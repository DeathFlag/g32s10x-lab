"""Generate AETHER 5.0 'Swiss Obsidian & Champagne Skeleton Chronometer' assets from scratch.

100% bespoke 4x supersampled haute horlogerie (zero legacy brown AI textures):
  - Deep satin-brushed PVD obsidian titanium chassis with 4 recessed watchmaker screws
  - Grand Openworked Skeleton Chronometer: stepped dark-titanium & champagne-gold bezel
    with 8 octagonal-aligned watchmaker bezel bolts, circular-perlage movement pit,
    Côtes de Genève ruthenium skeleton bridges with hand-beveled gold chamfers & synthetic
    ruby chatons, precision 60-minute railroad track + 12 applied faceted baton indices,
    and sapphire crystal anti-reflective sheen
  - Dedicated openworked windows inside the dial for live 60 FPS meshing gear train
    (10 o'clock) + live 60 FPS oscillating exposed balance wheel / tourbillon (6 o'clock)
  - Sleek recessed obsidian telemetry bars (CPU / RAM / USB MB/S)
  - Low-saturation sculpted dark-titanium tactile control deck with crisp 4x typography
  - Matching Obsidian & Champagne Regulator settings modals (portrait + landscape)
"""
from pathlib import Path
import io
import math
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

OUT = Path(r'C:\Users\user\Documents\deepseek_games\_usbdisp\hub_v3_repo\apps\usb_display\ui\themes\steampunk\assets')
PREVIEW = Path(r'C:\Users\user\.gemini\antigravity\brain\48ee0e99-896f-44ce-bd55-f21faf7eb6f0\scratch\aether_v50_preview')
OUT.mkdir(parents=True, exist_ok=True)
PREVIEW.mkdir(parents=True, exist_ok=True)
FONTS = Path(r'C:\Windows\Fonts')

# Haute Horlogerie Obsidian & Champagne Palette
OBS_DEEP   = (8, 10, 14)
OBS_MID    = (15, 19, 26)
TITANIUM   = (24, 30, 40)
RUTHENIUM  = (42, 49, 62)
STEEL_HI   = (132, 145, 166)
GOLD_LO    = (118, 95, 56)
GOLD_MID   = (196, 166, 110)
GOLD_HI    = (240, 218, 168)
IVORY      = (236, 240, 246)
SUB_TXT    = (136, 150, 170)
RUBY_CORE  = (228, 44, 94)
RUBY_HI    = (255, 152, 184)
CYAN_ACC   = (92, 198, 224)


def pick_font(names, size):
    for n in names:
        p = FONTS / n
        if p.exists():
            return ImageFont.truetype(str(p), max(8, int(round(size))))
    return ImageFont.truetype(str(FONTS / 'msyh.ttc'), max(8, int(round(size))))


def make_obsidian_chassis(w: int, h: int, cx_glow: float, cy_glow: float, seed: int = 5001) -> Image.Image:
    """Create satin vertical-brushed PVD obsidian titanium plate with subtle studio lighting."""
    yy = np.linspace(0.0, 1.0, h, dtype=np.float32)[:, None]
    xx = np.linspace(0.0, 1.0, w, dtype=np.float32)[None, :]

    # Base deep obsidian gradient (top-left studio key light)
    r = 10.0 + 9.0 * (1.0 - yy) + 3.0 * (1.0 - xx)
    g = 12.5 + 11.0 * (1.0 - yy) + 3.5 * (1.0 - xx)
    b = 17.0 + 14.0 * (1.0 - yy) + 4.5 * (1.0 - xx)

    # Subtle warm champagne radial reflection pool behind the chronometer
    gx, gy = cx_glow / w, cy_glow / h
    dist2 = ((xx - gx) * (w / float(h))) ** 2 + (yy - gy) ** 2
    halo = np.exp(-dist2 * 5.5)
    r += halo * 22.0
    g += halo * 18.0
    b += halo * 12.0

    # Fine vertical satin brushed titanium micro-striations
    rng = np.random.default_rng(seed)
    col_streaks = rng.normal(0.0, 1.35, (1, w)).astype(np.float32)
    fine_grain = rng.normal(0.0, 0.75, (h, w)).astype(np.float32)
    brush = col_streaks + fine_grain

    rgb = np.stack([
        np.clip(r + brush, 4, 255),
        np.clip(g + brush * 1.04, 5, 255),
        np.clip(b + brush * 1.12, 7, 255),
    ], axis=-1).astype(np.uint8)
    base = Image.fromarray(rgb, 'RGB').convert('RGBA')

    # Crisp 4x outer architectural chamfered titanium bezel + champagne hairline + 4 hex screws
    S = 2
    ov = Image.new('RGBA', (w * S, h * S), (0, 0, 0, 0))
    d = ImageDraw.Draw(ov)
    pad = 7 * S
    d.rounded_rectangle((pad, pad, w * S - pad - 1, h * S - pad - 1),
                        radius=14 * S, outline=(62, 74, 92, 130), width=2)
    d.rounded_rectangle((pad + 2, pad + 2, w * S - pad - 3, h * S - pad - 3),
                        radius=13 * S, outline=GOLD_MID + (95,), width=1)
    # Top specular rim highlight
    d.line([(pad + 18 * S, pad + 1), (w * S - pad - 18 * S, pad + 1)],
           fill=GOLD_HI + (110,), width=2)

    # 4 watchmaker recessed titanium/champagne corner screws
    for sx, sy, ang in (
        (18 * S, 18 * S, 42),
        ((w - 18) * S, 18 * S, 135),
        (18 * S, (h - 18) * S, 125),
        ((w - 18) * S, (h - 18) * S, 38),
    ):
        draw_watch_screw(d, sx, sy, 4.4 * S, ang, gold=False)

    return Image.alpha_composite(base, ov.resize((w, h), Image.Resampling.LANCZOS))


