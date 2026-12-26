"""COM18 acceptance. Requires pyserial, Pillow and the VM build manifest."""
import argparse
import json
from pathlib import Path
import re
import sys
import time

from PIL import Image

sys.dont_write_bytecode = True
from flash_com18 import BOARD, check_boot, check_image, open_serial_clean

MIN_FPS = 30


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def lines_from(ser, seconds):
    deadline = time.monotonic() + seconds
    buf = b""
    while time.monotonic() < deadline:
        buf += ser.read(max(1, min(8192, ser.in_waiting)))
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            yield line.decode("utf-8", "replace").strip()
        require(len(buf) < 16384, "Unterminated UART line")
    raise TimeoutError(f"UART timeout after {seconds}s")


def send(ser, cmd):
    ser.reset_input_buffer()
    ser.write(("cpr " + cmd + "\r\n").encode("ascii"))
    ser.flush()


def fields(line):
    return dict(re.findall(r"\b([a-z0-9_]+)=([^\s]+)", line))


def command(ser, cmd, prefix, count=1, timeout=8):
    print(">", "cpr", cmd, flush=True)
    send(ser, cmd)
    responses = []
    for line in lines_from(ser, timeout):
        if any(s in line for s in ("CPR unavailable", "usage: cpr", "CPR ready", "CPR bench failed")):
            raise RuntimeError(line)
        pos = line.find(prefix)
        if pos < 0:
            continue
        print(line[pos:], flush=True)
        responses.append(fields(line[pos:]))
        if len(responses) == count:
            return responses[0] if count == 1 else responses


def identity(ser, expected, rotation=90):
    row = command(ser, "identity", "CPR identity=")
    for key, want in dict(identity="1.0.0", hash=expected, width="854", height="480",
                          panel="480x854", rot=str(rotation), lcd_hz="60", ready="1",
                          touch="1", nand="1", save_v="3").items():
        require(row.get(key) == want, f"Wrong {key}: {row}")
    require(0 <= int(row["mode"]) <= 3 and 0 <= int(row["stage"]) < 25 and
            0 < int(row["coins"]) <= 288, "Invalid game state")
    return row


def validate_bench(rows):
    require([r["scene"] for r in rows] == ["adventure", "sim", "jp"], "Missing bench scene")
    for r in rows:
        require(r["frames"] == "60" and r["draw_errors"] == "0" and
                int(r["triangles_max"]) > 0 and int(r["batches_max"]) > 0, f"Invalid 3D bench: {r}")
        for kind in ("logic", "draw", "rot"):
            mean, median, p95, peak = [int(r[f"{kind}_{k}_us"]) for k in ("mean", "p50", "p95", "max")]
            require(0 < median <= p95 <= peak and 0 < mean <= peak, f"Bad timings: {r}")


def validate_fps(r, *, defer_floor=False):
    us, n = int(r["elapsed_us"]), int(r["presented"])
    require(2900000 <= us <= 3500000 and n > 0 and
            int(r["draw_errors"]) == int(r["swap_errors"]) == 0,
            f"Presentation failure: {r}")
    for name in ("draw_bins", "pan_bins"):
        bins = list(map(int, r[name].split(",")))
        require(len(bins) == 5 and min(bins) >= 0 and sum(bins) == n, f"Missing {name} samples")
    fps = n * 1000000 / us
    require(abs(float(r["fps"]) - fps) < .011 and fps <= 61, f"Inconsistent FPS: {r}")
    require(int(r["samples"]) == n and int(r["heap_free"]) > 0 and
            0 < int(r["draw_p50_us"]) <= int(r["draw_p95_us"]) <= int(r["draw_max_us"]) and
            0 < int(r["rot_p50_us"]) <= int(r["rot_p95_us"]) <= int(r["rot_max_us"]) and
            0 <= int(r["pan_p50_us"]) <= int(r["pan_p95_us"]), "Invalid FPS timings")
    if not defer_floor:
        require(fps >= MIN_FPS, f"Below {MIN_FPS} FPS: {fps:.3f}")
    return fps


def measure(ser, report, name, mode, demo):
    row = report[name] = command(ser, "fps 3000", "CPR fps ")
    require(row["mode"] == str(mode) and row["demo"] == str(demo),
            f"Wrong scene during {name}: {row}")
    if name == "jp_burst":
        require(0 < int(row["jp_frames"]) <= int(row["presented"]), "No JP frames presented")
    # Keep collecting the other windows, PNGs and reboot evidence on slow boards.
    # Any missed floor still fails the run, before an optional progress reset.
    fps = validate_fps(row, defer_floor=True)
    row.update(pass_30=fps >= MIN_FPS, reached_50=fps >= 50, at_60hz=59 <= fps <= 61)
    print(f"{name}: {fps:.3f} FPS, >=30 {'PASS' if row['pass_30'] else 'FAIL'}, "
          f"50+={row['reached_50']} 60Hz={row['at_60hz']}", flush=True)


