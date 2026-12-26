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
        if "CPR unavailable" in line or "usage: cpr" in line or "CPR ready" in line:
            raise RuntimeError(line)
        pos = line.find(prefix)
        if pos < 0:
            continue
        print(line[pos:], flush=True)
        responses.append(fields(line[pos:]))
        if len(responses) == count:
            return responses[0] if count == 1 else responses


def identity(ser, expected):
    row = command(ser, "identity", "CPR identity=")
    for key, want in dict(identity="1.0.0", hash=expected, width="480", height="854",
                          lcd_hz="60", ready="1", touch="1", nand="1").items():
        require(row.get(key) == want, f"Wrong {key}: {row}")
    require(0 <= int(row["mode"]) <= 3 and 0 <= int(row["stage"]) < 25 and
            0 < int(row["coins"]) <= 220, "Invalid game state")
    return row


def validate_bench(rows):
    require([r["scene"] for r in rows] == ["adventure", "jp"], "Missing bench scene")
    for r in rows:
        require(r["frames"] == "60", "Incomplete bench")
        for kind in ("logic", "draw"):
            mean, median, p95, peak = [int(r[f"{kind}_{k}_us"]) for k in ("mean", "p50", "p95", "max")]
            require(0 < median <= p95 <= peak and 0 < mean <= peak, f"Bad timings: {r}")


def validate_fps(r):
    us, n = int(r["elapsed_us"]), int(r["presented"])
    require(2900000 <= us <= 3500000 and n > 0 and
            int(r["draw_errors"]) == int(r["swap_errors"]) == 0,
            f"Presentation failure: {r}")
    for name in ("draw_bins", "pan_bins"):
        bins = list(map(int, r[name].split(",")))
        require(len(bins) == 5 and min(bins) >= 0 and sum(bins) == n, f"Missing {name} samples")
    fps = n * 1000000 / us
    require(abs(float(r["fps"]) - fps) < .011 and 59 <= fps <= 61,
            f"Outside 60 Hz tolerance: {fps:.3f} FPS")
    require(int(r["samples"]) == n and int(r["heap_free"]) > 0 and
            0 < int(r["draw_p50_us"]) <= int(r["draw_p95_us"]) <= int(r["draw_max_us"]) and
            0 <= int(r["pan_p50_us"]) <= int(r["pan_p95_us"]), "Invalid FPS timings")


def decode_frame(lines, full=False):
    """Require contiguous row chunks, exact dimensions and per-pixel FNV-1a."""
    w, h = (480, 854) if full else (240, 427)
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
    require(saved["length"] == "3228" and ready.get("save_loaded") == "1" and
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
    require(len(set(slots)) == len(slots) == 2 and all(1009 <= b <= 1013 for b in slots)
            and r["active"] in ("0", "1"), "Unsafe slot selection")
    return r


def control(ser, cmd):
    return command(ser, cmd, "CPR " + cmd.split()[0] + " ok ")


def verify(ser, expected, out, full, reset, report):
    report["initial"] = identity(ser, expected)
    report["bench"] = command(ser, "bench 60", "CPR bench scene=", count=2, timeout=30)
    validate_bench(report["bench"])
    report["normal"] = command(ser, "fps 3000", "CPR fps ")
    validate_fps(report["normal"])

    # Verify shell injection with a reversible drawer open/close.
    for tab in ("1", "0"):
        result = control(ser, "touch down 48 820")
        control(ser, "touch up 48 820")
        require(result["tab"] == tab, "Drawer did not follow simulated tap")
    demo = control(ser, "demo 1")
    require(demo["demo"] == "1", "Cruise disabled")
    try:
        time.sleep(3.5)
        report["cruise"] = command(ser, "fps 3000", "CPR fps ")
        validate_fps(report["cruise"])
        running = identity(ser, expected)
        require(running["demo"] == "1" and int(running["demo_shots"]) > 0,
                "No automatic drops during demo")
        report["play_fnv"] = capture(ser, out / "board_shot_play.png", full)
        jp = control(ser, "jp")
        require(int(jp["shock"]) > 0 and int(jp["wheel"]) > 0, "JP or wheel inactive")
        time.sleep(.18)
        report["jp_fnv"] = capture(ser, out / "board_shot_jp.png", full)
        require(report["play_fnv"] != report["jp_fnv"], "Identical play and JP captures")
        control(ser, "jp")
        report["jp_burst"] = command(ser, "fps 3000", "CPR fps ")
        validate_fps(report["jp_burst"])
    finally:
        control(ser, "demo 0")

    require(control(ser, "key p")["paused"] == "1", "Could not freeze checkpoint")
    report["flush"] = save(ser, "flush")
    report["before"] = save(ser, "sync")
    saved = report["saved"] = save(ser, "sync")
    before = report["before"]
    require(saved["crc"] == before["crc"] and saved["frame"] == before["frame"],
            "Game changed while paused")
    require(saved["active"] != before["active"] and saved["slots"] == before["slots"] and
            int(saved["seq"]) == (int(before["seq"]) + 1) % (1 << 32),
            "A/B commit did not advance")
    ready = report["ready"] = hard_reset(ser, expected)
    live = report["rebooted"] = identity(ser, expected)
    compare_save(saved, ready, live)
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
    ap.add_argument("--full", action="store_true", help="Capture 480x854 instead of 240x427")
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
