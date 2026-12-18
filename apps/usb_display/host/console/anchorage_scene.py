"""Studio-grade 2x supersampled UI scene for THE HUB V3 PC Console.

Design aesthetic: Midnight Obsidian glass + Brushed Champagne Gold + Glacier Cyan,
combining an iconic circular orbital command hub with flagship hardware refinement.
All silhouettes, shadows, gradients, vector icons, and typography are rendered at
2x supersampling via Pillow and downsampled with LANCZOS for crisp anti-aliasing.

1280 x 720 logical design space, uniformly scaled and centered to any window size.
All transport, VDD, USB, and board state remain owned by g32_console.App.
"""
from __future__ import annotations

import math
import os
from pathlib import Path
import time
import tkinter as tk
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont, ImageTk

# Studio Obsidian & Champagne Palette (RGB / RGBA)
BG_HEX      = '#090d13'
GOLD_RGB    = (228, 194, 122)
GOLD_HI_RGB = (248, 224, 168)
CYAN_RGB    = (88, 196, 220)
CORAL_RGB   = (232, 110, 92)
MINT_RGB    = (94, 214, 158)
IVORY_RGB   = (238, 243, 249)
SUB_RGB     = (134, 153, 174)
DIM_RGB     = (94, 112, 132)

_FONT_CACHE: dict[tuple[str, int], ImageFont.FreeTypeFont] = {}


def _font(kind: str, px: int) -> ImageFont.FreeTypeFont:
    px = max(10, int(round(px)))
    key = (kind, px)
    cached = _FONT_CACHE.get(key)
    if cached is not None:
        return cached
    fdir = Path(os.environ.get('SystemRoot', r'C:\Windows')) / 'Fonts'
    candidates = {
        'zh_bold': ('msyhbd.ttc', 'msyh.ttc', 'segoeuib.ttf'),
        'zh':      ('msyh.ttc', 'segoeui.ttf'),
        'mono':    ('consolab.ttf', 'consola.ttf', 'bahnschrift.ttf'),
        'display': ('bahnschrift.ttf', 'segoeuib.ttf', 'segoeui.ttf'),
    }.get(kind, ('msyh.ttc',))
    for name in candidates:
        p = fdir / name
        if p.is_file():
            try:
                f = ImageFont.truetype(str(p), px)
                _FONT_CACHE[key] = f
                return f
            except Exception:
                pass
    f = ImageFont.load_default()
    _FONT_CACHE[key] = f
    return f


def _draw_icon(d: ImageDraw.ImageDraw, kind: str, cx: float, cy: float, r: float, color: tuple):
    """Crisp 2x supersampled minimalist vector icons."""
    w = max(2, int(round(r * 0.17)))
    if kind == 'screen':
        # Primary monitor + secondary vertical side display
        d.rounded_rectangle([cx - r*0.95, cy - r*0.62, cx + r*0.32, cy + r*0.36],
                            radius=r*0.18, outline=color, width=w)
        d.line([(cx - r*0.32, cy + r*0.36), (cx - r*0.32, cy + r*0.68)], fill=color, width=w)
        d.line([(cx - r*0.68, cy + r*0.68), (cx + r*0.04, cy + r*0.68)], fill=color, width=w)
        d.rounded_rectangle([cx + r*0.48, cy - r*0.50, cx + r*1.02, cy + r*0.62],
                            radius=r*0.15, fill=color)
    elif kind == 'mirror':
        d.rounded_rectangle([cx - r*0.85, cy - r*0.65, cx + r*0.45, cy + r*0.30],
                            radius=r*0.18, outline=color, width=w)
        d.rounded_rectangle([cx - r*0.35, cy - r*0.25, cx + r*0.90, cy + r*0.65],
                            radius=r*0.18, outline=color, width=w)
    elif kind == 'test':
        bars = [0.42, 0.72, 1.0, 0.65, 0.86]
        bw = r * 0.24
        gap = r * 0.14
        x0 = cx - (len(bars) * bw + (len(bars) - 1) * gap) * 0.5
        for i, h in enumerate(bars):
            bx = x0 + i * (bw + gap)
            d.rounded_rectangle([bx, cy + r*0.65 - r*1.25*h, bx + bw, cy + r*0.65],
                                radius=bw*0.35, fill=color)
    elif kind == 'music':
        # Elegant eighth-note / spectrum wave
        d.line([(cx - r*0.20, cy + r*0.42), (cx - r*0.20, cy - r*0.68),
                (cx + r*0.62, cy - r*0.82), (cx + r*0.62, cy + r*0.25)], fill=color, width=w)
        d.ellipse([cx - r*0.64, cy + r*0.18, cx - r*0.14, cy + r*0.66], fill=color)
        d.ellipse([cx + r*0.18, cy + r*0.02, cx + r*0.68, cy + r*0.50], fill=color)
    elif kind == 'report':
        d.rounded_rectangle([cx - r*0.66, cy - r*0.76, cx + r*0.66, cy + r*0.76],
                            radius=r*0.18, outline=color, width=w)
        for off, frac in ((-0.34, 0.72), (0.0, 0.85), (0.34, 0.55)):
            d.line([(cx - r*0.38, cy + r*off), (cx - r*0.38 + r*0.85*frac, cy + r*off)],
                   fill=color, width=w)
    elif kind == 'portrait':
        d.rounded_rectangle([cx - r*0.48, cy - r*0.80, cx + r*0.48, cy + r*0.80],
                            radius=r*0.16, outline=color, width=w)
        d.line([(cx - r*0.18, cy + r*0.56), (cx + r*0.18, cy + r*0.56)], fill=color, width=w)
    elif kind == 'land_rot':
        d.rounded_rectangle([cx - r*0.78, cy - r*0.42, cx + r*0.78, cy + r*0.56],
                            radius=r*0.16, outline=color, width=w)
        d.arc([cx - r*0.42, cy - r*0.92, cx + r*0.42, cy - r*0.20], start=200, end=340,
              fill=color, width=w)
        d.polygon([(cx + r*0.46, cy - r*0.60), (cx + r*0.22, cy - r*0.76), (cx + r*0.22, cy - r*0.44)],
                  fill=color)
    elif kind == 'land_flat':
        d.rounded_rectangle([cx - r*0.52, cy - r*0.80, cx + r*0.52, cy + r*0.80],
                            radius=r*0.16, outline=color, width=w)
        d.rounded_rectangle([cx - r*0.36, cy - r*0.24, cx + r*0.36, cy + r*0.24],
                            radius=r*0.08, fill=color)
    elif kind == 'osd':
        d.rounded_rectangle([cx - r*0.82, cy - r*0.62, cx + r*0.82, cy + r*0.62],
                            radius=r*0.18, outline=color, width=w)
        d.rounded_rectangle([cx - r*0.56, cy - r*0.36, cx + r*0.05, cy - r*0.02],
                            radius=r*0.06, fill=color)
        d.line([(cx - r*0.56, cy + r*0.22), (cx + r*0.48, cy + r*0.22)], fill=color, width=w)
    elif kind == 'theme':
        # Dual overlapping circles (dual theme)
        d.ellipse([cx - r*0.78, cy - r*0.56, cx + r*0.22, cy + r*0.44], outline=color, width=w)
        d.ellipse([cx - r*0.22, cy - r*0.44, cx + r*0.78, cy + r*0.56], fill=color)
    elif kind == 'orb':
        d.ellipse([cx - r*0.72, cy - r*0.72, cx + r*0.72, cy + r*0.72], outline=color, width=w)
        d.ellipse([cx - r*0.32, cy - r*0.32, cx + r*0.32, cy + r*0.32], fill=color)
    elif kind == 'wizard':
        # Clean 4-point star spark
        pts = [
            (cx, cy - r*0.82), (cx + r*0.22, cy - r*0.22),
            (cx + r*0.82, cy), (cx + r*0.22, cy + r*0.22),
            (cx, cy + r*0.82), (cx - r*0.22, cy + r*0.22),
            (cx - r*0.82, cy), (cx - r*0.22, cy - r*0.22),
        ]
        d.polygon(pts, fill=color)
    elif kind == 'detect':
        d.arc([cx - r*0.68, cy - r*0.68, cx + r*0.68, cy + r*0.68], start=35, end=325,
              fill=color, width=w)
        d.polygon([(cx + r*0.72, cy - r*0.32), (cx + r*0.36, cy - r*0.50), (cx + r*0.64, cy - r*0.68)],
                  fill=color)
    elif kind == 'repair':
        d.line([(cx - r*0.58, cy + r*0.58), (cx + r*0.44, cy - r*0.44)], fill=color, width=max(w+1, int(w*1.3)))
        d.ellipse([cx + r*0.18, cy - r*0.76, cx + r*0.78, cy - r*0.16], outline=color, width=w)
    elif kind == 'admin':
        pts = [(cx, cy - r*0.80), (cx + r*0.66, cy - r*0.46), (cx + r*0.58, cy + r*0.22),
               (cx, cy + r*0.82), (cx - r*0.58, cy + r*0.22), (cx - r*0.66, cy - r*0.46)]
        d.polygon(pts, outline=color, width=w)
    elif kind == 'advanced':
        for yy, knob in ((-0.48, 0.25), (0.0, -0.30), (0.48, 0.35)):
            d.line([(cx - r*0.76, cy + r*yy), (cx + r*0.76, cy + r*yy)], fill=color, width=w)
            kx = cx + r*knob
            d.ellipse([kx - r*0.19, cy + r*yy - r*0.19, kx + r*0.19, cy + r*yy + r*0.19], fill=color)
    elif kind == 'ssaa':
        # Layered 2x supersampling frame (outer crisp box + inner diamond)
        d.rounded_rectangle([cx - r*0.80, cy - r*0.64, cx + r*0.80, cy + r*0.64],
                            radius=r*0.18, outline=color, width=w)
        d.line([(cx - r*0.42, cy - r*0.24), (cx - r*0.04, cy + r*0.24)], fill=color, width=w)
        d.line([(cx - r*0.04, cy - r*0.24), (cx - r*0.42, cy + r*0.24)], fill=color, width=w)
        d.arc([cx + r*0.06, cy - r*0.30, cx + r*0.52, cy + r*0.24], start=190, end=40, fill=color, width=w)
        d.line([(cx + r*0.08, cy + r*0.24), (cx + r*0.50, cy + r*0.24)], fill=color, width=w)
    elif kind == 'cas':
        # Precision optical diamond prism (adaptive sharpening)
        pts = [(cx, cy - r*0.84), (cx + r*0.66, cy), (cx, cy + r*0.84), (cx - r*0.66, cy)]
        d.polygon(pts, outline=color, width=w)
        pts2 = [(cx, cy - r*0.36), (cx + r*0.28, cy), (cx, cy + r*0.36), (cx - r*0.28, cy)]
        d.polygon(pts2, fill=color)
    elif kind == 'c422':
        # Tri-color chroma rings (4:2:2 full-chroma)
        d.ellipse([cx - r*0.42, cy - r*0.78, cx + r*0.42, cy + r*0.06], outline=color, width=w)
        d.ellipse([cx - r*0.78, cy - r*0.12, cx + r*0.06, cy + r*0.72], outline=color, width=w)
        d.ellipse([cx - r*0.06, cy - r*0.12, cx + r*0.78, cy + r*0.72], fill=color)


