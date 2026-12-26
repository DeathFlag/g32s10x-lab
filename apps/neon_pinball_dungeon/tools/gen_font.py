#!/usr/bin/env python3
"""Bake five hard-edged bitmap tiers. Run after editing C string literals."""
from __future__ import annotations

import glob
import os
import re
import struct
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src")

CJK = r"C:\Windows\Fonts\simhei.ttf"
SYMBOLS = r"C:\Windows\Fonts\seguisym.ttf"
TIERS = (14, 18, 22, 30, 44)

ASCII = "".join(chr(c) for c in range(0x20, 0x7F))
PUNCT = ("。，、；：？！“”‘’（）《》【】—…·×÷±°→←↑↓"
         "△▲▽▼★☆●○◆◇■□▶◀")


# ------------------------------------------------------------ string scan ----
_RE_BLOCK_COMMENT = re.compile(r"/\*.*?\*/", re.S)
_RE_LINE_COMMENT = re.compile(r"//[^\n]*")
_RE_STRING = re.compile(r'"((?:[^"\\\n]|\\.)*)"')


def _decode_c_escapes(s):
    """Decode the C escape sequences that can appear in a string literal."""
    out = []
    i = 0
    n = len(s)
    while i < n:
        ch = s[i]
        if ch != "\\":
            out.append(ch)
            i += 1
            continue
        i += 1
        if i >= n:
            break
        e = s[i]
        i += 1
        if e == "n":
            out.append("\n")
        elif e == "t":
            out.append("\t")
        elif e == "r":
            out.append("\r")
        elif e == "\\":
            out.append("\\")
        elif e == '"':
            out.append('"')
        elif e == "'":
            out.append("'")
        elif e == "0":
            out.append("\x01")
        elif e in "1234567":
            j = i
            while j < n and j < i + 2 and s[j] in "01234567":
                j += 1
            i = j
            out.append("\x01")
        elif e == "x":
            j = i
            while j < n and s[j] in "0123456789abcdefABCDEF":
                j += 1
            i = j
            out.append("\x01")
        elif e == "u" and i + 4 <= n:
            try:
                out.append(chr(int(s[i:i + 4], 16)))
            except ValueError:
                pass
            i += 4
        elif e == "U" and i + 8 <= n:
            try:
                out.append(chr(int(s[i:i + 8], 16)))
            except ValueError:
                pass
            i += 8
        else:
            out.append(e)
    return "".join(out)


def scan_file(path, cps):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        text = f.read()
    text = _RE_BLOCK_COMMENT.sub(" ", text)
    text = _RE_LINE_COMMENT.sub(" ", text)
    for m in _RE_STRING.finditer(text):
        lit = _decode_c_escapes(m.group(1))
        for ch in lit:
            cp = ord(ch)
            if cp >= 0x20 and cp != 0x7F:
                cps.add(cp)


def collect_codepoints(scan_dirs, include_tests=True):
    cps = set(ord(ch) for ch in ASCII)
    cps.update(ord(ch) for ch in PUNCT)
    files = []
    for d in scan_dirs:
        files += sorted(glob.glob(os.path.join(d, "*.c")))
        files += sorted(glob.glob(os.path.join(d, "*.h")))
        if include_tests:
            files += sorted(glob.glob(os.path.join(d, "tests", "*.c")))
            files += sorted(glob.glob(os.path.join(d, "tests", "*.h")))
    skip = {"npd_font.c", "npd_font.h"}
    used = []
    for f in files:
        if os.path.basename(f) in skip:
            continue
        scan_file(f, cps)
        used.append(os.path.relpath(f, ROOT))
    cps = sorted(c for c in cps if c >= 0x20 and c != 0x7F)
    return cps, used