def decode_frame(lines, full=False):
    """Require contiguous row chunks, exact dimensions and per-pixel FNV-1a."""
    w, h = (854, 480) if full else (427, 240)
    expected = f"FRAME begin width={w} height={h} rgb=565"
    pixels = []
    checksum = 2166136261
    started = False
    for line in lines:
        if "FRAME " not in line:
            if "CPR shot:" in line or "CPR ready" in line:
                raise RuntimeError(line)
            continue
        line = line[line.index("FRAME "):]
        if not started:
            require(line == expected, f"Bad frame header: {line}")
            started = True
            continue
        if line.startswith("FRAME end"):
            require(len(pixels) == w * h and line == f"FRAME end checksum={checksum:08x}",
                    "Incomplete screenshot or FNV-1a mismatch")
            require(len(set(pixels)) > 32, "Blank or implausible capture")
            img = Image.new("RGB", (w, h))
            img.putdata([((v >> 11) * 255 // 31, ((v >> 5) & 63) * 255 // 63,
                          (v & 31) * 255 // 31) for v in pixels])
            return img, f"{checksum:08x}"
        match = re.fullmatch(r"FRAME row=(\d+) start=(\d+) data=([0-9a-f]+)", line)
        require(match, "Bad frame row")
        y, x = divmod(len(pixels), w)
        data = match[3]
        require(y < h and (int(match[1]), int(match[2])) == (y, x)
                and len(data) % 6 == 0, "Non-contiguous frame")
        end = len(pixels) + min(64, w - x)
        for i in range(0, len(data), 6):
            run, value = int(data[i:i+2], 16), int(data[i+2:i+6], 16)
            require(run and len(pixels) + run <= end, "Invalid RLE run")
            pixels.extend([value] * run)
            for _ in range(run):
                checksum = ((checksum ^ value) * 16777619) & 0xffffffff
        require(len(pixels) == end, "Short RLE chunk")
    raise RuntimeError("Missing FRAME end")


def capture(ser, path, full):
    send(ser, "shot full" if full else "shot")
    image, digest = decode_frame(lines_from(ser, 300 if full else 90), full)
    image.save(path)
    print(f"{path} {image.size} checksum={digest}", flush=True)
    return digest


def hard_reset(ser, expected):
    ser.rts = False
    ser.reset_input_buffer()
    ser.dtr = True
    time.sleep(.086)
    ser.dtr = False
    boot = []
    for line in lines_from(ser, 10):
        boot.append(line)
        if "CPR ready version=" in line:
            check_boot(boot, expected)
            time.sleep(.25)
            return fields(line)


def compare_save(saved, ready, live):
    require(saved["length"] == "4064" and saved["save_v"] == live["save_v"] == "3" and
            ready.get("save_loaded") == "1" and
            live.get("save_loaded") == "1", "Full CPR save not restored")
    for key in ("gold", "stage"):
        require(ready.get(key) == saved[key], f"Wrong {key} at startup")
    for key in ("seq", "crc", "frame", "mode", "stage", "gold", "gems", "coins"):
        require(saved[key] == live["boot_" + key], f"Restored {key} differs from snapshot")


def save(ser, action):
    r = command(ser, "save " + action, "CPR save " + action + " ")
    require(r["rc"] == r["err"] == r["busy"] == "0" and r["ready"] == "1",
            f"NAND {action} failed: {r}")
    slots = json.loads(r["slots"])
    require(slots == [1013, 1012] and r["active"] in ("0", "1"),
            f"Unexpected A/B slots on this EVB: {r}")
    require(r.get("save_v") == "3" and re.fullmatch(r"[0-9a-f]{8}", r["crc"]),
            f"Bad v3 save status: {r}")
    if action == "sync":
        require(r["length"] == "4064", f"Wrong snapshot length: {r}")
    return r


def control(ser, cmd):
    return command(ser, cmd, "CPR " + cmd.split()[0] + " ok ")


def verify(ser, expected, out, full, reset, report):
    initial = report["initial"] = identity(ser, expected)
    try:
        require(control(ser, "rotate 270")["rot"] == "270", "Rotation command failed")
        report["rotated"] = identity(ser, expected, 270)
    finally:
        require(control(ser, "rotate 90")["rot"] == "90", "Default rotation not restored")
    report["bench"] = command(ser, "bench 60", "CPR bench scene=", count=3, timeout=60)
    validate_bench(report["bench"])
    control(ser, "demo 0")
    if initial["paused"] == "1":
        control(ser, "key p")
    if initial["auto"] == "1":
        control(ser, "key a")
    if initial["fast"] == "1":
        control(ser, "key f")
    require(control(ser, "mode 0")["mode"] == "0", "Could not enter adventure")
    normal = identity(ser, expected)
    require(normal["auto"] == normal["fast"] == normal["paused"] == normal["tab"] == "0",
            "Adventure must be running in manual, normal-speed mode")
    measure(ser, report, "normal", 0, 0)

    # Verify shell injection with a reversible drawer open/close.
    for tab in ("1", "0"):
        result = control(ser, "touch down 410 15")
        released = control(ser, "touch up 410 15")
        require(result["tab"] == released["tab"] == tab, "Hero tab did not follow simulated tap")
    demo = control(ser, "demo 1")
    require(demo["demo"] == "1", "Cruise disabled")
    try:
        time.sleep(3.5)
        measure(ser, report, "cruise", 0, 1)
        running = identity(ser, expected)
        require(running["mode"] == "0" and running["demo"] == "1" and int(running["demo_shots"]) > 0,
                "No automatic drops during demo")
        report["play_fnv"] = capture(ser, out / "board_shot_play.png", full)
        require(control(ser, "mode 3")["mode"] == "3", "Could not enter simulator")
        time.sleep(.5)
        measure(ser, report, "sim", 3, 1)
        report["sim_fnv"] = capture(ser, out / "board_shot_sim.png", full)
        jp = control(ser, "jp")
        require(jp["mode"] == "3" and int(jp["shock"]) > 0 and int(jp["payout"]) >= 3000,
                "JP/ALL payout inactive")
        time.sleep(.18)
        report["jp_fnv"] = capture(ser, out / "board_shot_jp.png", full)
        require(len({report[k + "_fnv"] for k in ("play", "sim", "jp")}) == 3, "Duplicate captures")
        control(ser, "jp")
        measure(ser, report, "jp_burst", 3, 1)
    finally:
        control(ser, "demo 0")

    # Restore the player's speed and automatic setting before the checkpoint.
    if initial["fast"] == "1":
        control(ser, "key f")
    if initial["auto"] == "1":
        control(ser, "key a")
    require(control(ser, "key p")["paused"] == "1", "Could not freeze checkpoint")
    report["flush"] = save(ser, "flush")
    report["before"] = save(ser, "sync")
    saved = report["saved"] = save(ser, "sync")
    before = report["before"]
    require(all(saved[k] == before[k] for k in ("crc", "frame", "mode", "stage", "gold", "gems", "coins")),
            "Game changed while paused")
    require(saved["active"] != before["active"] and saved["slots"] == before["slots"] and
            int(saved["writes"]) == int(before["writes"]) + 1 and
            int(saved["seq"]) == (int(before["seq"]) + 1) % (1 << 32),
            "A/B commit did not advance")
    ready = report["ready"] = hard_reset(ser, expected)
    live = report["rebooted"] = identity(ser, expected)
    compare_save(saved, ready, live)
    slow = [name for name in ("normal", "cruise", "sim", "jp_burst") if not report[name]["pass_30"]]
    require(not slow, f"Below {MIN_FPS} FPS: {', '.join(slow)}")
    if reset:
        report["reset"] = save(ser, "reset")
        require(report["reset"]["length"] == "0", "Reset marker missing")
        clean = hard_reset(ser, expected)
        require(clean["save_loaded"] == "0" and clean["gold"] == "1500" and
                clean["stage"] == "0", "Reset was not persistent")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", choices=["COM18"], default="COM18")
    ap.add_argument("--out-dir", type=Path, default=BOARD)
    ap.add_argument("--full", action="store_true", help="Capture 854x480 instead of 427x240")
    ap.add_argument("--reset", action="store_true", help="Erase CPR progress after successful verification")
    args = ap.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    report = {"status": "FAIL"}
    try:
        expected = check_image(BOARD / "spl_with_zero.bin")
        with open_serial_clean(args.port, timeout=.2) as ser:
            verify(ser, expected, args.out_dir, args.full, args.reset, report)
        report["status"] = "PASS"
    except Exception as exc:
        report["error"] = str(exc)
        print("FAIL:", exc, file=sys.stderr)
    finally:
        path = args.out_dir / "verification.json"
        path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        print("CPR verification", report["status"], path)
    return 0 if report["status"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())