def _vgrad_rounded_rect(w: int, h: int, radius: int, top_rgba: tuple, bot_rgba: tuple) -> Image.Image:
    """Create a smooth vertical gradient RGBA image clipped to a rounded rectangle."""
    y = np.linspace(0.0, 1.0, h, dtype=np.float32)[:, None, None]
    c0 = np.array(top_rgba, dtype=np.float32)[None, None, :]
    c1 = np.array(bot_rgba, dtype=np.float32)[None, None, :]
    arr = np.broadcast_to(c0 * (1.0 - y) + c1 * y, (h, w, 4)).astype(np.uint8).copy()
    grad = Image.fromarray(arr, 'RGBA')
    mask = Image.new('L', (w, h), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, w - 1, h - 1], radius=radius, fill=255)
    grad.putalpha(Image.fromarray(
        ((arr[:, :, 3].astype(np.uint16) * np.asarray(mask, dtype=np.uint16)) // 255).astype(np.uint8)
    ))
    return grad


class SceneControl:
    """Interactive control item with hit testing and cached supersampled sprite keys."""

    def __init__(self, scene, key, title, subtitle, icon, rect_or_center, command,
                 kind='deck', radius=0):
        self.scene = scene
        self.key = key
        self.title = title
        self.subtitle = subtitle
        self.icon = icon
        self.command = command
        self.kind = kind      # 'hub', 'petal', 'deck', 'top'
        self.radius = radius
        self._sel = False
        if kind == 'hub':
            cx, cy = rect_or_center
            self.center = (float(cx), float(cy))
            self.rect = (cx - radius, cy - radius, cx + radius, cy + radius)
        else:
            x0, y0, x1, y1 = rect_or_center
            self.rect = (float(x0), float(y0), float(x1), float(y1))
            self.center = ((x0 + x1) * 0.5, (y0 + y1) * 0.5)

    def set_selected(self, on):
        if self._sel != bool(on):
            self._sel = bool(on)
            self.scene.schedule()

    def _activate(self):
        self.command()

    def bounds(self):
        return self.rect

    def hit(self, x, y):
        if self.kind == 'hub':
            return math.hypot(x - self.center[0], y - self.center[1]) <= self.radius
        x0, y0, x1, y1 = self.rect
        return x0 <= x <= x1 and y0 <= y <= y1


class SceneCaption:
    """Adapter for App's lbl_* .configure(text=...) calls."""

    def __init__(self, scene):
        self.scene = scene
        self.text = ''

    def configure(self, **kw):
        if 'text' in kw:
            self.text = kw['text']
            self.scene.schedule()


def _render_backdrop(cw: int, ch: int, scale: float, ox: float, oy: float) -> Image.Image:
    """Render studio-grade anti-aliased obsidian backdrop (2x supersampled vector overlay)."""
    # 1. Base obsidian studio gradient + subtle radial atmospheric lighting
    yy = np.linspace(0.0, 1.0, ch, dtype=np.float32)[:, None]
    xx = np.linspace(0.0, 1.0, cw, dtype=np.float32)[None, :]
    r = 9.0 + 7.0 * (1.0 - yy) + 3.0 * np.sin(xx * math.pi)
    g = 13.0 + 9.0 * (1.0 - yy) + 5.0 * np.sin(xx * math.pi)
    b = 19.0 + 13.0 * (1.0 - yy) + 8.0 * np.sin(xx * math.pi)

    # Warm champagne radial pool behind left hub (252, 316)
    hx = (ox + 252.0 * scale) / max(1, cw)
    hy = (oy + 316.0 * scale) / max(1, ch)
    d_hub = np.exp(-(((xx - hx) * 1.45) ** 2 + ((yy - hy) * 1.65) ** 2) * 5.2)
    r += d_hub * 24.0
    g += d_hub * 19.0
    b += d_hub * 11.0

    # Cool glacier ambient pool behind center device showcase (668, 362)
    cx = (ox + 668.0 * scale) / max(1, cw)
    cy = (oy + 362.0 * scale) / max(1, ch)
    d_mid = np.exp(-(((xx - cx) * 1.5) ** 2 + ((yy - cy) * 1.35) ** 2) * 5.8)
    r += d_mid * 8.0
    g += d_mid * 24.0
    b += d_mid * 34.0

    # Subtle deterministic fine studio grain (+/- 1.2) to prevent dark banding
    rng = np.random.default_rng(2026)
    grain = rng.uniform(-1.1, 1.1, size=(ch, cw)).astype(np.float32)
    rgb = np.stack([
        np.clip(r + grain, 0, 255),
        np.clip(g + grain, 0, 255),
        np.clip(b + grain, 0, 255),
    ], axis=-1).astype(np.uint8)
    base = Image.fromarray(rgb, 'RGB').convert('RGBA')

    # 2. 2x supersampled architectural layer (glass bars, orbital rings, device bezel, right bay)
    ss = 2
    ow, oh = cw * ss, ch * ss
    ov = Image.new('RGBA', (ow, oh), (0, 0, 0, 0))
    d = ImageDraw.Draw(ov)

    def sx(x): return (ox + x * scale) * ss
    def sy(y): return (oy + y * scale) * ss
    def sr(v): return v * scale * ss

    # Subtle architectural dot matrix across canvas
    step = sr(44)
    if step >= 18:
        for gx in range(int(sx(36)), int(sx(1248)), int(step)):
            for gy in range(int(sy(86)), int(sy(652)), int(step)):
                d.ellipse([gx - 1, gy - 1, gx + 1, gy + 1], fill=(120, 148, 178, 22))

    # Left orbital wheel delicate machined rings (centered at 252, 316)
    lcx, lcy = sx(252), sy(316)
    for rr, col, w in (
        (108, (228, 194, 122, 62), 2),
        (140, (110, 145, 178, 30), 1),
        (188, (110, 145, 178, 36), 2),
    ):
        r_px = sr(rr)
        d.ellipse([lcx - r_px, lcy - r_px, lcx + r_px, lcy + r_px], outline=col, width=w)

    # Fine 60-division bezel ticks around the central orbital dial
    for i in range(60):
        ang = math.radians(i * 6.0)
        major = (i % 5 == 0)
        r0 = sr(97 if major else 101)
        r1 = sr(108)
        col = (228, 194, 122, 115) if major else (130, 158, 184, 52)
        d.line([(lcx + math.cos(ang) * r0, lcy + math.sin(ang) * r0),
                (lcx + math.cos(ang) * r1, lcy + math.sin(ang) * r1)],
               fill=col, width=2 if major else 1)

    # Lower-left Live Image Pipeline Glass Dock (20, 528, 484, 646) — flush with center & right bays!
    qx0, qy0, qx1, qy1 = int(sx(20)), int(sy(528)), int(sx(484)), int(sy(646))
    qrad = int(sr(18))
    qsh = Image.new('RGBA', (ow, oh), (0, 0, 0, 0))
    ImageDraw.Draw(qsh).rounded_rectangle([qx0 - 2, qy0 + 8, qx1 + 2, qy1 + 14],
                                          radius=qrad + 4, fill=(0, 0, 0, 110))
    qsh = qsh.filter(ImageFilter.GaussianBlur(radius=max(5, int(sr(11)))))
    ov = Image.alpha_composite(qsh, ov)
    q_fill = _vgrad_rounded_rect(qx1 - qx0, qy1 - qy0, qrad,
                                 (19, 27, 38, 218), (12, 17, 25, 232))
    ov.alpha_composite(q_fill, (qx0, qy0))
    d = ImageDraw.Draw(ov)
    d.rounded_rectangle([qx0, qy0, qx1, qy1], radius=qrad, outline=(62, 86, 110, 105), width=2)
    d.line([(qx0 + qrad, qy0 + 1), (qx1 - qrad, qy0 + 1)], fill=(228, 194, 122, 100), width=2)
    d.text((sx(38), sy(542)), '实时画质增强', fill=GOLD_RGB + (235,), font=_font('zh_bold', sr(12)))
    q_en = 'LIVE IMAGE PIPELINE'
    q_tw = d.textlength(q_en, font=_font('mono', sr(9.5)))
    d.text((sx(466) - q_tw, sy(544)), q_en, fill=DIM_RGB + (195,), font=_font('mono', sr(9.5)))

    # Top glass bar (0..64)
    d.rectangle([0, 0, ow, int(sy(64))], fill=(12, 17, 25, 226))
    d.line([(0, int(sy(64))), (ow, int(sy(64)))], fill=(228, 194, 122, 72), width=2)
    d.line([(0, int(sy(64)) + 2), (ow, int(sy(64)) + 2)], fill=(88, 196, 220, 26), width=1)

    # Bottom status bar (672..720)
    d.rectangle([0, int(sy(672)), ow, oh], fill=(10, 14, 21, 232))
    d.line([(0, int(sy(672))), (ow, int(sy(672)))], fill=(64, 88, 112, 95), width=2)

    # Center device showcase outer frame (504, 88, 832, 646) with soft shadow
    bx0, by0, bx1, by1 = int(sx(504)), int(sy(88)), int(sx(832)), int(sy(646))
    brad = int(sr(22))
    sh = Image.new('RGBA', (ow, oh), (0, 0, 0, 0))
    ImageDraw.Draw(sh).rounded_rectangle([bx0 - 4, by0 + 12, bx1 + 4, by1 + 20],
                                         radius=brad + 4, fill=(0, 0, 0, 130))
    sh = sh.filter(ImageFilter.GaussianBlur(radius=max(6, int(sr(14)))))
    ov = Image.alpha_composite(sh, ov)
    d = ImageDraw.Draw(ov)

    frame_fill = _vgrad_rounded_rect(bx1 - bx0, by1 - by0, brad,
                                     (21, 30, 42, 230), (12, 18, 26, 240))
    ov.alpha_composite(frame_fill, (bx0, by0))
    d = ImageDraw.Draw(ov)
    d.rounded_rectangle([bx0, by0, bx1, by1], radius=brad, outline=(72, 102, 130, 115), width=2)
    # Crisp 1px top specular light highlight on device bezel
    d.line([(bx0 + brad, by0 + 1), (bx1 - brad, by0 + 1)], fill=(210, 230, 250, 90), width=2)

    # Right control deck bay (868, 88, 1252, 646) — unified frosted obsidian glass bay
    rx0, ry0, rx1, ry1 = int(sx(868)), int(sy(88)), int(sx(1252)), int(sy(646))
    rrad = int(sr(20))
    rsh = Image.new('RGBA', (ow, oh), (0, 0, 0, 0))
    ImageDraw.Draw(rsh).rounded_rectangle([rx0 - 2, ry0 + 10, rx1 + 2, ry1 + 18],
                                          radius=rrad + 4, fill=(0, 0, 0, 115))
    rsh = rsh.filter(ImageFilter.GaussianBlur(radius=max(5, int(sr(12)))))
    ov = Image.alpha_composite(rsh, ov)
    bay_fill = _vgrad_rounded_rect(rx1 - rx0, ry1 - ry0, rrad,
                                   (19, 27, 38, 214), (12, 17, 25, 228))
    ov.alpha_composite(bay_fill, (rx0, ry0))
    d = ImageDraw.Draw(ov)
    d.rounded_rectangle([rx0, ry0, rx1, ry1], radius=rrad, outline=(62, 86, 110, 100), width=2)
    d.line([(rx0 + rrad, ry0 + 1), (rx1 - rrad, ry0 + 1)], fill=(228, 194, 122, 95), width=2)

    # Subtle brand monogram emblem in top-left (34, 32)
    ecx, ecy, er = sx(34), sy(32), sr(15)
    d.ellipse([ecx - er, ecy - er, ecx + er, ecy + er], outline=(228, 194, 122, 220), width=3)
    d.ellipse([ecx - er*0.42, ecy - er*0.42, ecx + er*0.42, ecy + er*0.42], fill=(88, 196, 220, 235))

    # Crisp brand title rendered in PIL (anti-aliased!)
    d.text((sx(60), sy(14)), 'THE HUB', fill=IVORY_RGB + (255,), font=_font('display', sr(20)))
    d.text((sx(150), sy(17)), '副屏控制台', fill=GOLD_RGB + (235,), font=_font('zh_bold', sr(15)))
    d.text((sx(60), sy(39)), 'USB 2.0 HIGH-SPEED DISPLAY  ·  60 Hz',
           fill=DIM_RGB + (220,), font=_font('mono', sr(9.5)))

    # Right bay section headers (clean default terminology)
    sections = [
        (890, 106, '显示方位与屏显', 'DISPLAY & OSD'),
        (890, 294, '板端控制',       'ON-BOARD HUB'),
        (890, 412, '设备与向导',     'SETUP & TOOLS'),
    ]
    for x, y, zh, en in sections:
        d.text((sx(x), sy(y)), zh, fill=GOLD_RGB + (235,), font=_font('zh_bold', sr(12)))
        tw = d.textlength(en, font=_font('mono', sr(9.5)))
        d.text((sx(1230) - tw, sy(y + 2)), en, fill=DIM_RGB + (195,), font=_font('mono', sr(9.5)))

    ov_small = ov.resize((cw, ch), Image.Resampling.LANCZOS)
    return Image.alpha_composite(base, ov_small).convert('RGB')


def _render_hub_sprite(radius_px: int, running: bool, hovered: bool) -> Image.Image:
    """2x supersampled brushed metallic circular centerpiece button."""
    pad = max(14, int(radius_px * 0.24))
    w = (radius_px + pad) * 2
    ss = 2
    sw = w * ss
    cx = cy = sw * 0.5
    r = radius_px * ss

    img = Image.new('RGBA', (sw, sw), (0, 0, 0, 0))
    # Soft outer ambient halo
    halo = Image.new('RGBA', (sw, sw), (0, 0, 0, 0))
    hd = ImageDraw.Draw(halo)
    glow_col = CORAL_RGB if running else GOLD_RGB
    glow_a = 120 if hovered else (88 if running else 62)
    hd.ellipse([cx - r*1.06, cy - r*1.06, cx + r*1.06, cy + r*1.06], fill=glow_col + (glow_a,))
    halo = halo.filter(ImageFilter.GaussianBlur(radius=max(8, int(r * 0.18))))
    img = Image.alpha_composite(img, halo)

    # Brushed radial-ish vertical metallic body
    top_c = (72, 34, 34, 248) if running else ((44, 56, 72, 248) if hovered else (28, 38, 52, 245))
    bot_c = (38, 18, 22, 252) if running else ((24, 32, 44, 252) if hovered else (15, 22, 32, 250))
    y_lin = np.linspace(0.0, 1.0, sw, dtype=np.float32)[:, None, None]
    c0 = np.array(top_c, dtype=np.float32)[None, None, :]
    c1 = np.array(bot_c, dtype=np.float32)[None, None, :]
    body_arr = np.broadcast_to(c0 * (1.0 - y_lin) + c1 * y_lin, (sw, sw, 4)).astype(np.uint8).copy()
    mask = Image.new('L', (sw, sw), 0)
    ImageDraw.Draw(mask).ellipse([cx - r, cy - r, cx + r, cy + r], fill=255)
    body = Image.fromarray(body_arr, 'RGBA')
    body.putalpha(mask)
    img = Image.alpha_composite(img, body)

    d = ImageDraw.Draw(img)
    # Outer metallic rim + inner hairline ring
    rim_col = CORAL_RGB if running else (GOLD_HI_RGB if hovered else GOLD_RGB)
    d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=rim_col + (240,), width=max(3, int(r * 0.032)))
    ir = r * 0.87
    d.ellipse([cx - ir, cy - ir, cx + ir, cy + ir],
              outline=(255, 255, 255, 55 if hovered else 34), width=2)
    # Subtle top specular arc
    d.arc([cx - r*0.93, cy - r*0.93, cx + r*0.93, cy + r*0.93], start=215, end=325,
          fill=(255, 248, 232, 115 if hovered else 70), width=2)

    # Crisp Play / Stop glyph
    g_r = r * 0.16
    gy = cy - r * 0.36
    if running:
        d.rounded_rectangle([cx - g_r*0.75, gy - g_r*0.75, cx + g_r*0.75, gy + g_r*0.75],
                            radius=g_r*0.2, fill=CORAL_RGB + (255,))
    else:
        d.polygon([
            (cx - g_r*0.55, gy - g_r*0.85),
            (cx + g_r*0.95, gy),
            (cx - g_r*0.55, gy + g_r*0.85),
        ], fill=GOLD_HI_RGB + (255,))

    # Crisp PIL typography (clean default Chinese!)
    main_txt = '停止投屏' if running else '开始投屏'
    sub_txt = 'STOP STREAM' if running else 'START STREAM'
    f_main = _font('zh_bold', int(r * 0.27))
    f_sub = _font('mono', int(r * 0.115))
    tw = d.textlength(main_txt, font=f_main)
    d.text((cx - tw * 0.5, cy - r * 0.06), main_txt,
           fill=(CORAL_RGB if running else IVORY_RGB) + (255,), font=f_main)
    sw_txt = d.textlength(sub_txt, font=f_sub)
    d.text((cx - sw_txt * 0.5, cy + r * 0.30), sub_txt,
           fill=(rim_col if hovered or running else SUB_RGB) + (225,), font=f_sub)

    return img.resize((w, w), Image.Resampling.LANCZOS)


