"""Offline acceptance of the UART decoder, boot gates and PID filtering."""
import contextlib
import hashlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import flash_com18 as flash
import verify_com18 as verify

HASH = "0123456789ab"
READY = f"CPR ready version=1.0.0 hash={HASH} width=480 height=854 lcd_hz=60 touch=1 nand=1"
PROGRESS = "seq=5 crc=f5de7743 mode=1 stage=3 frame=718 gold=2301 gems=32 coins=156"
IDENT = f"CPR identity=1.0.0 hash={HASH} width=480 height=854 lcd_hz=60 ready=1 touch=1 nand=1"
FPS = ("CPR fps elapsed_us=3000000 presented=179 fps=59.66 samples=179 draw_errors=0 swap_errors=0 "
       "draw_bins=0,179,0,0,0 pan_bins=0,0,179,0,0 "
       "heap_free=123456 draw_p50_us=5000 draw_p95_us=6000 draw_max_us=7000 "
       "pan_p50_us=9000 pan_p95_us=10000")
BENCH = " ".join(f"{kind}_{stat}_us=100" for kind in ("draw", "logic")
                 for stat in ("mean", "p50", "p95", "max"))


class SerialReplay:
    """Fragment responses across arbitrary UART reads, including split RLE lines."""
    data = b""
    rebooted = False
    tab = 0
    shots = 0
    commits = 0

    def reset_input_buffer(self):
        self.data = b""

    @property
    def in_waiting(self):
        return min(997, len(self.data))

    def read(self, n):
        if not self.data:
            raise RuntimeError("Unexpected UART read")
        chunk, self.data = self.data[:n], self.data[n:]
        return chunk

    def flush(self):
        pass

    @property
    def dtr(self):
        return self._reset

    @dtr.setter
    def dtr(self, value):
        if not value and self._reset and not self.rts:
            self.rebooted = True
            self.data = f"payload entered\n{READY} save_loaded=1 gold=2301 stage=3\n".encode()
        self._reset = value

    def write(self, message):
        cmd = message.decode().strip()[4:]
        if cmd == "identity":
            r = IDENT + " demo=1 demo_shots=32 mode=1 stage=3 coins=158"
            if self.rebooted:
                r += " save_loaded=1 " + " ".join("boot_" + f for f in PROGRESS.split())
        elif cmd == "bench 60":
            r = "\n".join(f"CPR bench scene={k} frames=60 {BENCH}" for k in ("adventure", "jp"))
        elif cmd.startswith("fps"):
            r = FPS
        elif cmd.startswith("touch"):
            if "down" in cmd:
                self.tab ^= 1
            r = f"CPR touch ok tab={self.tab}"
        elif cmd == "shot":
            self.data = frames[self.shots * 2].encode()
            self.shots += 1
            return
        elif cmd.startswith("save "):
            r = f"CPR {cmd} ready=1 busy=0 rc=0 err=0 slots=[1013,1012] "
            if "flush" in cmd:
                r += "active=1 seq=3"
            else:
                self.commits += 1
                r += f"active={self.commits-1} length=3228 " + PROGRESS.replace("seq=5", f"seq={3+self.commits}")
        else:
            r = f"CPR {cmd.split()[0]} ok demo=1 paused=1 shock=90 wheel=140"
        self.data = message + r.encode() + b"\r\n$ "


