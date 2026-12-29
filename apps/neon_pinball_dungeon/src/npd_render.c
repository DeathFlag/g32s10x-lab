/* Neon Pinball Dungeon — primitive drawing helpers (RGB565, stride-safe).
 * Pure C11.
 */
#include "npd_render.h"
#include "npd_ui.h"
#include "npd_pixels.h"
#include "npd_math.h"
#include "npd_font.h"
#include "npd_table_art.h"
#include "npd_scene_priv.h"

extern npd_sim_t npd_g_sim;
extern npd_ui_t npd_g_ui;

uint32_t npd_g_oob_count = 0;

uint32_t npd_render_oob_count(void) { return npd_g_oob_count; }
void npd_render_oob_reset(void) { npd_g_oob_count = 0; }

/* ---- clipping helpers --------------------------------------------- */
static int clip_rect(int *x0, int *y0, int *x1, int *y1)
{
    if (*x0 < 0) *x0 = 0;
    if (*y0 < 0) *y0 = 0;
    if (*x1 > NPD_W) *x1 = NPD_W;
    if (*y1 > NPD_H) *y1 = NPD_H;
    return (*x0 < *x1) && (*y0 < *y1);
}

static inline uint16_t blend565(uint16_t dst, uint16_t src, int alpha)
{
    if (alpha <= 0) return dst;
    if (alpha >= 32) return src;
    return npd_over(dst, npd_expand(src), (unsigned)alpha);
}

/* ---- filled / blended rects -------------------------------------- */
void npd_draw_fill(uint16_t *fb, uint32_t stride, int x0, int y0, int x1, int y1, uint16_t color)
{
    if (!clip_rect(&x0, &y0, &x1, &y1)) return;
    /* Narrow clipped blocks dominate the score dots and cabinet strokes. */
    const unsigned width = (unsigned)(x1 - x0);
    if (width == 2 || width == 3) {
        for (int y = y0; y < y1; ++y) {
            uint16_t *row = fb + (uint32_t)y * stride + (uint32_t)x0;
            row[0] = row[1] = color;
            if (width == 3) row[2] = color;
        }
        return;
    }
    for (int y = y0; y < y1; ++y) {
        npd_fill_pixels(fb + (uint32_t)y * stride + (uint32_t)x0, (unsigned)(x1 - x0), color);
    }
}

void npd_draw_blend(uint16_t *fb, uint32_t stride, int x0, int y0, int x1, int y1, uint16_t color, int alpha)
{
    if (alpha <= 0) return;
    if (alpha >= 32) { npd_draw_fill(fb, stride, x0, y0, x1, y1, color); return; }
    if (!clip_rect(&x0, &y0, &x1, &y1)) return;
    const uint32_t esrc = npd_expand(color);
    const unsigned a = (unsigned)alpha;
    const unsigned ia = 32u - a;
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    const uint16_t sr = (uint16_t)(((color >> 11) & 31u) * a);
    const uint16_t sg = (uint16_t)(((color >> 5) & 63u) * a);
    const uint16_t sb = (uint16_t)((color & 31u) * a);
    const uint16_t ia16 = (uint16_t)ia;
    const npd_aie_u16_t v_ia = {ia16, ia16, ia16, ia16, ia16, ia16, ia16, ia16};
    const npd_aie_u16_t v_sr = {sr, sr, sr, sr, sr, sr, sr, sr};
    const npd_aie_u16_t v_sg = {sg, sg, sg, sg, sg, sg, sg, sg};
    const npd_aie_u16_t v_sb = {sb, sb, sb, sb, sb, sb, sb, sb};
    for (int y = y0; y < y1; ++y) {
        uint16_t *row = fb + (uint32_t)y * stride + (uint32_t)x0;
        unsigned n = (unsigned)(x1 - x0);
        while (n && ((uintptr_t)row & 15u)) {
            const uint32_t c = ((npd_expand(*row) * ia + esrc * a) >> 5) & 0x07e0f81fu;
            *row++ = (uint16_t)(c | (c >> 16));
            --n;
        }
        while (n >= 8u) {
            npd_aie_u16_t *blk = (npd_aie_u16_t *)row;
            const npd_aie_u16_t px = *blk;
            const npd_aie_u16_t r = ((((px >> 11) * v_ia) + v_sr) >> 5) << 11;
            const npd_aie_u16_t g = (((((px >> 5) & 63) * v_ia) + v_sg) >> 5) << 5;
            const npd_aie_u16_t b = (((px & 31) * v_ia) + v_sb) >> 5;
            *blk = r | g | b;
            row += 8;
            n -= 8u;
        }
        while (n--) {
            const uint32_t c = ((npd_expand(*row) * ia + esrc * a) >> 5) & 0x07e0f81fu;
            *row++ = (uint16_t)(c | (c >> 16));
        }
    }
#else
    for (int y = y0; y < y1; ++y) {
        uint16_t *row = fb + (uint32_t)y * stride + (uint32_t)x0;
        for (int x = x0; x < x1; ++x) {
            const uint32_t c = ((npd_expand(*row) * ia + esrc * a) >> 5) & 0x07e0f81fu;
            *row++ = (uint16_t)(c | (c >> 16));
        }
    }
#endif
}

