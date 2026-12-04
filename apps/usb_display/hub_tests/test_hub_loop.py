"""Tests for the Workbench MCP client and the flash-verify loop verdict logic.

No Workbench, no hardware, no network: everything here runs against fakes.
"""
import json
import os
import sys
import tempfile
import unittest
from unittest.mock import patch
import uuid
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
import threading

BASE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BASE / "tools"))
sys.dont_write_bytecode = True

import shutil


def _tmpdir():
    """Workspace-local scratch dir.

    Two environment constraints decide this: the OS temp dir is outside the
    sandbox, and ``tempfile.mkdtemp`` yields a directory this process cannot
    write into. ``Path.mkdir`` with a unique name works.
    """
    root = BASE / "build" / ".test-tmp"
    root.mkdir(parents=True, exist_ok=True)
    for _ in range(100):
        candidate = root / ("case-" + uuid.uuid4().hex[:12])
        try:
            candidate.mkdir()
        except FileExistsError:
            continue
        return str(candidate)
    raise RuntimeError("could not allocate a scratch directory under %s" % root)


def _rmtree(path):
    shutil.rmtree(path, ignore_errors=True)

from workbench_mcp import (parse_rpc_body, RpcError, McpClient,
                           McpTransportError, McpToolError)


class _FakeMcp(BaseHTTPRequestHandler):
    """Scripted MCP server: each request pops the next canned response."""
    protocol_version = "HTTP/1.1"
    seen = []
    responses = []
    session_header = None

    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(length) or b"{}"
        payload = json.loads(raw)
        type(self).seen.append((self.path, dict(self.headers), payload))
        kind, obj = type(self).responses.pop(0)
        body = json.dumps(obj).encode()
        if kind == "json":
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
        elif kind == "sse":
            body = b"data: " + body + b"\n\n"
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
        else:                                     # notification, no body
            self.send_response(202)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if type(self).session_header:
            self.send_header("Mcp-Session-Id", type(self).session_header)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


class McpClientTest(unittest.TestCase):
    def setUp(self):
        _FakeMcp.seen = []
        _FakeMcp.session_header = None
        self.server = HTTPServer(("127.0.0.1", 0), _FakeMcp)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.url = "http://127.0.0.1:%d/mcp" % self.server.server_address[1]

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=5)

    def test_initialize_then_call_uses_session_header(self):
        _FakeMcp.session_header = "sess-42"
        _FakeMcp.responses = [
            ("json", {"jsonrpc": "2.0", "id": 1, "result": {"protocolVersion": "x"}}),
            ("empty", None),
            ("sse", {"jsonrpc": "2.0", "id": 2, "result": {
                "content": [{"type": "text", "text": "{\"ok\": 7}"}]}}),
        ]
        client = McpClient(self.url)
        client.initialize()
        self.assertEqual(client.call_tool("workbench.list_devices", {}), {"ok": 7})

        methods = [payload.get("method") for _, _, payload in _FakeMcp.seen]
        self.assertEqual(methods, ["initialize", "notifications/initialized", "tools/call"])
        # the notification carries no id
        self.assertNotIn("id", _FakeMcp.seen[1][2])
        # session header adopted from initialize and resent afterwards
        self.assertNotIn("Mcp-session-id", {k.lower(): v for k, v in _FakeMcp.seen[0][1].items()})
        last_headers = {k.lower(): v for k, v in _FakeMcp.seen[2][1].items()}
        self.assertEqual(last_headers.get("mcp-session-id"), "sess-42")

    def test_bearer_token_sent_only_when_given(self):
        _FakeMcp.responses = [
            ("json", {"jsonrpc": "2.0", "id": 1, "result": {}}),
            ("empty", None),
        ]
        McpClient(self.url, token="tok-abc").initialize()
        headers = {k.lower(): v for k, v in _FakeMcp.seen[0][1].items()}
        self.assertEqual(headers.get("authorization"), "Bearer tok-abc")

        _FakeMcp.seen = []
        _FakeMcp.responses = [
            ("json", {"jsonrpc": "2.0", "id": 1, "result": {}}),
            ("empty", None),
        ]
        McpClient(self.url).initialize()
        headers = {k.lower(): v for k, v in _FakeMcp.seen[0][1].items()}
        self.assertNotIn("authorization", headers)

    def test_tool_iserror_raises(self):
        _FakeMcp.responses = [
            ("json", {"jsonrpc": "2.0", "id": 1, "result": {}}),
            ("empty", None),
            ("json", {"jsonrpc": "2.0", "id": 2, "result": {
                "content": [{"type": "text", "text": "boom"}], "isError": True}}),
        ]
        client = McpClient(self.url)
        client.initialize()
        with self.assertRaises(McpToolError) as ctx:
            client.call_tool("workbench.burntool.execute", {})
        self.assertIn("boom", str(ctx.exception))

    def test_list_tools_returns_names(self):
        _FakeMcp.responses = [
            ("json", {"jsonrpc": "2.0", "id": 1, "result": {}}),
            ("empty", None),
            ("json", {"jsonrpc": "2.0", "id": 2, "result": {"tools": [
                {"name": "workbench.list_devices"},
                {"name": "workbench.burntool.execute"},
            ]}}),
        ]
        client = McpClient(self.url)
        client.initialize()
        self.assertEqual(client.list_tools(),
                         ["workbench.list_devices", "workbench.burntool.execute"])

    def test_connection_refused_is_transport_error(self):
        client = McpClient("http://127.0.0.1:1/mcp", timeout=2)
        with self.assertRaises(McpTransportError):
            client.initialize()


