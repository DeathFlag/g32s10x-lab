"""Generate the 4-bit Baskervville display subsets with Pillow and fontTools.

Usage: python generate_type.py Baskervville.ttf
Source: https://github.com/google/fonts/tree/main/ofl/baskervville
Copyright belongs to the Baskervville Project Authors. See Baskervville-OFL.txt.
"""
from io import BytesIO
from pathlib import Path
import sys

from fontTools.ttLib import TTFont
from PIL import Image, ImageDraw, ImageFont


def lining_figures(path):
    """Apply the existing lining-figure substitution to the in-memory cmap.

    This selects the same OpenType alternates on Pillow builds without RAQM.
    The modified outline font is transient; only coverage is exported.
    """
    font = TTFont(path)
    gsub = font["GSUB"].table
    lookup = next(f.Feature.LookupListIndex[0] for f in gsub.FeatureList.FeatureRecord
                  if f.FeatureTag == "lnum")
    alternates = gsub.LookupList.Lookup[lookup].SubTable[0].mapping
    for table in font["cmap"].tables:
        if table.isUnicode():
            for ch in "0123456789%":
                glyph = table.cmap[ord(ch)]
                table.cmap[ord(ch)] = alternates.get(glyph, glyph)
    stream = BytesIO()
    font.save(stream)
    stream.seek(0)
    return stream


def atlas(path, size, name, chars):
    font = ImageFont.truetype(path, size)
    top = min(font.getbbox(ch, anchor="ls")[1] for ch in chars)
    bottom = max(font.getbbox(ch, anchor="ls")[3] for ch in chars)
    height = bottom - top
    table = []
    data = []
    for ch in chars:
        left, _, right, _ = font.getbbox(ch, anchor="ls")
        width = max(right, round(font.getlength(ch))) - min(left, 0)
        image = Image.new("L", (width, height))
        ImageDraw.Draw(image).text((-min(left, 0), -top), ch, font=font, fill=255, anchor="ls")
        glyph = [(p + 8) // 17 for p in image.get_flattened_data()]
        if len(glyph) % 2:
            glyph.append(0)
        table.append(f"    {{ {len(data)}, {width} }}, /* {ch} */")
        data.extend(a * 16 + b for a, b in zip(glyph[::2], glyph[1::2]))
    rows = ["    " + ", ".join(f"0x{v:02x}" for v in data[i:i+16]) + "," for i in range(0, len(data), 16)]
    return "\n".join([
        f"enum {{ {name}_HEIGHT = {height} }};",
        f'static const char {name}_chars[] = "{chars}";',
        f"static const steam_glyph_t {name}_glyphs[] = {{", *table, "};",
        f"static const uint8_t {name}_coverage[] = {{", *rows, "};",
    ])


def main():
    path = sys.argv[1]
    result = [
        "/* Generated with generate_type.py. Coverage from Baskervville (SIL OFL 1.1). */",
        "#ifndef STEAM_TYPE_DATA_H", "#define STEAM_TYPE_DATA_H",
        atlas(path, 36, "DIAL", "AEHIRTVX"),
        atlas(lining_figures(path), 18, "CAPTION", "%-./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"),
        "#endif", "",
    ]
    Path(__file__).with_name("type_data.h").write_text("\n".join(result), encoding="ascii", newline="\n")


if __name__ == "__main__":
    main()
