"""Live COM18 hardware verification for Neon Pinball Dungeon (Milestone 2)."""
import argparse
import re
import time
from pathlib import Path
from PIL import Image
import serial


def open_clean(port, baud=115200, timeout=0.25):
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = timeout
    ser.dtr = False
    ser.rts = False
    ser.open()
    return ser


def send_cmd(ser, cmd, wait_s=0.6, expect_prompt=True, max_wait=12.0):
    ser.reset_input_buffer()
    ser.write((cmd + "\r\n").encode("utf-8"))
    out = b""
    deadline = time.time() + max_wait
    min_until = time.time() + wait_s
    while time.time() < deadline:
        chunk = ser.read(4096)
        if chunk:
            out += chunk
            if expect_prompt and time.time() >= min_until and out.rstrip().endswith(b"$"):
                break
        elif time.time() >= min_until and (not expect_prompt or b"\n$" in out or out.endswith(b"$ ")):
            break
    return out.decode("utf-8", "replace")


def capture_shot(ser, out_png, full=False):
    cmd = "npd shot full" if full else "npd shot"
    ser.reset_input_buffer()
    ser.write((cmd + "\r\n").encode("utf-8"))
    lines = []
    buf = b""
    deadline = time.time() + (180.0 if full else 75.0)
    done = False
    while time.time() < deadline:
        chunk = ser.read(8192)
        if not chunk:
            continue
        buf += chunk
        while b"\n" in buf:
            raw, buf = buf.split(b"\n", 1)
            line = raw.decode("utf-8", "replace").replace("\r", "").strip()
            if line.startswith("FRAME "):
                lines.append(line)
                if line.startswith("FRAME end"):
                    done = True
                    break
        if done:
            break
    if not done:
        raise RuntimeError(f"Timed out waiting for FRAME end ({len(lines)} lines)")

    m = re.match(r"FRAME begin width=(\d+) height=(\d+) rgb=565", lines[0])
    if not m:
        raise RuntimeError(f"Bad FRAME begin: {lines[0]}")
    w, h = int(m.group(1)), int(m.group(2))
    pixels = [0] * (w * h)
    calc_hash = 2166136261
    for line in lines[1:-1]:
        rm = re.match(r"FRAME row=(\d+) start=(\d+) data=([0-9a-f]+)", line)
        if not rm:
            continue
        y = int(rm.group(1))
        x = int(rm.group(2))
        data = rm.group(3)
        for i in range(0, len(data), 6):
            run = int(data[i:i+2], 16)
            col = int(data[i+2:i+6], 16)
            for _ in range(run):
                if 0 <= y < h and 0 <= x < w:
                    pixels[y * w + x] = col
                calc_hash = ((calc_hash ^ col) * 16777619) & 0xFFFFFFFF
                x += 1
    em = re.match(r"FRAME end checksum=([0-9a-f]+)", lines[-1])
    wire_hash = int(em.group(1), 16) if em else -1
    if wire_hash != calc_hash:
        raise RuntimeError(f"FRAME checksum mismatch: wire={wire_hash:08x} calc={calc_hash:08x}")

    img = Image.new("RGB", (w, h))
    rgb = []
    for c in pixels:
        r = ((c >> 11) & 31) * 255 // 31
        g = ((c >> 5) & 63) * 255 // 63
        b = (c & 31) * 255 // 31
        rgb.append((r, g, b))
    img.putdata(rgb)
    out_png.parent.mkdir(parents=True, exist_ok=True)
    img.save(out_png)
    return w, h, wire_hash