class ParseRpcBodyTest(unittest.TestCase):
    def test_plain_json(self):
        body = '{"jsonrpc":"2.0","id":3,"result":{"ok":true}}'
        self.assertEqual(parse_rpc_body(body, "application/json")["result"], {"ok": True})

    def test_sse_single_event(self):
        body = 'event: message\ndata: {"jsonrpc":"2.0","id":3,"result":{"ok":1}}\n\n'
        self.assertEqual(parse_rpc_body(body, "text/event-stream")["result"], {"ok": 1})

    def test_sse_skips_heartbeat_comment(self):
        body = (': heartbeat\n\n'
                'event: message\n'
                'data: {"jsonrpc":"2.0","id":3,"result":{"ok":2}}\n\n')
        self.assertEqual(parse_rpc_body(body, "text/event-stream")["result"], {"ok": 2})

    def test_sse_multiline_data_joined(self):
        body = 'data: {"jsonrpc":"2.0",\ndata: "id":3,"result":{"ok":3}}\n\n'
        self.assertEqual(parse_rpc_body(body, "text/event-stream")["result"], {"ok": 3})

    def test_sse_takes_matching_id_only(self):
        body = ('data: {"jsonrpc":"2.0","id":1,"method":"notifications/progress"}\n\n'
                'data: {"jsonrpc":"2.0","id":3,"result":{"ok":4}}\n\n')
        self.assertEqual(
            parse_rpc_body(body, "text/event-stream", want_id=3)["result"], {"ok": 4})

    def test_error_response_raises(self):
        body = '{"jsonrpc":"2.0","id":3,"error":{"code":-32601,"message":"Method not found"}}'
        with self.assertRaises(RpcError) as ctx:
            parse_rpc_body(body, "application/json")
        self.assertIn("Method not found", str(ctx.exception))


from hub_loop import (REQUIRED_TOOLS, MissingToolsError, require_tools,
                      resolve_image, parse_offset, find_slot, assert_fits,
                      ImageTooLargeError, evaluate_boot_log, parse_hub_status,
                      compare_identity, run_step, StepFailed, build_env,
                      MissingPasswordError, run_loop, RunResult, wait_for_boot, read_log,
                      SERIAL_ENDPOINT, EXIT_OK, EXIT_BOOT, EXIT_ENV,
                      EXIT_FLASH, EXIT_IDENTITY, read_device_slot)

class RequireToolsTest(unittest.TestCase):
    def test_all_present_passes(self):
        require_tools(list(REQUIRED_TOOLS))

    def test_missing_reports_names_and_available(self):
        with self.assertRaises(MissingToolsError) as ctx:
            require_tools(["workbench.list_devices"], required=REQUIRED_TOOLS)
        msg = str(ctx.exception)
        self.assertIn("workbench.termlink.log", msg)
        self.assertIn("workbench.list_devices", msg)


