#!/usr/bin/env python3
"""Verify the real board through its LVGL input path and an isolated SD test directory."""
from __future__ import annotations

import argparse
import csv
import hashlib
import json
from pathlib import Path
import re
import struct
import sys
import time

import serial
from serial.tools.list_ports import comports

ADAPTER = "5CF7020601"
# Periodic diagnostics share the UART with the interactive shell. Strip
# complete logging lines before parsing, including when one splits a field.
DEVICE_LOG = re.compile(rb"\[\d+(?:\.\d+)?\]\[(?:DEBUG|INFO|WARN|WARNING|ERROR)\]"
                        rb"\[[^\]\r\n]+\][^\r\n]*\r?\n")


class Board:
    def __init__(self, link, log):
        self.link = link
        self.log = log
        self.buffer = bytearray()

    def send(self, command):
        self.link.write(command.encode("ascii") + b"\r")
        self.link.flush()

    def expect(self, pattern, timeout=6):
        expression = re.compile(pattern, re.MULTILINE)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            match = expression.search(self.buffer)
            if match:
                end = match.end()
                raw = bytes(self.buffer[:end])
                del self.buffer[:end]
                return raw
            raw = self.link.read(self.link.in_waiting or 1)
            if raw:
                self.log.write(raw)
                self.log.flush()
                self.buffer.extend(raw)
                if len(self.buffer) > 1048576:
                    del self.buffer[:-524288]
        raise TimeoutError(f"Waiting for {pattern!r}: {self.buffer[-700:]!r}")

    def command(self, sub, pattern, timeout=6):
        self.send("plant_life " + sub)
        return self.expect(pattern, timeout)

    def verify(self, command, action_id=None):
        if action_id is None:
            receipt = {"begin": b"begin ready", "end": b"end restored"}[command]
            return self.command("verify " + command, rb"VERIFY " + receipt + rb"[^\n]*\n", 10)
        wanted = fr"VERIFY action={action_id} (?:ok|rejected)[^\n]*\n".encode()
        # A retry is safe for a pointer position or scene selection. Time and
        # storage commands can advance or commit state, so those use one send.
        attempts = 3 if action_id in (4, 5, 6) else 1
        for attempt in range(attempts):
            try:
                raw = self.command("verify " + command, wanted)
                if b"rejected" not in raw.split(b"VERIFY")[-1]:
                    return raw
            except TimeoutError:
                if attempt + 1 == attempts:
                    raise
            time.sleep(.07)
        raise RuntimeError(f"Board rejected verification action {command}")

    def status(self):
        for _ in range(4):
            try:
                raw = self.command("status", rb"  life grid=[^\n]*\n")
                state = match_record(raw, b"STATE ")
                pots, orders = records(raw, b"POT "), records(raw, b"ORDER ")
                if (len(pots) == state["slots"] and len(orders) == 3
                    and all(k in state for k in ("day", "hour", "coins", "paused", "stock", "sold", "drainage"))
                    and all(all(k in pot for k in ("crop", "alive", "stage", "water", "units", "quality", "soil", "shade", "lamp")) for pot in pots)
                    and all(all(k in order for k in ("index", "crop", "units", "quality", "bonus", "end")) for order in orders)):
                    return state, pots, orders
            except (KeyError, ValueError, TimeoutError):
                pass
        raise RuntimeError("Could not read intact world state over UART")

    def touch(self, x, y, down):
        self.verify(f"touch {x} {y} {int(down)}", 4)
        time.sleep(0.035)

    def click(self, x, y):
        self.touch(x, y, True)
        self.touch(x, y, False)
        time.sleep(0.045)

    def drag(self, points, interval=0.055):
        for x, y in points:
            self.touch(x, y, True)
            time.sleep(interval)
        self.touch(x, y, False)

    def storage(self, action, selector, kind):
        self.verify(action, selector)
        raw = self.expect(fr"PLANTLIFE storage job={kind} rc=-?\d+ us=\d+ detail=[^\n]*\n".encode(), 17)
        return self.storage_result(action, kind, raw)

    def storage_result(self, action, kind, raw=None):
        if raw is None:
            raw = self.expect(fr"PLANTLIFE storage job={kind} rc=-?\d+ us=\d+ detail=[^\n]*\n".encode(), 17)
        result = match_record(raw, b"PLANTLIFE storage ")
        if result["rc"] != 0:
            raise RuntimeError(f"{action}: {raw[-300:]!r}")
        return result

    def readout(self, command, fields, timeout):
        prefix = f"PLANTLIFE {command} ".encode()
        for attempt in range(4):
            try:
                raw = self.command(command, re.escape(prefix) + rb"[^\n]*\n", timeout)
                row = match_record(raw, prefix)
                if all(key in row for key in fields):
                    return row
            except (ValueError, TimeoutError):
                pass
            print(f"Retrying read-only {command} after interleaved serial telemetry ({attempt+1})", flush=True)
        raise RuntimeError(f"Could not read intact {command} telemetry")

    def perf(self):
        return self.readout("perf", ("steps", "touches", "touch_p95", "frame_p95", "heap_min_sampled", "errors"), 6)

    def fps(self):
        return self.readout("fps", ("frames", "elapsed_us", "fps_x100", "steps", "grid"), 9)

    def frame(self, target):
        sets = {}
        for _ in range(4):
            raw = self.command("verify frame 2", rb"FRAME end checksum=[a-f0-9]+[^\n]*\n", 120)
            width, height = map(int, re.search(rb"FRAME begin width=(\d+) height=(\d+)", raw).groups())
            expected = int(re.search(rb"FRAME end checksum=([a-f0-9]+)", raw)[1], 16)
            chunks = sets.setdefault((width, height, expected), {})
            for y, start, encoded in re.findall(rb"FRAME row=(\d+) start=(\d+) data=([a-f0-9]+)", raw):
                y, start = int(y), int(start)
                if not (0 <= y < height and 0 <= start < width and start % 64 == 0 and len(encoded) % 6 == 0):
                    continue
                values = []
                for offset in range(0, len(encoded), 6):
                    copies = int(encoded[offset:offset+2], 16)
                    color = int(encoded[offset+2:offset+6], 16)
                    if not 0 < copies <= 64:
                        break
                    values.extend([color] * copies)
                if len(values) == min(64, width-start):
                    chunks[y,start] = values
            positions = [(y,x) for y in range(height) for x in range(0,width,64)]
            if len(chunks) != len(positions):
                continue
            pixels = [pixel for pos in positions for pixel in chunks[pos]]
            checksum = 2166136261
            for color in pixels:
                checksum = ((checksum ^ color) * 16777619) & 0xffffffff
            if checksum == expected:
                break
        else:
            raise AssertionError("Captured frame never passed device pixel checksum")
        stride = (width * 3 + 3) & ~3
        with target.open("wb") as output:
            output.write(struct.pack("<2sIHHI", b"BM", 54 + stride*height, 0, 0, 54))
            output.write(struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, stride*height, 0, 0, 0, 0))
            for y in range(height-1, -1, -1):
                row=bytearray(stride)
                for x,color in enumerate(pixels[y*width:(y+1)*width]):
                    r,g,b=color>>11,(color>>5)&63,color&31
                    row[x*3:x*3+3]=bytes(((b<<3)|(b>>2),(g<<2)|(g>>4),(r<<3)|(r>>2)))
                output.write(row)
        phase("Verified hardware snapshot", {"path": str(target), "device_checksum": f"{expected:08x}"})