def _render_card_sprite(w_px: int, h_px: int, title: str, sub: str, icon: str,
                        kind: str, selected: bool, hovered: bool, accent_hint: str = '') -> Image.Image:
    """2x supersampled frosted-glass button sprite with soft drop shadow & vector icon."""
    pad = 8
    tw, th = w_px + pad * 2, h_px + pad * 2
    ss = 2
    sw, sh = tw * ss, th * ss
    x0, y0 = pad * ss, pad * ss
    x1, y1 = (pad + w_px) * ss, (pad + h_px) * ss
    rad = int((18 if kind == 'petal' else (11 if kind == 'top' else 13)) * ss)

    canvas = Image.new('RGBA', (sw, sh), (0, 0, 0, 0))
    # Soft elevation shadow
    shadow = Image.new('RGBA', (sw, sh), (0, 0, 0, 0))
    ImageDraw.Draw(shadow).rounded_rectangle([x0, y0 + 5, x1, y1 + 8], radius=rad,
                                             fill=(0, 0, 0, 115 if (selected or hovered) else 80))
    shadow = shadow.filter(ImageFilter.GaussianBlur(radius=6))
    canvas = Image.alpha_composite(canvas, shadow)

    # Glass gradient fill
    if selected:
        top_c = (44, 48, 56, 238)
        bot_c = (26, 32, 42, 245)
        border = GOLD_RGB + (235,)
        icon_c = GOLD_HI_RGB + (255,)
        title_c = GOLD_HI_RGB + (255,)
        sub_c = GOLD_RGB + (215,)
    elif hovered:
        top_c = (36, 52, 68, 236)
        bot_c = (22, 34, 48, 244)
        border = CYAN_RGB + (210,)
        icon_c = CYAN_RGB + (255,)
        title_c = IVORY_RGB + (255,)
        sub_c = CYAN_RGB + (220,)
    else:
        top_c = (25, 35, 48, 218)
        bot_c = (17, 24, 34, 230)
        border = (GOLD_RGB + (125,)) if accent_hint == 'gold' else (68, 92, 118, 120)
        icon_c = (GOLD_RGB + (235,)) if accent_hint == 'gold' else (155, 178, 202, 230)
        title_c = IVORY_RGB + (242,)
        sub_c = SUB_RGB + (210,)

    fill = _vgrad_rounded_rect(x1 - x0, y1 - y0, rad, top_c, bot_c)
    canvas.alpha_composite(fill, (x0, y0))
    d = ImageDraw.Draw(canvas)

    # Subtle selected gold left indicator bar or glow dot
    if selected and kind != 'top':
        bar_h = int((y1 - y0) * 0.52)
        by0 = int((y0 + y1 - bar_h) * 0.5)
        d.rounded_rectangle([x0 + 6, by0, x0 + 12, by0 + bar_h], radius=3, fill=GOLD_HI_RGB + (255,))

    # Outer border + delicate top specular rim
    d.rounded_rectangle([x0, y0, x1 - 1, y1 - 1], radius=rad, outline=border,
                        width=3 if (selected or hovered) else 2)
    d.line([(x0 + rad, y0 + 1), (x1 - rad, y0 + 1)],
           fill=(255, 250, 238, 110 if (selected or hovered) else 50), width=2)

    # Layout content cleanly by button kind
    bw, bh = x1 - x0, y1 - y0
    if kind == 'top':
        f = _font('zh_bold', int(bh * 0.36))
        _draw_icon(d, icon, x0 + bh * 0.44, (y0 + y1) * 0.5, bh * 0.22, icon_c)
        d.text((x0 + bh * 0.78, (y0 + y1) * 0.5 - bh * 0.22), title, fill=title_c, font=f)
    elif kind == 'wide':
        f_t = _font('zh_bold', int(bh * 0.35))
        f_s = _font('mono', int(bh * 0.25))
        _draw_icon(d, icon, x0 + bh * 0.58, (y0 + y1) * 0.5, bh * 0.24, icon_c)
        d.text((x0 + bh * 1.02, (y0 + y1) * 0.5 - bh * 0.21), title, fill=title_c, font=f_t)
        sw_t = d.textlength(sub, font=f_s)
        d.text((x1 - bh * 0.42 - sw_t, (y0 + y1) * 0.5 - bh * 0.14), sub, fill=sub_c, font=f_s)
    else:
        # Icon on left, crisp 2-line title + subtitle on right
        ic_r = min(bh * 0.24, bw * 0.11)
        ic_x = x0 + bh * 0.46
        ic_y = (y0 + y1) * 0.5
        _draw_icon(d, icon, ic_x, ic_y, ic_r, icon_c)
        tx = x0 + bh * 0.84
        f_t = _font('zh_bold', int(min(bh * 0.25, bw * 0.105)))
        f_s = _font('zh' if any('\u4e00' <= c <= '\u9fff' for c in sub) else 'mono',
                    int(min(bh * 0.175, bw * 0.078)))
        d.text((tx, y0 + bh * 0.20), title, fill=title_c, font=f_t)
        d.text((tx, y0 + bh * 0.57), sub, fill=sub_c, font=f_s)

    return canvas.resize((tw, th), Image.Resampling.LANCZOS)