class ResolveImageTest(unittest.TestCase):
    def test_reads_image_name_field(self):
        d = _tmpdir()
        self.addCleanup(_rmtree, d)
        p = Path(d)
        (p / "spl_with_zero_withoutHS_v2.99.7.bin").write_bytes(b"x" * 10)
        (p / "build-info-withoutHS.json").write_text(
            json.dumps({"image_name": "spl_with_zero_withoutHS_v2.99.7.bin"}))
        self.assertEqual(resolve_image(p).name, "spl_with_zero_withoutHS_v2.99.7.bin")

    def test_missing_receipt_raises(self):
        d = _tmpdir()
        self.addCleanup(_rmtree, d)
        with self.assertRaises(FileNotFoundError):
            resolve_image(Path(d))


class SlotTest(unittest.TestCase):
    def test_parse_offset_hex_and_int(self):
        self.assertEqual(parse_offset("0x400000"), 4194304)
        self.assertEqual(parse_offset(4194304), 4194304)
        self.assertEqual(parse_offset("0x0"), 0)

    def test_find_slot_by_name(self):
        parts = [{"name": "uboot", "offset": "0x0", "size": "0x400000"},
                 {"name": "data", "offset": "0x400000", "size": "0xC00000"}]
        self.assertEqual(find_slot(parts, "uboot"), (0, 4194304))

    def test_find_slot_missing_raises(self):
        with self.assertRaises(KeyError):
            find_slot([{"name": "data", "offset": "0x0", "size": "0x100"}], "uboot")

    def test_image_too_large_aborts(self):
        with self.assertRaises(ImageTooLargeError):
            assert_fits(image_size=9517360, slot_offset=0, slot_size=4194304)

    def test_image_fits(self):
        assert_fits(image_size=826776, slot_offset=0, slot_size=4194304)


class EvaluateBootLogTest(unittest.TestCase):
    def test_pass_when_both_present(self):
        lines = ["spl ok!", "image entry point:80000080",
                 "[0.391032][INFO][init.c:226] payload entered",
                 "[0.434609][INFO][init.c:190] start FreeRTOS scheduler"]
        v = evaluate_boot_log(lines)
        self.assertTrue(v.booted)
        self.assertEqual(v.missing, [])

    def test_line_numbers_do_not_matter(self):
        lines = ["[0.740018][INFO][init.c:230] payload entered",
                 "[0.750973][INFO][init.c:194] start FreeRTOS scheduler"]
        self.assertTrue(evaluate_boot_log(lines).booted)

    def test_fail_when_second_missing(self):
        v = evaluate_boot_log(["[0.39][INFO][init.c:226] payload entered"])
        self.assertFalse(v.booted)
        self.assertIn("start FreeRTOS scheduler", v.missing)

    def test_only_last_boot_segment_counts(self):
        lines = ["spl ok!", "image entry point:80000080",
                 "[0.3][INFO][init.c:226] payload entered",
                 "[0.4][INFO][init.c:190] start FreeRTOS scheduler",
                 "spl ok!", "image entry point:80000080", "garbage", "hang"]
        v = evaluate_boot_log(lines)
        self.assertFalse(v.booted)
        self.assertIn("start FreeRTOS scheduler", v.missing)

    def test_empty_log_fails(self):
        self.assertFalse(evaluate_boot_log([]).booted)

    def test_negative_marker_reported_but_does_not_flip_pass(self):
        lines = ["spl ok!", "[0.3] payload entered",
                 "[0.4] start FreeRTOS scheduler", "Kernel panic - not syncing"]
        v = evaluate_boot_log(lines)
        self.assertTrue(v.booted)
        self.assertIn("Kernel panic", " ".join(v.hits))


