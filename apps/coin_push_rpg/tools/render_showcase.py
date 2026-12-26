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
        g3 = APP.parents[1] / "libs" / "graphics3d"
        sources = [g3 / "graphics3d.c", *sorted(SRC.glob("cpr_*.c")), APP / "tools" / "showcase_driver.c"]
        subprocess.run(["clang", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-I", SRC, "-I", g3 / "include", *sources, "-o", exe], cwd=work, check=True)
        subprocess.run([exe], cwd=work, check=True)
        frames = sorted(work.glob("[0-9][0-9]_*"))
        assert len(frames) == 30
        images = {}
        for file in frames:
            px = np.fromfile(file, dtype="<u2").reshape(480, 854)
            assert np.unique(px).size > 100
            rgb = np.stack([(px >> 11)*255//31, ((px >> 5)&63)*255//63,
                            (px&31)*255//31], axis=-1)
            im = Image.fromarray(rgb.astype("uint8"))
            im.save(OUT / (file.name + ".png"))
            images[int(file.name[:2])] = im
            print(file.name)
        grid = Image.new("RGB", (5 * 435 + 8, 6 * 248 + 8), "#090c1b")
        for i, key in enumerate([1, 6, 3, 17, 20, 11, 12, 13, 14, 15,
                                 16, 5, 18, 19, 22, 2, 21, 23, 24, 25, 4, 7, 8, 9, 10,
                                 26, 27, 28, 29, 30]):
            grid.paste(images[key].resize((427,240),Image.Resampling.LANCZOS),
                       (8+i%5*435, 8+i//5*248))
        grid.save(OUT / "showcase_grid.png")


if __name__ == "__main__":
    render()