def records(raw, prefix):
    raw = DEVICE_LOG.sub(b"", raw)
    return [
        {key.decode(): int(value) for key, value in re.findall(rb"([a-zA-Z0-9_]+)=(-?\d+)", line)}
        for line in (row[4:] if row.startswith(b"/ $ ") else row for row in raw.replace(b"\r", b"").splitlines())
        if line.startswith(prefix)
    ]


def match_record(raw, prefix):
    found = records(raw, prefix)
    if not found:
        raise ValueError(f"Missing {prefix!r} in {raw[-700:]!r}")
    return found[-1]


def phase(name, state=None):
    print(name, json.dumps(state, ensure_ascii=False) if state is not None else "", flush=True)


def make_progress(board, selector, ready, limit=600):
    for hours in range(0, limit + 1, 6):
        if hours % 24 == 0:
            state, pots, _ = board.status()
            if ready(pots[selector]):
                return hours, state, pots[selector]
            if not pots[selector]["alive"]:
                raise AssertionError(pots[selector])
        board.verify("care 6", 3)
    raise AssertionError(f"Crop in slot {selector} did not reach its planned stage")


def open_market(board):
    board.click(405, 79)


def environment(board):
    open_market(board)
    board.click(237, 190)


def sow(board, crop, buy):
    board.click(78, 762)
    y = 347 + (crop - 1) * 172
    if buy:
        board.click(274, y)
    board.click(385, y)
    board.click(409, 137)