class IdentityTest(unittest.TestCase):
    RECEIPT = {"theme": "endfield", "theme_version": "1.0.0", "api": 1, "core": "2.16.1"}

    def test_parse_two_lines(self):
        text = ("MUSIC active=0 seq=1\r\n"
                "HUB theme=endfield theme_version=1.0.0 api=1\r\n"
                "HUB v2.16.1 home=0 settings=0 sync=3\r\n")
        self.assertEqual(parse_hub_status(text),
                         {"theme": "endfield", "theme_version": "1.0.0",
                          "api": 1, "core": "2.16.1"})

    def test_match(self):
        text = "HUB theme=endfield theme_version=1.0.0 api=1\r\nHUB v2.16.1 x=1\r\n"
        v = compare_identity(text, self.RECEIPT)
        self.assertEqual(v.state, "match")
        self.assertEqual(v.mismatches, [])

    def test_mismatch_lists_fields(self):
        text = "HUB theme=steampunk theme_version=1.0.0 api=1\r\nHUB v2.15.0 x=1\r\n"
        v = compare_identity(text, self.RECEIPT)
        self.assertEqual(v.state, "mismatch")
        joined = " ".join(v.mismatches)
        self.assertIn("theme", joined)
        self.assertIn("core", joined)

    def test_no_output_is_skipped(self):
        self.assertEqual(compare_identity("", self.RECEIPT).state, "skipped")
        self.assertEqual(compare_identity("/ $ \r\n", self.RECEIPT).state, "skipped")

    def test_noise_does_not_hide_mismatch(self):
        text = ("[1.2][INFO][x.c:1] noise\r\n"
                "HUB theme=endfield theme_version=9.9.9 api=1\r\n"
                "HUB v2.16.1 y=2\r\n")
        self.assertEqual(compare_identity(text, self.RECEIPT).state, "mismatch")

    def test_ansi_escapes_tolerated(self):
        text = "\x1b[32mHUB theme=endfield theme_version=1.0.0 api=1\x1b[0m\r\nHUB v2.16.1 z=1\r\n"
        self.assertEqual(compare_identity(text, self.RECEIPT).state, "match")


class RunStepTest(unittest.TestCase):
    def test_success_tees_output_to_log(self):
        d = _tmpdir()
        self.addCleanup(_rmtree, d)
        log = Path(d) / "build.log"
        run_step("build", [sys.executable, "-c", "print('hello build')"],
                 Path(d), dict(os.environ), log)
        self.assertIn("hello build", log.read_text(encoding="utf-8"))

    def test_nonzero_raises_with_exit_code(self):
        d = _tmpdir()
        self.addCleanup(_rmtree, d)
        log = Path(d) / "build.log"
        with self.assertRaises(StepFailed) as ctx:
            run_step("build", [sys.executable, "-c", "import sys; sys.exit(3)"],
                     Path(d), dict(os.environ), log)
        self.assertEqual(ctx.exception.exit_code, 3)
        self.assertIn("build", str(ctx.exception))


class BuildEnvTest(unittest.TestCase):
    def test_password_optional_with_key_auth(self):
        """No password is fine: sync_build falls back to the SSH key."""
        env = build_env({"PATH": "/x"})
        self.assertNotIn("HUB_SSH_PASSWORD", env)
        self.assertEqual(env["PATH"], "/x")

    def test_passes_password_through(self):
        self.assertEqual(build_env({"HUB_SSH_PASSWORD": "s3cret",
                                    "PATH": "/x"})["HUB_SSH_PASSWORD"], "s3cret")


class FakeClient(object):
    """Scripted MCP client: answers by tool name, records every call."""

    def __init__(self, tools=None, answers=None, log_sequence=None, raise_for=()):
        self.tools = list(REQUIRED_TOOLS) if tools is None else list(tools)
        self.answers = answers or {}
        self.log_sequence = list(log_sequence or [])
        self.raise_for = set(raise_for)
        self.calls = []

    def list_tools(self):
        return self.tools

    def call_tool(self, name, arguments=None):
        self.calls.append((name, arguments or {}))
        if name in self.raise_for:
            from workbench_mcp import McpToolError
            raise McpToolError("%s 失败: PMT Mini serial controls are not available"
                               " in this operation path" % name)
        handler = self.answers.get(name)
        if callable(handler):
            return handler(arguments or {})
        if handler is not None:
            return handler
        if name == "workbench.termlink.log":
            if self.log_sequence:
                return self.log_sequence.pop(0)
            return {"lines": []}
        return {}

    def called(self, name):
        return [args for tool, args in self.calls if tool == name]


READY_BOOT = {
    "lines": ["spl ok!", "image entry point:80000080",
              "[0.391032][INFO][init.c:226] payload entered",
              "[0.434609][INFO][init.c:190] start FreeRTOS scheduler"],
    "file": {"available": True, "lines": []},
}

