"""Offline acceptance of the UART decoder, boot gates and PID filtering."""
import contextlib
import hashlib
import io
import json
from pathlib import Path
import re
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch
import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import flash_com18 as flash
import verify_com18 as verify

HASH = "0123456789ab"
READY = (f"CPR ready version=1.0.0 hash={HASH} width=854 height=480 panel=480x854 "
         "rot=90 lcd_hz=60 touch=1 nand=1")
FPS = ("CPR fps elapsed_us=3000000 presented=179 fps=59.66 samples=179 draw_errors=0 swap_errors=0 "
       "draw_bins=0,179,0,0,0 pan_bins=0,0,179,0,0 "
       "heap_free=123456 draw_p50_us=5000 draw_p95_us=6000 draw_max_us=7000 "
       "rot_p50_us=2000 rot_p95_us=3000 rot_max_us=4000 "
       "pan_p50_us=9000 pan_p95_us=10000")


def trace(prefix, index=0):
    """C firmware output from the real shell handler, using the mock board."""
    return [s for s in diagnostics if s.startswith("CPR " + prefix)][index]


class SerialReplay:
    """Fragment responses across arbitrary UART reads, including split RLE lines."""
    data = b""
    rebooted = False
    tab = 0
    shots = 0
    commits = 0
    rot = 90
    mode = demo = 0
    peak = False
    fps = None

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
            self.data = f"payload entered\n{trace('ready', 1)}\n".encode()
        self._reset = value

    def write(self, message):
        cmd = message.decode().strip()[4:]
        if cmd == "identity":
            r = trace("identity", int(self.rebooted))
            r = r.replace("rot=90", f"rot={self.rot}").replace("demo=0", f"demo={self.demo}")
            if self.demo:
                r = re.sub(r"demo_shots=\d+", "demo_shots=32", r)
        elif cmd.startswith("rotate "):
            self.rot = int(cmd.split()[1])
            r = f"CPR rotate ok rot={self.rot}"
        elif cmd == "bench 60":
            r = "\n".join(trace("bench", i) for i in range(3))
        elif cmd == "fps 3000":
            r = self.fps or trace("fps")
            r = r.replace("mode=0", f"mode={self.mode}").replace("demo=0", f"demo={self.demo}")
            if self.peak:
                r = r.replace("jp_frames=0", "jp_frames=40")
        elif cmd in ("touch down 410 15", "touch up 410 15"):
            if "down" in cmd:
                self.tab ^= 1
            r = f"CPR touch ok tab={self.tab}"
        elif cmd in ("shot", "shot full"):
            if (self.mode, self.peak) != [(0, False), (3, False), (3, True)][self.shots]:
                raise AssertionError("Unexpected screenshot scene")
            self.data = frames[self.shots * 2 + int(cmd == "shot full")].encode()
            self.shots += 1
            return
        elif cmd == "save sync":
            r = trace(cmd, self.commits)
            self.commits += 1
        elif cmd == "save flush":
            r = trace(cmd)
        elif cmd.startswith("mode "):
            self.mode = int(cmd.split()[1])
            r = f"CPR mode ok mode={self.mode}"
        elif cmd.startswith("demo "):
            self.demo = int(cmd.split()[1])
            r = f"CPR demo ok demo={self.demo}"
        elif cmd == "jp":
            self.peak = True
            r = f"CPR jp ok mode={self.mode} shock=90 wheel=0 payout=3000"
        elif cmd == "key p":
            r = trace("key ok")
        else:
            raise AssertionError(cmd)
        self.data = message + r.encode() + b"\r\n$ "


