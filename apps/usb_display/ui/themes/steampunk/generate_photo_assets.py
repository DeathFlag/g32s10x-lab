"""Generate compact photographic AETHER 4.2 assets from the original AETHER 2.1 PNGs.

Outputs assets/steam_photo_data.h and assets/steam_photo_data.c (~355 KiB total,
down from 9.52 MiB — a 27x reduction while preserving photographic brass, glass
reflection, 3D tourbillon, parchment rulers, and photographic torn metal rim).
"""
from pathlib import Path
import io
import math
import numpy as np
from PIL import Image, ImageDraw, ImageFont

SRC = Path(r'\\wsl.localhost\Ubuntu-20.04\home\deathflag\g32s10x\im_sdk_playground\proj\app\usb_display\ui\themes\steampunk\assets')
OUT = Path(r'C:\Users\user\Documents\deepseek_games\_usbdisp\hub_v3_repo\apps\usb_display\ui\themes\steampunk\assets')
PREVIEW = Path(r'C:\Users\user\.gemini\antigravity\brain\48ee0e99-896f-44ce-bd55-f21faf7eb6f0\scratch\aether_compact_preview')
OUT.mkdir(parents=True, exist_ok=True)
PREVIEW.mkdir(parents=True, exist_ok=True)
FONTS = Path(r'C:\Windows\Fonts')


def patch_key_label(img: Image.Image, box, new_text: str, font_size: int):
    """Replace baked text inside a bakelite keycap while matching adjacent key typography."""
    x0, y0, w, h = box
    arr = np.asarray(img).copy()
    # Wipe the full interior face cleanly (avoiding left/right stroke remnants)
    inner_x0, inner_x1 = x0 + 8, x0 + w - 8
    inner_y0, inner_y1 = y0 + 10, y0 + h - 10
    top_strip = arr[y0 + 7 : y0 + 10, inner_x0 + 4 : inner_x1 - 4].mean(axis=(0, 1))
    bot_strip = arr[y0 + h - 10 : y0 + h - 7, inner_x0 + 4 : inner_x1 - 4].mean(axis=(0, 1))
    for y in range(inner_y0, inner_y1):
        t = (y - inner_y0) / max(1, inner_y1 - inner_y0 - 1)
        base_col = top_strip * (1.0 - t) + bot_strip * t
        rng = np.random.default_rng(y * 131 + x0)
        noise = rng.normal(0, 1.4, (inner_x1 - inner_x0, 3))
        arr[y, inner_x0:inner_x1] = np.clip(base_col[None, :] + noise, 0, 255).astype(np.uint8)
    patched = Image.fromarray(arr)

    # STZHONGS (华文中宋) matches the warm classical medium-weight serif of 文件管理/计算器
    font_candidates = [
        FONTS / 'STZHONGS.TTF',
        FONTS / 'simsun.ttc',
        FONTS / 'STSONG.TTF',
        FONTS / 'msyh.ttc',
    ]
    font_path = next((p for p in font_candidates if p.exists()), FONTS / 'msyh.ttc')
    S = 4
    fnt = ImageFont.truetype(str(font_path), font_size * S)
    overlay = Image.new('RGBA', (w * S, h * S), (0, 0, 0, 0))
    od = ImageDraw.Draw(overlay)
    cx, cy = w * S // 2, h * S // 2
    # Deep recessed shadow + warm champagne ivory-gold lettering matching adjacent keys
    od.text((cx, cy + S), new_text, font=fnt, fill=(8, 7, 5, 220), anchor='mm')
    od.text((cx, cy), new_text, font=fnt, fill=(238, 223, 188, 255), anchor='mm')
    overlay_small = overlay.resize((w, h), Image.Resampling.LANCZOS)
    patched_rgba = patched.convert('RGBA')
    patched_rgba.alpha_composite(overlay_small, (x0, y0))
    return patched_rgba.convert('RGB')


def encode_baseline_420(im: Image.Image, quality: int = 94) -> bytes:
    """Encode a 480x854 RGB image as Baseline 4:2:0 JPEG compatible with G32S107 JPEGD."""
    assert im.size == (480, 854)
    buf = io.BytesIO()
    im.save(buf, format='JPEG', quality=quality, subsampling=2, optimize=False, progressive=False)
    data = buf.getvalue()
    assert data[:2] == b'\xff\xd8' and data[-2:] == b'\xff\xd9'
    return data


def rgb565_array(im: Image.Image) -> np.ndarray:
    p = np.asarray(im.convert('RGB'), dtype=np.uint16)
    return ((p[:, :, 0] >> 3) << 11) | ((p[:, :, 1] >> 2) << 5) | (p[:, :, 2] >> 3)


def c_array(name: str, vals, ctype: str = 'uint8_t', per: int = 24) -> str:
    arr = list(vals)
    lines = [f'const {ctype} {name}[{len(arr)}] = {{']
    for i in range(0, len(arr), per):
        lines.append('    ' + ','.join(str(v) for v in arr[i:i + per]) + ',')
    lines.append('};')
    return '\n'.join(lines) + '\n'