# --------------------------------------------------------------- cmap reader ----
def _cmap_set(path, face=0):
    """Minimal TrueType/TTC cmap reader (formats 12 and 4)."""
    data = open(path, "rb").read()
    offs = [0]
    if data[:4] == b"ttcf":
        n = struct.unpack_from(">I", data, 8)[0]
        offs = list(struct.unpack_from(">%dI" % n, data, 12))
    off = offs[min(face, len(offs) - 1)]
    nt = struct.unpack_from(">H", data, off + 4)[0]
    tabs = {}
    for i in range(nt):
        tag, _cs, o, l = struct.unpack_from(">4sIII", data, off + 12 + 16 * i)
        tabs[tag.decode("latin1")] = (o, l)
    co = tabs["cmap"][0]
    n = struct.unpack_from(">H", data, co + 2)[0]
    subs = []
    for i in range(n):
        pid, eid, so = struct.unpack_from(">HHI", data, co + 4 + 8 * i)
        sub = co + so
        fmt = struct.unpack_from(">H", data, sub)[0]
        subs.append((fmt, pid, eid, sub))
    for fmt, pid, eid, sub in subs:
        if fmt == 12 and (pid, eid) == (3, 10):
            ng = struct.unpack_from(">I", data, sub + 12)[0]
            cps = set()
            for g in range(ng):
                s, e, gid = struct.unpack_from(">III", data, sub + 16 + 12 * g)
                if gid:
                    cps.update(range(s, e + 1))
            return cps
    for fmt, pid, eid, sub in subs:
        if fmt == 4 and (pid, eid) == (3, 1):
            segx2 = struct.unpack_from(">H", data, sub + 6)[0]
            seg = segx2 // 2
            ends = struct.unpack_from(">%dH" % seg, data, sub + 14)
            starts = struct.unpack_from(">%dH" % seg, data, sub + 16 + segx2)
            deltas = struct.unpack_from(">%dh" % seg, data, sub + 16 + 2 * segx2)
            ro_base = sub + 16 + 3 * segx2
            ros = struct.unpack_from(">%dH" % seg, data, ro_base)
            cps = set()
            for i in range(seg):
                if starts[i] == 0xFFFF:
                    continue
                for c in range(starts[i], ends[i] + 1):
                    if ros[i] == 0:
                        gid = (c + deltas[i]) & 0xFFFF
                    else:
                        addr = ro_base + 2 * i + ros[i] + 2 * (c - starts[i])
                        gid = struct.unpack_from(">H", data, addr)[0]
                        if gid:
                            gid = (gid + deltas[i]) & 0xFFFF
                    if gid:
                        cps.add(c)
            return cps
    return set()