/* ------------------------------------------------------------------ */
/* top-level scene / frame composition                                 */
/* ------------------------------------------------------------------ */
void npd_render_scene(uint16_t *fb, uint32_t stride)
{
    const npd_sim_t *s = &npd_g_sim;
    const npd_ui_t *ui = &npd_g_ui;
    const int hud = s->state != NPD_ST_TITLE && !s->attract;
    /* The HUD paints rows [0,64) opaquely after the shake. The shake
     * cannot sample these rows. Keep the general path for padded pages. */
    if (hud && stride == NPD_W && NPD_HUD_H == 64) {
        const uint16_t *table = npd_table_art_load_stage(s->stage);
        const unsigned skip = NPD_W * NPD_HUD_H;
        npd_copy_pixels(fb + skip, table + skip, NPD_W * NPD_H - skip);
    } else {
        npd_scene_background(fb, stride, s);
    }
    npd_scene_lights(fb, stride, s);
    if (s->vortex.active) npd_scene_vortex(fb, stride, s);
    npd_scene_slingshots(fb, stride, s);
    npd_scene_bumpers(fb, stride, s);
    npd_scene_targets(fb, stride, s);
    npd_scene_pads(fb, stride, s);
    npd_scene_gate_plunger(fb, stride, s);
    npd_scene_shield(fb, stride, s);
    if (s->cannon_beam_t>0) npd_cannon(fb,stride,s);
    npd_scene_boss(fb, stride, s);
    npd_scene_enemies(fb, stride, s);
    npd_scene_emps(fb, stride, s);
    npd_scene_fx(fb, stride, s);
    npd_scene_flippers(fb, stride, s, ui);
    npd_scene_balls(fb, stride, s);
    /* Shake the assembled cabinet as one piece so the sockets never
     * slip relative to the colliders. Leave the HUD and touch layer fixed. */
    if (s->shake>3 && s->state==NPD_ST_PLAY) {
        const int dy=npd_clampi(snap(npd_sin(s->fx_time*68)*s->shake*.35f),-6,6);
        if (dy) {
            int first=NPD_HUD_H+(dy>0?dy:0);
            int last=NPD_H+(dy<0?dy:0);
            /* Whole regions can overlap. Walk in memmove order so each
             * disjoint row uses the same RGB565 path, even for packed pages. */
            for (int k=0;k<last-first;++k) {
                int y=dy>0?last-1-k:first+k;
                npd_copy_pixels(fb+y*stride,fb+(y-dy)*stride,NPD_W);
            }
            if (dy<0) npd_draw_fill(fb,stride,0,last,NPD_W,NPD_H,COL_DARK);
        }
    }
    npd_scene_touch_dots(fb, stride, ui);
    if (hud) npd_scene_hud(fb, stride, s, ui);
}

