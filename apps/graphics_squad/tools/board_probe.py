"""Read Glassline frame timings and optional screenshots from the known COM18 fixture."""
import argparse
import importlib.util
from pathlib import Path
import time

from release import open_console

spec = importlib.util.spec_from_file_location("graphics_validation", "graphics-lab-validation.py")
validation = importlib.util.module_from_spec(spec)
spec.loader.exec_module(validation)

parser = argparse.ArgumentParser()
parser.add_argument("identity")
parser.add_argument("--frames", nargs="*", type=int, default=[120, 350, 640, 980, 1270])
parser.add_argument("--shot", type=int)
parser.add_argument("--duration", type=int, default=10000)
args = parser.parse_args()

with open_console() as port, Path(f"glassline-{args.identity}-bench.log").open("ab") as log:
    board = validation.Lab(port, log)
    board.verify_identity(args.identity)
    board.readout("panel check", "screen")
    board.readout("panel", "panel")
    board.readout("clock", "clock")
    try:
        for tick in args.frames:
            board.readout(f"pose {tick}", "pose")
            first = board.command("status", rb"SQUAD render [^\n]*\n")
            print(first.decode("ascii", "replace").strip(), flush=True)
            board.readout("fps 1200", "fps", 8)
        if args.shot is not None:
            board.readout(f"pose {args.shot}", "pose")
            board.frame(Path(f"glassline-{args.identity}-tick{args.shot}.png"))
    finally:
        board.command("resume", rb"\$ ", 5)
    if args.duration:
        board.readout(f"fps {args.duration}", "fps", args.duration / 1000 + 10)
    raw = board.command("status", rb"SQUAD render [^\n]*\n")
    print(raw.decode("ascii", "replace").strip(), flush=True)
