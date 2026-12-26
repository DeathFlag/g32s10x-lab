#!/usr/bin/env python3
"""Neon Pinball Dungeon - 8-scene visual showcase + 60 Hz whole-run benchmark.

All intermediates live under $env:TEMP and are removed on exit:
  1. compile tools/showcase_driver.c + src/npd_*.c -> <tmp>/npd_showcase_driver.exe
  2. run `driver scenes <tmp>` -> 8 raw RGB565 keyframes (480x854*2 bytes each)
  3. convert each frame to PNG -> out/showcase/scene_01_title.png ...
  4. build the 2x4 overview montage -> out/showcase/showcase_npd.png
  5. run `driver bench <reps>` x3 -> JSON perf report (<= 0.45 ms/frame)

Usage:  python tools/render_showcase.py --reps 3
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
OUT = ROOT / "out" / "showcase"
DRIVER_SRC = ROOT / "tools" / "showcase_driver.c"

W, H = 480, 854

SCENES = [
    ("scene_01_title", "01   地牢入口   /   TITLE", (206, 132, 69)),
    ("scene_02_stage1_fight", "02   炽铁熔炉   /   FORGE GOLEM", (244, 135, 41)),
    ("scene_03_multiball", "03   三球狂潮   /   LOCK MULTIBALL", (225, 106, 55)),
    ("scene_04_cards", "04   遗物三选一   /   RELICS", (205, 163, 92)),
    ("scene_05_vortex", "05   极寒晶渊   /   ABYSSAL EYE", (134, 182, 218)),
    ("scene_06_boss", "06   血月王座   /   IRON OVERLORD", (202, 75, 49)),
    ("scene_07_boss_break", "07   破盾暴击   /   CORE EXPOSED", (242, 148, 62)),
    ("scene_08_victory", "08   胜利结算   /   VICTORY", (236, 183, 100)),
]

C_SOURCES = [
    "npd_math.c", "npd_sim.c", "npd_render.c", "npd_scene_table.c",
    "npd_scene_actors.c", "npd_scene_fx.c", "npd_text.c", "npd_ui.c",
    "npd_ui_pages.c", "npd_game.c", "npd_font.c", "npd_table_art.c",
]


def rgb565_to_rgb(raw: bytes, w: int, h: int) -> np.ndarray:
    a = np.frombuffer(raw, dtype=np.uint16).reshape(h, w).astype(np.uint32)
    r = ((a >> 11) & 31) * 255 // 31
    g = ((a >> 5) & 63) * 255 // 63
    b = (a & 31) * 255 // 31
    return np.stack([r, g, b], axis=-1).astype(np.uint8)


def find_font(size: int):
    for cand in (r"C:\Windows\Fonts\simhei.ttf",
                 r"C:\Windows\Fonts\segoeuib.ttf", r"C:\Windows\Fonts\arialbd.ttf"):
        if os.path.exists(cand):
            try:
                return ImageFont.truetype(cand, size)
            except Exception:
                pass
    return ImageFont.load_default()


def compile_driver(build_dir: Path) -> Path:
    exe = build_dir / ("npd_showcase_driver.exe" if os.name == "nt" else "npd_showcase_driver")
    for f in C_SOURCES:
        if not (SRC / f).exists():
            raise SystemExit(f"missing source file: src/{f}")
    cmd = ["clang", "-std=c11", "-O2", "-Wall", "-Wextra", "-Wno-unused-function", f"-I{SRC}", str(DRIVER_SRC)]
    cmd += [str(SRC / f) for f in C_SOURCES]
    cmd += ["-o", str(exe)]
    print("[build] clang -std=c11 -O2 -I src tools/showcase_driver.c src/npd_*.c -o <tmp>/npd_showcase_driver.exe")
    subprocess.run(cmd, check=True)
    return exe


def run_scenes(exe: Path, tmp: Path):
    data_dir = tmp / "frames"
    data_dir.mkdir(parents=True, exist_ok=True)
    print("[run] driver scenes")
    subprocess.run([str(exe), "scenes", str(data_dir)], check=True)
    OUT.mkdir(parents=True, exist_ok=True)
    expected = W * H * 2
    for name, _cap, _col in SCENES:
        raw_path = data_dir / (name + ".rgb565")
        if not raw_path.exists():
            raise SystemExit(f"driver did not produce {raw_path}")
        raw = raw_path.read_bytes()
        if len(raw) != expected:
            raise SystemExit(f"bad frame size for {name}: {len(raw)} != {expected}")
        arr = rgb565_to_rgb(raw, W, H)
        img = Image.fromarray(arr, "RGB")
        img.save(OUT / (name + ".png"), optimize=True)
        print(f"[png] {name}.png  mean={arr.mean():.1f}  max={arr.max()}")


def make_montage():
    cols, rows = 4, 2
    pad = 16
    cap_h = 44
    head_h = 88
    mw = cols * W + (cols + 1) * pad
    mh = head_h + rows * (H + cap_h + pad) + pad
    bg = Image.new("RGB", (mw, mh), (5, 7, 14))
    d = ImageDraw.Draw(bg)
    f_title = find_font(30)
    f_small = find_font(15)
    f_cap = find_font(19)
    d.text((pad, 12), "霓虹弹球地牢 · NEON PINBALL DUNGEON — 16-BIT ARCADE",
           font=f_title, fill=(240, 248, 255))
    d.text((pad, 54),
           "480×854 RGB565  ·  pure C11 engine  ·  480 Hz rigid-body pinball  ·  8 roguelike modules  ·  3 worlds / 3 guardians  ·  WASM offline build",
           font=f_small, fill=(206, 172, 131))
    d.line([(pad, head_h - 8), (mw - pad, head_h - 8)], fill=(151, 86, 47), width=2)
    for i, (name, cap, col) in enumerate(SCENES):
        r, c = divmod(i, cols)
        x = pad + c * (W + pad)
        y = head_h + r * (H + cap_h + pad)
        img = Image.open(OUT / (name + ".png")).convert("RGB")
        d.rectangle([x - 2, y - 2, x + W + 1, y + H + 1], fill=col)
        bg.paste(img, (x, y))
        d.rectangle([x, y + H, x + W, y + H + cap_h], fill=(10, 14, 26))
        d.rectangle([x, y + H, x + 6, y + H + cap_h], fill=col)
        d.text((x + 16, y + H + 9), cap, font=f_cap, fill=(235, 245, 255))
    out_path = OUT / "showcase_npd.png"
    bg.save(out_path, optimize=True)
    print(f"[montage] {out_path.relative_to(ROOT)}  {mw}x{mh}  ({out_path.stat().st_size} bytes)")


def run_bench(exe: Path, reps: int):
    print(f"[bench] driver bench {reps} (x3 runs)")
    runs = []
    for k in range(3):
        p = subprocess.run([str(exe), "bench", str(reps)], check=True, stdout=subprocess.PIPE, text=True)
        lines = [ln for ln in p.stdout.splitlines() if ln.strip().startswith("{")]
        rep = json.loads(lines[-1])
        runs.append(rep)
        print(f"  run {k + 1}: render_mean={rep['render_ms_mean']:.4f} ms  tick_mean={rep['tick_ms_mean']:.4f} ms  frames={rep['frames_total']}  end_state={rep['per_rep_end_state']}")
    pooled = sum(r["render_ms_mean"] * r["frames_total"] for r in runs) / max(1, sum(r["frames_total"] for r in runs))
    worst = max(r["render_ms_mean"] for r in runs)
    report = {
        "target_budget_ms": 0.45,
        "host": "x86-64 desktop, clang -O2",
        "reps_per_run": reps,
        "runs": runs,
        "render_ms_mean_pooled": round(pooled, 4),
        "render_ms_mean_worst_run": round(worst, 4),
        "pass": bool(pooled <= 0.45 and worst <= 0.45 and all(r["pass"] for r in runs)),
    }
    (OUT / "perf_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("[bench] " + json.dumps({k: report[k] for k in ("render_ms_mean_pooled", "render_ms_mean_worst_run", "pass")}))
    return report


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--reps", type=int, default=3)
    ap.add_argument("--skip-bench", action="store_true")
    ap.add_argument("--bench-only", action="store_true")
    args = ap.parse_args()

    tmp = Path(tempfile.mkdtemp(prefix="npd_showcase_"))
    try:
        exe = compile_driver(tmp)
        if not args.bench_only:
            run_scenes(exe, tmp)
            make_montage()
        report = None
        if not args.skip_bench:
            report = run_bench(exe, args.reps)
        if report is not None and not report["pass"]:
            print("[FAIL] render budget exceeded (<= 0.45 ms/frame required)", file=sys.stderr)
            return 3
        print("[done] showcase complete")
        return 0
    finally:
        shutil.rmtree(tmp)


if __name__ == "__main__":
    sys.exit(main())