# --------------------------------------------------------------- font baking ----
def _pack_bits(mask):
    """Bool 2-D mask -> bytes, row-major, MSB-first, 1 = ink."""
    h, w = mask.shape
    bits = bytearray((w * h + 7) // 8)
    k = 0
    for yy in range(h):
        row = mask[yy]
        for xx in range(w):
            if row[xx]:
                bits[k >> 3] |= 0x80 >> (k & 7)
            k += 1
    return bytes(bits)


# Native 5x7 ROM lettering. Each byte is a five-bit scanline.
ROM = dict(zip("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ", [
    "0e11131519110e","040c040404040e","0e11010204081f","1e01010e01011e","02060a121f0202",
    "1f10101e01011e","0e10101e11110e","1f010204080808","0e11110e11110e","0e11110f01010e",
    "0e11111f111111","1e11111e11111e","0f10101010100f","1e11111111111e","1f10101e10101f",
    "1f10101e101010","0f10101711110f","1111111f111111","0e04040404040e","0702020212120c",
    "11121418141211","1010101010101f","111b1515111111","11191915131311","0e11111111110e",
    "1e11111e101010","0e11111115120d","1e11111e141211","0f10100e01011e","1f040404040404",
    "1111111111110e","11111111110a04","1111111515150a","11110a040a1111","11110a04040404",
    "1f01020408101f",
]))
ROM.update({"!":"04040404040004", ",":"00000000060408", ".":"00000000000606",
            ":":"00040400040400", "-":"0000001f000000", "/":"01010204081010",
            "+":"0004041f040400", "x":"0000110a040a11", "%":"19190204081313",
            " ":"00000000000000"})


def bake_all(cps):
    import numpy as np
    from PIL import Image, ImageDraw, ImageFont
    cmaps = [_cmap_set(path) for path in (CJK, SYMBOLS)]
    tiers = []
    for ti, px in enumerate(TIERS):
        zoom = 2 if ti >= 3 else 1
        size = px // zoom
        fonts = [ImageFont.truetype(path, size) for path in (CJK, SYMBOLS)]
        glyphs, bits = [], bytearray()
        for cp in cps:
            ch = chr(cp)
            key = ch if ch in ROM else ch.upper()
            if key in ROM:
                matrix = np.array([[bool(row & (16 >> i)) for i in range(5)]
                                   for row in bytes.fromhex(ROM[key])])
                scale = (2, 2, 3, 4, 6)[ti]
                m = matrix.repeat(scale, 0).repeat(scale, 1)
                adv = 6*scale
                if ch == " ":
                    m = m[0:0, 0:0]
                    adv = 4*scale
                xoff, yoff = 0, (px-m.shape[0])//2
            else:
                f = next((font for font, cmap in zip(fonts, cmaps) if cp in cmap), None)
                if f is None:
                    raise SystemExit(f"No source glyph for {ch!r} (U+{cp:04X})")
                im = Image.new("1", (size*3, size*3))
                ImageDraw.Draw(im).text((size, size), ch, font=f, fill=1)
                box = im.getbbox()
                if not box:
                    raise SystemExit(f"Empty glyph {ch!r} at {size}px")
                m = np.asarray(im.crop(box)).repeat(zoom, 0).repeat(zoom, 1)
                adv = max(px if cp >= 0x2e80 else round(f.getlength(ch))*zoom, m.shape[1]+zoom)
                xoff, yoff = (adv-m.shape[1])//2, (px-m.shape[0])//2
                if ch in "。，、":
                    yoff = px - m.shape[0]
            h, w = m.shape
            glyphs.append(dict(cp=cp, w=w, h=h, xoff=xoff, yoff=yoff, adv=adv, off=len(bits)*8))
            bits += _pack_bits(m)
        tiers.append(dict(px=px, line_h=px, ascent=px, glyphs=glyphs, bits=bytes(bits)))
    return tiers


def verify_bake(tiers, cps):
    """Assert every requested codepoint has a glyph in every tier and tables are sorted."""
    for ti, t in enumerate(tiers):
        got = [g["cp"] for g in t["glyphs"]]
        assert got == sorted(got), "tier %d glyphs not sorted" % ti
        assert len(set(got)) == len(got), "tier %d duplicate codepoints" % ti
        bycp = {g["cp"]: g for g in t["glyphs"]}
        missing = [cp for cp in cps if cp not in bycp]
        assert not missing, "tier %d missing baked cps: %r" % (ti, missing[:8])
        for g in t["glyphs"]:
            if g["cp"] == 0x20:
                assert g["w"] == 0 and g["h"] == 0
                continue
            assert g["w"] > 0 and g["h"] > 0, "tier %d cp U+%04X empty bitmap" % (ti, g["cp"])
            assert g["adv"] > 0, "tier %d cp U+%04X zero advance" % (ti, g["cp"])
            need = g["off"] + g["w"] * g["h"]
            assert need <= len(t["bits"]) * 8, "tier %d cp U+%04X data OOB" % (ti, g["cp"])
    counts = [len(t["glyphs"]) for t in tiers]
    assert len(set(counts)) == 1, "tier glyph counts differ: %r" % counts
    return counts[0]


# --------------------------------------------------------------- C emission ----
def emit_header():
    return """#ifndef NPD_FONT_H
#define NPD_FONT_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 5 size tiers: 0=14px, 1=18px, 2=22px, 3=30px, 4=44px */
#define NPD_FONT_TIERS 5
typedef struct {
    uint32_t cp;        /* Unicode codepoint */
    uint16_t w, h;      /* bitmap dimensions in pixels */
    int16_t  xoff, yoff;/* offset from pen origin (top-left of line box) to bitmap top-left */
    uint16_t adv;       /* advance width in pixels */
    uint32_t data_off;  /* bit offset into npd_font_bits (1 bit per pixel, row-major, MSB-first, 1=ink) */
} npd_glyph_t;
typedef struct {
    const npd_glyph_t *glyphs;  /* sorted by cp ascending */
    uint16_t count;
    int16_t  line_h;            /* line height */
    int16_t  ascent;            /* baseline y from top of line box */
} npd_font_tier_t;
extern const npd_font_tier_t npd_font_tiers[NPD_FONT_TIERS];
int npd_font_tier_for_size(int px);         /* map arbitrary px to nearest tier 0..4 */
uint16_t npd_font_measure(int tier, const char *utf8);       /* pixel width */
uint16_t npd_font_measure_n(int tier, const char *utf8, int nbytes);
const npd_glyph_t *npd_font_find(int tier, uint32_t cp);     /* binary search; NULL if missing */
/* decode next UTF-8 codepoint from s, advancing *pos; returns 0 at end */
uint32_t npd_utf8_next(const char *s, int *pos);
/* number of UTF-8 codepoints with no glyph in `tier` */
int npd_font_missing_count(int tier, const char *utf8);
/* first missing codepoint (0 if none) */
uint32_t npd_font_first_missing(int tier, const char *utf8);
/* Extension used by the renderer: read one bit from the single concatenated
 * 1-bit bitmap. bit_index = glyph->data_off + y*w + x; row-major, MSB-first. */
uint8_t npd_font_bits_get(uint32_t bit_index);
#ifdef __cplusplus
}
#endif
#endif
"""


def _c_bytes(name, data):
    out = ["static const uint8_t %s[%d] = {" % (name, len(data))]
    for i in range(0, len(data), 24):
        out.append("    " + ",".join("0x%02x" % b for b in data[i:i + 24]) + ",")
    out.append("};")
    return "\n".join(out)


C_RUNTIME = r'''
int npd_font_tier_for_size(int px)
{
    int best = 0;
    int bestd = 0x7FFFFFFF;
    int i;
    static const int sizes[NPD_FONT_TIERS] = { 14, 18, 22, 30, 44 };
    for (i = 0; i < NPD_FONT_TIERS; ++i) {
        int d = px - sizes[i];
        if (d < 0) d = -d;
        if (d < bestd) { bestd = d; best = i; }
    }
    return best;
}

uint8_t npd_font_bits_get(uint32_t bit_index)
{
    return (uint8_t)((npd_font_bits[bit_index >> 3] >> (7u - (bit_index & 7u))) & 1u);
}

const npd_glyph_t *npd_font_find(int tier, uint32_t cp)
{
    const npd_font_tier_t *t;
    int lo, hi;
    if (tier < 0 || tier >= NPD_FONT_TIERS) return 0;
    t = &npd_font_tiers[tier];
    lo = 0;
    hi = (int)t->count - 1;
    while (lo <= hi) {
        int mid = lo + ((hi - lo) >> 1);
        uint32_t k = t->glyphs[mid].cp;
        if (k == cp) return &t->glyphs[mid];
        if (k < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return 0;
}

uint32_t npd_utf8_next(const char *s, int *pos)
{
    const unsigned char *p;
    int i;
    uint32_t cp;
    int extra;
    int k;
    if (!s || !pos) return 0;
    i = *pos;
    if (i < 0) i = 0;
    p = (const unsigned char *)s + i;
    if (p[0] == 0) { *pos = i; return 0; }
    if (p[0] < 0x80u) { *pos = i + 1; return (uint32_t)p[0]; }
    if ((p[0] & 0xE0u) == 0xC0u) { cp = (uint32_t)(p[0] & 0x1Fu); extra = 1; }
    else if ((p[0] & 0xF0u) == 0xE0u) { cp = (uint32_t)(p[0] & 0x0Fu); extra = 2; }
    else if ((p[0] & 0xF8u) == 0xF0u) { cp = (uint32_t)(p[0] & 0x07u); extra = 3; }
    else { *pos = i + 1; return 0xFFFDu; }
    for (k = 1; k <= extra; ++k) {
        unsigned char c = p[k];
        if ((c & 0xC0u) != 0x80u) {
            /* truncated / malformed: consume the lead byte only */
            *pos = i + 1;
            return 0xFFFDu;
        }
        cp = (cp << 6) | (uint32_t)(c & 0x3Fu);
    }
    *pos = i + extra + 1;
    return cp;
}

static uint16_t npd_font_measure_impl(int tier, const char *utf8, int nbytes)
{
    int i = 0;
    uint32_t total = 0;
    if (tier < 0 || tier >= NPD_FONT_TIERS || !utf8) return 0;
    if (nbytes < 0) {
        size_t n = strlen(utf8);
        nbytes = (int)n;
    }
    while (i < nbytes) {
        int start = i;
        uint32_t cp = npd_utf8_next(utf8, &i);
        const npd_glyph_t *g;
        if (cp == 0 || i == start) break;
        if (i > nbytes) break;                 /* literal ends mid-sequence: stop */
        if (cp == '\n' || cp == '\r') continue;
        g = npd_font_find(tier, cp);
        if (g) total += g->adv;
        else if (cp == '\t') total += (uint32_t)npd_font_tiers[tier].ascent;
        else total += (uint32_t)(npd_font_tiers[tier].ascent / 2);
    }
    if (total > 0xFFFFu) total = 0xFFFFu;
    return (uint16_t)total;
}

uint16_t npd_font_measure(int tier, const char *utf8)
{
    return npd_font_measure_impl(tier, utf8, -1);
}

uint16_t npd_font_measure_n(int tier, const char *utf8, int nbytes)
{
    return npd_font_measure_impl(tier, utf8, nbytes);
}

int npd_font_missing_count(int tier, const char *utf8)
{
    int i = 0;
    int missing = 0;
    if (tier < 0 || tier >= NPD_FONT_TIERS || !utf8) return 0;
    for (;;) {
        int start = i;
        uint32_t cp = npd_utf8_next(utf8, &i);
        if (cp == 0 || i == start) break;
        if (!npd_font_find(tier, cp)) ++missing;
    }
    return missing;
}

uint32_t npd_font_first_missing(int tier, const char *utf8)
{
    int i = 0;
    if (tier < 0 || tier >= NPD_FONT_TIERS || !utf8) return 0;
    for (;;) {
        int start = i;
        uint32_t cp = npd_utf8_next(utf8, &i);
        if (cp == 0 || i == start) break;
        if (!npd_font_find(tier, cp)) return cp;
    }
    return 0;
}
'''


def emit_c(tiers, cps, used_files):
    L = []
    A = L.append
    A("/* Neon Pinball Dungeon -- generated 1-bit bitmap font (DO NOT EDIT).")
    A(" * Generated by tools/gen_font.py from hand-drawn 5x7 ROM lettering and")
    A(" * SimHei and Segoe UI Symbol bitmaps. %d codepoints x %d tiers." % (len(cps), len(TIERS)))
    A(" * Bitmaps: 1 bit/pixel, row-major, MSB-first, 1 = ink. data_off is a bit offset")
    A(" * into the single static npd_font_bits[] pool (absolute bit index).")
    A(" * Scanned: %s" % ", ".join(os.path.basename(f) for f in used_files))
    A(" */")
    A('#include "npd_font.h"')
    A("")
    A("#include <string.h>")
    A("")
    A("#define NPD_FONT_NGLYPHS %d" % len(cps))
    A("")
    allbits = bytearray()
    tier_base = []
    for t in tiers:
        tier_base.append(len(allbits) * 8)
        allbits += t["bits"]
    A("/* Concatenated 1-bit bitmap pool for all tiers (%d bytes). Bit index = data_off + y*w + x, */" % len(allbits))
    A("/* byte = bit >> 3, mask = 0x80 >> (bit & 7) (MSB-first, 1 = ink). */")
    A(_c_bytes("npd_font_bits", bytes(allbits)))
    A("")
    for ti, t in enumerate(tiers):
        base = tier_base[ti]
        A("/* ---- tier %d: %dpx, line_h=%d ascent=%d, %d glyphs, bits at %d..%d ---- */" %
          (ti, t["px"], t["line_h"], t["ascent"], len(t["glyphs"]), base, base + len(t["bits"]) * 8))
        A("static const npd_glyph_t npd_font_glyphs_t%d[NPD_FONT_NGLYPHS] = {" % ti)
        row = []
        for g in t["glyphs"]:
            row.append("{0x%04Xu,%d,%d,%d,%d,%d,%uu}" %
                       (g["cp"], g["w"], g["h"], g["xoff"], g["yoff"], g["adv"], base + g["off"]))
        for i in range(0, len(row), 4):
            A("    " + ",".join(row[i:i + 4]) + ",")
        A("};")
        A("")
    A("const npd_font_tier_t npd_font_tiers[NPD_FONT_TIERS] = {")
    for ti, t in enumerate(tiers):
        A("    { npd_font_glyphs_t%d, (uint16_t)NPD_FONT_NGLYPHS, %d, %d }," % (ti, t["line_h"], t["ascent"]))
    A("};")
    A("")
    A(C_RUNTIME)
    return "\n".join(L)


def main():
    t0 = time.time()
    args = sys.argv[1:]
    scan_dirs = []
    include_tests = True
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--scan" and i + 1 < len(args):
            scan_dirs.append(os.path.abspath(args[i + 1]))
            i += 2
        elif a == "--no-tests":
            include_tests = False
            i += 1
        else:
            i += 1
    if not scan_dirs:
        scan_dirs = [SRC]

    cps, used = collect_codepoints(scan_dirs, include_tests)
    tiers = bake_all(cps)
    n = verify_bake(tiers, cps)

    htxt = emit_header()
    ctxt = emit_c(tiers, cps, used)
    hpath = os.path.join(SRC, "npd_font.h")
    cpath = os.path.join(SRC, "npd_font.c")
    with open(hpath, "w", encoding="utf-8", newline="\n") as f:
        f.write(htxt)
    with open(cpath, "w", encoding="utf-8", newline="\n") as f:
        f.write(ctxt)

    print("[font] %d codepoints (%d ASCII, %d non-ASCII), scanned %d files" %
          (len(cps), sum(1 for c in cps if c < 0x80), sum(1 for c in cps if c >= 0x80), len(used)))
    for ti, t in enumerate(tiers):
        ink = sum(1 for g in t["glyphs"] if g["w"] > 0)
        print("[font] tier %d (%dpx): %d glyphs (%d inked), line_h=%d ascent=%d, bits=%d bytes" %
              (ti, TIERS[ti], len(t["glyphs"]), ink, t["line_h"], t["ascent"], len(t["bits"])))
    print("[font] wrote %s (%d bytes)" % (hpath, len(htxt)))
    print("[font] wrote %s (%d bytes, %.1f KiB)" % (cpath, len(ctxt.encode("utf-8")), len(ctxt.encode("utf-8")) / 1024.0))
    print("[font] bake time %.2fs" % (time.time() - t0))
    if len(ctxt.encode("utf-8")) > 900 * 1024:
        raise SystemExit("font C source exceeds 900 KiB target: %d" % len(ctxt.encode("utf-8")))
    print("[done] gen_font OK")


if __name__ == "__main__":
    main()