def draw_watch_screw(d: ImageDraw.ImageDraw, cx: float, cy: float, r: float, angle_deg: float = 35.0, gold: bool = True):
    """Precision watchmaker slotted screw head (hex-beveled chamfer)."""
    d.ellipse((cx - r - 1.5, cy - r - 1.5, cx + r + 1.5, cy + r + 1.5), fill=(4, 5, 8, 240))
    rim = GOLD_LO if gold else (54, 64, 78)
    face = GOLD_MID if gold else (96, 108, 126)
    hi = GOLD_HI if gold else (156, 168, 186)
    d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=rim + (255,))
    d.ellipse((cx - r * 0.84, cy - r * 0.84, cx + r * 0.84, cy + r * 0.84), fill=face + (255,))
    d.arc((cx - r * 0.84, cy - r * 0.84, cx + r * 0.84, cy + r * 0.84),
          start=200, end=340, fill=hi + (210,), width=max(1, int(r * 0.22)))
    rad = math.radians(angle_deg)
    dx, dy = math.cos(rad) * (r * 0.72), math.sin(rad) * (r * 0.72)
    d.line([(cx - dx, cy - dy), (cx + dx, cy + dy)], fill=(12, 14, 18, 255), width=max(2, int(r * 0.30)))


def draw_ruby_chaton(d: ImageDraw.ImageDraw, cx: float, cy: float, r: float):
    """Gleaming synthetic watchmaker ruby jewel set inside a polished champagne-gold chaton."""
    # Recessed dark bevel + polished gold chaton ring
    d.ellipse((cx - r * 1.48, cy - r * 1.48, cx + r * 1.48, cy + r * 1.48), fill=(8, 10, 14, 240))
    d.ellipse((cx - r * 1.32, cy - r * 1.32, cx + r * 1.32, cy + r * 1.32), fill=GOLD_MID + (255,))
    d.arc((cx - r * 1.32, cy - r * 1.32, cx + r * 1.32, cy + r * 1.32),
          start=205, end=335, fill=GOLD_HI + (255,), width=max(1, int(r * 0.28)))
    # Deep crimson-magenta ruby body
    d.ellipse((cx - r * 0.92, cy - r * 0.92, cx + r * 0.92, cy + r * 0.92), fill=(122, 14, 46, 255))
    d.ellipse((cx - r * 0.74, cy - r * 0.74, cx + r * 0.74, cy + r * 0.74), fill=RUBY_CORE + (255,))
    # Inner gold pivot pin + specular ruby glint
    d.ellipse((cx - r * 0.26, cy - r * 0.26, cx + r * 0.26, cy + r * 0.26), fill=GOLD_HI + (255,))
    d.ellipse((cx - r * 0.52, cy - r * 0.56, cx - r * 0.16, cy - r * 0.20), fill=RUBY_HI + (245,))