def profile(board, path):
    for grid in (128, 256, 512):
        board.verify(f"grid {grid}", 6)
        board.verify("view 2", 5)
        time.sleep(0.7)
        start = time.monotonic_ns()
        before = board.perf()
        frames = board.fps()
        metrics = board.perf()
        step_sample_seconds = (time.monotonic_ns() - start) / 1e9
        measured = {"grid": grid, "frames": frames, "performance": metrics,
                    "step_delta": metrics["steps"] - before["steps"],
                    "step_sample_seconds": step_sample_seconds}
        measured["steps_per_second"] = measured["step_delta"] / step_sample_seconds
        phase(f"Live grid {grid}", measured)
        path.append(measured)
    board.verify("grid 256", 6)


def opening(board, out, directory):
    initial, pots, _ = board.status()
    assert initial["slots"] == 1 and initial["coins"] == 8 and pots[0]["crop"] == 0
    sow(board, 1, False)
    state, pots, _ = board.status()
    assert pots[0]["crop"] == 1
    phase("Sowed basil by touch", state)

    board.click(175, 79)
    before = pots[0]["water"]
    board.drag([(235, 254), (238, 258), (241, 261)], .11)
    state, pots, _ = board.status()
    assert pots[0]["water"] > before, (before, pots[0])
    board.click(67, 79)
    environment(board)
    board.click(116, 307)
    assert board.status()[1][0]["shade"]
    board.click(116, 307)
    board.click(328, 489)
    board.click(408, 137)
    board.click(182, 626)
    sow(board, 2, True)
    assert board.status()[1][1]["crop"] == 2
    environment(board)
    board.click(116, 307)
    board.click(408, 137)
    board.click(74, 626)

    hours, _, basil = make_progress(board, 0, lambda pot: pot["units"] >= 3)
    board.click(77, 764)
    state, pots, _ = board.status()
    assert state["stock"] and pots[0]["crop"] == 1
    board.click(77, 764)
    state, _, orders = board.status()
    before_sale = state["sold"]
    open_market(board)
    for order in orders:
        if order["crop"] == 1 and order["end"] >= state["day"] and order["quality"] <= basil["quality"]:
            board.click(390, 447 + 105 * order["index"])
            break
    state, _, _ = board.status()
    delivered = state["sold"] > before_sale
    board.click(378, 337)
    board.click(408, 137)
    state, _, _ = board.status()
    assert delivered and state["coins"] >= 14 and state["sold"] >= 3
    phase("Basil harvested and sold by touch", {"hours": hours, "pot": basil, "world": state})

    environment(board)
    board.click(328, 489)
    board.click(408, 137)
    board.click(290, 626)
    sow(board, 3, True)
    state, pots, _ = board.status()
    assert state["slots"] == 3 and [p["crop"] for p in pots] == [1, 2, 3]
    phase("Three crops together", pots)
    board.storage("export", 9, 3)

    board.click(185, 626)
    make_progress(board, 1, lambda pot: pot["units"] >= 1)
    board.click(77, 764)
    state, pots, orders = board.status()
    assert pots[1]["crop"] == 0 and state["stock"] > 0
    before = state["sold"]
    open_market(board)
    for order in orders:
        board.click(390, 447 + 105 * order["index"])
    board.click(408, 137)
    state, _, _ = board.status()
    delivered = delivered or state["sold"] > before

    board.click(292, 626)
    _, _, green_tomato = make_progress(board, 2, lambda pot: pot.get("phase") == 5)
    assert green_tomato["units"] == 0
    _, _, ripe_tomato = make_progress(board, 2, lambda pot: pot["units"] >= 2 and pot.get("phase") == 6)
    phase("Tomato green fruit followed by mature harvest", {"green": green_tomato, "ripe": ripe_tomato})
    board.click(77, 764)
    state, pots, orders = board.status()
    assert pots[2]["crop"] == 3
    if not delivered:
        before = state["sold"]
        open_market(board)
        for order in orders:
            board.click(390, 447 + 105 * order["index"])
        board.click(408, 137)
        state, _, _ = board.status()
        delivered = state["sold"] > before
    assert delivered, "No eligible order was delivered in the fixed opening route"
    open_market(board)
    board.click(385, 337)
    board.click(408, 137)

    environment(board)
    board.click(223, 405)
    board.click(124, 489)
    board.click(324, 307)
    board.click(408, 137)
    state, pots, _ = board.status()
    assert pots[2]["soil"] == 1 and state["drainage"] & 4 and pots[2]["lamp"] == 1
    before = state["coins"]
    board.click(187, 817)
    assert board.status()[0]["coins"] == before - 1
    board.click(185, 626)
    sow(board, 2, True)
    assert board.status()[1][1]["crop"] == 2
    phase("Order delivered, soil and drainage upgraded, relighting and resowing checked", board.status()[0])

    board.click(283, 79)
    for preset in range(4):
        board.verify(f"preset {preset}", 11)
        board.drag([(215, 219), (233, 238), (260, 251)])
    board.verify("mode 1", 10)
    board.verify("preset 1", 11)
    time.sleep(0.7)
    board.drag([(175, 232), (219, 235), (232, 254)])
    board.verify("mode 0", 10)
    board.verify("grid 256", 6)
    board.click(65, 79)

    saved, before_pots, _ = board.status()
    saved_io = board.storage("save", 7, 1)
    board.click(295, 818)
    assert board.status()[0]["hour"] != saved["hour"]
    loaded_io = board.storage("load", 8, 2)
    restored, restored_pots, _ = board.status()
    assert restored == saved and restored_pots == before_pots
    phase("Save reloaded with identical world", {"write": saved_io, "read": loaded_io})

    open_market(board)
    board.click(323, 190)
    board.click(125, 475)
    seed_write = board.storage_result("save seed from screen", 4)
    board.click(334, 475)
    seed_read = board.storage_result("read seed from screen", 5)
    board.click(405, 137)
    phase("Ecosystem seed written and loaded by touch", {"write": seed_write, "read": seed_read})
    out["opening"] = {"elapsed_game_hours_at_basil_harvest": hours, "order_delivered": delivered,
                      "state": restored, "pots": restored_pots,
                      "tomato_green": green_tomato, "tomato_ripe": ripe_tomato,
                      "save_us": saved_io["us"], "load_us": loaded_io["us"],
                      "seed_save_us": seed_write["us"], "seed_load_us": seed_read["us"]}
    out["profile"] = []
    profile(board, out["profile"])


