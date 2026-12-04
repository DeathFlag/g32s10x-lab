#!/usr/bin/env python3
"""Audit the recorded board run and write a compact, reproducible metric summary."""
from __future__ import annotations

import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import re
import shutil
import statistics
import struct


def line_record(line: str) -> dict[str, int | str]:
    output = {}
    for key, value in re.findall(r"(\w+)=([\w-]+)", line):
        output[key] = int(value) if re.fullmatch(r"-?\d+", value) else value
    return output


def p95(values):
    ordered = sorted(values)
    return ordered[(95 * len(ordered) + 99) // 100 - 1]


def bmp_info(path: Path):
    data = path.read_bytes()
    signature, length = struct.unpack_from("<2sI", data)
    width, height = struct.unpack_from("<ii", data, 18)
    assert signature == b"BM" and length == len(data)
    assert (width, height) == (240, 427)
    return {"width": width, "height": height, "sha256": hashlib.sha256(data).hexdigest()}


def assemble(root: Path, runs: dict[str, Path]):
    states = {phase: json.loads((source / "results.json").read_text(encoding="utf-8"))
              for phase, source in runs.items()}
    images = {(value["firmware"], value["sha256"]) for value in states.values()}
    assert len(images) == 1, "Every hardware run must use the same firmware SHA-256"
    root.mkdir(parents=True, exist_ok=True)
    for phase, source in runs.items():
        shutil.copyfile(source / "serial.log", root / f"serial-{phase}.log")
        shutil.copyfile(source / "results.json", root / f"result-{phase}.json")
    for section in ("full", "replay", "tnpu"):
        shutil.copyfile(runs["bench"] / f"bench-{section}.log", root / f"bench-{section}.log")
    if "stress" in runs:
        shutil.copyfile(runs["stress"] / "stress.csv", root / "stress.csv")
    for name in ("board-garden.bmp", "board-512.bmp"):
        shutil.copyfile(runs["captures"] / name, root / name)
    report = dict(states.get("stress", states["opening"]))
    report["opening"] = states["opening"]["opening"]
    report["profile"] = states["opening"]["profile"]
    report["source_runs"] = list(runs)
    (root / "results.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    chronology = bytearray()
    for phase in runs:
        chronology.extend(f"\n[{phase}]\n".encode())
        chronology.extend((root / f"serial-{phase}.log").read_bytes())
    (root / "serial.log").write_bytes(chronology)


def audit(root: Path, digest: str, require_stress: bool = True) -> dict:
    cfg = json.loads((root / "results.json").read_text(encoding="utf-8"))
    cycle = (root / "serial.log").read_text(encoding="utf-8", errors="replace")
    assert not re.search(r"assert failed|hardfault|illegal instruction|panic", cycle, re.I)
    assert "VERIFY end restored" in cycle
    assert f"hash={cfg['firmware']}" in cycle
    assert cfg["opening"]["order_delivered"] and cfg["opening"]["save_us"] and cfg["opening"]["load_us"]
    assert cfg["opening"]["seed_save_us"] and cfg["opening"]["seed_load_us"]
    for section in ("full", "replay", "tnpu"):
        assert "PLANTLIFE bench end rc=0" in (root / f"bench-{section}.log").read_text(errors="replace")

    benchmark = (root / "bench-full.log").read_text(errors="replace")
    replay = line_record(re.search(r"REPLAY digest=[^\n]+", benchmark)[0])
    assert str(replay["digest"]) == digest and replay["hours"] == 720
    eco = [line_record(line) for line in re.findall(r"^ECO [^\n]+", benchmark, re.M)]
    assert len(eco) == 12 and all(row["poison"] == 0 for row in eco)
    ref = {(row["mode"], row["grid"], row["path"]): row for row in eco}
    assert all(ref["gs", grid, "aie"]["checked_max_ppb"] <= 10000 for grid in (128, 256, 512))
    assert ref["lenia", 256, "fft"]["checked_max_ppb"] <= 30000

    tnpu_log = (root / "bench-tnpu.log").read_text(errors="replace")
    assert "TNPU small grid=8 result=exact" in tnpu_log
    tnpu = [line_record(line) for line in re.findall(r"^TNPU lenia [^\n]+", tnpu_log, re.M)]
    assert {row["grid"] for row in tnpu} == {128, 256}
    for row in tnpu:
        row["measured_total_us"] = sum(row[key] for key in
            ("quant_us", "pack_us", "cache_us", "submit_us", "wait_us", "update_us"))

    profile = {item["grid"]: item for item in cfg["profile"]}
    assert set(profile) == {128, 256, 512}
    normal_fps = profile[256]["frames"]["fps_x100"] / 100
    assert normal_fps >= 20
    tomato = cfg["opening"]
    green = tomato.get("tomato_green")
    ripe = tomato.get("tomato_ripe")
    if green or ripe:
        assert green and ripe and green["phase"] == 5 and green["units"] == 0
        assert ripe["phase"] == 6 and ripe["units"] >= 2
    has_stress = "stress" in cfg
    if require_stress and not has_stress:
        raise ValueError("No completed mixed pressure data for this release")
    stress = audit_stress(root, cfg) if has_stress else {"status": "deferred", "verified": False}
    return {
        "firmware": cfg["firmware"], "sha256": cfg["sha256"], "replay": replay,
        "bench": eco, "tnpu": tnpu, "live_grids": profile, "normal_fps": normal_fps,
        "tomato_phases_verified": bool(green and ripe),
        "stress": stress,
        "normal_frame": bmp_info(root / "board-garden.bmp"),
        "pressure_frame": bmp_info(root / "board-512.bmp"),
    }


def audit_stress(root: Path, cfg: dict) -> dict:
    summary = cfg["stress"]
    serial = (root / "serial-stress.log").read_text(encoding="utf-8", errors="replace")
    if not all(marker in serial for marker in ("VERIFY begin ready", "VERIFY end restored",
                                               f"hash={cfg['firmware']}")):
        raise ValueError("Mixed run requires its own firmware identity and restore receipt")
    with (root / "stress.csv").open(newline="", encoding="utf-8") as stream:
        rows = [{k: float(v) for k, v in row.items()} for row in csv.DictReader(stream)]

    duration = summary["duration"]
    if (not rows or not math.isfinite(duration) or duration < 1800 or
        summary["samples"] != len(rows) or not -0.01 <= duration - rows[-1]["elapsed"] <= 5 or
        any(a["elapsed"] >= b["elapsed"] for a, b in zip(rows, rows[1:]))):
        raise ValueError("Mixed-run samples do not cover the required 30 minutes")
    if any(not math.isfinite(value) for row in rows for value in row.values()):
        raise ValueError("Invalid mixed-run telemetry")
    if summary["last_performance"]["errors"] or any(row["errors"] for row in rows):
        raise ValueError("Observed a panel submit error during the mixed run")
    if {row["grid"] for row in rows} != {256, 512}:
        raise ValueError("Both 256 and 512 grid windows are required")
    start = summary["world_start"]
    end = summary["world_end"]
    if start["paused"] or end["paused"] or (end["day"], end["hour"]) <= (start["day"], start["hour"]):
        raise ValueError("The cultivation clock did not advance during the mixed run")
    if summary["touch_frame_samples"] < 128 or sum(row["save_us"] > 0 and row["load_us"] > 0 for row in rows) < 10:
        raise ValueError("Insufficient touch or SD round-trip samples during the mixed run")
    for row in rows:
        expected = round(row["fps_window_us"] * cfg["lcd_hz"] / 1_000_000)
        if (row["fps_window_us"] <= 0 or row["presented_frames"] <= 0 or
            row["heap_min_sampled"] <= 0 or
            row["unfilled_refreshes"] != max(0, expected - row["presented_frames"])):
            raise ValueError("Inconsistent panel frame accounting in a mixed-run window")
    stable = [row for row in rows if row["grid"] == 256]
    # Each on-device P95 uses its last 128 stimuli. Exclude the inherited
    # history until one full post-start ring of touch-to-frame samples exists.
    touch_start = cfg.get("stress_start_touch_counter", rows[0]["touches"])
    warm_windows = [row for row in stable if row["touches"] >= touch_start + 128]
    stress_touch = [row["touch_p95"] / 1000 for row in warm_windows if row["touch_p95"]]
    assert stress_touch
    all_touch = [row["touch_p95"] / 1000 for row in stable if row["touch_p95"]]
    return {
        "status": "complete",
        "verified": True,
        "duration_seconds": duration,
        "world_start": start, "world_end": end,
        "windows": len(rows), "minimum_sampled_heap_bytes": min(row["heap_min_sampled"] for row in rows),
        "typical_256_fps": statistics.median(row["fps_x100"] for row in stable) / 100,
        "touch_frames": cfg["stress"]["touch_frame_samples"],
        "median_rolling_touch_p95_ms": statistics.median(stress_touch),
        "p95_of_rolling_touch_p95_ms": p95(stress_touch),
        "maximum_rolling_touch_p95_ms": max(stress_touch),
        "warm_up_exclusion_samples": 128,
        "all_windows_max_touch_p95_ms": max(all_touch),
        "touch_target_ms": 100,
        "touch_target_met_in_all_256_windows": max(stress_touch) <= 100,
        "peak_present_errors": max(row["errors"] for row in rows),
        "observed_panel_window_seconds": sum(row["fps_window_us"] for row in rows) / 1_000_000,
        "nominal_unfilled_refreshes_in_observed_windows": int(sum(row["unfilled_refreshes"] for row in rows)),
        "maximum_nominal_unfilled_refreshes_per_window": int(max(row["unfilled_refreshes"] for row in rows)),
        "write_windows": sum(row["save_us"] > 0 for row in rows),
        "save_p95_ms": p95([row["save_us"] for row in rows if row["save_us"]]) / 1000,
        "load_p95_ms": p95([row["load_us"] for row in rows if row["load_us"]]) / 1000,
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    parser.add_argument("--host-digest", default="eb1f1c45")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--runs", type=Path, nargs=4,
                       metavar=("BENCH", "STRESS", "OPENING", "CAPTURES"))
    group.add_argument("--short-runs", type=Path, nargs=3,
                       metavar=("BENCH", "OPENING", "CAPTURES"),
                       help="Audit verified work without treating stress as passed")
    args = parser.parse_args()
    if args.runs:
        assemble(args.directory, dict(zip(("bench", "stress", "opening", "captures"), args.runs)))
    if args.short_runs:
        assemble(args.directory, dict(zip(("bench", "opening", "captures"), args.short_runs)))
    evidence = audit(args.directory, args.host_digest, require_stress=not args.short_runs)
    result = json.dumps(evidence, indent=2)
    (args.directory / "audit.json").write_text(result + "\n", encoding="utf-8")
    print(result)
