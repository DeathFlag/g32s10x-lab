"""Bake the three 240x427 playfields and the cabinet sprites. No resampling."""
from pathlib import Path
from itertools import groupby
import math
import sys
from PIL import Image, ImageDraw

sys.dont_write_bytecode = True
from gen_sprites import parts, balls, bosses

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
MASTERS = ROOT / "assets/pixel_masters"
STAGES = ("foundry", "frost", "citadel")
# Shadow, gunmetal, patina, raised edge, specular, hot enamel.
METAL = [
    ("#110e10", "#352329", "#774130", "#b47342", "#ffd28b", "#ff741e"),
    ("#070f21", "#1c3046", "#466481", "#83a9c4", "#e8ffff", "#7fd3ff"),
    ("#100c14", "#271b22", "#684328", "#ac7d40", "#ffe297", "#eb362a"),
]


def playfield(stage):
    im = Image.open(MASTERS / f"bg_stage{stage+1}_{STAGES[stage]}.png")
    assert im.size == (240, 427) and im.mode == "RGB"
    d = ImageDraw.Draw(im)
    dark, iron, base, rim, shine, hot = METAL[stage]

    def bolt(x, y):
        d.ellipse((x-2, y-2, x+2, y+2), dark)
        d.rectangle((x-1, y-1, x+1, y+1), base)
        d.line((x-1, y-1, x, y-1), shine)
        d.point((x+1, y+1), iron)

    def rail(x, y, u, v):
        for dx, dy, w, c in [(1, 2, 7, dark), (0, 0, 5, dark), (0, 0, 4, base),
                            (0, 0, 2, rim), (-1, 0, 1, shine), (1, 0, 1, iron)]:
            d.line((x+dx, y+dy, u+dx, v+dy), c, w)
        bolt(x, y)
        bolt(u, v)

    # Outer and inner dome edges, inlane capsules, drain and shooter wall.
    for radius in (113, 92):
        for offset, color in [(3, dark), (2, iron), (1, base), (0, rim), (-1, shine), (-2, dark)]:
            r = radius + offset
            box = (121-r, 160-r, 121+r, 160+r)
            if radius == 92:
                d.arc(box, 180, 251, color)
                d.arc(box, 289, 360, color)
            else:
                d.arc(box, 180, 360, color)
        for i in range(1, 20):
            rad = math.pi * i / 20
            x, y = round(121 + radius * math.cos(rad)), round(160 - radius * math.sin(rad))
            if radius == 92 and abs(x-121) < 30:
                continue
            if i % 2 == 0:
                bolt(x, y)
            else:
                d.rectangle((x-1, y-1, x+1, y+1), iron)
                d.line((x-1, y, x+1, y), hot)
    for x in (29, 213):
        rail(x, 160, x, 167)
    for x, top, bottom in [(7, 160, 402), (216, 171, 408), (235, 160, 417)]:
        rail(x, top, x, bottom)
        for y in range(top+12, bottom-3, 22):
            d.rectangle((x-2, y-3, x+2, y+3), iron, dark)
            bolt(x, y)
    for y in range(190, 388, 24):
        for k in (0, 3):
            d.line([(223, y+k+2), (226, y+k), (229, y+k+2)], rim if k else base)
    # Twin upper switch posts and orbit exit. The mouths of the two outer
    # lanes remain clear below the guide fork all the way to the trough.
    for x in (91,151):
        bolt(x,73)
    for x in (111,131):
        rail(x,68,x,80)
    for x in (101,121,141):
        d.ellipse((x-7,67,x+7,81),dark,base)
        d.ellipse((x-6,68,x+6,80),iron,dark)
        d.arc((x-6,68,x+6,80),15,165,rim)
        d.line((x-2,67,x+2,67),shine)
    rail(8,161,22,185)
    for x in (10,28):
        d.rectangle((x-2,144,x+2,156),iron,dark)
        bolt(x,150)
    for x in (23,200):
        l = 9 if x == 23 else 202
        d.rectangle((l,332,l+11,426),iron)
        d.rectangle((l+1,333,l+10,426),dark)
        for y in range(338,411,13):
            d.line([(l+2,y),(l+5,y+3),(l+8,y)],base)
        rail(x,334,x,404)
        rail(x,353,60 if x==23 else 163,383)
        rail(x,404,x+(48 if x==23 else -48),425)
        bolt(x,353)
    d.rectangle((10,382,19,396),base,dark)
    for y in range(384,396,3):
        d.line((11,y+1,18,y-1),rim)
    d.line((10,383,19,383),shine,2)
    for x, y, r in [(70,176,10), (121,155,10), (172,176,10),
                    (60,383,8), (163,383,8)]:
        for k, dy, c in [(0, 2, dark), (0, 0, iron), (1, 0, rim), (2, 0, dark)]:
            a = r-k
            d.ellipse((x-a, y-a+dy, x+a, y+a+dy), c)
        for side in (-1, 1):
            bolt(x+side*(r-1), y)
    for y in (202, 228, 254):
        d.rectangle((15, y-10, 29, y+10), iron, rim)
        d.rectangle((16, y-9, 28, y+9), dark)
        d.line((18, y+7, 26, y+7), base)
    for y in (210,236,262):
        d.polygon([(202,y-10),(211,y-10),(213,y-7),(213,y+7),(211,y+10),(202,y+10),
                   (200,y+7),(200,y-7)],iron,base)
        d.rectangle((202,y-8,212,y+8),dark)
        d.line((201,y-6,201,y+6),rim)
        d.line((203,y-9,210,y-9),shine)
    # Counterbored lock, with three inset charge windows below the lip.
    x, y = 99, 181 if stage == 1 else 240
    for r,dy,c in [(13,2,dark),(13,0,iron),(12,0,rim),(11,0,base),(10,0,dark),
                   (8,0,iron),(7,0,dark)]:
        d.ellipse((x-r,y-r+dy,x+r,y+r+dy),c)
    d.arc((x-12,y-12,x+12,y+12),192,293,shine)
    d.arc((x-8,y-8,x+8,y+8),18,148,rim)
    for dx,dy in [(-11,-5),(11,-5),(-10,7),(10,7)]:
        bolt(x+dx,y+dy)
    return im


