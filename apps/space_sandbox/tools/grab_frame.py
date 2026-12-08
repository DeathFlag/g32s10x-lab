"""Reassemble a frame dump from the console log into a PNG.

The board cannot hand over a picture directly: this build has no filesystem and
no debugger channel, so sandbox_board_dump_frame() writes the presented frame
out the console UART as hex. This turns that back into an image.

Usage:
    python tools/grab_frame.py <serial.log> [out.png]

The dump is delimited by "SANDBOX|frame|dump start" / "dump done", so a log with
other lines around it is fine. Each dumped row is one line of three hex nibbles
per pixel (4 bits a channel), which is what main.c writes.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

HEADER = re.compile(r"SANDBOX\|frame\|(\d+)x(\d+)x(\d+)\s*$")
ROW = re.compile(r"(?:[0-9a-f]{4}|z[0-9a-f]{6})+")
RUN = re.compile(r"[0-9a-f]{4}|z[0-9a-f]{6}")


def unpack_row(payload: str, width: int) -> str | None:
    """Expand the optional zNNhhhh run, returning exactly one validated row."""
    if not ROW.fullmatch(payload):
        return None
    if "z" not in payload:
        return payload if len(payload) == width * 4 else None
    out = []
    total = 0
    for match in RUN.finditer(payload):
        token = match[0]
        if token[0] == "z":
            count = int(token[1:3], 16)
            total += count
            if count < 3 or total > width:
                return None
            out.append(token[3:] * count)
        else:
            total += 1
            out.append(token)
    return "".join(out) if total == width else None


def rgb565_to_rgb888(value: int) -> tuple[int, int, int]:
    """Expand a 5/6/5 pixel to 8 bits a channel.

    Replicating the high bits rather than shifting alone is what makes 31 map to
    255 instead of 248, so a white stays white.
    """
    r = (value >> 11) & 0x1F
    g = (value >> 5) & 0x3F
    b = value & 0x1F
    return ((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2))


def parse(lines: list[str]) -> tuple[int, int, int, list[tuple[int, int, int]]]:
    """Return (width, height, step, pixels) from the dumped lines."""
    header = None
    start = None
    for i, line in enumerate(lines):
        m = HEADER.search(line)
        if m:
            header = (int(m.group(1)), int(m.group(2)), int(m.group(3)))
            start = i + 1
            break
    if header is None:
        raise SystemExit("no 'SANDBOX|frame|WxHxSTEP' header in the log")

    width, height, step = header
    pixels: list[tuple[int, int, int]] = []
    for line in lines[start:]:
        if line.startswith("SANDBOX|frame|end"):
            break
        # Serial lines carry a timestamp prefix; keep only the hex payload.
        body = line.rsplit("]", 1)[-1].strip()
        # Rows are "<index>:<hex>" so a sliding-window capture can be stitched
        # back together; the index is not needed once order is known.
        if ":" in body:
            head, _, tail = body.partition(":")
            if head.isdigit():
                body = tail.strip()
        decoded = unpack_row(body, width)
        if decoded is None:
            if body.startswith("SANDBOX"):
                continue
            raise SystemExit(f"invalid RGB565 row: {line[:48]!r}")
        body = decoded
        for x in range(width):
            pixels.append(rgb565_to_rgb888(int(body[x * 4:x * 4 + 4], 16)))

    if len(pixels) != width * height:
        raise SystemExit(
            f"got {len(pixels) // width} rows, header said {height}"
        )
    return width, height, step, pixels


def save_image(lines: list[str], target: Path) -> None:
    from PIL import Image

    width, height, step, pixels = parse(lines)
    image = Image.new("RGB", (width, height))
    image.putdata(pixels)
    if step > 1:
        image = image.resize((width * step, height * step), Image.Resampling.NEAREST)
    image.save(target)
    print(f"wrote {target}  {width}x{height} sampled every {step}px")


def main(argv: list[str]) -> int:
    if len(argv) < 2:
        print(__doc__)
        return 2
    source = Path(argv[1])
    target = Path(argv[2]) if len(argv) > 2 else source.with_suffix(".png")
    save_image(source.read_text(encoding="utf-8", errors="replace").splitlines(), target)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