void npd_render_overlay(uint16_t *fb, uint32_t stride)
{
    npd_ui_draw_page(fb, stride, &npd_g_sim, &npd_g_ui);
}

void npd_render_frame(uint16_t *fb, uint32_t stride)
{
    npd_render_scene(fb, stride);
    npd_ui_draw_page(fb, stride, &npd_g_sim, &npd_g_ui);
    if (npd_g_ui.flash_alpha > 0.02f) {
        int a = (int)(npd_g_ui.flash_alpha * 5.f);
        if (a > 32) a = 32;
        npd_draw_blend(fb, stride, 0, 0, NPD_W, NPD_H, COL_AMBER, a);
    }
}

void npd_draw_sprite(uint16_t *fb, uint32_t stride, const npd_ball_sprite_t *spr,
                     float cx, float cy, float scale, int alpha_mul, int additive)
{
    if (!spr || !spr->rgb || !spr->a5 || scale <= 0.f || alpha_mul <= 0) return;
    if (alpha_mul > 32) alpha_mul = 32;
    const int w = spr->w, h = spr->h;
    if (scale == 1.f && alpha_mul == 32 && !additive) {
        const int l = npd_iround(cx) - (int)spr->cx, t = npd_iround(cy) - (int)spr->cy;
        const int end = l+w > NPD_W ? NPD_W-l : w;
        for (int j = t < 0 ? -t : 0; j < h && t+j < NPD_H; ++j) {
            uint16_t *row = fb + (t+j)*stride;
            const uint8_t *a = spr->a5 + j*w;
            const uint16_t *rgb = spr->rgb + j*w;
            for (int i = l < 0 ? -l : 0; i < end; ++i) {
                if (a[i]) row[l+i] = blend565(row[l+i],rgb[i],a[i]);
            }
        }
        return;
    }
    const float dst_w = (float)w * scale, dst_h = (float)h * scale;
    const float left = cx - spr->cx * scale, top = cy - spr->cy * scale;
    int x0 = (int)npd_floor(left), y0 = (int)npd_floor(top);
    int x1 = (int)npd_floor(left + dst_w) + 1, y1 = (int)npd_floor(top + dst_h) + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > NPD_W) x1 = NPD_W;
    if (y1 > NPD_H) y1 = NPD_H;
    const float inv = 1.f / scale;
    for (int y = y0; y < y1; ++y) {
        int sy = (int)(((float)y + 0.5f - top) * inv);
        if (sy < 0) sy = 0; else if (sy >= h) sy = h - 1;
        const uint16_t *srow = spr->rgb + sy * w;
        const uint8_t *srowa = spr->a5 + sy * w;
        uint16_t *drow = fb + (uint32_t)y * stride;
        for (int x = x0; x < x1; ++x) {
            int sx = (int)(((float)x + 0.5f - left) * inv);
            if (sx < 0) sx = 0; else if (sx >= w) sx = w - 1;
            const int a5 = srowa[sx];
            if (a5 <= 0) continue;
            int a = ((a5 * alpha_mul) + 16) >> 5;
            if (a <= 0) continue;
            if (a > 32) a = 32;
            const uint16_t sc = srow[sx];
            if (additive) {
                const unsigned rr = ((drow[x] >> 11) & 31u) + ((((sc >> 11) & 31u) * (unsigned)a) >> 5);
                const unsigned gg = ((drow[x] >> 5) & 63u) + ((((sc >> 5) & 63u) * (unsigned)a) >> 5);
                const unsigned bb = (drow[x] & 31u) + (((sc & 31u) * (unsigned)a) >> 5);
                drow[x] = (uint16_t)(((rr > 31u ? 31u : rr) << 11) | ((gg > 63u ? 63u : gg) << 5) | (bb > 31u ? 31u : bb));
            } else {
                drow[x] = blend565(drow[x], sc, a);
            }
        }
    }
}