def main():
    chrono = Image.open(SRC / 'chronometer.png').convert('RGBA')

    # 1. Portrait home (480x854)
    p_home = Image.open(SRC / 'machine-portrait.png').convert('RGB').resize((480, 854), Image.Resampling.LANCZOS)
    c_p = chrono.resize((400, 400), Image.Resampling.LANCZOS)
    p_rgba = p_home.convert('RGBA')
    p_rgba.alpha_composite(c_p, (40, 40))
    p_home = patch_key_label(p_rgba.convert('RGB'), (357, 586, 98, 52), '音乐空间', 19)

    # 2. Landscape home (854x480 -> rotated 90 CCW to 480x854 for native JPEGD)
    l_home = Image.open(SRC / 'machine-landscape.png').convert('RGB').resize((854, 480), Image.Resampling.LANCZOS)
    c_l = chrono.resize((300, 300), Image.Resampling.LANCZOS)
    l_rgba = l_home.convert('RGBA')
    l_rgba.alpha_composite(c_l, (63, 5))
    S = 3
    title_l = Image.new('L', (320 * S, 48 * S), 0)
    td = ImageDraw.Draw(title_l)
    td.text((160 * S, 24 * S), 'A E T H E R', font=ImageFont.truetype(str(FONTS / 'times.ttf'), 34 * S), fill=255, anchor='mm')
    title_a = title_l.resize((320, 48), Image.Resampling.LANCZOS)
    brass = Image.new('RGBA', (320, 48), (206, 184, 140, 255))
    brass.putalpha(title_a)
    l_rgba.alpha_composite(brass, (453, 45))
    l_home = patch_key_label(l_rgba.convert('RGB'), (733, 316, 94, 60), '音乐空间', 18)
    l_home_480 = l_home.transpose(Image.Transpose.ROTATE_90)

    # 3. Portrait regulator modal (416x526 at top-left of 480x854)
    p_reg = Image.open(SRC / 'regulator-portrait.png').convert('RGB').resize((416, 526), Image.Resampling.LANCZOS)
    p_reg_480 = Image.new('RGB', (480, 854), (0, 0, 0))
    p_reg_480.paste(p_reg, (0, 0))

    # 4. Landscape regulator modal (560x380 rotated 90 CCW -> 380x560 at top-left of 480x854)
    l_reg = Image.open(SRC / 'regulator-landscape.png').convert('RGB').resize((560, 380), Image.Resampling.LANCZOS)
    l_reg_480 = Image.new('RGB', (480, 854), (0, 0, 0))
    l_reg_480.paste(l_reg.transpose(Image.Transpose.ROTATE_90), (0, 0))

    # 5. Photographic torn metal rim (64x80)
    W, H = 64, 80
    rim = Image.open(SRC / 'rupture-rim.png').convert('RGBA').resize((W, H), Image.Resampling.LANCZOS)
    rim_alpha = np.asarray(rim)[:, :, 3]
    barrier = Image.fromarray(np.where(rim_alpha > 32, 255, 0).astype(np.uint8)).copy()
    ImageDraw.floodfill(barrier, (W // 2, H // 2), 128, thresh=0)
    inside = (np.asarray(barrier) == 128).astype(np.uint8)
    assert inside.sum() > 1200

    jpgs = {
        'home_0': encode_baseline_420(p_home, 94),
        'home_1': encode_baseline_420(l_home_480, 94),
        'reg_0': encode_baseline_420(p_reg_480, 94),
        'reg_1': encode_baseline_420(l_reg_480, 94),
    }

    # Save visual previews of the patched keys
    Image.open(io.BytesIO(jpgs['home_0'])).save(PREVIEW / 'v2_home_p.png')
    Image.open(io.BytesIO(jpgs['home_1'])).transpose(Image.Transpose.ROTATE_270).save(PREVIEW / 'v2_home_l.png')

    h_lines = [
        '#ifndef STEAM_PHOTO_DATA_H',
        '#define STEAM_PHOTO_DATA_H',
        '#include <stdint.h>',
        '#define STEAM_TEAR_W 64',
        '#define STEAM_TEAR_H 80',
        '#define STEAM_CRANK_W 68',
        '#define STEAM_CRANK_H 28',
        '#define STEAM_REG_P_W 416',
        '#define STEAM_REG_P_H 526',
        '#define STEAM_REG_L_W 560',
        '#define STEAM_REG_L_H 380',
    ]
    for k, b in jpgs.items():
        h_lines.append(f'#define STEAM_JPG_{k.upper()}_SIZE {len(b)}U')
        h_lines.append(f'extern const uint8_t steam_jpg_{k}[{len(b)}];')
    h_lines += [
        f'extern const uint16_t steam_tear_rim[{W * H}];',
        f'extern const uint8_t steam_tear_alpha[{W * H}];',
        f'extern const uint8_t steam_tear_inside[{W * H}];',
        '#endif',
    ]
    (OUT / 'steam_photo_data.h').write_text('\n'.join(h_lines) + '\n', encoding='utf-8', newline='\n')

    c_parts = ['#include "steam_photo_data.h"\n']
    for k, b in jpgs.items():
        c_parts.append(c_array(f'steam_jpg_{k}', b, 'uint8_t', 24))
    c_parts.append(c_array('steam_tear_rim', rgb565_array(rim).ravel(), 'uint16_t', 20))
    c_parts.append(c_array('steam_tear_alpha', rim_alpha.ravel(), 'uint8_t', 28))
    c_parts.append(c_array('steam_tear_inside', inside.ravel(), 'uint8_t', 32))
    (OUT / 'steam_photo_data.c').write_text('\n'.join(c_parts), encoding='utf-8', newline='\n')

    total = sum(len(b) for b in jpgs.values()) + W * H * 4
    print(f'Generated steam_photo_data.{{h,c}}: total static assets = {total} B ({total/1024:.1f} KiB)')
    for k, b in jpgs.items():
        print(f'  steam_jpg_{k}: {len(b)} B ({len(b)/1024:.1f} KiB)')


if __name__ == '__main__':
    main()
