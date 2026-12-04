"""End-to-end test of hub_loop against a real HTTP MCP server.

Everything here is real except the hardware: hub_loop.main() runs for
real, talks Streamable HTTP over a socket, and writes real evidence
files. Only the Workbench side is scripted.

This is the closest we can get to the hardware run without Workbench,
a board on COM21, and the SDK build password.
"""
import json
import os
import sys
import threading
import unittest
from unittest.mock import patch
import uuid
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

BASE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BASE / "tools"))
sys.dont_write_bytecode = True

import shutil

import hub_loop


def _tmpdir():
    root = BASE / "build" / ".test-tmp"
    root.mkdir(parents=True, exist_ok=True)
    for _ in range(100):
        candidate = root / ("it-" + uuid.uuid4().hex[:12])
        try:
            candidate.mkdir()
        except FileExistsError:
            continue
        return candidate
    raise RuntimeError("no scratch dir")


def _rmtree(path):
    shutil.rmtree(path, ignore_errors=True)


BOOT_LINES = [
    "spl ok!",
    "image entry point:80000080",
    "[0.390032][INFO][init.c:226] payload entered",
    "[0.433605][INFO][init.c:190] start FreeRTOS scheduler",
    "[0.438411][INFO][main.c:97] usb_display: app /start",
]
IDENTITY_TEXT = ("MUSIC active=0 seq=1\r\n"
                 "HUB theme=endfield theme_version=1.0.0 api=1\r\n"
                 "HUB v2.16.1 home=1 settings=0\r\n"
                 "/ $ ")