/* Bresenham in native pixels. Width is a count of 2x2 blocks. */
void pixel_line(uint16_t *fb, uint32_t stride, int x, int y, int u, int v, int w, uint16_t c)
{
    x /= 2; y /= 2; u /= 2; v /= 2;
    if (x == u || y == v) {
        /* The union of the square brush stamps on an axis is a rectangle. */
        int size = w > 1 ? w : 1;
        int l = (x < u ? x : u) - size/2, t = (y < v ? y : v) - size/2;
        int r = (x < u ? u : x) - size/2 + size;
        int b = (y < v ? v : y) - size/2 + size;
        npd_draw_fill(fb, stride, l*2, t*2, r*2, b*2, c);
        return;
    }
    int sx = u > x ? 1 : -1, sy = v > y ? 1 : -1;
    int dx = (u-x)*sx, dy = (y-v)*sy, err = dx+dy;
    for (;;) {
        if (w <= 1) dot(fb, stride, x*2, y*2, c);
        else {
            int l = (x-w/2)*2, t = (y-w/2)*2;
            npd_draw_fill(fb, stride, l, t, l+2*w, t+2*w, c);
        }
        if (x == u && y == v) break;
        int e = 2*err;
        if (e >= dy) { err += dy; x += sx; }
        if (e <= dx) { err += dx; y += sy; }
    }
}

void pixel_disc(uint16_t *fb, uint32_t stride, int x, int y, int radius, uint16_t c)
{
    x &= ~1; y &= ~1;
    int r = radius/2, w = r;
    for (int i = 0; i <= r; ++i) {
        while (w*w+i*i > r*r) --w;
        npd_draw_fill(fb,stride,x-2*w,y+2*i,x+2*w+2,y+2*i+2,c);
        if (i) npd_draw_fill(fb,stride,x-2*w,y-2*i,x+2*w+2,y-2*i+2,c);
    }
}

void pixel_part(uint16_t *fb, uint32_t stride, int id, int x, int y, int flash)
{
    const npd_part_t *a = &npd_parts[id];
    /* Each opaque source sample paints one 2x2 block. Snap first, then
     * clip the sprite in block units once, exactly as dot() clips each pixel. */
    const int l = (x & ~1) - (a->w & ~1), t = (y & ~1) - (a->h & ~1);
    if (l >= NPD_W || t >= NPD_H || l <= -2*a->w || t <= -2*a->h) return;
    const int first_x = l < 0 ? -l/2 : 0, first_y = t < 0 ? -t/2 : 0;
    const int end_x = l + 2*a->w > NPD_W ? (NPD_W-l)/2 : a->w;
    const int end_y = t + 2*a->h > NPD_H ? (NPD_H-t)/2 : a->h;
    const uint32_t white = npd_expand(COL_BONE);
    for (int j = first_y; j < end_y; ++j) {
        const uint16_t *src = a->rgb + j*a->w;
        uint16_t *dst = fb + (t + 2*j)*stride + (l + 2*first_x);
        for (int i = first_x; i < end_x; ++i, dst+=2) {
            uint16_t c = src[i];
            if (!c) continue;
            if (flash) c = npd_over(c,white,flash);
            const uint32_t pair = (uint32_t)c | ((uint32_t)c << 16);
            if (!((uintptr_t)dst & 3u) && !(stride & 1u)) {
                __builtin_memcpy(__builtin_assume_aligned(dst,4), &pair, 4);
                __builtin_memcpy(__builtin_assume_aligned(dst+stride,4), &pair, 4);
            } else {
                dst[0] = dst[1] = dst[stride] = dst[stride+1] = c;
            }
        }
    }
}