def rgb565(rgb):
    r, g, b = rgb[:3]
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def indexed(im, colors):
    q = im.convert("RGB").quantize(colors, dither=Image.Dither.NONE)
    p = q.getpalette()
    return [rgb565(p[i:i+3]) for i in range(0, len(p), 3)], q.tobytes()


def rle(indices):
    # 0..191 literal, 192..255 repeat the next index 3..66 times.
    out = bytearray()
    for idx, run in groupby(indices):
        n = sum(1 for _ in run)
        while n >= 3:
            k = min(66, n)
            out.extend((189+k, idx))
            n -= k
        out.extend([idx]*n)
    return out


def array(name, data, bits=8):
    rows = [",".join(map(str, data[i:i+32])) for i in range(0, len(data), 32)]
    return f"static const uint{bits}_t {name}[] = {{\n" + ",\n".join(rows) + "\n};\n"


HEADER = """/* Generated by tools/gen_table_art.py. */
#ifndef NPD_TABLE_ART_H
#define NPD_TABLE_ART_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define NPD_ART_W 480
#define NPD_ART_H 854
typedef struct {
    const uint16_t *rgb;
    const uint8_t *a5;
    int w, h;
    float cx, cy;
} npd_ball_sprite_t;
extern const npd_ball_sprite_t npd_ball_sprites[6];
/* Logical pixels, zero is transparent. */
typedef struct {
    const uint16_t *rgb;
    int w, h;
} npd_part_t;
typedef struct {
    const uint16_t *palette;
    const uint8_t *pixels;
    int w, h, core_y;
} npd_boss_art_t;
extern const npd_boss_art_t npd_boss_art[3];
enum {
    @PARTS@,
    ART_COUNT
};
extern const npd_part_t npd_parts[ART_COUNT];
/* Single shared surface. A stage change invalidates its previous contents. */
const uint16_t *npd_table_art_load_stage(int stage);
const uint16_t *npd_table_art_load(void);
uint32_t npd_table_art_size_bytes(void);
void npd_table_art_unpack(uint16_t *dst);
#ifdef __cplusplus
}
#endif
#endif
"""

