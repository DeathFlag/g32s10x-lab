"""Convert a capture from `usb_display bench capture` to a logical RGB PNG."""

import argparse
import base64
from pathlib import Path
import re
import struct


def decode_row(data, width):
    row = []
    offset = 0
    while offset < len(data):
        control = data[offset]
        count = (control & 127) + 1
        offset += 1
        stored = 1 if control & 128 else count
        size = stored * 2
        if offset + size > len(data) or len(row) + count > width:
            raise ValueError('invalid row length')
        values = struct.unpack_from(f'<{stored}H', data, offset)
        row.extend(values * count if control & 128 else values)
        offset += size
    if len(row) != width:
        raise ValueError(f'row has {len(row)} of {width} pixels')
    return row


def decode(lines):
    width = height = rotation = 0
    rows = []
    for raw in lines:
        line = raw.strip()
        if header := re.fullmatch(r'HUBCAP (\d+)x(\d+) rot=(\d+)', line):
            width, height, rotation = map(int, header.groups())
            if rotation not in (0, 90, 180, 270):
                raise ValueError('invalid rotation')
            expected = (480, 854) if rotation % 180 == 0 else (854, 480)
            if (width, height) != expected:
                raise ValueError('invalid capture dimensions')
            rows = []
        elif width and (row := re.fullmatch(r'R(\d+)', line)):
            if int(row[1]) != len(rows) or len(rows) == height:
                raise ValueError('unexpected row number')
            rows.append(bytearray())
        elif width and rows and line.startswith('D'):
            rows[-1].extend(base64.b64decode(line[1:], validate=True))
        elif width and (end := re.fullmatch(r'HUBCAP END ([0-9a-fA-F]{8})', line)):
            if len(rows) != height:
                raise ValueError(f'capture has {len(rows)} of {height} rows')
            pixels = bytearray()
            digest = 2166136261
            for row_bytes in rows:
                for pixel in decode_row(row_bytes, width):
                    digest = ((digest ^ pixel) * 16777619) & 0xffffffff
                    r, g, b = pixel >> 11, (pixel >> 5) & 63, pixel & 31
                    pixels.extend(((r << 3) | (r >> 2), (g << 2) | (g >> 4),
                                   (b << 3) | (b >> 2)))
            if digest != int(end[1], 16):
                raise ValueError(f'capture checksum {digest:08x} != {end[1]}')
            return (width, height), rotation, pixels
    raise ValueError('missing complete HUBCAP frame')


def write_png(log, output):
    from PIL import Image

    with log.open(encoding='ascii', errors='replace') as handle:
        size, rotation, pixels = decode(handle)
    Image.frombytes('RGB', size, bytes(pixels)).save(output)
    return size, rotation


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('png', type=Path)
    args = parser.parse_args()
    write_png(args.log, args.png)