IDENTITY_OK = {"text": "HUB theme=endfield theme_version=1.0.0 api=1\r\n"
                       "HUB v2.16.1 home=1\r\n"}


def _options(**overrides):
    opts = {
        "theme": "endfield",
        "device": "test",
        "from_flash": True,
        "only_capture": False,
        "no_reset": False,
        "skip_flash": False,
        "auto_stop_workbench": False,
        "runs_dir": None,
        "artifacts_dir": None,
        "boot_timeout": 2.0,
        "settle_seconds": 0.0,
        "poll_interval": 0.0,
        "target_timeout": 1.0,
        "command_timeout": 1.0,
    }
    opts.update(overrides)
    return opts


def _cfg_file(size="0x400000"):
    path = Path(_tmpdir()) / "G32S10_sfc_nand.cfg"
    path.write_text(
        "[meta]\nchip=G32S10\n\n[storage.nand]\n"
        'Partition0="uboot,0x0,%s,0,MTD_MODE,1,C:\\img.bin"\n'
        'Partition1="data,%s,0xC00000,0,MTD_MODE,0,"\n' % (size, size),
        encoding="utf-8")
    return path


class OrchestrationTest(unittest.TestCase):
    def setUp(self):
        d = _tmpdir()
        self.addCleanup(_rmtree, d)
        self.runs = Path(d) / "runs"
        os.environ["HUB_SSH_PASSWORD"] = "test-only"

    def _artifacts(self, theme="endfield", core="2.16.1", payload=826776):
        d = _tmpdir()
        self.addCleanup(_rmtree, d)
        theme_dir = Path(d) / theme
        theme_dir.mkdir(parents=True)
        name = "spl_with_zero_withoutHS_v%s.bin" % core
        (theme_dir / name).write_bytes(b"\0" * payload)
        receipt = {"theme": theme, "theme_version": "1.0.0", "api": 1,
                   "core": core, "image_name": name}
        (theme_dir / "build-info.json").write_text(json.dumps(receipt))
        (theme_dir / "build-info-withoutHS.json").write_text(json.dumps(receipt))
        return Path(d)

    def _device_cfg(self, size="0x400000"):
        path = self.runs.parent / "G32S10_sfc_nand.cfg"
        path.write_text(
            "[meta]\nchip=G32S10\n\n[storage.nand]\n"
            'Partition0="uboot,0x0,%s,0,MTD_MODE,1,C:\\img.bin"\n'
            'Partition1="data,%s,0xC00000,0,MTD_MODE,0,"\n' % (size, size),
            encoding="utf-8")
        return path

    def _answers(self, size="0x400000", identity=None):
        return {
            "workbench.list_devices": {"devices": [{"name": "test"}]},
            "workbench.burntool.list_configs": {"chips": [
                {"chip": "G32S10", "defaultStorage": "nand"}]},
            "workbench.burntool.config_show": {"partitions": [
                {"name": "uboot", "offset": "0x0", "size": size}]},
            "workbench.burntool.list_devices": {"targets": [{"id": "usb:x"}]},
            "workbench.burntool.plan": {"ok": True},
            "workbench.burntool.execute": {"operationId": "op-1"},
            "workbench.operation.wait": {"state": "succeeded"},
            "workbench.termlink.command": identity or IDENTITY_OK,
        }

    def _run(self, boot=None, identity=None, size="0x400000",
             raise_for=(), tools=None, **option_overrides):
        client = FakeClient(
            tools=tools,
            answers=self._answers(size=size, identity=identity),
            log_sequence=[{"lines": [], "latestSeq": 100},
                          boot if boot is not None else
                          dict(READY_BOOT, latestSeq=200)],
            raise_for=raise_for)
        return run_loop(_options(runs_dir=self.runs,
                                 device_cfg=self._device_cfg(size),
                                 artifacts_dir=self._artifacts(),
                                 **option_overrides), client), client

    def test_happy_path_returns_0_and_writes_evidence(self):
        result, _ = self._run()
        self.assertEqual(result.exit_code, EXIT_OK, result.verdict)
        files = list(self.runs.glob("*/verdict.json"))
        self.assertEqual(len(files), 1)
        saved = json.loads(files[0].read_text(encoding="utf-8"))
        self.assertTrue(saved["boot"]["booted"])
        self.assertEqual(saved["identity"]["state"], "match")
        self.assertEqual(saved["image"]["bytes"], 826776)

    def test_boot_failure_returns_3(self):
        result, _ = self._run(boot={"lines": ["spl ok!", "hang"],
                                    "latestSeq": 200})
        self.assertEqual(result.exit_code, EXIT_BOOT)

    def test_identity_mismatch_returns_5(self):
        wrong = {"text": "HUB theme=steampunk theme_version=1.0.0 api=1\r\n"
                         "HUB v2.16.1 x=1\r\n"}
        result, _ = self._run(identity=wrong)
        self.assertEqual(result.exit_code, EXIT_IDENTITY)

    def test_image_too_large_returns_2_and_never_flashes(self):
        result, client = self._run(size="0x1000")
        self.assertEqual(result.exit_code, EXIT_FLASH)
        self.assertEqual(client.called("workbench.burntool.execute"), [])

    def test_missing_tool_returns_4(self):
        result, _ = self._run(tools=["workbench.list_devices"])
        self.assertEqual(result.exit_code, EXIT_ENV)

    def test_missing_identity_is_a_failed_verification(self):
        result, _ = self._run(identity={"text": "/ $ \r\n"})
        self.assertEqual(result.exit_code, EXIT_IDENTITY)
        self.assertTrue(result.verdict["boot"]["booted"])
        self.assertEqual(result.verdict["identity"]["state"], "skipped")

    def test_quiesces_active_display_before_capture_reset(self):
        def shell(args):
            if args["command"] == "usb_display stop":
                return {"text": "usb_display stop: ok (0)\r\n/ $ "}
            return {"text": "usb_display: running=1 sample=8\r\n" + IDENTITY_OK["text"]}

        with patch("hub_loop.time.sleep"):
            result, client = self._run(identity=shell, skip_flash=True, serial_port="COM18")

        commands = client.called("workbench.termlink.command")
        self.assertEqual([args["command"] for args in commands],
                         ["usb_display status", "usb_display stop", "usb_display status"])
        self.assertTrue(all(args["serialEndpointId"].endswith(":COM18") for args in commands))
        steps = [name for name, _ in client.calls]
        cycle = steps.index("workbench.powercontrol.cycle")
        stop = next(i for i, (_, args) in enumerate(client.calls)
                    if args.get("command") == "usb_display stop")
        self.assertLess(stop, cycle)
        self.assertEqual(result.verdict["pre_reset_display"]["state"], "stopped")
        self.assertEqual(result.exit_code, EXIT_OK)

    def test_capture_without_reset_leaves_the_display_alone(self):
        result, client = self._run(only_capture=True, no_reset=True)
        self.assertNotIn("pre_reset_display", result.verdict)
        self.assertEqual([args["command"] for args in client.called("workbench.termlink.command")],
                         ["usb_display status"])

    def test_serial_calls_pin_com21(self):
        _, client = self._run()
        for args in client.called("workbench.termlink.log"):
            self.assertEqual(args.get("serialEndpointId"), SERIAL_ENDPOINT)

    def test_unavailable_power_still_captures(self):
        """With every reset path refused, the loop still judges the log."""
        with patch('hub_loop._pulse_dtr', return_value=(False, 'test port busy')):
            result, _ = self._run(raise_for={"workbench.powercontrol.cycle"},
                                  auto_stop_workbench=False)
        self.assertEqual(result.exit_code, EXIT_OK, result.verdict)
        self.assertFalse(result.verdict["reset"]["ok"])
        self.assertTrue(result.verdict["reset"]["manual"])
        self.assertTrue(result.verdict["boot"]["booted"])

    def test_no_reset_skips_powercontrol(self):
        result, client = self._run(no_reset=True)
        self.assertEqual(result.exit_code, EXIT_OK)
        self.assertEqual(client.called("workbench.powercontrol.cycle"), [])

    def test_reset_via_reported(self):
        result, _ = self._run()
        self.assertEqual(result.verdict["reset"]["via"], "powercontrol.cycle")

    def test_device_slot_wins_over_config_show(self):
        """The device layer decides, even when config_show reports less."""
        result, _ = self._run(size="0x100000")
        self.assertEqual(result.exit_code, EXIT_OK, result.verdict)
        self.assertEqual(result.verdict["slot"]["size"], 0x100000)
        self.assertEqual(result.verdict["slot"]["source"], "device-config")

    def test_default_device_cfg_path_builds(self):
        """The default cfg path must be a real Path, not a Path%tuple error."""
        client = FakeClient(answers=self._answers(),
                            log_sequence=[{"lines": [], "latestSeq": 100},
                                          dict(READY_BOOT, latestSeq=200)])
        result = run_loop(_options(runs_dir=self.runs,
                                   device_cfg=None,
                                   artifacts_dir=self._artifacts()), client)
        # Whatever it resolves to, composing the path must not crash.
        self.assertIn(result.exit_code,
                      (EXIT_OK, EXIT_FLASH, EXIT_ENV, EXIT_BOOT))
        self.assertNotIn("unsupported operand",
                         json.dumps(result.verdict, default=str))