class BoardTools(unittest.TestCase):
    def test_rle(self):
        for i in range(2):
            image, _ = verify.decode_frame(frames[i].splitlines(), bool(i))
            self.assertEqual(image.size, [(240, 427), (480, 854)][i])
        for bad in [frames[0].replace("start=0", "start=1", 1),
                    frames[0].replace("checksum=", "checksum=0"),
                    frames[0].replace("data=", "data=00ffff", 1)]:
            with self.assertRaises(RuntimeError):
                verify.decode_frame(bad.splitlines())

    def test_replay(self):
        with tempfile.TemporaryDirectory() as d, patch.object(verify.time, "sleep"), \
                contextlib.redirect_stdout(io.StringIO()):
            report = {}
            verify.verify(SerialReplay(), HASH, Path(d), False, False, report)
            self.assertEqual(len(list(Path(d).glob("*.png"))), 2)
            report["rebooted"]["boot_crc"] = "bad"
            with self.assertRaises(RuntimeError):
                verify.compare_save(report["saved"], report["ready"], report["rebooted"])

    def test_gates(self):
        for wrong in [FPS.replace("179", "159"), FPS.replace("errors=0", "errors=1")]:
            with self.assertRaises(RuntimeError):
                verify.validate_fps(verify.fields(wrong))
        with contextlib.redirect_stdout(io.StringIO()):
            for lines in [[READY], ["payload entered", READY.replace(HASH, "stale")]]:
                with self.assertRaises(RuntimeError):
                    flash.check_boot(lines, HASH)
        flash.require_success({"state": "succeeded"})
        for bad in [{}, {"state": "running"}, {"status": "failed"}, {"state": "completed", "error": 1}]:
            with self.assertRaises(RuntimeError):
                flash.require_success(bad)
        self.assertTrue(flash.target_present({"targets": ["USB\\VID_A108&PID_C309"]}))
        self.assertFalse(flash.target_present({"targets": ["unrelated"]}))
        with self.assertRaises(RuntimeError):
            flash.target_present({"targets": ["one", "two"]})

    def test_image(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "spl_with_zero.bin"
            path.write_bytes(b"sample")
            sha = hashlib.sha256(path.read_bytes()).hexdigest()
            (Path(d) / "cpr_manifest.txt").write_text(f"{flash.source_identity()} {sha}\n")
            self.assertEqual(flash.check_image(path), flash.source_identity())
            for invalid in (b"stale", b"", bytes(4194305)):
                path.write_bytes(invalid)
                with self.assertRaises(ValueError):
                    flash.check_image(path)

    def test_partition_plan(self):
        for slot in ("0x400000", "0x77E0000"):
            with self.subTest(slot=slot):
                self.check_partition_plan(slot)

    def check_partition_plan(self, slot):
        # No process, socket or serial access. Exercise the real planner inputs.
        with tempfile.TemporaryDirectory() as d, contextlib.ExitStack() as stack:
            root = Path(d)
            path = root / "spl_with_zero.bin"
            path.write_bytes(b"build")
            sha = hashlib.sha256(path.read_bytes()).hexdigest()
            expected = flash.source_identity()
            (root / "cpr_manifest.txt").write_text(f"{expected} {sha}\n")
            cfg = root / "Workbench/test/burn-config/G32S10/G32S10_sfc_nand.cfg"
            cfg.parent.mkdir(parents=True)
            cfg.write_text(f'[storage.nand]\nPartition0="uboot,0x0,{slot},"\n'
                           'Partition1="data,0x77e0000,0x780000,"\n')
            stack.enter_context(patch.object(flash, "WORKBENCH_103_DATA", root))
            stack.enter_context(contextlib.redirect_stdout(io.StringIO()))
            fake = {name: stack.enter_context(patch.object(flash, name)) for name in (
                "start_wb103", "stop_wb103_only", "require_listener", "connect_mcp",
                "enter_burn_mode_dtr", "reset_and_capture")}
            client = fake["connect_mcp"].return_value
            client.call_tool.side_effect = [
                {"targets": ["USB\\VID_A108&PID_C309"]}, {"ok": True},
                {"operationId": "one"}, {"state": "succeeded", "operationId": "one"}]
            fake["reset_and_capture"].return_value = ["payload entered", READY.replace(HASH, expected)]
            flash.flash_image(path)
            fake["enter_burn_mode_dtr"].assert_called_once_with("COM18")
            self.assertEqual(fake["require_listener"].call_count, 3)
            name, args = client.call_tool.call_args_list[2].args
            self.assertEqual(name, "workbench.burntool.execute")
            self.assertEqual(args["scope"], "partitions")
            self.assertEqual(args["writes"], [{"name": "uboot", "offset": "0x0",
                                              "size": hex(int(slot, 0)), "imagePath": str(path.resolve())}])
            # The maximum payload is 4 MiB even when uboot spans 0x77e0000 bytes.
            if int(slot, 0) > flash.MAX_IMAGE_BYTES:
                large = bytes(flash.MAX_IMAGE_BYTES + 1)
                path.write_bytes(large)
                manifest = root / "cpr_manifest.txt"
                manifest.write_text(f"{expected} {hashlib.sha256(large).hexdigest()}\n")
                with self.assertRaisesRegex(ValueError, "4 MiB"):
                    flash.flash_image(path)
                path.write_bytes(b"build")
                manifest.write_text(f"{expected} {sha}\n")
            cfg.write_text(cfg.read_text().replace("0x780000", "0x20000"))
            with self.assertRaises(ValueError):
                flash.flash_image(path)
            self.assertEqual(client.call_tool.call_count, 4)

    def test_pid(self):
        target = str(flash.WORKBENCH_103_EXE)
        entries = [{"ExecutablePath": p, "ProcessId": n + 10}
                   for n, p in enumerate([target, target.replace("1.0.3", "1.0.4"), None])]
        with patch.object(flash.subprocess, "run") as proc, contextlib.redirect_stdout(io.StringIO()):
            proc.return_value.stdout = json.dumps(entries)
            self.assertEqual(flash.list_wb103_pids(), [10])


if __name__ == "__main__":
    raw = Path(sys.argv.pop()).read_text(encoding="ascii")
    frames = ["FRAME begin" + part for part in raw.split("FRAME begin")[1:]]
    unittest.main()