RUNTIME = """
static uint16_t table[NPD_ART_W * NPD_ART_H];
static int current = -1;

static void decode(uint16_t *dst, int stage)
{
    static const uint16_t *const palettes[] = {pal0, pal1, pal2};
    static const uint8_t *const streams[] = {rle0, rle1, rle2};
    const uint16_t *pal = palettes[stage];
    const uint8_t *src = streams[stage];
    int left = 0;
    uint16_t c = 0;
    for (int y = 0; y < NPD_ART_H; y += 2) {
        for (int x = 0; x < NPD_ART_W; x += 2) {
            if (!left) {
                int code = *src++;
                left = code < 192 ? 1 : code - 189;
                c = pal[code < 192 ? code : *src++];
            }
            --left;
            dst[x] = dst[x+1] = dst[x+NPD_ART_W] = dst[x+NPD_ART_W+1] = c;
        }
        dst += 2 * NPD_ART_W;
    }
}
void npd_table_art_unpack(uint16_t *dst) { decode(dst, 0); }
const uint16_t *npd_table_art_load_stage(int stage)
{
    if ((unsigned)stage >= 3) stage = 0;
    if (stage != current) {
        decode(table, stage);
        current = stage;
    }
    return table;
}
const uint16_t *npd_table_art_load(void) { return npd_table_art_load_stage(0); }
uint32_t npd_table_art_size_bytes(void) { return current < 0 ? 0 : sizeof(table); }
"""


def main():
    art = parts()
    h = HEADER.replace("@PARTS@", ",\n    ".join("ART_"+k for k in art))
    out = ['/* Generated by tools/gen_table_art.py. */\n#include "npd_table_art.h"\n']
    for i in range(3):
        palette, pixels = indexed(playfield(i), 192)
        data = rle(pixels)
        print(STAGES[i], len(palette), "colors,", len(data), "RLE bytes")
        out += [array(f"pal{i}", palette, 16), array(f"rle{i}", data)]
    entries = []
    for i, (im, core) in enumerate(bosses(MASTERS)):
        palette, pixels = indexed(im, 127)
        data = bytes(x+1 if a >= 128 else 0 for x, a in zip(pixels, im.getchannel("A").tobytes()))
        out += [array(f"bp{i}", [0]+palette, 16), array(f"boss{i}", data)]
        entries.append(f"{{bp{i}, boss{i}, {im.width}, {im.height}, {core}}}")
        print("boss", i+1, len(data)+2*(len(palette)+1), "bytes")
    out.append("const npd_boss_art_t npd_boss_art[3] = {\n"+",\n".join(entries)+"\n};\n")
    entries = []
    for name, im in art.items():
        data = [rgb565(c) if c[3] else 0 for c in im.get_flattened_data()]
        out.append(array(name, data, 16))
        entries.append(f"{{{name}, {im.width}, {im.height}}}")
    out.append("const npd_part_t npd_parts[ART_COUNT] = {\n"+",\n".join(entries)+"\n};\n")
    entries = []
    for i, im in enumerate(balls()):
        w = im.width*2
        im = im.resize((w, w), Image.Resampling.NEAREST)
        out += [array(f"ball{i}", [rgb565(c) for c in im.get_flattened_data()], 16),
                array(f"alpha{i}", [32 if a else 0 for a in im.getchannel("A").tobytes()])]
        entries.append(f"{{ball{i}, alpha{i}, {w}, {w}, {w//2}, {w//2}}}")
    out.append("const npd_ball_sprite_t npd_ball_sprites[6] = {\n"+",\n".join(entries)+"\n};\n")
    (SRC / "npd_table_art.h").write_text(h, encoding="utf8", newline="\n")
    (SRC / "npd_table_art.c").write_text("".join(out)+RUNTIME, encoding="utf8", newline="\n")


if __name__ == "__main__":
    main()
