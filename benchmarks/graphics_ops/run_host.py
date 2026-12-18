#!/usr/bin/env python3
"""Build and run the graphics_ops host benchmark, validate CSV, clean temp files.

Usage:
  python3 benchmarks/graphics_ops/run_host.py [--samples N] [--cc CC] [--out FILE]

Builds in a unique temporary directory under benchmarks/graphics_ops/ and
removes only that directory on exit. Existing files in the benchmark directory
(including --out) are never touched. No hardware, network, or SDK is used.
"""
import argparse
import csv
import io
import os
import shutil
import subprocess
import sys
import tempfile
import uuid
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent

SOURCES = [
    HERE / "host_main.c",
    HERE / "graphics_ops_bench.c",
    ROOT / "libs" / "graphics" / "graphics565.c",
    ROOT / "libs" / "graphics" / "graphics565_damage.c",
    ROOT / "libs" / "graphics3d" / "graphics3d.c",
    ROOT / "libs" / "image_accel" / "image_accel_reference.c",
]

INCLUDES = [
    HERE,
    ROOT / "libs" / "graphics" / "include",
    ROOT / "libs" / "graphics3d" / "include",
    ROOT / "libs" / "image_accel" / "include",
]

EXPECTED_CASES = {
    "fill", "copy", "blend", "restore", "depth_clear", "raster3d",
    "raster3d_scene", "rotate_rgb565", "rgb565_to_rgb888",
}
HEADER = [
    "sample", "phase", "case_id", "op", "backend", "width", "height", "pitch",
    "src_pitch", "x", "y", "rect_w", "rect_h", "align_bytes", "effective_bytes",
    "elapsed_us", "checksum", "check_ok",
]


def find_cc(explicit):
    for cand in ([explicit] if explicit else []) + [os.environ.get("CC"), "clang", "gcc", "cc"]:
        if cand and shutil.which(cand):
            return cand
    raise SystemExit("no C compiler found (set --cc or CC)")


def make_build_dir():
    """Create an exclusive unique build directory beside the sources."""
    if os.name != "nt":
        return Path(tempfile.mkdtemp(prefix="_run_host_tmp_", dir=str(HERE)))
    # On Windows, tempfile.mkdtemp uses a restrictive directory mode that can
    # make the directory inaccessible under some accounts. os.mkdir(..., 0o777)
    # inherits the parent permissions and remains removable by its creator.
    for _ in range(100):
        candidate = HERE / ("_run_host_tmp_" + uuid.uuid4().hex[:12])
        try:
            os.mkdir(candidate, 0o777)
            return candidate
        except FileExistsError:
            continue
    raise SystemExit("could not create a unique build directory")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--samples", type=int, default=3)
    ap.add_argument("--cc", default=None)
    ap.add_argument("--out", default=None, help="also write CSV to this file")
    args = ap.parse_args()
    if args.samples < 1 or args.samples > 10000:
        raise SystemExit("--samples must be 1..10000")

    cc = find_cc(args.cc)
    # Unique private build directory next to the sources (avoids OS temp ACLs).
    tmpdir = make_build_dir()
    try:
        exe = tmpdir / ("_run_host.exe" if os.name == "nt" else "_run_host.bin")
        cmd = [cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-pedantic"]
        for inc in INCLUDES:
            cmd += ["-I", str(inc)]
        cmd += [str(p) for p in SOURCES]
        cmd += ["-o", str(exe)]
        proc = subprocess.run(cmd, capture_output=True, text=True)
        if proc.returncode != 0:
            sys.stderr.write(proc.stdout + proc.stderr)
            raise SystemExit("build failed")
        run = subprocess.run([str(exe), str(args.samples)], capture_output=True, text=True)
        if run.returncode != 0:
            sys.stderr.write(run.stdout + run.stderr)
            raise SystemExit("benchmark reported failure")
        text = run.stdout
    finally:
        # Remove only the unique directory created above and its generated exe.
        shutil.rmtree(tmpdir, ignore_errors=True)

    if args.out:
        Path(args.out).write_text(text, encoding="utf-8")

    rows = list(csv.reader(io.StringIO(text)))
    if not rows or rows[0] != HEADER:
        raise SystemExit("unexpected CSV header")
    data = [dict(zip(HEADER, r)) for r in rows[1:]]
    if not data:
        raise SystemExit("no CSV rows")
    bad = [r for r in data if r["check_ok"] != "1"]
    if bad:
        raise SystemExit(f"{len(bad)} failed checks, first: {bad[0]['case_id']}/{bad[0]['phase']}")

    verify = [r for r in data if r["phase"] == "verify"]
    timed = [r for r in data if r["phase"] == "timed"]
    if not verify or len(timed) != len(verify) * args.samples:
        raise SystemExit("verify/timed row pairing mismatch")
    if any(r["elapsed_us"] != "0" for r in verify):
        raise SystemExit("verify rows must not be timed")
    for r in verify:
        seen = [t for t in timed if t["case_id"] == r["case_id"]]
        if len(seen) != args.samples:
            raise SystemExit(f"case {r['case_id']} has wrong sample count")
        if any(t["checksum"] != r["checksum"] for t in seen):
            raise SystemExit(f"case {r['case_id']} checksum drift between verify and timed")

    ops = {r["op"] for r in data}
    missing = EXPECTED_CASES - ops
    if missing:
        raise SystemExit(f"missing operation coverage: {sorted(missing)}")

    # Every backend must be unambiguous about real library vs scalar reference.
    for r in data:
        if r["backend"] == "scalar_baseline_no_hw":
            if not r["case_id"].startswith(("rotate_", "convert_")):
                raise SystemExit(f"scalar backend on unexpected case {r['case_id']}")
        elif r["backend"] not in ("library_cpu", "library_reference", "library_incremental"):
            raise SystemExit(f"unknown backend {r['backend']}")

    summary = {}
    for r in timed:
        summary.setdefault(r["case_id"], []).append(int(r["elapsed_us"]))
    total_eff = sum(int(r["effective_bytes"]) for r in verify)
    print(f"PASS cases={len(verify)} verify={len(verify)} timed={len(timed)} "
          f"samples={args.samples} cc={cc} effective_bytes_total={total_eff} "
          f"ops={len(ops)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
