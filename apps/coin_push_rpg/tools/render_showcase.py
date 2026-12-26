"""Build and execute the real host renderer. All intermediates stay in TEMP."""
from pathlib import Path
import subprocess
import tempfile
import numpy as np
from PIL import Image

APP = Path(__file__).resolve().parents[1]
SRC = APP / "src"
OUT = APP / "out" / "showcase"


def render():
    OUT.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(prefix="cpr_gallery_") as directory:
        work = Path(directory)
        exe = work / "frames.exe"
        sources = [*sorted(SRC.glob("cpr_*.c")), APP / "tools" / "showcase_driver.c"]
        subprocess.run(["clang", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-I", SRC, *sources, "-o", exe], cwd=work, check=True)
        subprocess.run([exe], cwd=work, check=True)
        frames = sorted(work.glob("[0-9][0-9]_*"))
        assert len(frames) == 23
        images = {}
        for file in frames:
            px = np.fromfile(file, dtype="<u2").reshape(854, 480)
            assert np.unique(px).size > 100
            rgb = np.stack([(px >> 11)*255//31, ((px >> 5)&63)*255//63,
                            (px&31)*255//31], axis=-1)
            im = Image.fromarray(rgb.astype("uint8"))
            im.save(OUT / (file.name + ".png"))
            images[int(file.name[:2])] = im
            print(file.name)
        # Keep all stage pixels at native resolution for side-by-side comparison.
        grid = Image.new("RGB", (5 * 488 + 8, 2 * 256 + 2 * 862 + 8), "#090c1b")
        for i, key in enumerate([11, 12, 13, 14, 15, 16, 5, 17, 18, 19]):
            grid.paste(images[key].crop((0, 0, 480, 248)), (8+i%5*488, 8+i//5*256))
        for i, key in enumerate([1, 2, 20, 3, 6, 4, 7, 8, 9, 10]):
            grid.paste(images[key], (8+i%5*488, 520+i//5*862))
        grid.save(OUT / "showcase_grid.png")


if __name__ == "__main__":
    render()