def stress(board, duration, csv_path, out):
    board.verify("view 0", 5)
    state, _, _ = board.status()
    if state["paused"]:
        board.click(80, 817)
    board.verify("view 2", 5)
    start_state, _, _ = board.status()
    first = board.perf()
    if start_state["paused"] or first["errors"]:
        raise RuntimeError("Mixed run must start with the clock running and zero panel submit errors")
    started = time.monotonic()
    expected = started + duration
    out["stress_start_touch_counter"] = first["touches"]
    rowlist = []
    with csv_path.open("w", newline="", encoding="utf-8") as file:
        writer = csv.DictWriter(file, fieldnames=[
            "elapsed", "fps_x100", "fps_window_us", "presented_frames", "unfilled_refreshes",
            "steps", "touches", "touch_p95", "frame_p95", "heap_min_sampled",
            "errors", "save_us", "load_us", "grid"])
        writer.writeheader()
        iteration = 0
        while time.monotonic() < expected:
            iteration += 1
            board.drag([(134, 223), (162, 233), (199, 251), (237, 276)])
            board.click(178, 78)
            if iteration % 4 == 0:
                board.click(73 if (iteration//4)%2 else 181, 626)
                board.click(238, 766)
            board.drag([(180, 235), (204, 262), (234, 291)], .085)
            board.click(274, 78)
            current_grid = 256
            if iteration % 10 == 0:
                board.verify("grid 512", 6)
                current_grid = 512
            data = board.fps()
            sample = board.perf()
            save_us = load_us = 0
            if iteration % 4 == 0:
                save_us = board.storage("save", 7, 1)["us"]
                load_us = board.storage("load", 8, 2)["us"]
            if current_grid == 512:
                board.verify("grid 256", 6)
            assert sample["errors"] == 0 and data["grid"] == current_grid, (sample, data)
            nominal_frames = round(data["elapsed_us"] * out["lcd_hz"] / 1_000_000)
            row = {"elapsed": round(time.monotonic() - started, 2),
                   "fps_x100": data["fps_x100"], "fps_window_us": data["elapsed_us"],
                   "presented_frames": data["frames"],
                   "unfilled_refreshes": max(0, nominal_frames - data["frames"]),
                   "steps": sample["steps"],
                   "touches": sample["touches"], "touch_p95": sample["touch_p95"],
                   "frame_p95": sample["frame_p95"], "heap_min_sampled": sample["heap_min_sampled"],
                   "errors": sample["errors"], "save_us": save_us, "load_us": load_us, "grid": current_grid}
            writer.writerow(row)
            file.flush()
            rowlist.append(row)
            if iteration % 6 == 0:
                phase("Mixed load", row)
            time.sleep(min(3.0, max(0.0, expected - time.monotonic())))
    elapsed = time.monotonic() - started
    end_state, _, _ = board.status()
    latest = board.perf()
    start_time = start_state["day"] * 24 + start_state["hour"]
    end_time = end_state["day"] * 24 + end_state["hour"]
    assert rowlist and not end_state["paused"] and end_time > start_time
    assert latest["touches"] > first["touches"] and latest["errors"] == 0
    out["stress"] = {"duration": elapsed, "requested_duration": duration, "samples": len(rowlist),
                     "touch_frame_samples": latest["touches"] - first["touches"],
                     "world_start": start_state, "world_end": end_state, "last_performance": latest}
    phase("Mixed load finished", out["stress"])


def quiet_frame(board, directory):
    board.verify("view 2", 5)
    board.click(187, 764)
    board.verify("view 0", 5)
    time.sleep(.6)
    board.frame(directory / "board-garden.bmp")
    board.verify("view 2", 5)
    board.click(187, 764)
    board.verify("grid 512", 6)
    time.sleep(1.2)
    board.click(187, 764)
    time.sleep(.4)
    board.frame(directory / "board-512.bmp")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("mode", choices=("opening", "stress", "bench", "captures", "all"))
    parser.add_argument("--port", default="COM18")
    parser.add_argument("--adapter", default=ADAPTER)
    parser.add_argument("--image", type=Path, required=True)
    parser.add_argument("--identity", required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--seconds", type=int, default=1800)
    parser.add_argument("--build-meta", type=Path)
    args = parser.parse_args()
    if args.seconds <= 0:
        parser.error("--seconds must be positive")
    if not any(p.device == args.port and p.serial_number == args.adapter for p in comports()):
        raise OSError("The selected serial port does not match the expected adapter")
    args.out.mkdir(parents=True, exist_ok=True)
    cfg = {"firmware": args.identity, "sha256": hashlib.sha256(args.image.read_bytes()).hexdigest(),
           "lcd_hz": 25, "psram": "APS256XXN 32 MiB / 800 MHz",
           "touch_method": "injected board input event through production LVGL path to successful panel submit"}
    if args.build_meta:
        metadata = json.loads(args.build_meta.read_text(encoding="utf-8"))
        if metadata["identity"] != cfg["firmware"] or metadata["sha256"] != cfg["sha256"]:
            raise ValueError("Build metadata does not match the tested firmware image")
        cfg["build_metadata"] = metadata
    with serial.Serial(port=None, baudrate=115200, timeout=.12, write_timeout=2) as link:
        link.port = args.port
        link.dtr = link.rts = False
        link.open()
        with (args.out / "serial.log").open("wb") as log:
            board = Board(link, log)
            link.reset_input_buffer()
            link.write(b"\x03")
            time.sleep(.12)
            identity = board.command("identity", rb"PLANTLIFE identity=[^\n]*\n")
            if f"hash={args.identity}".encode() not in identity:
                raise RuntimeError(f"Different firmware on board: {identity!r}")
            rate = re.search(rb"\blcd_hz=(\d+)", identity)
            if rate:
                cfg["lcd_hz"] = int(rate[1])
                if args.build_meta and metadata.get("lcd_hz") != cfg["lcd_hz"]:
                    raise ValueError("Panel rate in build metadata differs from the firmware")
            try:
                if args.mode in ("bench", "all"):
                    for section, timeout in (("full", 160), ("replay", 45), ("tnpu", 180)):
                        data = board.command("bench " + section, rb"PLANTLIFE bench end rc=-?\d+[^\n]*\n", timeout)
                        (args.out / f"bench-{section}.log").write_bytes(data)
                        phase(f"Bench {section}", data.splitlines()[-1].decode("ascii", "replace"))
                if args.mode in ("opening", "stress", "captures", "all"):
                    reply = board.verify("begin")
                    phase("Isolated board test", reply.splitlines()[-1].decode("ascii", "replace"))
                    try:
                        if args.mode in ("opening", "all"):
                            opening(board, cfg, args.out)
                        if args.mode == "captures":
                            sow(board, 1, False)
                            make_progress(board, 0, lambda pot: pot["stage"] == 5, 300)
                            quiet_frame(board, args.out)
                        if args.mode == "stress":
                            sow(board, 1, False)
                            environment(board)
                            board.click(328, 489)
                            board.click(408, 137)
                            board.click(181, 626)
                            sow(board, 2, True)
                            assert [pot["crop"] for pot in board.status()[1]] == [1, 2]
                            cfg["profile"] = []
                            profile(board, cfg["profile"])
                        if args.mode in ("stress", "all"):
                            stress(board, args.seconds, args.out / "stress.csv", cfg)
                            if args.mode == "all":
                                board.verify("view 0", 5)
                                if not board.status()[0]["paused"]:
                                    board.click(73, 817)
                                quiet_frame(board, args.out)
                    finally:
                        reply = board.verify("end")
                        phase("Original running world restored", reply.splitlines()[-1].decode("ascii", "replace"))
            finally:
                (args.out / "results.json").write_text(json.dumps(cfg, ensure_ascii=False, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