class BoardTools(unittest.TestCase):
    def test_board_gallery(self):
        expected = sorted((flash.APP / "out/showcase").glob("[0-9][0-9]_*.png"))
        self.assertEqual(len(expected), 30)
        for png in expected:
            with self.subTest(scene=png.stem), Image.open(png) as reference:
                pixels = np.fromfile(png.stem, dtype="<u2").reshape(480, 854)
                rgb = np.stack([(pixels >> 11)*255//31, ((pixels >> 5)&63)*255//63,
                                (pixels&31)*255//31], axis=-1)
                self.assertEqual(reference.size, (854, 480))
                self.assertTrue(np.array_equal(rgb, np.asarray(reference)))

    def test_source_archive(self):
        app = flash.APP
        packer = (app / "tools/build_vm.ps1").read_text(encoding="utf-8").split("$Pack = @'\n")[1].split("\n'@")[0]
        names = {"CMakeLists.txt", "g32s107_evb_cpr_defconfig"}
        for folder in (app, app / "src"):
            names.update(f.relative_to(app).as_posix() for f in folder.iterdir()
                         if f.is_file() and f.suffix in (".c", ".h"))
        self.assertTrue({"src/cpr_scene.c", "src/cpr_scene.h", "main.c", "cpr_display.c"} <= names)
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "app.tar"
            subprocess.run([sys.executable, "-B", "-c", packer, app, path], check=True)
            with tarfile.open(path) as archive:
                self.assertEqual(set(archive.getnames()), names | {"tools/build.sh", "tools/build_on_vm.sh"})
                material = "cpr_board=g32s107_60hz"
                for name in sorted(names):
                    raw = archive.extractfile(name).read()
                    self.assertNotIn(b"\r\n", raw)
                    material += "\n" + hashlib.sha256(raw).hexdigest()
                self.assertEqual(hashlib.sha256(material.encode()).hexdigest()[:12], flash.source_identity())
        cmake = (app / "CMakeLists.txt").read_text(encoding="utf-8")
        sources = re.findall(r'/((?:cpr_\w+|main)\.c)"', cmake)
        self.assertEqual(set(sources), {Path(f).name for f in names if f.endswith(".c")})
        hot = cmake.split("set_property(SOURCE")[1].split("TARGET_DIRECTORY")[0]
        self.assertEqual(set(re.findall(r'/(\w+\.c)"', hot)),
                         {"graphics3d.c", "cpr_scene.c", "cpr_draw.c", "cpr_pusher.c", "cpr_display.c"})

    def test_rle(self):
        self.assertEqual(len(frames), 6)
        for i in range(0, 6, 2):
            half, _ = verify.decode_frame(frames[i].splitlines())
            full, _ = verify.decode_frame(frames[i+1].splitlines(), True)
            self.assertEqual(half.size, (427, 240))
            self.assertEqual(full.size, (854, 480))
            self.assertEqual(half.tobytes(), bytes(v for y in range(0, 480, 2)
                                                  for x in range(0, 854, 2) for v in full.getpixel((x, y))))
        for bad in [frames[0].replace("start=0", "start=1", 1),
                    frames[0].replace("checksum=", "checksum=0"),
                    frames[0].replace("data=", "data=00ffff", 1)]:
            with self.assertRaises(RuntimeError):
                verify.decode_frame(bad.splitlines())

    def test_replay(self):
        for full in (False, True):
            with self.subTest(full=full), tempfile.TemporaryDirectory() as d, \
                    patch.object(verify.time, "sleep") as delay, contextlib.redirect_stdout(io.StringIO()):
                report = {}
                verify.verify(SerialReplay(), HASH, Path(d), full, False, report)
                delay.assert_any_call(.086)
                self.assertEqual({f.name for f in Path(d).glob("*.png")},
                                 {f"board_shot_{s}.png" for s in ("play", "sim", "jp")})
                for name in ("normal", "cruise", "sim", "jp_burst"):
                    row = report[name]
                    self.assertTrue(row["pass_30"])
                    self.assertFalse(row["reached_50"] or row["at_60hz"])
                    self.assertEqual((row["rot_p50_us"], row["rot_p95_us"]), ("2060", "2113"))
                for field in ("crc", "seq", "gold", "stage", "coins", "frame", "mode", "gems"):
                    wrong = dict(report["rebooted"])
                    wrong["boot_" + field] = "bad"
                    with self.assertRaises(RuntimeError):
                        verify.compare_save(report["saved"], report["ready"], wrong)

    def test_slow_board(self):
        ser = SerialReplay()
        ser.fps = trace("fps").replace("=120", "=60").replace("40.00", "20.00")
        ser.fps = re.sub(r"(bins=)[0-9,]+", r"\g<1>60,0,0,0,0", ser.fps)
        report = {}
        with tempfile.TemporaryDirectory() as d, patch.object(verify.time, "sleep"), \
                contextlib.redirect_stdout(io.StringIO()), self.assertRaisesRegex(RuntimeError, "Below 30"):
            verify.verify(ser, HASH, Path(d), False, True, report)
        self.assertTrue(ser.rebooted and ser.shots == 3 and ser.commits == 2)

    def test_gates(self):
        self.assertGreater(verify.validate_fps(verify.fields(FPS)), 59)
        boundary = FPS.replace("179", "90").replace("59.66", "30.00")
        self.assertEqual(verify.validate_fps(verify.fields(boundary)), 30)
        for wrong in [FPS.replace("179", "159"), FPS.replace("errors=0", "errors=1"),
                      FPS.replace("rot_p95_us=3000", "rot_p95_us=10"),
                      FPS.replace("179", "89").replace("59.66", "29.66")]:
            with self.assertRaises(RuntimeError):
                verify.validate_fps(verify.fields(wrong))
        with contextlib.redirect_stdout(io.StringIO()):
            flash.check_boot(["payload entered", trace("ready")], HASH)
            for lines in [[READY], ["payload entered", READY.replace(HASH, "stale")],
                          ["payload entered", READY.replace("rot=90", "rot=270")],
                          ["payload entered", READY.replace("panel=480x854", "panel=854x480")],
                          ["payload entered", READY.replace("width=854 height=480", "width=480 height=854")]]:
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
    diagnostics = [line.replace("hash=dev", "hash=" + HASH) for line in raw.splitlines()
                   if line.startswith("CPR ")]
    frames = re.findall(r"FRAME begin.*?FRAME end checksum=[0-9a-f]+\n", raw, re.S)
    unittest.main()