class AnchorageScene(tk.Canvas):
    """Studio-grade 2x supersampled interactive UI for THE HUB V3."""

    DESIGN_W = 1280.0
    DESIGN_H = 720.0

    def __init__(self, parent, app, theme):
        super().__init__(parent, bg=BG_HEX, highlightthickness=0, bd=0, takefocus=True)
        self.app = app
        self.th = theme
        self.controls: list[SceneControl] = []
        self.hover: SceneControl | None = None
        self.focus_index = -1
        self.scale = 1.0
        self.offset = (0.0, 0.0)
        self._pending = None
        self._bg_photo = None
        self._bg_size = None
        self._sprite_cache: dict[tuple, ImageTk.PhotoImage] = {}
        self._orbit_angle = 0.0
        self._last_tick = None
        self._animation_job = None
        self._alive = True
        self._trace_ids = []

        self._build_controls()

        self.bind('<Configure>', lambda e: self.schedule())
        self.bind('<Motion>', self._motion)
        self.bind('<Leave>', self._leave)
        self.bind('<Button-1>', self._click)
        self.bind('<Tab>', lambda e: self._focus_next(1))
        self.bind('<Shift-Tab>', lambda e: self._focus_next(-1))
        self.bind('<Return>', self._key_activate)
        self.bind('<space>', self._key_activate)
        self.bind('<FocusOut>', lambda e: self.schedule())
        self.bind('<Map>', self._resume_motion)
        self.bind('<Unmap>', self._pause_motion)
        self.bind('<Destroy>', self._dispose_motion)

        watch_vars = [
            app.v_fps_readout, app.v_rate_readout, app.v_frame_readout,
            app.v_latest_event, app.v_state, app.v_vdd, app.v_hint, app.v_osd,
            app.v_rotate, app.v_fmt,
        ]
        for attr in ('v_usb_speed', 'v_board_theme', 'v_board_orb',
                     'v_ssaa', 'v_sharpen', 'v_jpeg422'):
            v = getattr(app, attr, None)
            if v is not None:
                watch_vars.append(v)
        for var in watch_vars:
            self._trace_ids.append((var, var.trace_add('write', lambda *args: self.schedule())))

    def _build_controls(self):
        a = self.app

        def add(key, title, sub, icon, rect_or_center, cmd, kind='deck', radius=0):
            ctrl = SceneControl(self, key, title, sub, icon, rect_or_center, cmd,
                                kind=kind, radius=radius)
            self.controls.append(ctrl)
            return ctrl

        # --- LEFT WING: Iconic Circular Orbital Command Hub (clean default terminology!) ---
        a.run_cv = add('run', '开始投屏', 'START STREAM', 'run',
                       (252.0, 316.0), a._toggle_run, kind='hub', radius=84.0)

        # 5 Orbiting Frosted-Glass Pill Petals around (252, 316)
        petals = [
            ('screen', '副屏模式', 'EXTEND DISPLAY', 'screen', (164,  96, 340, 162), lambda: a._set_mode('screen'), True),
            ('mirror', '全屏镜像', 'MIRROR MODE',    'mirror', (20,  204, 176, 270), lambda: a._set_mode('mirror'), True),
            ('test',   '测试图案', 'SIGNAL TEST',    'test',   (20,  364, 176, 430), lambda: a._set_mode('test'),   True),
            ('music',  '音乐空间', 'MUSIC SPACE',    'music',  (328, 204, 484, 270), a._toggle_music,               False),
            ('report', '运行日志', 'EVENT LOG',      'report', (328, 364, 484, 430), a._toggle_log,                 False),
        ]
        a.mode_btns = {}
        for key, title, sub, icon, rect, cmd, is_mode in petals:
            btn = add(key, title, sub, icon, rect, cmd, kind='petal')
            if is_mode:
                a.mode_btns[key] = btn

        # --- LOWER-LEFT BAY: 3 Live Instant Image-Quality Toggles ---
        ssaa_cmd = getattr(a, '_toggle_ssaa', lambda: None)
        cas_cmd = getattr(a, '_toggle_cas', lambda: None)
        c422_cmd = getattr(a, '_toggle_jpeg422', lambda: None)
        add('q_ssaa', '2× 超采样', '1708×960', 'ssaa', (34,  572, 172, 632), ssaa_cmd, kind='deck')
        add('q_cas',  'CAS 锐化',  '无振铃',   'cas',  (183, 572, 321, 632), cas_cmd,  kind='deck')
        add('q_422',  '4:2:2 色彩', 'YUYV',     'c422', (332, 572, 470, 632), c422_cmd, kind='deck')

        # --- RIGHT WING: Frosted-Glass Instrument Bay (868..1252) ---
        a.orient_btns = {}
        d1 = [
            ('portrait',  '竖屏摆放', 'PORTRAIT',       'portrait',  (888, 134, 1054, 202), lambda: a._set_layout('portrait')),
            ('land_rot',  '横屏旋转', '90° / 270°',     'land_rot',  (1066, 134, 1232, 202), lambda: a._set_layout('land_rot')),
            ('land_flat', '横屏适应', 'FIT TO PANEL',   'land_flat', (888, 212, 1054, 280), lambda: a._set_layout('land_flat')),
            ('osd',       '屏显信息', 'OSD METRICS',    'osd',       (1066, 212, 1232, 280), a._toggle_osd),
        ]
        for key, title, sub, icon, rect, cmd in d1:
            btn = add(key, title, sub, icon, rect, cmd, kind='deck')
            if key in a.LAYOUT_PRESETS:
                a.orient_btns[key] = btn

        theme_cmd = getattr(a, '_toggle_board_theme', lambda: None)
        orb_cmd = getattr(a, '_toggle_board_orb', lambda: None)
        add('theme', '切换主题', 'ANCHOR', 'theme', (888, 322, 1054, 392), theme_cmd, kind='deck')
        add('orb',   '悬浮球',   '显示中', 'orb',   (1066, 322, 1232, 392), orb_cmd,   kind='deck')

        wiz_cmd = getattr(a, '_open_onboarding_wizard', a.check_vdd)
        add('wizard',   '首次向导', '安装指引', 'wizard',   (888, 440, 1054, 506), wiz_cmd,              kind='deck')
        add('detect',   '重新检测', 'DETECT',   'detect',   (1066, 440, 1232, 506), a.check_vdd,         kind='deck')
        add('repair',   '修复启用', 'REPAIR',   'repair',   (888, 516, 1054, 582), a.enable_vdd,         kind='deck')
        add('admin',    '权限管理', 'ADMIN',    'admin',    (1066, 516, 1232, 582), a._relaunch_as_admin, kind='deck')
        add('advanced', '高级参数', 'FORMAT / FPS / QUALITY', 'advanced', (888, 592, 1232, 634), a._toggle_adv, kind='wide')

        # --- TOP BAR quick pills ---
        add('top_wizard',   '向导', '', 'wizard',   (310, 15, 394, 49), wiz_cmd,       kind='top')
        add('top_messages', '日志', '', 'report',   (404, 15, 488, 49), a._toggle_log, kind='top')
        add('top_settings', '设置', '', 'advanced', (498, 15, 582, 49), a._toggle_adv, kind='top')

        a.lbl_orient_note = SceneCaption(self)
        a.lbl_hint = SceneCaption(self)
        a.lbl_vdd = SceneCaption(self)

    # ---------- Coordinate Transform ----------
    def _update_transform(self):
        cw = max(1, self.winfo_width())
        ch = max(1, self.winfo_height())
        if cw <= 2 or ch <= 2:
            cw, ch = 1280, 720
        s = min(cw / self.DESIGN_W, ch / self.DESIGN_H)
        ox = (cw - self.DESIGN_W * s) * 0.5
        oy = (ch - self.DESIGN_H * s) * 0.5
        self.scale = s
        self.offset = (ox, oy)
        return cw, ch

    def to_screen(self, x, y):
        ox, oy = self.offset
        return ox + x * self.scale, oy + y * self.scale

    def to_design(self, sx, sy):
        ox, oy = self.offset
        s = max(1e-4, self.scale)
        return (sx - ox) / s, (sy - oy) / s

    def _tk_font(self, size, bold=False, mono=False):
        fam = self.th.F_MONO if mono else self.th.F_UI
        px = max(9, int(round(size * self.scale)))
        return (fam, -px, 'bold') if bold else (fam, -px)

    # ---------- Scheduling & Subtle Orbital Animation ----------
    def schedule(self):
        if self._alive and self._pending is None and self.winfo_exists():
            self._pending = self.after_idle(self.redraw)

    def _resume_motion(self, event=None):
        if event is not None and event.widget is not self:
            return
        if self._alive and self._animation_job is None:
            self._last_tick = time.perf_counter()
            self._animation_job = self.after(33, self._animate)

    def _pause_motion(self, event=None):
        if event is not None and event.widget is not self:
            return
        if self._animation_job is not None:
            self.after_cancel(self._animation_job)
            self._animation_job = None
        self._last_tick = None

    def _dispose_motion(self, event):
        if event.widget is not self:
            return
        self._alive = False
        self._pause_motion()
        if self._pending is not None:
            self.after_cancel(self._pending)
            self._pending = None
        for var, trace in self._trace_ids:
            try:
                var.trace_remove('write', trace)
            except Exception:
                pass
        self._trace_ids.clear()

    def _animate(self):
        self._animation_job = None
        if not self._alive or not self.winfo_exists():
            return
        now = time.perf_counter()
        dt = min(0.08, now - (self._last_tick or now))
        self._last_tick = now
        self._orbit_angle = (self._orbit_angle + dt * (42.0 if self.app._running else 16.0)) % 360.0
        self._update_orbital_dots()
        self._animation_job = self.after(33, self._animate)

    def _update_orbital_dots(self):
        if self.find_withtag('hub_bead'):
            cx, cy = self.to_screen(252.0, 316.0)
            r = 108.0 * self.scale
            a = math.radians(self._orbit_angle)
            bx = cx + math.cos(a) * r
            by = cy + math.sin(a) * r
            br = max(2.5, 3.6 * self.scale)
            self.coords('hub_bead', bx - br, by - br, bx + br, by + br)

        if self.find_withtag('mid_bead') and not self.app._running:
            cx, cy = self.to_screen(668.0, 354.0)
            r = 108.0 * self.scale
            a = math.radians(-self._orbit_angle * 1.15)
            bx = cx + math.cos(a) * r
            by = cy + math.sin(a) * r
            br = max(2.2, 3.0 * self.scale)
            self.coords('mid_bead', bx - br, by - br, bx + br, by + br)

        if self.app._running:
            px, py = self.to_screen(668.0, 360.0)
            self.app._preview_center = (int(px), int(py))
            if self.app.lbl_preview.winfo_ismapped():
                self.app.lbl_preview.place_configure(x=int(px), y=int(py))

    # ---------- Input Handling ----------
    def _hit(self, sx, sy):
        dx, dy = self.to_design(sx, sy)
        for ctrl in self.controls:
            if ctrl.hit(dx, dy):
                return ctrl
        return None

    def _motion(self, event):
        hit = self._hit(event.x, event.y)
        if hit is not self.hover:
            self.hover = hit
            self.configure(cursor='hand2' if hit else '')
            self.schedule()

    def _leave(self, event):
        if self.hover is not None:
            self.hover = None
            self.configure(cursor='')
            self.schedule()

    def _click(self, event):
        hit = self._hit(event.x, event.y)
        if hit is not None:
            self.focus_set()
            self.focus_index = self.controls.index(hit)
            hit._activate()
            self.schedule()

    def _focus_next(self, step):
        if not self.controls:
            return 'break'
        self.focus_index = (self.focus_index + step) % len(self.controls)
        self.schedule()
        return 'break'

    def _key_activate(self, event):
        if 0 <= self.focus_index < len(self.controls):
            self.controls[self.focus_index]._activate()
            self.schedule()

    # ---------- Sprite Cache ----------
    def _get_hub_photo(self, r_px: int, running: bool, hovered: bool) -> ImageTk.PhotoImage:
        key = ('hub', r_px, running, hovered)
        photo = self._sprite_cache.get(key)
        if photo is None:
            photo = ImageTk.PhotoImage(_render_hub_sprite(r_px, running, hovered))
            self._sprite_cache[key] = photo
        return photo

    def _get_card_photo(self, w_px: int, h_px: int, title: str, sub: str, icon: str,
                        kind: str, selected: bool, hovered: bool, accent_hint: str) -> ImageTk.PhotoImage:
        key = ('card', w_px, h_px, title, sub, icon, kind, selected, hovered, accent_hint)
        photo = self._sprite_cache.get(key)
        if photo is None:
            photo = ImageTk.PhotoImage(_render_card_sprite(
                w_px, h_px, title, sub, icon, kind, selected, hovered, accent_hint))
            self._sprite_cache[key] = photo
        return photo

    def _get_telemetry_photo(self, w_px: int, h_px: int, lbl: str, val: str, col_rgb: tuple) -> ImageTk.PhotoImage:
        key = ('tel', w_px, h_px, lbl, val, col_rgb)
        photo = self._sprite_cache.get(key)
        if photo is None:
            ss = 2
            sw, sh = w_px * ss, h_px * ss
            rad = int(11 * ss)
            im = _vgrad_rounded_rect(sw, sh, rad, (22, 31, 44, 232), (14, 20, 29, 240))
            d = ImageDraw.Draw(im)
            d.rounded_rectangle([0, 0, sw - 1, sh - 1], radius=rad, outline=(58, 80, 104, 125), width=2)
            # Subtle glowing dot indicator + top highlight
            d.line([(rad, 1), (sw - rad, 1)], fill=col_rgb + (135,), width=2)
            dr = int(4 * ss)
            dx, dy = int(14 * ss), int(sh * 0.5)
            d.ellipse([dx - dr, dy - dr, dx + dr, dy + dr], fill=col_rgb + (235,))
            tx = int(26 * ss)
            d.text((tx, int(sh * 0.14)), lbl, fill=SUB_RGB + (225,), font=_font('zh', int(sh * 0.24)))
            d.text((tx, int(sh * 0.48)), val or '—', fill=col_rgb + (255,),
                   font=_font('zh_bold' if any('\u4e00' <= c <= '\u9fff' for c in (val or '')) else 'mono',
                              int(sh * 0.30)))
            photo = ImageTk.PhotoImage(im.resize((w_px, h_px), Image.Resampling.LANCZOS))
            self._sprite_cache[key] = photo
        return photo

    # ---------- Dynamic HUD Drawing ----------
    def _draw_top_telemetry(self):
        a = self.app
        usb_var = getattr(a, 'v_usb_speed', None)
        usb_val = usb_var.get() if usb_var is not None else '检测中'
        slots = [
            ('帧率 FPS', a.v_fps_readout.get(),   CYAN_RGB),
            ('速率',     a.v_rate_readout.get(),  GOLD_RGB),
            ('单帧大小', a.v_frame_readout.get(), IVORY_RGB),
            ('USB 链路', usb_val,                 MINT_RGB if '高速' in usb_val else GOLD_RGB),
        ]
        x0 = 606.0
        sw = 155.0
        w_px = max(40, int(round(sw * self.scale)))
        h_px = max(24, int(round(42.0 * self.scale)))
        for idx, (lbl, val, col_rgb) in enumerate(slots):
            sx, sy = self.to_screen(x0 + idx * (sw + 10) + sw * 0.5, 32.0)
            photo = self._get_telemetry_photo(w_px, h_px, lbl, val, col_rgb)
            self.create_image(sx, sy, image=photo, anchor='center')

    def _draw_center_showcase(self):
        a = self.app
        # Header status row inside center bezel
        hx, hy = self.to_screen(526, 110)
        live = a._running
        self.create_text(hx, hy, text=('● 正在投屏' if live else '○ 待机就绪'), anchor='w',
                         fill='#5ed69e' if live else '#e4c27a',
                         font=self._tk_font(11, bold=True))
        mode_zh = {'screen': '副屏模式', 'mirror': '全屏镜像', 'test': '测试图案'}.get(a.v_mode.get(), '')
        rx, ry = self.to_screen(810, 110)
        self.create_text(rx, ry, text=mode_zh, anchor='e', fill='#58c4dc',
                         font=self._tk_font(11, bold=True))

        # Divider line inside bezel
        l0 = self.to_screen(524, 128)
        l1 = self.to_screen(812, 128)
        self.create_line(l0[0], l0[1], l1[0], l1[1], fill='#1e2b3b', width=1)

        cx, cy = 668.0, 354.0
        scx, scy = self.to_screen(cx, cy)
        if not live:
            # Refined minimal concentric rings + animated specular orbiting dot
            for rr, col in ((108, '#233548'), (74, '#2a4158')):
                sr = rr * self.scale
                self.create_oval(scx - sr, scy - sr, scx + sr, scy + sr, outline=col, width=1)
            ang = math.radians(-self._orbit_angle * 1.15)
            mr = 108.0 * self.scale
            bx, by = scx + math.cos(ang) * mr, scy + math.sin(ang) * mr
            br = max(2.2, 3.0 * self.scale)
            self.create_oval(bx - br, by - br, bx + br, by + br,
                             fill='#58c4dc', outline='', tags='mid_bead')

            # Clean centered title & board live status pills
            tx, ty = self.to_screen(cx, cy - 16)
            self.create_text(tx, ty, text='THE HUB', fill='#edf2f7',
                             font=self._tk_font(22, bold=True))
            tx2, ty2 = self.to_screen(cx, cy + 12)
            self.create_text(tx2, ty2, text='60 Hz  ·  USB 2.0 高速副屏', fill='#e4c27a',
                             font=self._tk_font(11))

            tv = getattr(a, 'v_board_theme', None)
            ov = getattr(a, 'v_board_orb', None)
            pill_txt = f"主题 {tv.get() if tv else 'ANCHOR'}   ·   悬浮球 {ov.get() if ov else '显示中'}"
            px, py = self.to_screen(cx, cy + 44)
            self.create_text(px, py, text=pill_txt, fill='#8da4bb', font=self._tk_font(10.5))

            # Clean guidance caption
            gx, gy = self.to_screen(cx, 540)
            self.create_text(gx, gy, text='点击左侧「开始投屏」即可连接副屏画面',
                             fill='#677d94', font=self._tk_font(10.5))
        else:
            px, py = self.to_screen(668.0, 360.0)
            a._preview_center = (int(px), int(py))
            if a.lbl_preview.winfo_ismapped():
                a.lbl_preview.place_configure(x=int(px), y=int(py))

        # Bezel footer: VDD status & format/OSD info
        l2 = self.to_screen(524, 586)
        l3 = self.to_screen(812, 586)
        self.create_line(l2[0], l2[1], l3[0], l3[1], fill='#1e2b3b', width=1)

        vdd_raw = " ".join(a.v_vdd.get().replace('\\\\.\\', '').split())
        vdd_col = '#5ed69e' if ('就绪' in vdd_raw or '60Hz' in vdd_raw) else '#e4c27a'
        vx, vy = self.to_screen(668, 604)
        self.create_text(vx, vy, text=vdd_raw[:42], fill=vdd_col, font=self._tk_font(10.5))

        osd_name = a.OSD_NAMES.get(a.v_osd.get(), '关')
        fmt_name = a.v_fmt.get().upper()
        orient_line = (a.lbl_orient_note.text or '').splitlines()[0] if a.lbl_orient_note.text else ''
        orient_line = orient_line.replace('横屏桌面 · ', '').replace('竖屏桌面 · ', '').replace(' × ', '×')
        fx, fy = self.to_screen(526, 626)
        self.create_text(fx, fy, text=f'编码 {fmt_name} · OSD {osd_name}', anchor='w',
                         fill='#70859c', font=self._tk_font(9.5, mono=True))
        fx2, fy2 = self.to_screen(810, 626)
        self.create_text(fx2, fy2, text=orient_line[:26], anchor='e',
                         fill='#9e8146', font=self._tk_font(9.5))

    def _draw_bottom_bar(self):
        a = self.app
        lx, ly = self.to_screen(24, 696)
        self.create_text(lx, ly, text=a.v_latest_event.get() or '◆  THE HUB V3 · 等待建立连接',
                         anchor='w', fill='#c8d5e3', font=self._tk_font(10.5))
        rx, ry = self.to_screen(1256, 696)
        hint = a.lbl_hint.text or a.v_hint.get() or '首次使用可点击「首次向导」快速完成配置'
        self.create_text(rx, ry, text=hint[:58], anchor='e',
                         fill='#74899e', font=self._tk_font(10))

    def redraw(self):
        self._pending = None
        if not self._alive or not self.winfo_exists():
            return
        cw, ch = self._update_transform()

        if self._bg_size != (cw, ch):
            self._sprite_cache.clear()
            bg_img = _render_backdrop(cw, ch, self.scale, self.offset[0], self.offset[1])
            self._bg_photo = ImageTk.PhotoImage(bg_img)
            self._bg_size = (cw, ch)

        self.delete('all')
        self.create_image(0, 0, image=self._bg_photo, anchor='nw')
        self._draw_top_telemetry()
        self._draw_center_showcase()

        # Subtle luminous orbiting bead on the left hub ring
        hcx, hcy = self.to_screen(252.0, 316.0)
        hr = 108.0 * self.scale
        ha = math.radians(self._orbit_angle)
        bx, by = hcx + math.cos(ha) * hr, hcy + math.sin(ha) * hr
        br = max(2.5, 3.6 * self.scale)
        self.create_oval(bx - br, by - br, bx + br, by + br,
                         fill='#e86e5c' if self.app._running else '#f5dc9f',
                         outline='', tags='hub_bead')

        # Draw all 2x supersampled controls
        a = self.app
        for idx, ctrl in enumerate(self.controls):
            hovered = (ctrl is self.hover)
            selected = ctrl._sel
            sx, sy = self.to_screen(*ctrl.center)

            if ctrl.kind == 'hub':
                r_px = max(36, int(round(ctrl.radius * self.scale)))
                photo = self._get_hub_photo(r_px, a._running, hovered)
                self.create_image(sx, sy, image=photo, anchor='center')
                continue

            # Dynamic labels for stateful buttons
            title, sub = ctrl.title, ctrl.subtitle
            accent = ''
            if ctrl.key == 'land_rot' and selected:
                deg = a.v_rotate.get()
                title = f'横屏 {deg}°'
                sub = f"再点切 {'270°' if deg == '90' else '90°'}"
            elif ctrl.key == 'osd' and a.v_osd.get() != 0:
                selected = True
                sub = f"位置: {a.OSD_NAMES.get(a.v_osd.get(), '开')}"
            elif ctrl.key == 'theme':
                tv = getattr(a, 'v_board_theme', None)
                sub = f"当前: {tv.get()}" if tv else 'ANCHOR'
            elif ctrl.key == 'orb':
                ov = getattr(a, 'v_board_orb', None)
                sub = ov.get() if ov else '显示中'
            elif ctrl.key == 'wizard':
                accent = 'gold'
            elif ctrl.key == 'q_ssaa':
                sv = getattr(a, 'v_ssaa', None)
                selected = bool(sv.get()) if sv is not None else False
                sub = '已开启 · 2×' if selected else '标准 1×'
            elif ctrl.key == 'q_cas':
                cv = getattr(a, 'v_sharpen', None)
                selected = bool(cv.get()) if cv is not None else False
                sub = '无振铃 · 开' if selected else '已关闭'
            elif ctrl.key == 'q_422':
                fv = getattr(a, 'v_jpeg422', None)
                selected = bool(fv.get()) if fv is not None else False
                sub = 'YUYV · 2×' if selected else '4:2:0 NV12'

            x0, y0, x1, y1 = ctrl.rect
            w_px = max(24, int(round((x1 - x0) * self.scale)))
            h_px = max(20, int(round((y1 - y0) * self.scale)))
            photo = self._get_card_photo(w_px, h_px, title, sub, ctrl.icon,
                                         ctrl.kind, selected, hovered, accent)
            self.create_image(sx, sy, image=photo, anchor='center')

            if idx == self.focus_index:
                p0 = self.to_screen(x0 - 2, y0 - 2)
                p1 = self.to_screen(x1 + 2, y1 + 2)
                self.create_rectangle(p0[0], p0[1], p1[0], p1[1],
                                      outline='#e4c27a', width=1.2, dash=(4, 3))

        self._draw_bottom_bar()
        if self._animation_job is None:
            self._resume_motion()