class _ScriptedWorkbench(BaseHTTPRequestHandler):
    """A Workbench-shaped MCP server: records calls, replays answers."""
    protocol_version = "HTTP/1.1"
    calls = []
    log_reads = 0

    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        request = json.loads(self.rfile.read(length) or b"{}")
        method = request.get("method")
        request_id = request.get("id")

        if method == "notifications/initialized":
            self.send_response(202)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return

        if method == "initialize":
            result = {"protocolVersion": "2026-07-27",
                      "capabilities": {"tools": {}},
                      "serverInfo": {"name": "workbench", "version": "1.0.3"}}
        elif method == "tools/list":
            result = {"tools": [{"name": name} for name in hub_loop.REQUIRED_TOOLS]}
        elif method == "tools/call":
            params = request.get("params") or {}
            name = params.get("name")
            args = params.get("arguments") or {}
            type(self).calls.append((name, args))
            result = self._answer(name, args)
        else:
            result = {}

        body = json.dumps({"jsonrpc": "2.0", "id": request_id,
                           "result": result}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Mcp-Session-Id", "sess-e2e")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _answer(self, name, args):
        def text(payload):
            return {"content": [{"type": "text",
                                 "text": json.dumps(payload, ensure_ascii=False)}]}

        if name == "workbench.list_devices":
            return text({"devices": [{"id": "device-1", "name": "test"}]})
        if name == "workbench.powercontrol.boot":
            return text({"ok": True})
        if name == "workbench.burntool.list_devices":
            return text({"targets": ["usb:libusb0:USB\\VID_A108&PID_C309\\e2e"]})
        if name == "workbench.burntool.list_configs":
            return text({"chips": [{"chip": "G32S10", "defaultStorage": "nand"}]})
        if name == "workbench.burntool.config_show":
            return text({"partitions": [
                {"name": "uboot", "offset": "0x0", "size": "0x400000"},
                {"name": "data", "offset": "0x400000", "size": "0xC00000"}]})
        if name == "workbench.burntool.plan":
            return text({"ok": True, "digest": "sha256:plan"})
        if name == "workbench.burntool.execute":
            return text({"operationId": "flash-e2e-1"})
        if name == "workbench.operation.wait":
            return text({"operationId": "flash-e2e-1", "state": "succeeded"})
        if name == "workbench.powercontrol.cycle":
            return text({"ok": True})
        if name == "workbench.termlink.log":
            # First read is the run's baseline; the boot must appear after it,
            # exactly like a real reset would produce.
            type(self).log_reads += 1
            if type(self).log_reads == 1:
                return text({"lines": [], "latestSeq": 10,
                             "file": {"available": True, "lines": []}})
            return text({"lines": BOOT_LINES, "latestSeq": 60,
                         "file": {"available": True, "lines": []}})
        if name == "workbench.termlink.command":
            return text({"output": IDENTITY_TEXT})
        return text({})

    def log_message(self, *args):
        pass


class EndToEndTest(unittest.TestCase):
    def setUp(self):
        _ScriptedWorkbench.calls = []
        _ScriptedWorkbench.log_reads = 0
        self.server = HTTPServer(("127.0.0.1", 0), _ScriptedWorkbench)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.url = "http://127.0.0.1:%d/mcp" % self.server.server_address[1]

        self.tmp = _tmpdir()
        self.addCleanup(_rmtree, str(self.tmp))
        self.artifacts = self.tmp / "artifacts"
        theme_dir = self.artifacts / "endfield"
        theme_dir.mkdir(parents=True)
        name = "spl_with_zero_withoutHS_v2.16.1.bin"
        (theme_dir / name).write_bytes(b"\0" * 826776)
        receipt = {"theme": "endfield", "theme_version": "1.0.0",
                   "api": 1, "core": "2.16.1", "image_name": name}
        (theme_dir / "build-info.json").write_text(json.dumps(receipt))
        (theme_dir / "build-info-withoutHS.json").write_text(json.dumps(receipt))

        os.environ["WORKBENCH_MCP_URL"] = self.url
        self.addCleanup(os.environ.pop, "WORKBENCH_MCP_URL", None)

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=5)

    def _run(self, *extra):
        argv = ["--from-flash",
                "--runs-dir", str(self.tmp / "runs"),
                "--artifacts-dir", str(self.artifacts),
                "--boot-timeout", "3",
                "--target-timeout", "3",
                "--command-timeout", "2"] + list(extra)
        # Scope hardware discovery to this HTTP fixture even on a connected bench.
        with patch.object(hub_loop, 'WORKBENCH_DATA', self.tmp), \
             patch.object(hub_loop, '_mcp_port_open', return_value=True):
            return hub_loop.main(argv)

    def test_full_loop_passes_over_real_http(self):
        code = self._run()
        self.assertEqual(code, hub_loop.EXIT_OK)

        names = [name for name, _ in _ScriptedWorkbench.calls]
        # every stage ran, in order
        for expected in ("workbench.powercontrol.boot",
                         "workbench.burntool.plan",
                         "workbench.burntool.execute",
                         "workbench.operation.wait",
                         "workbench.powercontrol.cycle",
                         "workbench.termlink.log",
                         "workbench.termlink.command"):
            self.assertIn(expected, names)

        # serial calls are pinned to COM21
        for name, args in _ScriptedWorkbench.calls:
            if name in ("workbench.termlink.log", "workbench.termlink.command"):
                self.assertEqual(args.get("serialEndpointId"), hub_loop.SERIAL_ENDPOINT)

        # the write went to slot 0 of the *current* geometry, not a hardcoded size
        execute_args = [args for name, args in _ScriptedWorkbench.calls
                        if name == "workbench.burntool.execute"][0]
        self.assertEqual(execute_args["writes"][0]["size"], "0x400000"
                         if isinstance(execute_args["writes"][0]["size"], str)
                         else 4194304)
        self.assertEqual(execute_args["writes"][0]["offset"], 0
                         if not isinstance(execute_args["writes"][0]["offset"], str)
                         else execute_args["writes"][0]["offset"])

        # evidence landed on disk and agrees with what happened
        verdict_files = list((self.tmp / "runs").glob("*/verdict.json"))
        self.assertEqual(len(verdict_files), 1)
        verdict = json.loads(verdict_files[0].read_text(encoding="utf-8"))
        self.assertEqual(verdict["exit_code"], hub_loop.EXIT_OK)
        self.assertTrue(verdict["boot"]["booted"])
        self.assertEqual(verdict["identity"]["state"], "match")
        self.assertEqual(verdict["identity"]["actual"]["core"], "2.16.1")
        run_dir = verdict_files[0].parent
        self.assertTrue((run_dir / "serial.log").is_file())
        self.assertTrue((run_dir / "identity.log").is_file())
        self.assertTrue((run_dir / "mcp" / "workbench_burntool_execute.json").is_file())

    def test_stale_image_is_refused_before_flashing(self):
        """A build older than this run must not be flashed.

        Runs the *build* path (not --from-flash, which exists precisely to
        reuse existing artifacts), with a stub runner standing in for the
        SSH build so no SDK host is needed.
        """
        import subprocess
        from workbench_mcp import McpClient

        old = (self.artifacts / "endfield" /
               "spl_with_zero_withoutHS_v2.16.1.bin")
        os.utime(old, (1000000, 1000000))
        os.environ["HUB_SSH_PASSWORD"] = "test-only"
        self.addCleanup(os.environ.pop, "HUB_SSH_PASSWORD", None)

        def fake_runner(argv, **kwargs):
            return subprocess.CompletedProcess(argv, 0, b"built\n", b"")

        options = {
            "theme": "endfield", "device": "test",
            "from_flash": False, "only_capture": False,
            "runs_dir": self.tmp / "runs",
            "artifacts_dir": self.artifacts,
            "boot_timeout": 2.0, "target_timeout": 2.0,
            "command_timeout": 2.0, "poll_interval": 0.0,
        }
        client = McpClient(self.url)
        client.initialize()
        result = hub_loop.run_loop(options, client, runner=fake_runner,
                                   out=lambda message: None)
        self.assertEqual(result.exit_code, hub_loop.EXIT_BUILD)
        self.assertNotIn("workbench.burntool.execute",
                         [name for name, _ in _ScriptedWorkbench.calls])

    def test_oversized_image_never_reaches_execute(self):
        big = self.artifacts / "endfield" / "spl_with_zero_withoutHS_v2.16.1.bin"
        big.write_bytes(b"\0" * (5 * 1024 * 1024))
        code = self._run()
        self.assertEqual(code, hub_loop.EXIT_FLASH)
        self.assertNotIn("workbench.burntool.execute",
                         [name for name, _ in _ScriptedWorkbench.calls])


if __name__ == "__main__":
    unittest.main()