def draw_skeleton_chronometer(canvas_rgba: Image.Image, cx: int, cy: int, radius: int):
    """Render a 4x supersampled Swiss Obsidian & Champagne Openworked Skeleton Chronometer.

    Leaves two clean openworked cavities for live 60 FPS C mechanisms:
      - Upper-left meshing gear train cavity around (cx - 0.30*r, cy - 0.25*r)
      - Lower 6 o'clock flying balance wheel / tourbillon aperture at (cx, cy + 0.44*r)
    """
    S = 4
    pad = 22
    side = (radius + pad) * 2
    W = side * S
    c = W * 0.5
    R = radius * S

    layer = Image.new('RGBA', (W, W), (0, 0, 0, 0))

    # 1. Soft multi-layered architectural drop shadow onto brushed chassis
    sh = Image.new('RGBA', (W, W), (0, 0, 0, 0))
    ImageDraw.Draw(sh).ellipse((c - R + 2 * S, c - R + 7 * S, c + R + 4 * S, c + R + 10 * S),
                               fill=(0, 0, 0, 215))
    sh = sh.filter(ImageFilter.GaussianBlur(radius=6.5 * S))
    layer.alpha_composite(sh)

    # 2. Vectorized metallic outer case + brushed titanium bezel + inner champagne rehaut
    yy, xx = np.mgrid[0:W, 0:W].astype(np.float32)
    dx = xx - c
    dy = yy - c
    dist = np.sqrt(dx * dx + dy * dy)
    ang = np.arctan2(dy, dx)  # -pi..pi

    # Directional studio sheen across radial metallic rings (top-left key light)
    light_dir = np.cos(ang + math.pi * 0.72)  # +1 at top-left, -1 at bottom-right
    sheen2 = np.cos(2.0 * (ang + math.pi * 0.68))  # classic conical sunburst brushed metal!

    case_arr = np.zeros((W, W, 4), dtype=np.uint8)

    # Outer champagne chamfer lip (R*0.975 .. R)
    m_lip = (dist <= R) & (dist > R * 0.972)
    t_lip = (R - dist[m_lip]) / (R * 0.028)
    lit = 0.55 + 0.35 * light_dir[m_lip] + 0.14 * sheen2[m_lip]
    case_arr[m_lip, 0] = np.clip(165 * lit + 35 * t_lip, 28, 250).astype(np.uint8)
    case_arr[m_lip, 1] = np.clip(138 * lit + 28 * t_lip, 22, 232).astype(np.uint8)
    case_arr[m_lip, 2] = np.clip(90 * lit + 18 * t_lip, 14, 185).astype(np.uint8)
    case_arr[m_lip, 3] = 255

    # Satin PVD brushed dark-titanium wide bezel (R*0.878 .. R*0.972)
    m_bez = (dist <= R * 0.972) & (dist > R * 0.878)
    l_b = 0.5 + 0.32 * light_dir[m_bez] + 0.22 * sheen2[m_bez]
    # Subtle concentric machined micro-grooves
    groove = np.sin(dist[m_bez] * 0.9) * 3.0
    case_arr[m_bez, 0] = np.clip(32 + 24 * l_b + groove, 10, 95).astype(np.uint8)
    case_arr[m_bez, 1] = np.clip(38 + 27 * l_b + groove, 12, 106).astype(np.uint8)
    case_arr[m_bez, 2] = np.clip(48 + 33 * l_b + groove, 16, 124).astype(np.uint8)
    case_arr[m_bez, 3] = 255

    # Inner champagne-gold stepped rehaut (R*0.848 .. R*0.878)
    m_reh = (dist <= R * 0.878) & (dist > R * 0.848)
    l_r = 0.55 + 0.38 * (-light_dir[m_reh]) + 0.16 * sheen2[m_reh]  # concave inner wall catches opposite light!
    case_arr[m_reh, 0] = np.clip(175 * l_r, 36, 245).astype(np.uint8)
    case_arr[m_reh, 1] = np.clip(146 * l_r, 28, 222).astype(np.uint8)
    case_arr[m_reh, 2] = np.clip(92 * l_r, 18, 170).astype(np.uint8)
    case_arr[m_reh, 3] = 255

    # Deep anthracite movement pit (dist <= R*0.848) with subtle perlage shimmer
    m_pit = dist <= R * 0.848
    # Subtle circular engine-turned perlage texture in dark ruthenium
    perl = (np.sin(dx[m_pit] * 0.16) * np.sin(dy[m_pit] * 0.16)) * 3.5
    vig = np.clip(1.0 - (dist[m_pit] / (R * 0.85)) ** 2 * 0.55, 0.35, 1.0)
    case_arr[m_pit, 0] = np.clip((10 + perl) * vig + 3, 5, 32).astype(np.uint8)
    case_arr[m_pit, 1] = np.clip((13 + perl) * vig + 4, 6, 38).astype(np.uint8)
    case_arr[m_pit, 2] = np.clip((18 + perl) * vig + 5, 8, 48).astype(np.uint8)
    case_arr[m_pit, 3] = 255

    layer.alpha_composite(Image.fromarray(case_arr, 'RGBA'))

    # 3. True Haute Horlogerie Openworked Skeleton Architecture (AP Calibre 3132 inspired!)
    # Deep open movement pit with subtle recessed underlying train plates & dark-gold barrel,
    # spanned by sweeping asymmetric Côte de Genève ruthenium skeleton bridges with
    # hand-beveled champagne-gold anglage and glowing synthetic ruby chatons.
    d_pit = ImageDraw.Draw(layer)

    # Recessed dark-rhodium & muted-gold secondary depth wheels inside the deep pit
    # (gives authentic 3D mechanical depth behind the live 60 FPS foreground gears & balance!)
    def draw_recessed_wheel(wcx, wcy, wr, teeth_n, spokes_n, col_rim, col_hub):
        d_pit.ellipse((wcx - wr, wcy - wr, wcx + wr, wcy + wr),
                      outline=col_rim, width=max(3, int(3.2 * S)))
        d_pit.ellipse((wcx - wr * 0.78, wcy - wr * 0.78, wcx + wr * 0.78, wcy + wr * 0.78),
                      outline=col_rim, width=max(1, int(1.0 * S)))
        for k in range(teeth_n):
            a = math.radians(k * 360.0 / teeth_n)
            d_pit.line([
                (wcx + math.cos(a) * wr * 0.96, wcy + math.sin(a) * wr * 0.96),
                (wcx + math.cos(a) * wr * 1.07, wcy + math.sin(a) * wr * 1.07),
            ], fill=col_rim, width=max(2, int(1.6 * S)))
        for k in range(spokes_n):
            a = math.radians(k * 360.0 / spokes_n + 14.0)
            d_pit.line([(wcx, wcy), (wcx + math.cos(a) * wr * 0.92, wcy + math.sin(a) * wr * 0.92)],
                       fill=col_rim, width=max(2, int(2.4 * S)))
        d_pit.ellipse((wcx - wr * 0.24, wcy - wr * 0.24, wcx + wr * 0.24, wcy + wr * 0.24),
                      fill=col_hub)

    # Recessed mainspring barrel at 1:30 (warm muted antique gold) + crown ratchet at 3:30 (dark steel)
    draw_recessed_wheel(c + 0.30 * R, c - 0.16 * R, 0.27 * R, 36, 5, (72, 60, 40, 225), (42, 36, 26, 255))
    draw_recessed_wheel(c + 0.38 * R, c + 0.20 * R, 0.19 * R, 28, 4, (54, 62, 74, 210), (30, 35, 44, 255))
    draw_recessed_wheel(c - 0.40 * R, c + 0.22 * R, 0.18 * R, 24, 4, (58, 66, 78, 200), (32, 37, 46, 255))
    # Subtle concentric spiral mainspring hairlines inside 1:30 barrel
    for rr_f in (0.11, 0.15, 0.19):
        rr_s = rr_f * R
        d_pit.ellipse((c + 0.30 * R - rr_s, c - 0.16 * R - rr_s,
                       c + 0.30 * R + rr_s, c - 0.16 * R + rr_s),
                      outline=(96, 80, 52, 130), width=max(1, int(0.8 * S)))

    # Build Côtes de Genève vertical-striped dark ruthenium texture
    geneva = np.zeros((W, W, 4), dtype=np.uint8)
    stripe_w = max(8.0, R * 0.068)
    phase = (xx % stripe_w) / stripe_w
    g_wave = np.sin(phase * math.pi) * 16.0 + (1.0 - yy / W) * 15.0
    geneva[:, :, 0] = np.clip(29 + g_wave, 16, 72).astype(np.uint8)
    geneva[:, :, 1] = np.clip(34 + g_wave * 1.06, 19, 80).astype(np.uint8)
    geneva[:, :, 2] = np.clip(43 + g_wave * 1.15, 24, 96).astype(np.uint8)
    geneva[:, :, 3] = 255
    geneva_img = Image.fromarray(geneva, 'RGBA')

    # Sculpted Openworked Y-Calibre + Sweeping Twin-Arch Skeleton Bridges!
    # Leaves LARGE continuous open movement space (no cartoonish isolated holes!):
    #   - 10 o'clock live meshing gears zone centered around (c - 0.30*R, c - 0.18*R)
    #   - 6 o'clock grand live flying balance wheel centered at (c, c + 0.38*R), r = 0.26*R
    bmask = Image.new('L', (W, W), 0)
    bd = ImageDraw.Draw(bmask)

    def pt(ux, uy):
        return (c + ux * R, c + uy * R)

    # Thin outer movement ring seat (0.74R .. 0.84R)
    bd.ellipse((c - R * 0.84, c - R * 0.84, c + R * 0.84, c + R * 0.84), fill=255)
    bd.ellipse((c - R * 0.74, c - R * 0.74, c + R * 0.74, c + R * 0.74), fill=0)

    # 1. Clean curved 12 o'clock horology cartouche bridge (generous space for AETHER signature!)
    bd.polygon([
        pt(-0.34, -0.76), pt(0.34, -0.76),
        pt(0.38, -0.58), pt(0.30, -0.34),
        pt(-0.30, -0.34), pt(-0.38, -0.58),
    ], fill=255)
    # Tapered spine connecting 12 o'clock bridge cleanly down into center arbor
    bd.polygon([pt(-0.075, -0.36), pt(0.075, -0.36), pt(0.11, 0.0), pt(-0.11, 0.0)], fill=255)

    # 2. Asymmetric sculptural diagonal skeleton struts (AP Royal Oak Openworked signature!)
    # Upper-right barrel cock (1:30 -> center)
    bd.polygon([pt(0.68, -0.34), pt(0.74, -0.22), pt(0.14, 0.06), pt(0.08, -0.07)], fill=255)
    # Lower-left diagonal gear-train strut (8:30 -> center)
    bd.polygon([pt(-0.74, 0.16), pt(-0.66, 0.30), pt(-0.06, 0.09), pt(-0.14, -0.04)], fill=255)
    # Lower-right asymmetric escapement bridge (4:00 -> 6 o'clock balance edge)
    bd.polygon([pt(0.72, 0.24), pt(0.62, 0.42), pt(0.26, 0.26), pt(0.32, 0.14)], fill=255)
    # Center arbor boss
    bd.ellipse((c - R * 0.135, c - R * 0.135, c + R * 0.135, c + R * 0.135), fill=255)

    # Keep the 10 o'clock live meshing gear zone & 6 o'clock grand balance wheel zone 100% open!
    g1x, g1y, g1r = c - 0.31 * R, c - 0.18 * R, 0.24 * R
    bd.ellipse((g1x - g1r, g1y - g1r, g1x + g1r, g1y + g1r), fill=0)
    bx, by, br = c, c + 0.38 * R, 0.275 * R
    bd.ellipse((bx - br, by - br, bx + br, by + br), fill=0)

    # Bridge drop shadow onto deep movement pit
    b_sh = Image.new('RGBA', (W, W), (0, 0, 0, 0))
    b_sh.paste((0, 0, 0, 185), (int(1.6 * S), int(3.2 * S)), bmask)
    layer.alpha_composite(b_sh.filter(ImageFilter.GaussianBlur(radius=2.8 * S)))

    # Hand-beveled champagne-gold 'anglage' edges along EVERY skeleton bridge contour!
    dilated = bmask.filter(ImageFilter.MaxFilter(5))
    edge_arr = np.clip(np.asarray(dilated, dtype=np.int16) - np.asarray(bmask, dtype=np.int16), 0, 255).astype(np.uint8)
    chamfer = Image.new('RGBA', (W, W), GOLD_MID + (245,))
    chamfer.putalpha(Image.fromarray(edge_arr))
    layer.alpha_composite(chamfer)

    # Composite Geneva-striped dark-ruthenium skeleton bridges
    bridge_layer = geneva_img.copy()
    bridge_layer.putalpha(bmask)
    layer.alpha_composite(bridge_layer)

    d = ImageDraw.Draw(layer)

    # Delicate sculpted chamfered champagne-gold tourbillon cock ring framing the 6 o'clock balance wheel
    d.ellipse((bx - br * 0.99, by - br * 0.99, bx + br * 0.99, by + br * 0.99),
              outline=GOLD_MID + (195,), width=max(2, int(1.3 * S)))
    # Horizontal skeletonized golden balance bridge anchor ears (left & right of 6 o'clock balance)
    for sign in (-1.0, 1.0):
        ax0 = bx + sign * br * 0.94
        ax1 = bx + sign * (br * 1.38)
        d.line([(ax0, by), (ax1, by)], fill=GOLD_MID + (240,), width=max(3, int(3.8 * S)))
        d.line([(ax0, by - S), (ax1, by - S)], fill=GOLD_HI + (210,), width=max(1, S // 2))
        draw_watch_screw(d, bx + sign * (br * 1.24), by, 3.0 * S, 40 if sign > 0 else 130, gold=True)

    # Synthetic Watchmaker Ruby Chatons & Gold Micro-Screws across the Skeleton Bridges!
    draw_ruby_chaton(d, c + 0.30 * R, c - 0.16 * R, 4.6 * S)   # 1:30 mainspring barrel ruby
    draw_ruby_chaton(d, c + 0.38 * R, c + 0.20 * R, 3.8 * S)   # 4:00 train ruby
    draw_ruby_chaton(d, c - 0.40 * R, c + 0.22 * R, 4.0 * S)   # 8:00 train ruby
    draw_watch_screw(d, c - 0.24 * R, c - 0.60 * R, 3.1 * S, 28, gold=True)
    draw_watch_screw(d, c + 0.24 * R, c - 0.60 * R, 3.1 * S, 118, gold=True)

    # Crisp Haute Horlogerie Brand Signature cleanly centered inside the 12 o'clock cartouche!
    f_brand = pick_font(['bahnschrift.ttf', 'timesbd.ttf', 'segoeuib.ttf'], max(9, int(radius * 0.088)) * S)
    f_sub = pick_font(['consola.ttf', 'bahnschrift.ttf'], max(6, int(radius * 0.045)) * S)
    d.text((c, c - 0.56 * R), 'A E T H E R', font=f_brand, fill=GOLD_HI + (255,), anchor='mm')
    d.text((c, c - 0.44 * R), 'GENEVE · CAL. 60', font=f_sub, fill=SUB_TXT + (235,), anchor='mm')

    # 8. Floating Suspended Chapter Ring + 60-Minute Precision Railroad Track + 12 Applied Faceted Baton Indices!
    d.ellipse((c - R * 0.848, c - R * 0.848, c + R * 0.848, c + R * 0.848),
              outline=GOLD_MID + (170,), width=max(2, int(1.2 * S)))
    d.ellipse((c - R * 0.778, c - R * 0.778, c + R * 0.778, c + R * 0.778),
              outline=(66, 78, 96, 150), width=max(1, int(0.8 * S)))

    # 60 precision minute ticks
    for i in range(60):
        a = math.radians(i * 6.0 - 90.0)
        ca, sa = math.cos(a), math.sin(a)
        is_hr = (i % 5 == 0)
        r_out = R * 0.840
        r_in = R * (0.785 if is_hr else 0.806)
        col = GOLD_HI + (240,) if is_hr else (150, 162, 180, 175)
        d.line([(c + ca * r_in, c + sa * r_in), (c + ca * r_out, c + sa * r_out)],
               fill=col, width=max(1, int((1.5 if is_hr else 0.9) * S)))

    # 12 Applied Faceted Champagne-Gold Baton Indices with Super-LumiNova core!
    for h_idx in range(12):
        a = math.radians(h_idx * 30.0 - 90.0)
        ca, sa = math.cos(a), math.sin(a)
        px, py = -sa, ca  # perpendicular tangent
        # Shorten 6 o'clock baton slightly to gracefully clear the flying balance aperture
        r_outer = R * 0.832
        r_inner = R * (0.752 if h_idx == 6 else 0.690)
        offsets = (-0.024 * R, 0.024 * R) if h_idx == 0 else (0.0,)
        half_w = (0.015 if h_idx == 0 else 0.022) * R
        for off in offsets:
            ox, oy = px * off, py * off
            # Outer gold faceted baton
            pts = [
                (c + ox + ca * r_outer + px * half_w, c + oy + sa * r_outer + py * half_w),
                (c + ox + ca * r_outer - px * half_w, c + oy + sa * r_outer - py * half_w),
                (c + ox + ca * r_inner - px * (half_w * 0.72), c + oy + sa * r_inner - py * (half_w * 0.72)),
                (c + ox + ca * r_inner + px * (half_w * 0.72), c + oy + sa * r_inner + py * (half_w * 0.72)),
            ]
            # Shadow
            sh_pts = [(p[0] + 1.2 * S, p[1] + 2.0 * S) for p in pts]
            d.polygon(sh_pts, fill=(4, 5, 8, 195))
            # Champagne gold body
            d.polygon(pts, fill=GOLD_MID + (255,), outline=GOLD_HI + (255,))
            # Luminous ivory Super-LumiNova center bar
            lw = half_w * 0.42
            l_in = r_inner + (r_outer - r_inner) * 0.14
            l_out = r_outer - (r_outer - r_inner) * 0.12
            lpts = [
                (c + ox + ca * l_out + px * lw, c + oy + sa * l_out + py * lw),
                (c + ox + ca * l_out - px * lw, c + oy + sa * l_out - py * lw),
                (c + ox + ca * l_in - px * (lw * 0.8), c + oy + sa * l_in - py * (lw * 0.8)),
                (c + ox + ca * l_in + px * (lw * 0.8), c + oy + sa * l_in + py * (lw * 0.8)),
            ]
            d.polygon(lpts, fill=IVORY + (248,))

    # 9. 8 Octagonal-Aligned Signature Watchmaker Bezel Bolts around the Dark Titanium Bezel!
    bolt_r = R * 0.925
    for k in range(8):
        a = math.radians(k * 45.0 + 22.5)
        bx_s = c + math.cos(a) * bolt_r
        by_s = c + math.sin(a) * bolt_r
        draw_watch_screw(d, bx_s, by_s, 4.6 * S, k * 45.0 + 22.5, gold=True)

    # 10. Delicate Curved Sapphire Crystal AR Reflection Arc (upper-left quadrant)
    gl = Image.new('RGBA', (W, W), (0, 0, 0, 0))
    gd = ImageDraw.Draw(gl)
    gd.arc((c - R * 0.83, c - R * 0.83, c + R * 0.83, c + R * 0.83),
           start=198, end=278, fill=(210, 232, 255, 42), width=max(4, int(10 * S)))
    gd.arc((c - R * 0.84, c - R * 0.84, c + R * 0.84, c + R * 0.84),
           start=205, end=265, fill=(255, 250, 235, 65), width=max(2, int(2.2 * S)))
    layer.alpha_composite(gl.filter(ImageFilter.GaussianBlur(radius=1.8 * S)))

    small = layer.resize((side, side), Image.Resampling.LANCZOS)
    canvas_rgba.alpha_composite(small, (cx - side // 2, cy - side // 2))


def draw_titanium_key(canvas_rgba: Image.Image, box, cn_text: str, en_text: str = '',
                      accent: str = 'none', font_size: int = 18):
    """Render a 4x supersampled sculpted low-saturation anodized dark-titanium tactile key."""
    x0, y0, w, h = box
    S = 4
    pad = 8
    W, H = (w + pad * 2) * S, (h + pad * 2) * S
    layer = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    bx0, by0 = pad * S, pad * S
    bx1, by1 = bx0 + w * S - 1, by0 + h * S - 1
    rad = 9 * S

    # Soft cast shadow
    sh = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    ImageDraw.Draw(sh).rounded_rectangle((bx0 + 1 * S, by0 + 2.5 * S, bx1 + 1.5 * S, by1 + 3.5 * S),
                                         radius=rad + 1, fill=(0, 0, 0, 170))
    layer.alpha_composite(sh.filter(ImageFilter.GaussianBlur(radius=2.5 * S)))

    # Sculpted concave-satin anodized dark titanium surface
    arr = np.zeros((H, W, 4), dtype=np.uint8)
    for y in range(by0, by1 + 1):
        t = (y - by0) / max(1, by1 - by0)
        if accent == 'gold':
            r = int(28 * (1 - t) + 17 * t)
            g = int(29 * (1 - t) + 18 * t)
            b = int(34 * (1 - t) + 22 * t)
        else:
            r = int(23 * (1 - t) + 13 * t)
            g = int(28 * (1 - t) + 17 * t)
            b = int(36 * (1 - t) + 23 * t)
        arr[y, bx0:bx1 + 1] = (r, g, b, 255)
    mask = Image.new('L', (W, H), 0)
    ImageDraw.Draw(mask).rounded_rectangle((bx0, by0, bx1, by1), radius=rad, fill=255)
    body = Image.fromarray(arr, 'RGBA')
    body.putalpha(mask)
    layer.alpha_composite(body)

    d = ImageDraw.Draw(layer)
    border_col = GOLD_MID + (165,) if accent == 'gold' else (56, 68, 86, 175)
    d.rounded_rectangle((bx0, by0, bx1, by1), radius=rad, outline=border_col, width=max(2, int(1.0 * S)))
    # Crisp 1px top specular catch-light
    d.line([(bx0 + rad, by0 + 1), (bx1 - rad, by0 + 1)],
           fill=(GOLD_HI + (120,) if accent == 'gold' else (180, 198, 224, 65)), width=max(1, S // 2))

    # Optional subtle champagne-gold left indicator pip for primary / theme switch key
    if accent == 'gold':
        ph = int((by1 - by0) * 0.44)
        py0 = (by0 + by1 - ph) // 2
        d.rounded_rectangle((bx0 + 7 * S, py0, bx0 + 9.5 * S, py0 + ph),
                            radius=S, fill=GOLD_HI + (235,))

    mid_x = (bx0 + bx1) // 2
    mid_y = (by0 + by1) // 2
    f_cn = pick_font(['msyh.ttc', 'msyhbd.ttc'], font_size * S)
    if en_text:
        f_en = pick_font(['bahnschrift.ttf', 'consolab.ttf'], (font_size - 3) * S)
        w_cn = d.textlength(cn_text, font=f_cn)
        w_en = d.textlength(en_text, font=f_en)
        gap = 16 * S
        left = mid_x - (w_cn + gap + w_en) / 2
        d.text((left + w_cn / 2, mid_y), cn_text, font=f_cn, fill=IVORY + (248,), anchor='mm')
        sep_x = left + w_cn + gap / 2
        ds = 2.6 * S
        d.polygon([(sep_x, mid_y - ds), (sep_x + ds, mid_y),
                   (sep_x, mid_y + ds), (sep_x - ds, mid_y)], fill=GOLD_HI + (230,))
        d.text((left + w_cn + gap + w_en / 2, mid_y), en_text, font=f_en, fill=GOLD_HI + (245,), anchor='mm')
    else:
        d.text((mid_x, mid_y), cn_text, font=f_cn, fill=IVORY + (245,), anchor='mm')

    small = layer.resize((w + pad * 2, h + pad * 2), Image.Resampling.LANCZOS)
    canvas_rgba.alpha_composite(small, (x0 - pad, y0 - pad))


def draw_telemetry_wells(canvas_rgba: Image.Image, gauge_xs, y0: int, slot_w: int, slot_h: int):
    """Render 3 sleek obsidian-and-champagne recessed telemetry bar wells at 4x SSAA."""
    labels = ['CPU', 'RAM', 'USB MB/S']
    S = 4
    f_lbl = pick_font(['bahnschrift.ttf', 'consolab.ttf'], 10 * S)
    for x_center, lbl in zip(gauge_xs, labels):
        x0 = x_center - slot_w // 2
        pad = 4
        W, H = (slot_w + pad * 2) * S, (slot_h + pad * 2) * S
        layer = Image.new('RGBA', (W, H), (0, 0, 0, 0))
        bx0, by0 = pad * S, pad * S
        bx1, by1 = bx0 + slot_w * S - 1, by0 + slot_h * S - 1
        rad = 7 * S
        d = ImageDraw.Draw(layer)
        d.rounded_rectangle((bx0, by0, bx1, by1), radius=rad, fill=(9, 12, 17, 245),
                            outline=(48, 58, 74, 185), width=max(2, int(0.8 * S)))
        d.line([(bx0 + rad, by1), (bx1 - rad, by1)], fill=GOLD_LO + (115,), width=max(1, S // 2))

        d.text((bx0 + 9 * S, by0 + 11 * S), lbl, font=f_lbl, fill=SUB_TXT + (230,), anchor='lm')

        # Hairline horizontal bar track (matches C dynamic bar: x_center - 52 .. x_center + 52)
        cx_s = bx0 + (slot_w // 2) * S
        half_t = (slot_w // 2 - 10) * S
        ty = by0 + 27 * S
        d.rounded_rectangle((cx_s - half_t, ty - 2 * S, cx_s + half_t, ty + 2 * S),
                            radius=2 * S, fill=(22, 27, 36, 255))
        # Subtle champagne ticks at 25/50/75%
        for frac in (0.25, 0.50, 0.75):
            tx = int((cx_s - half_t) + frac * (2 * half_t))
            d.line([(tx, ty - 4 * S), (tx, ty - 2 * S)], fill=GOLD_LO + (170,), width=max(1, S // 2))

        small = layer.resize((slot_w + pad * 2, slot_h + pad * 2), Image.Resampling.LANCZOS)
        canvas_rgba.alpha_composite(small, (x0 - pad, y0 - pad))


def draw_status_deck(canvas_rgba: Image.Image, box):
    """Sleek recessed obsidian-and-champagne status & live spectrum plaque."""
    x0, y0, w, h = box
    S = 4
    pad = 4
    W, H = (w + pad * 2) * S, (h + pad * 2) * S
    layer = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    bx0, by0 = pad * S, pad * S
    bx1, by1 = bx0 + w * S - 1, by0 + h * S - 1
    rad = 9 * S
    d = ImageDraw.Draw(layer)
    d.rounded_rectangle((bx0, by0, bx1, by1), radius=rad, fill=(10, 13, 19, 245),
                        outline=(52, 63, 80, 175), width=max(2, int(0.8 * S)))
    d.line([(bx0 + rad, by0 + 1), (bx1 - rad, by0 + 1)], fill=GOLD_MID + (95,), width=max(1, S // 2))
    # Subtle vertical dividers
    d1 = bx0 + int(w * 0.34) * S
    d2 = bx0 + int(w * 0.67) * S
    d.line([(d1, by0 + 9 * S), (d1, by1 - 9 * S)], fill=(52, 64, 82, 140), width=max(1, S // 2))
    d.line([(d2, by0 + 9 * S), (d2, by1 - 9 * S)], fill=(52, 64, 82, 140), width=max(1, S // 2))
    small = layer.resize((w + pad * 2, h + pad * 2), Image.Resampling.LANCZOS)
    canvas_rgba.alpha_composite(small, (x0 - pad, y0 - pad))


def draw_landscape_wordmark(canvas_rgba: Image.Image, x_center: int, y_top: int):
    """Crisp architectural Swiss horology header plaque for landscape right column."""
    S = 4
    w, h = 400, 62
    W, H = w * S, h * S
    layer = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    f_t = pick_font(['bahnschrift.ttf', 'times.ttf'], 28 * S)
    f_s = pick_font(['consola.ttf', 'bahnschrift.ttf'], 10 * S)
    cx = W // 2
    d.text((cx, 18 * S), 'A  E  T  H  E  R', font=f_t, fill=GOLD_HI + (255,), anchor='mm')
    ry = 38 * S
    d.line([(16 * S, ry), (cx - 14 * S, ry)], fill=GOLD_LO + (180,), width=max(1, S // 2))
    d.line([(cx + 14 * S, ry), (W - 16 * S, ry)], fill=GOLD_LO + (180,), width=max(1, S // 2))
    ds = 2.8 * S
    d.polygon([(cx, ry - ds), (cx + ds, ry), (cx, ry + ds), (cx - ds, ry)], fill=GOLD_HI + (235,))
    d.text((cx, 52 * S), 'OBSIDIAN SKELETON  ·  CAL. 60 Hz', font=f_s, fill=SUB_TXT + (225,), anchor='mm')
    small = layer.resize((w, h), Image.Resampling.LANCZOS)
    canvas_rgba.alpha_composite(small, (x_center - w // 2, y_top))


def build_regulator_modal(w: int, h: int, sliders, close_rect, land: bool) -> Image.Image:
    """Build bespoke 4x SSAA Obsidian & Champagne Regulator Settings Modal."""
    S = 2
    W, H = w * S, h * S
    base = make_obsidian_chassis(w, h, w * 0.5, h * 0.25, seed=5090 + (1 if land else 0))
    ov = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(ov)

    # Outer gold accent bezel
    d.rounded_rectangle((2, 2, W - 3, H - 3), radius=14 * S, outline=GOLD_MID + (180,), width=3)
    d.line([(20 * S, 3), (W - 20 * S, 3)], fill=GOLD_HI + (170,), width=2)

    # Header bar
    f_title = pick_font(['bahnschrift.ttf', 'msyhbd.ttc'], 16 * S)
    f_sub = pick_font(['msyh.ttc'], 12 * S)
    d.text((24 * S, 28 * S), 'REGULATOR', font=f_title, fill=GOLD_HI + (250,), anchor='lm')
    d.text((130 * S, 29 * S), '副屏参数调节', font=f_sub, fill=SUB_TXT + (230,), anchor='lm')
    d.line([(20 * S, 54 * S), (W - 20 * S, 54 * S)], fill=(54, 66, 84, 160), width=2)

    # Close button (X)
    cx0, cy0, cw, ch = close_rect
    d.rounded_rectangle((cx0 * S, cy0 * S, (cx0 + cw) * S, (cy0 + ch) * S),
                        radius=8 * S, fill=(24, 30, 40, 235), outline=(66, 78, 96, 185), width=2)
    ccx, ccy = (cx0 + cw / 2) * S, (cy0 + ch / 2) * S
    arm = 7 * S
    d.line([(ccx - arm, ccy - arm), (ccx + arm, ccy + arm)], fill=IVORY + (235,), width=3)
    d.line([(ccx + arm, ccy - arm), (ccx - arm, ccy + arm)], fill=IVORY + (235,), width=3)

    # Dual vertical machined fader channels (Volume & Brightness)
    f_lbl = pick_font(['msyh.ttc'], 12 * S)
    for (sx, sy, sw, sh), lbl in zip(sliders, ('音量', '亮度')):
        # Recessed fader well
        d.rounded_rectangle((sx * S, sy * S, (sx + sw) * S, (sy + sh) * S),
                            radius=8 * S, fill=(8, 10, 15, 250), outline=(56, 68, 86, 195), width=2)
        d.rounded_rectangle(((sx + 3) * S, (sy + 3) * S, (sx + sw - 3) * S, (sy + sh - 3) * S),
                            radius=6 * S, outline=GOLD_LO + (85,), width=1)
        # Fine graduation marks alongside the fader
        for k in range(11):
            ty = (sy + 8 + k * (sh - 16) / 10.0) * S
            major = (k % 5 == 0)
            tw = (8 if major else 4) * S
            col = GOLD_MID + (190,) if major else (82, 96, 116, 150)
            d.line([((sx - 4) * S - tw, ty), ((sx - 4) * S, ty)], fill=col, width=2 if major else 1)
            d.line([((sx + sw + 4) * S, ty), ((sx + sw + 4) * S + tw, ty)], fill=col, width=2 if major else 1)
        # Label below fader
        d.text(((sx + sw / 2) * S, (sy + sh + 16) * S), lbl, font=f_lbl, fill=GOLD_HI + (235,), anchor='mm')

    return Image.alpha_composite(base, ov.resize((w, h), Image.Resampling.LANCZOS)).convert('RGB')


def encode_baseline_420(im: Image.Image, quality: int = 94) -> bytes:
    assert im.size == (480, 854)
    buf = io.BytesIO()
    im.save(buf, format='JPEG', quality=quality, subsampling=2, optimize=False, progressive=False)
    data = buf.getvalue()
    assert data[:2] == b'\xff\xd8' and data[-2:] == b'\xff\xd9'
    return data


def c_array(name: str, vals, ctype: str = 'uint8_t', per: int = 24) -> str:
    arr = list(vals)
    lines = [f'const {ctype} {name}[{len(arr)}] = {{']
    for i in range(0, len(arr), per):
        lines.append('    ' + ','.join(str(v) for v in arr[i:i + per]) + ',')
    lines.append('};')
    return '\n'.join(lines) + '\n'


def main():
    # ===== 1. Portrait Home (480 x 854) =====
    p = make_obsidian_chassis(480, 854, 240, 224, seed=5001)
    draw_skeleton_chronometer(p, 240, 224, 192)
    draw_telemetry_wells(p, [95, 240, 385], 440, 134, 38)

    # Row 1: Media transport (y=494..544)
    draw_titanium_key(p, (26,  494, 102, 50), '上一首', font_size=17)
    draw_titanium_key(p, (138, 494, 204, 50), '播放暂停', font_size=18)
    draw_titanium_key(p, (352, 494, 102, 50), '下一首', font_size=17)
    # Row 2: Quick shortcuts (y=556..608)
    draw_titanium_key(p, (26,  556, 100, 52), '文件管理', font_size=16)
    draw_titanium_key(p, (136, 556, 100, 52), '记事本', font_size=16)
    draw_titanium_key(p, (244, 556, 100, 52), '计算器', font_size=16)
    draw_titanium_key(p, (354, 556, 100, 52), '音乐空间', font_size=16)
    # Row 3: Primary actions (y=620..676)
    draw_titanium_key(p, (26,  620, 208, 56), '副屏设置', font_size=18)
    draw_titanium_key(p, (246, 620, 208, 56), '返回投屏', accent='gold', font_size=18)
    # Row 4: Theme switcher bar (y=690..734)
    draw_titanium_key(p, (26,  690, 428, 44), '切换主题', 'ANCHOR', accent='gold', font_size=16)
    # Row 5: Recessed Status & Spectrum Deck (y=752..824)
    draw_status_deck(p, (26, 752, 428, 72))
    p_home = p.convert('RGB')

    # ===== 2. Landscape Home (854 x 480 -> rotated 90 CCW to 480 x 854) =====
    l = make_obsidian_chassis(854, 480, 218, 184, seed=5002)
    draw_skeleton_chronometer(l, 218, 184, 152)
    # Left bottom primary keys (y=360..416)
    draw_titanium_key(l, (28,  360, 184, 56), '副屏设置', font_size=17)
    draw_titanium_key(l, (224, 360, 184, 56), '返回投屏', accent='gold', font_size=17)

    # Right column (x=432..826, width=394)
    draw_landscape_wordmark(l, 629, 20)
    draw_telemetry_wells(l, [496, 629, 762], 94, 126, 38)
    draw_titanium_key(l, (432, 146, 394, 44), '切换主题', 'ANCHOR', accent='gold', font_size=16)
    # Media row (y=204..254)
    draw_titanium_key(l, (432, 204,  94, 50), '上一首', font_size=16)
    draw_titanium_key(l, (536, 204, 186, 50), '播放暂停', font_size=17)
    draw_titanium_key(l, (732, 204,  94, 50), '下一首', font_size=16)
    # Utility row (y=266..320)
    draw_titanium_key(l, (432, 266,  92, 54), '文件管理', font_size=15)
    draw_titanium_key(l, (532, 266,  92, 54), '记事本', font_size=15)
    draw_titanium_key(l, (633, 266,  92, 54), '计算器', font_size=15)
    draw_titanium_key(l, (734, 266,  92, 54), '音乐空间', font_size=15)
    # Right status & spectrum plaque aligned flush with left bottom keys (y=360..416)!
    draw_status_deck(l, (432, 360, 394, 56))
    l_home = l.convert('RGB')
    l_home_480 = l_home.transpose(Image.Transpose.ROTATE_90)

    # ===== 3 & 4. Obsidian & Champagne Regulator Settings Modals =====
    # Portrait modal: 416x526 at (32, 166) -> local sliders at (105, 128, 68, 221) & (245, 128, 69, 221)
    p_reg = build_regulator_modal(
        416, 526,
        sliders=((105, 128, 68, 221), (245, 128, 69, 221)),
        close_rect=(416 - 58, 12, 38, 34),
        land=False,
    )
    p_reg_480 = Image.new('RGB', (480, 854), (0, 0, 0))
    p_reg_480.paste(p_reg, (0, 0))

    # Landscape modal: 560x380 at (147, 50) -> local sliders at (150, 92, 80, 146) & (331, 92, 78, 146)
    l_reg = build_regulator_modal(
        560, 380,
        sliders=((150, 92, 80, 146), (331, 92, 78, 146)),
        close_rect=(560 - 58, 12, 38, 34),
        land=True,
    )
    l_reg_480 = Image.new('RGB', (480, 854), (0, 0, 0))
    l_reg_480.paste(l_reg.transpose(Image.Transpose.ROTATE_90), (0, 0))

    jpgs = {
        'home_0': encode_baseline_420(p_home, 94),
        'home_1': encode_baseline_420(l_home_480, 94),
        'reg_0': encode_baseline_420(p_reg_480, 94),
        'reg_1': encode_baseline_420(l_reg_480, 94),
    }

    # Save visual previews!
    Image.open(io.BytesIO(jpgs['home_0'])).save(PREVIEW / 'v50_home_p.png')
    Image.open(io.BytesIO(jpgs['home_1'])).transpose(Image.Transpose.ROTATE_270).save(PREVIEW / 'v50_home_l.png')
    p_reg.save(PREVIEW / 'v50_reg_p.png')
    l_reg.save(PREVIEW / 'v50_reg_l.png')

    h_lines = [
        '#ifndef STEAM_PHOTO_DATA_H',
        '#define STEAM_PHOTO_DATA_H',
        '#include <stdint.h>',
        '#define STEAM_REG_P_W 416',
        '#define STEAM_REG_P_H 526',
        '#define STEAM_REG_L_W 560',
        '#define STEAM_REG_L_H 380',
    ]
    for k, b in jpgs.items():
        h_lines.append(f'#define STEAM_JPG_{k.upper()}_SIZE {len(b)}U')
        h_lines.append(f'extern const uint8_t steam_jpg_{k}[{len(b)}];')
    h_lines.append('#endif')
    (OUT / 'steam_photo_data.h').write_text('\n'.join(h_lines) + '\n', encoding='utf-8', newline='\n')

    c_parts = ['#include "steam_photo_data.h"\n']
    for k, b in jpgs.items():
        c_parts.append(c_array(f'steam_jpg_{k}', b, 'uint8_t', 24))
    (OUT / 'steam_photo_data.c').write_text('\n'.join(c_parts), encoding='utf-8', newline='\n')

    total = sum(len(b) for b in jpgs.values())
    print(f'Generated AETHER 5.0 Swiss Obsidian Skeleton assets: total = {total} B ({total/1024:.1f} KiB)')
    for k, b in jpgs.items():
        print(f'  steam_jpg_{k}: {len(b)} B ({len(b)/1024:.1f} KiB)')


if __name__ == '__main__':
    main()