class StaleBootTest(unittest.TestCase):
    """A boot that finished before the run began must never pass."""

    STALE = ["spl ok!", "image entry point:80000080",
             "[0.389032][INFO][init.c:226] payload entered",
             "[0.432602][INFO][init.c:190] start FreeRTOS scheduler",
             "/ $ ", "/ $ "]
    FRESH = ["/ $  spl ok!", "image entry point:80000080",
             "[0.390032][INFO][init.c:226] payload entered",
             "[0.433605][INFO][init.c:190] start FreeRTOS scheduler"]

    def _client(self, pages):
        class _C(object):
            def __init__(self):
                self.pages = list(pages)
                self.calls = []

            def call_tool(self, name, args=None):
                self.calls.append((name, args or {}))
                if name == "workbench.termlink.log":
                    return self.pages.pop(0) if len(self.pages) > 1 else self.pages[0]
                return {}
        return _C()

    def test_stale_boot_is_not_accepted(self):
        client = self._client([{"lines": self.STALE, "latestSeq": 100}])
        options = {"boot_timeout": 0.2, "settle_seconds": 0.0, "poll_interval": 0.0}
        transcript, boot = wait_for_boot(client, "test", options,
                                         out=lambda m: None,
                                         baseline_seq=100)
        self.assertFalse(boot.booted)
        self.assertTrue(any("基线之后没有新输出" in r for r in boot.reasons))

    def test_new_boot_after_baseline_is_accepted(self):
        stale_page = {"lines": self.STALE, "latestSeq": 100}
        fresh_page = {"lines": self.STALE + self.FRESH, "latestSeq": 140}
        client = self._client([stale_page, fresh_page])
        options = {"boot_timeout": 5.0, "settle_seconds": 0.0, "poll_interval": 0.0}
        transcript, boot = wait_for_boot(client, "test", options,
                                         out=lambda m: None,
                                         baseline_seq=100)
        self.assertTrue(boot.booted)
        self.assertEqual(boot.missing, [])

    def test_zero_baseline_judges_whole_buffer(self):
        client = self._client([{"lines": self.STALE, "latestSeq": 100}])
        options = {"boot_timeout": 0.2, "settle_seconds": 0.0, "poll_interval": 0.0}
        _, boot = wait_for_boot(client, "test", options, out=lambda m: None,
                                baseline_seq=0)
        self.assertTrue(boot.booted)

    def test_boot_must_settle_before_passing(self):
        """Markers present but still streaming must not count as a finished boot."""
        pages = [
            {"lines": self.STALE, "latestSeq": 100},
            {"lines": self.STALE + self.FRESH, "latestSeq": 150},
            {"lines": self.STALE + self.FRESH + ["[3.0] still printing"],
             "latestSeq": 200},
        ]
        client = self._client(pages)
        options = {"boot_timeout": 3.0, "settle_seconds": 60.0,
                   "poll_interval": 0.0}
        _, boot = wait_for_boot(client, "test", options, out=lambda m: None,
                                baseline_seq=100)
        self.assertFalse(boot.booted)
        self.assertTrue(any("仍在持续输出" in r for r in boot.reasons))


if __name__ == "__main__":
    unittest.main()