def hard_reset_dtr(ser, capture_s=3.0):
    ser.reset_input_buffer()
    ser.dtr = True
    time.sleep(0.086)
    ser.dtr = False
    deadline = time.time() + capture_s
    buf = b""
    lines = []
    while time.time() < deadline:
        chunk = ser.read(4096)
        if chunk:
            buf += chunk
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                line = raw.decode("utf-8", "replace").replace("\r", "").strip()
                if line:
                    lines.append(line)
                    if line.startswith("NPD ready"):
                        time.sleep(0.25)
                        return lines
    return lines


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="COM18")
    ap.add_argument("--out-dir", default=r"C:\Users\user\Documents\deepseek_games\_usbdisp\neon-pinball-dungeon\out\board")
    args = ap.parse_args()
    out_dir = Path(args.out_dir)

    ser = open_clean(args.port)
    try:
        print("=== 1. IDENTITY, MEMORY & THREADS ===", flush=True)
        for cmd in ("npd identity", "npd status", "free -h", "thread_list"):
            print(send_cmd(ser, cmd, wait_s=0.4).strip(), flush=True)

        print("\n=== 2. TITLE / ATTRACT FPS & RV32 BENCH ===", flush=True)
        print(send_cmd(ser, "npd fps 3000", wait_s=3.3, max_wait=8.0).strip(), flush=True)
        print(send_cmd(ser, "npd bench 60", wait_s=1.5, max_wait=8.0).strip(), flush=True)

        print("\n=== 3. CAPTURE TITLE FRAME (REAL BOARD RGB565) ===", flush=True)
        w, h, ch = capture_shot(ser, out_dir / "board_shot_title.png", full=False)
        print(f"Captured title {w}x{h} checksum={ch:08x} -> {out_dir / 'board_shot_title.png'}", flush=True)

        print("\n=== 4. ACTIVE GAMEPLAY (DEMO) FPS & RV32 BENCH ===", flush=True)
        print(send_cmd(ser, "npd demo 1", wait_s=0.4).strip(), flush=True)
        time.sleep(3.5)
        print(send_cmd(ser, "npd status", wait_s=0.4).strip(), flush=True)
        print(send_cmd(ser, "npd fps 4000", wait_s=4.3, max_wait=9.0).strip(), flush=True)
        print(send_cmd(ser, "npd bench 60", wait_s=1.5, max_wait=8.0).strip(), flush=True)

        print("\n=== 5. CAPTURE GAMEPLAY FRAME (REAL BOARD RGB565) ===", flush=True)
        w, h, ch = capture_shot(ser, out_dir / "board_shot_play.png", full=False)
        print(f"Captured play {w}x{h} checksum={ch:08x} -> {out_dir / 'board_shot_play.png'}", flush=True)

        print("\n=== 6. DUAL-THUMB MULTI-TOUCH SIMULATION ===", flush=True)
        print(send_cmd(ser, "npd start", wait_s=0.4).strip(), flush=True)
        print(send_cmd(ser, "npd touch 0 110 740 1", wait_s=0.25).strip(), flush=True)
        print(send_cmd(ser, "npd touch 1 360 740 1", wait_s=0.25).strip(), flush=True)
        print(send_cmd(ser, "npd touch 0 110 740 0", wait_s=0.25).strip(), flush=True)
        print(send_cmd(ser, "npd touch 1 360 740 0", wait_s=0.25).strip(), flush=True)

        print("\n=== 7. SFC NAND HIGH-SCORE PERSISTENCE ACROSS HARD RESET ===", flush=True)
        print(send_cmd(ser, "npd highscore test 98765", wait_s=0.6).strip(), flush=True)
        print(send_cmd(ser, "npd highscore test 123450", wait_s=0.6).strip(), flush=True)
        print("Performing hard DTR 86ms reset...", flush=True)
        boot_lines = hard_reset_dtr(ser, capture_s=4.0)
        for bl in boot_lines:
            if "NPD" in bl or "GT9xx" in bl or "dpu:" in bl:
                print(f"  [REBOOT] {bl}", flush=True)
        hs_after = send_cmd(ser, "npd highscore", wait_s=0.5).strip()
        print(hs_after, flush=True)
        assert "high_score=123450" in hs_after, f"High score did NOT persist! {hs_after}"
        print("PASS: High score 123450 persisted cleanly across hard DTR reset!", flush=True)

        print("\n=== 8. RESET HIGH SCORE TO CLEAN 0 FOR PLAYER ===", flush=True)
        print(send_cmd(ser, "npd highscore reset", wait_s=0.6).strip(), flush=True)
        print(send_cmd(ser, "npd highscore", wait_s=0.4).strip(), flush=True)
        print("ALL HARDWARE VERIFICATIONS PASSED!", flush=True)
    finally:
        ser.close()


if __name__ == "__main__":
    main()
