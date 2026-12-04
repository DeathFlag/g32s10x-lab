#include "mountain_render.h"
#include "mountain_rays.h"
#include "mountain_models.h"

#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
#include <riscv_aie.h>
typedef aie_vuint32_t sky_vector_t __attribute__((may_alias, aligned(16)));
#endif
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Retain far-side clouds and late drops even when every object slot is full. */
#define MAX_BATCH_VERTS 28672U
#define MAX_BATCH_TRIS 10752U
_Static_assert(MAX_BATCH_VERTS <= UINT16_MAX, "Graphics3D index range");

#define HALO_RAD  216
#define HALO_RAD2 (HALO_RAD * HALO_RAD)

static _Alignas(64) uint16_t s_depth[MOUNTAIN_WIDTH * MOUNTAIN_HEIGHT];
static graphics3d_vertex_t s_verts[MAX_BATCH_VERTS];
static graphics3d_indexed_triangle_t s_tris[MAX_BATCH_TRIS];

static inline float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline float lerpf(float a, float b, float t)
{
    return a + (b - a) * t;
}

static inline float smoothstep(float e0, float e1, float x)
{
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static inline uint16_t rgb565(int r, int g, int b)
{
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return (uint16_t)(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3));
}

static inline uint16_t blend565(uint16_t dst, uint16_t src, unsigned alpha32)
{
    if (alpha32 >= 32U) return src;
    if (alpha32 == 0U) return dst;
    unsigned inv = 32U - alpha32;
    unsigned r = (((dst >> 11) & 31U) * inv + ((src >> 11) & 31U) * alpha32 + 16U) >> 5;
    unsigned g = (((dst >> 5) & 63U) * inv + ((src >> 5) & 63U) * alpha32 + 16U) >> 5;
    unsigned b = ((dst & 31U) * inv + (src & 31U) * alpha32 + 16U) >> 5;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static inline uint16_t add565(uint16_t dst, int ar, int ag, int ab)
{
    int r = (int)((dst >> 11) & 31U) * 8 + ar;
    int g = (int)((dst >> 5) & 63U) * 4 + ag;
    int b = (int)(dst & 31U) * 8 + ab;
    return rgb565(r, g, b);
}

/* 4x4 Bayer ordered dither offsets (-4..+3) for photographic smooth RGB565 gradients */
static const int8_t k_bayer4[4][4] = {
    {-4,  2, -2,  3},
    { 0, -3,  1, -1},
    {-2,  3, -4,  2},
    { 1, -1,  0, -3}
};

/* =========================================================================
 * Crisp minimalist 5x7 uppercase bitmap font
 * ========================================================================= */
static const uint8_t *glyph_5x7(char c)
{
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    switch (c) {
        case 'A': { static const uint8_t g[7]={0x0e,0x11,0x11,0x1f,0x11,0x11,0x11}; return g; }
        case 'B': { static const uint8_t g[7]={0x1e,0x11,0x11,0x1e,0x11,0x11,0x1e}; return g; }
        case 'C': { static const uint8_t g[7]={0x0e,0x11,0x10,0x10,0x10,0x11,0x0e}; return g; }
        case 'D': { static const uint8_t g[7]={0x1c,0x12,0x11,0x11,0x11,0x12,0x1c}; return g; }
        case 'E': { static const uint8_t g[7]={0x1f,0x10,0x10,0x1e,0x10,0x10,0x1f}; return g; }
        case 'F': { static const uint8_t g[7]={0x1f,0x10,0x10,0x1e,0x10,0x10,0x10}; return g; }
        case 'G': { static const uint8_t g[7]={0x0e,0x11,0x10,0x17,0x11,0x11,0x0f}; return g; }
        case 'H': { static const uint8_t g[7]={0x11,0x11,0x11,0x1f,0x11,0x11,0x11}; return g; }
        case 'I': { static const uint8_t g[7]={0x0e,0x04,0x04,0x04,0x04,0x04,0x0e}; return g; }
        case 'J': { static const uint8_t g[7]={0x07,0x02,0x02,0x02,0x12,0x12,0x0c}; return g; }
        case 'K': { static const uint8_t g[7]={0x11,0x12,0x14,0x18,0x14,0x12,0x11}; return g; }
        case 'L': { static const uint8_t g[7]={0x10,0x10,0x10,0x10,0x10,0x10,0x1f}; return g; }
        case 'M': { static const uint8_t g[7]={0x11,0x1b,0x15,0x15,0x11,0x11,0x11}; return g; }
        case 'N': { static const uint8_t g[7]={0x11,0x19,0x15,0x13,0x11,0x11,0x11}; return g; }
        case 'O': { static const uint8_t g[7]={0x0e,0x11,0x11,0x11,0x11,0x11,0x0e}; return g; }
        case 'P': { static const uint8_t g[7]={0x1e,0x11,0x11,0x1e,0x10,0x10,0x10}; return g; }
        case 'Q': { static const uint8_t g[7]={0x0e,0x11,0x11,0x11,0x15,0x12,0x0d}; return g; }
        case 'R': { static const uint8_t g[7]={0x1e,0x11,0x11,0x1e,0x14,0x12,0x11}; return g; }
        case 'S': { static const uint8_t g[7]={0x0f,0x10,0x10,0x0e,0x01,0x01,0x1e}; return g; }
        case 'T': { static const uint8_t g[7]={0x1f,0x04,0x04,0x04,0x04,0x04,0x04}; return g; }
        case 'U': { static const uint8_t g[7]={0x11,0x11,0x11,0x11,0x11,0x11,0x0e}; return g; }
        case 'V': { static const uint8_t g[7]={0x11,0x11,0x11,0x11,0x11,0x0a,0x04}; return g; }
        case 'W': { static const uint8_t g[7]={0x11,0x11,0x11,0x15,0x15,0x1b,0x11}; return g; }
        case 'X': { static const uint8_t g[7]={0x11,0x11,0x0a,0x04,0x0a,0x11,0x11}; return g; }
        case 'Y': { static const uint8_t g[7]={0x11,0x11,0x0a,0x04,0x04,0x04,0x04}; return g; }
        case 'Z': { static const uint8_t g[7]={0x1f,0x01,0x02,0x04,0x08,0x10,0x1f}; return g; }
        case '0': { static const uint8_t g[7]={0x0e,0x11,0x13,0x15,0x19,0x11,0x0e}; return g; }
        case '1': { static const uint8_t g[7]={0x04,0x0c,0x04,0x04,0x04,0x04,0x0e}; return g; }
        case '2': { static const uint8_t g[7]={0x0e,0x11,0x01,0x06,0x08,0x10,0x1f}; return g; }
        case '3': { static const uint8_t g[7]={0x1e,0x01,0x01,0x0e,0x01,0x01,0x1e}; return g; }
        case '4': { static const uint8_t g[7]={0x02,0x06,0x0a,0x12,0x1f,0x02,0x02}; return g; }
        case '5': { static const uint8_t g[7]={0x1f,0x10,0x1e,0x01,0x01,0x11,0x0e}; return g; }
        case '6': { static const uint8_t g[7]={0x0e,0x10,0x1e,0x11,0x11,0x11,0x0e}; return g; }
        case '7': { static const uint8_t g[7]={0x1f,0x01,0x02,0x04,0x08,0x08,0x08}; return g; }
        case '8': { static const uint8_t g[7]={0x0e,0x11,0x11,0x0e,0x11,0x11,0x0e}; return g; }
        case '9': { static const uint8_t g[7]={0x0e,0x11,0x11,0x0f,0x01,0x02,0x0c}; return g; }
        case ':': { static const uint8_t g[7]={0x00,0x04,0x04,0x00,0x04,0x04,0x00}; return g; }
        case '.': { static const uint8_t g[7]={0x00,0x00,0x00,0x00,0x00,0x04,0x04}; return g; }
        case '/': { static const uint8_t g[7]={0x01,0x02,0x02,0x04,0x08,0x08,0x10}; return g; }
        case '-': { static const uint8_t g[7]={0x00,0x00,0x00,0x1f,0x00,0x00,0x00}; return g; }
        case '+': { static const uint8_t g[7]={0x00,0x04,0x04,0x1f,0x04,0x04,0x00}; return g; }
        case '?': { static const uint8_t g[7]={0x0e,0x11,0x02,0x04,0x04,0x00,0x04}; return g; }
        case '\'':{ static const uint8_t g[7]={0x04,0x04,0x00,0x00,0x00,0x00,0x00}; return g; }
        default:  return NULL;
    }
}

static void draw_rect_blend(uint16_t *p, uint32_t stride, int x, int y, int w, int h,
                            uint16_t color, unsigned alpha32)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)MOUNTAIN_WIDTH) w = (int)MOUNTAIN_WIDTH - x;
    if (y + h > (int)MOUNTAIN_HEIGHT) h = (int)MOUNTAIN_HEIGHT - y;
    if (w <= 0 || h <= 0) return;
    if (alpha32 >= 32U) {
        for (int j = 0; j < h; ++j) {
            uint16_t *row = p + (size_t)(y + j) * stride + (unsigned)x;
            for (int i = 0; i < w; ++i) row[i] = color;
        }
    } else if (alpha32 > 0U) {
        for (int j = 0; j < h; ++j) {
            uint16_t *row = p + (size_t)(y + j) * stride + (unsigned)x;
            for (int i = 0; i < w; ++i) row[i] = blend565(row[i], color, alpha32);
        }
    }
}

static void draw_text_centered(uint16_t *p, uint32_t stride, int cx, int y,
                               const char *text, int scale, int tracking,
                               uint16_t color, unsigned alpha32)
{
    if (!text || alpha32 == 0U) return;
    int len = (int)strlen(text);
    if (len == 0) return;
    int step = 5 * scale + tracking;
    int total_w = len * step - tracking;
    int x0 = cx - total_w / 2;

    for (int i = 0; i < len; ++i) {
        const uint8_t *g = glyph_5x7(text[i]);
        if (g) {
            for (int row = 0; row < 7; ++row) {
                uint8_t bits = g[row];
                for (int col = 0; col < 5; ++col) {
                    if (bits & (1U << (4 - col))) {
                        int px = x0 + i * step + col * scale;
                        int py = y + row * scale;
                        draw_rect_blend(p, stride, px + 1, py + 1, scale, scale, 0x0000, alpha32 >> 1);
                        draw_rect_blend(p, stride, px, py, scale, scale, color, alpha32);
                    }
                }
            }
        }
    }
}

static void draw_line_2d(uint16_t *p, uint32_t stride, int x0, int y0, int x1, int y1,
                         uint16_t color, unsigned alpha32, int thick)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int steps = 0;
    while (steps++ < 1024) {
        draw_rect_blend(p, stride, x0, y0, thick, thick, color, alpha32);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void draw_circle_outline(uint16_t *p, uint32_t stride, int cx, int cy, int r,
                                uint16_t color, unsigned alpha32)
{
    if (r <= 1 || alpha32 == 0U) return;
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        const int pts[8][2] = {
            {cx + x, cy + y}, {cx + y, cy + x}, {cx - y, cy + x}, {cx - x, cy + y},
            {cx - x, cy - y}, {cx - y, cy - x}, {cx + y, cy - x}, {cx + x, cy - y}
        };
        for (int k = 0; k < 8; ++k) {
            int px = pts[k][0], py = pts[k][1];
            if ((unsigned)px < MOUNTAIN_WIDTH && (unsigned)py < MOUNTAIN_HEIGHT) {
                uint16_t *dst = &p[(size_t)py * stride + (unsigned)px];
                *dst = blend565(*dst, color, alpha32);
            }
        }
        y++;
        if (err < 0) err += 2 * y + 1;
        else { x--; err += 2 * (y - x + 1); }
    }
}

/* =========================================================================
 * Camera & Continuous Dual-Light Atmosphere (ZERO Dawn/Dusk Lighting Snap!)
 * ========================================================================= */
typedef struct {
    mtn_vec3_t eye, right, up, fwd;
    float focal;
    float cx, cy;
    float z_near, z_far;
} cam_frame_t;

static cam_frame_t build_camera(const mountain_sim_t *sim)
{
    float cp = cosf(sim->cam.pitch), sp = sinf(sim->cam.pitch);
    mtn_vec3_t aim = {0.0f, 0.38f, 0.0f};
    mtn_vec3_t eye = {
        aim.x + sim->cam.dist * cp * sinf(sim->cam.yaw),
        aim.y + sim->cam.dist * sp,
        aim.z + sim->cam.dist * cp * cosf(sim->cam.yaw)
    };
    mtn_vec3_t fwd = {aim.x - eye.x, aim.y - eye.y, aim.z - eye.z};
    float fl = sqrtf(fwd.x * fwd.x + fwd.y * fwd.y + fwd.z * fwd.z);
    fwd.x /= fl; fwd.y /= fl; fwd.z /= fl;

    mtn_vec3_t world_up = {0.0f, 1.0f, 0.0f};
    mtn_vec3_t right = {
        world_up.y * fwd.z - world_up.z * fwd.y,
        world_up.z * fwd.x - world_up.x * fwd.z,
        world_up.x * fwd.y - world_up.y * fwd.x
    };
    float rl = sqrtf(right.x * right.x + right.y * right.y + right.z * right.z);
    right.x /= rl; right.y /= rl; right.z /= rl;
    mtn_vec3_t up = {
        fwd.y * right.z - fwd.z * right.y,
        fwd.z * right.x - fwd.x * right.z,
        fwd.x * right.y - fwd.y * right.x
    };

    cam_frame_t c;
    c.eye = eye;
    c.right = right;
    c.up = up;
    c.fwd = fwd;
    c.focal = 540.0f;
    c.cx = (float)MOUNTAIN_WIDTH * 0.5f;
    c.cy = (float)MOUNTAIN_HEIGHT * 0.52f;
    c.z_near = 0.35f;
    c.z_far = 26.0f;
    return c;
}

typedef struct {
    float top_r, top_g, top_b;
    float mid_r, mid_g, mid_b;
    float bot_r, bot_g, bot_b;
    float halo_r, halo_g, halo_b;
    /* Continuous dual lights: BOTH Sun and Moon fade smoothly with ZERO snapping! */
    mtn_vec3_t sun_dir;
    mtn_vec3_t moon_dir;
    float sun_r, sun_g, sun_b;
    float moon_r, moon_g, moon_b;
    float cloud_r, cloud_g, cloud_b;
    float amb_r, amb_g, amb_b;
    float rim_r, rim_g, rim_b;
    float fog_r, fog_g, fog_b;
    float star_vis;
    float night_amt;
    float sun_elev;
    float sun_vis;
    float sun_offset, moon_offset;
    float moon_vis;
    float blood;
} atmo_t;

static void compute_atmosphere(const mountain_sim_t *sim, const cam_frame_t *cam, atmo_t *a)
{
    /* Celestial angle: 0.25 = dawn, 0.50 = noon, 0.75 = dusk, 0/1 = midnight */
    float ang = (sim->day_time - 0.25f) * (float)(2.0 * M_PI);
    float sun_elev = sinf(ang);
    float sun_horiz = cosf(ang);
    a->sun_elev = sun_elev;
    a->blood = sim->blood_moon;

    /* A world-fixed celestial arc. Moving the camera changes the view of
       the disk and reflections while a mountain's cast shadow stays put. */
    const mtn_vec3_t east = {-.852525f, 0, .522687f}, south = {.522687f, 0, .852525f};
    float horiz = .86f * sun_horiz;
    mtn_vec3_t sun = {east.x * horiz + south.x * .50f, sun_elev + .15f,
                      east.z * horiz + south.z * .50f};
    mtn_vec3_t moon = {-east.x * horiz + south.x * .50f, -sun_elev + .15f,
                       -east.z * horiz + south.z * .50f};
    a->sun_offset = 218.6f * (sun.x * cam->right.x + sun.z * cam->right.z);
    a->moon_offset = 218.6f * (moon.x * cam->right.x + moon.z * cam->right.z);
    float su = 1.0f / sqrtf(sun.x * sun.x + sun.y * sun.y + sun.z * sun.z);
    float mo = 1.0f / sqrtf(moon.x * moon.x + moon.y * moon.y + moon.z * moon.z);
    a->sun_dir = (mtn_vec3_t){sun.x * su, sun.y * su, sun.z * su};
    a->moon_dir = (mtn_vec3_t){moon.x * mo, moon.y * mo, moon.z * mo};

    /* Smooth C1-continuous twilight envelopes */
    float day_w = smoothstep(-0.18f, 0.24f, sun_elev);
    float night_w = 1.0f - day_w;
    float twi_w = smoothstep(-0.32f, 0.0f, sun_elev) * (1.0f - smoothstep(0.0f, 0.32f, sun_elev));
    a->night_amt = night_w;

    /* Smooth Sun & Moon visibility & light strength (ZERO snapping!) */
    float gloom = clampf(sim->rain_intensity * 0.65f + sim->fog_intensity * 0.24f, 0.0f, 0.80f);
    a->sun_vis = smoothstep(-0.14f, 0.16f, sun_elev) * (1.0f - sim->blood_moon) * (1.0f - smoothstep(0.35f, 0.72f, sim->rain_intensity));
    a->moon_vis = smoothstep(0.10f, -0.14f, sun_elev);

    float sun_str = smoothstep(-0.16f, 0.18f, sun_elev) * (1.0f - sim->blood_moon) * (1.0f - gloom * 0.44f);
    float moon_str = smoothstep(0.14f, -0.18f, sun_elev) * (1.0f - gloom * 0.34f);

    a->sun_r = lerpf(1.06f, 1.24f, twi_w) * sun_str;
    a->sun_g = lerpf(1.00f, 0.76f, twi_w) * sun_str;
    a->sun_b = lerpf(0.92f, 0.54f, twi_w) * sun_str;

    a->moon_r = lerpf(0.54f, 0.98f, sim->blood_moon) * moon_str;
    a->moon_g = lerpf(0.64f, 0.24f, sim->blood_moon) * moon_str;
    a->moon_b = lerpf(0.88f, 0.20f, sim->blood_moon) * moon_str;

    a->cloud_r = clampf(a->sun_r + a->moon_r + 0.32f, 0.26f, 1.15f);
    a->cloud_g = clampf(a->sun_g + a->moon_g + lerpf(0.34f, 0.14f, sim->blood_moon), 0.18f, 1.10f);
    a->cloud_b = clampf(a->sun_b + a->moon_b + lerpf(0.40f, 0.14f, sim->blood_moon), 0.18f, 1.15f);

    /* Cosmic sky palette */
    float tr = lerpf(6.0f,  26.0f, day_w) + 46.0f * twi_w;
    float tg = lerpf(10.0f, 68.0f, day_w) + 22.0f * twi_w;
    float tb = lerpf(24.0f, 138.0f, day_w) + 52.0f * twi_w;

    float mr = lerpf(14.0f, 68.0f, day_w) + 122.0f * twi_w;
    float mg = lerpf(20.0f, 128.0f, day_w) + 48.0f * twi_w;
    float mb = lerpf(44.0f, 194.0f, day_w) + 46.0f * twi_w;

    float br = lerpf(10.0f, 112.0f, day_w) + 148.0f * twi_w;
    float bg = lerpf(16.0f, 164.0f, day_w) + 54.0f * twi_w;
    float bb = lerpf(36.0f, 214.0f, day_w) + 18.0f * twi_w;

    if (sim->blood_moon > 0.005f) {
        float bm = sim->blood_moon;
        tr = lerpf(tr, 24.0f, bm); tg = lerpf(tg, 6.0f,  bm); tb = lerpf(tb, 16.0f, bm);
        mr = lerpf(mr, 52.0f, bm); mg = lerpf(mg, 12.0f, bm); mb = lerpf(mb, 24.0f, bm);
        br = lerpf(br, 36.0f, bm); bg = lerpf(bg, 10.0f, bm); bb = lerpf(bb, 18.0f, bm);
    }

    float keep = 1.0f - gloom;
    a->top_r = tr * keep + 16.0f * gloom;
    a->top_g = tg * keep + 20.0f * gloom;
    a->top_b = tb * keep + 34.0f * gloom;
    a->mid_r = mr * keep + 30.0f * gloom;
    a->mid_g = mg * keep + 38.0f * gloom;
    a->mid_b = mb * keep + 54.0f * gloom;
    a->bot_r = br * keep + 38.0f * gloom;
    a->bot_g = bg * keep + 46.0f * gloom;
    a->bot_b = bb * keep + 62.0f * gloom;

    if (sim->lightning > 0.01f) {
        float lf = sim->lightning * 110.0f;
        a->top_r += lf * 0.65f; a->top_g += lf * 0.78f; a->top_b += lf;
        a->mid_r += lf * 0.75f; a->mid_g += lf * 0.85f; a->mid_b += lf;
        a->bot_r += lf * 0.65f; a->bot_g += lf * 0.78f; a->bot_b += lf;
    }

    a->halo_r = lerpf(0.42f, 0.85f, twi_w);
    a->halo_g = lerpf(0.54f, 0.56f, twi_w);
    a->halo_b = lerpf(0.74f, 0.58f, twi_w);
    if (sim->blood_moon > 0.005f) {
        a->halo_r = lerpf(a->halo_r, 0.92f, sim->blood_moon);
        a->halo_g = lerpf(a->halo_g, 0.22f, sim->blood_moon);
        a->halo_b = lerpf(a->halo_b, 0.24f, sim->blood_moon);
    }

    a->amb_r = lerpf(0.42f, 0.22f, night_w) + twi_w * 0.10f + sim->lightning * 0.45f + sim->blood_moon * 0.14f;
    a->amb_g = lerpf(0.46f, 0.27f, night_w) + twi_w * 0.04f + sim->lightning * 0.50f;
    a->amb_b = lerpf(0.55f, 0.40f, night_w) + twi_w * 0.06f + sim->lightning * 0.65f;

    a->rim_r = lerpf(0.32f, 0.22f, night_w) + sim->blood_moon * 0.22f;
    a->rim_g = lerpf(0.40f, 0.32f, night_w);
    a->rim_b = lerpf(0.56f, 0.54f, night_w);

    a->fog_r = a->mid_r;
    a->fog_g = a->mid_g;
    a->fog_b = a->mid_b;
    a->star_vis = clampf((night_w * 0.95f + twi_w * 0.40f + sim->blood_moon * 0.8f + 0.10f)
                         * (1.0f - sim->rain_intensity * 0.75f), 0.0f, 1.0f);
}

/* =========================================================================
 * Hyper-Optimized Single-Pass Sky + Mirrored LUT Halo + Seamless Aurora
 * + Anti-Aliased Shadow-Free Crescent / Blood Moon!
 * ========================================================================= */
/* Each brush spans eight pixels, retaining the four-pixel RGB565 dither.
 * Solid sky rows usually need a single brush. Runs inside the halo are
 * coalesced too, so the display buffer is written once, with no PSRAM read. */
typedef struct {
    uint32_t even, odd;
} sky_brush_t;

/* Four dithered RGB565 pixels have separable channels. A small lookup
 * avoids recalculating four clamped colors for every eight-pixel sky span. */
enum { SKY_LEVELS = 260 };
typedef struct {
    sky_brush_t five[SKY_LEVELS], six[SKY_LEVELS];
} sky_dither_t;
static sky_dither_t sky_lut[4];
static void init_sky_brushes(void)
{
    for (unsigned y = 0; y < 4; ++y)
        for (unsigned v = 0; v < SKY_LEVELS; ++v) {
            uint16_t five[4], six[4];
            for (unsigned i = 0; i < 4; ++i) {
                int x = (int)v + k_bayer4[y][i], g = (int)v + (k_bayer4[y][i] >> 1);
                five[i] = (uint16_t)((x < 0 ? 0 : x > 255 ? 255 : x) >> 3);
                six[i] = (uint16_t)(((g < 0 ? 0 : g > 255 ? 255 : g) >> 2) << 5);
            }
            sky_lut[y].five[v] =
                (sky_brush_t){five[0] | (uint32_t)five[1] << 16, five[2] | (uint32_t)five[3] << 16};
            sky_lut[y].six[v] =
                (sky_brush_t){six[0] | (uint32_t)six[1] << 16, six[2] | (uint32_t)six[3] << 16};
        }
}
static inline sky_brush_t sky_brush(unsigned r, unsigned g, unsigned b, const sky_dither_t *d)
{
    sky_brush_t red = d->five[r < SKY_LEVELS ? r : SKY_LEVELS - 1],
                green = d->six[g < SKY_LEVELS ? g : SKY_LEVELS - 1],
                blue = d->five[b < SKY_LEVELS ? b : SKY_LEVELS - 1];
    return (sky_brush_t){(red.even << 11) | green.even | blue.even,
                         (red.odd << 11) | green.odd | blue.odd};
}

static void sky_span(uint16_t *row, unsigned groups, sky_brush_t brush)
{
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    if (((uintptr_t)row & 15U) == 0) {
        sky_vector_t color = {brush.even, brush.odd, brush.even, brush.odd};
        sky_vector_t *dst = (sky_vector_t *)row;
        for (unsigned i = 0; i < groups; ++i)
            dst[i] = color;
        return;
    }
#endif
    for (unsigned i = 0; i < groups; ++i, row += 8) {
        memcpy(row, &brush, sizeof(brush));
        memcpy(row + 4, &brush, sizeof(brush));
    }
}

/* The four two-pixel weights use the original sampled ribbon and Bayer matrix.
 * Quantize all eight RGB565 pixels in one store on the V1 AIE128. */
static inline void ribbon_group(uint16_t *dst, unsigned y, unsigned red, unsigned green,
                                unsigned blue, unsigned blue_gain, const uint8_t weights[4])
{
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    if (!((uintptr_t)dst & 15U)) {
        static const aie_vint16_t dither[4] = {{-4, 2, -2, 3, -4, 2, -2, 3},
                                               {0, -3, 4, -1, 0, -3, 4, -1},
                                               {-2, 3, -4, 2, -2, 3, -4, 2},
                                               {4, -1, 0, -3, 4, -1, 0, -3}};
        aie_vint16_t w = {weights[0], weights[0], weights[1], weights[1],
                          weights[2], weights[2], weights[3], weights[3]};
        aie_vint16_t d = dither[y & 3], zero = _aie_mfcpuh(0), cap = _aie_mfcpuh(255);
        aie_vint16_t r =
            _aie_addh(_aie_addh(_aie_mfcpuh(red), d), _aie_sraih(_aie_mulh(w, _aie_mfcpuh(24)), 8));
        aie_vint16_t g =
            _aie_addh(_aie_addh(_aie_mfcpuh(green), _aie_sraih(d, 1)), _aie_sraih(w, 1));
        aie_vint16_t b = _aie_addh(_aie_addh(_aie_mfcpuh(blue), d),
                                   _aie_sraih(_aie_mulh(w, _aie_mfcpuh(blue_gain)), 8));
        r = _aie_sllih(_aie_sraih(_aie_minsh(cap, _aie_maxsh(zero, r)), 3), 11);
        g = _aie_sllih(_aie_sraih(_aie_minsh(cap, _aie_maxsh(zero, g)), 2), 5);
        b = _aie_sraih(_aie_minsh(cap, _aie_maxsh(zero, b)), 3);
        _aie_savh((aie_vuint16_t)_aie_addh(_aie_addh(r, g), b), (aie_vint16_t *)dst, 0);
        return;
    }
#endif
    const sky_dither_t *d = sky_lut + (y & 3);
    for (unsigned pair = 0; pair < 4; ++pair) {
        unsigned w = weights[pair];
        sky_brush_t brush =
            sky_brush(red + ((24 * w) >> 8), green + (w >> 1), blue + ((blue_gain * w) >> 8), d);
        uint32_t two = (pair & 1) ? brush.odd : brush.even;
        memcpy(dst + 2 * pair, &two, sizeof(two));
    }
}

static void draw_sky_and_cosmos(uint16_t *pixels, uint32_t stride,
                                const mountain_sim_t *sim, const atmo_t *a)
{
    enum { GROUPS = MOUNTAIN_WIDTH / 8U };
    static uint8_t radial[HALO_RAD][GROUPS / 2];
    static uint8_t next_run[HALO_RAD][GROUPS / 2];
    static bool ready;
    static uint32_t falloff[60][60];
    if (!ready) {
        init_sky_brushes();
        for (unsigned h = 1; h < 60; ++h)
            for (unsigned d = 0; d <= h; ++d) {
                unsigned e = d * 256 / h;
                falloff[h][d] = e * e;
            }
        for (int y = 0; y < HALO_RAD; ++y)
            for (int i = 0; i < GROUPS / 2; ++i) {
                int x = 8 * i + 4;
                int v = HALO_RAD2 - y * y - x * x;
                radial[y][i] = v > 0 ? (uint8_t)(v * 255 / HALO_RAD2) : 0;
            }
        for (int y = 0; y < HALO_RAD; ++y)
            for (int i = GROUPS / 2 - 1; i >= 0; --i)
                next_run[y][i] = (uint8_t)(i + 1 < GROUPS / 2 && radial[y][i] == radial[y][i + 1]
                                               ? next_run[y][i + 1]
                                               : i + 1);
        ready = true;
    }

    uint8_t glow[256][3];
    float gain = 0.20f + 0.13f * (1.0f - a->night_amt) + 0.18f * sim->fog_intensity +
                 0.14f * sim->blood_moon;
    for (unsigned k = 0; k < 256; ++k) {
        float intensity = (float)(k * k) * (gain / 255.0f);
        glow[k][0] = (uint8_t)(intensity * a->halo_r);
        glow[k][1] = (uint8_t)(intensity * a->halo_g);
        glow[k][2] = (uint8_t)(intensity * a->halo_b);
    }
    bool aurora = sim->aurora > 0.03f;
    int crest[GROUPS + 1], height[GROUPS + 1], blue[GROUPS + 1];
    int16_t lane_h[GROUPS * 4], lane_c[GROUPS * 4];
    if (aurora) {
        float phase = (float)sim->frame * 0.025f;
        for (int i = 0; i <= GROUPS; ++i) {
            float x = (i * 8) * 0.014f;
            crest[i] = (int)(132 + 30 * sinf(x + phase) + 14 * cosf(2.1f * x - 0.7f * phase));
            height[i] = (int)(42 + 16 * sinf(1.7f * x + 1.3f * phase));
            blue[i] = (int)(108 * (0.7f + 0.3f * sinf(x + phase)));
        }
        for (int i = 0; i < GROUPS; ++i)
            for (int pair = 0; pair < 4; ++pair) {
                int u = 2 * pair + 1;
                lane_h[i * 4 + pair] = height[i] + (height[i + 1] - height[i]) * u / 8;
                lane_c[i * 4 + pair] = crest[i] + (crest[i + 1] - crest[i]) * u / 8;
            }
    }
    const unsigned aur_gain = (unsigned)(255 * sim->aurora);
    static uint8_t weights_by_distance[60][64];
    static unsigned cached_gain = UINT32_MAX;
    int lo_group[GROUPS], hi_group[GROUPS], ribbon_top = MOUNTAIN_HEIGHT, ribbon_bottom = 0;
    if (aurora) {
        if (cached_gain != aur_gain) {
            for (unsigned h = 26; h <= 58; ++h)
                for (unsigned d = 0; d < h; ++d)
                    weights_by_distance[h][d] = (uint8_t)((falloff[h][h - d] * aur_gain) >> 16);
            cached_gain = aur_gain;
        }
        for (unsigned i = 0; i < GROUPS; ++i) {
            int lo = crest[i] - height[i], hi = crest[i] + height[i];
            int l = crest[i + 1] - height[i + 1], r = crest[i + 1] + height[i + 1];
            lo_group[i] = lo < l ? lo : l;
            hi_group[i] = hi > r ? hi : r;
            if (lo_group[i] < ribbon_top)
                ribbon_top = lo_group[i];
            if (hi_group[i] > ribbon_bottom)
                ribbon_bottom = hi_group[i];
        }
    }
    for (unsigned y = 0; y < MOUNTAIN_HEIGHT; ++y) {
        float t = y < 480 ? (float)y / 480.0f : (float)(y - 480) / (MOUNTAIN_HEIGHT - 480);
        int r = (int)(y < 480 ? lerpf(a->top_r, a->mid_r, t) : lerpf(a->mid_r, a->bot_r, t));
        int g = (int)(y < 480 ? lerpf(a->top_g, a->mid_g, t) : lerpf(a->mid_g, a->bot_g, t));
        int b = (int)(y < 480 ? lerpf(a->top_b, a->mid_b, t) : lerpf(a->mid_b, a->bot_b, t));
        uint16_t *row = pixels + y * stride;
        const sky_dither_t *d = sky_lut + (y & 3U);
        int dy = abs((int)y - 448);
        bool ribbon =
            aurora && y >= 29 && y <= 237 && (int)y >= ribbon_top && (int)y <= ribbon_bottom;
        sky_brush_t base = sky_brush(r, g, b, d);
        if (dy >= HALO_RAD && !ribbon) {
            sky_span(row, GROUPS, base);
            continue;
        }

        /* Mirror the radially symmetric halo. A single color calculation
           serves both halves of the row and eight hardware lanes per half. */
        if (!ribbon) {
            for (unsigned i = 0; i < GROUPS / 2;) {
                unsigned k = radial[dy][i];
                unsigned stop = next_run[dy][i];
                sky_brush_t brush =
                    k ? sky_brush(r + glow[k][0], g + glow[k][1], b + glow[k][2], d) : base;
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
                if (!((uintptr_t)row & 15U)) {
                    sky_vector_t *center = (sky_vector_t *)row + GROUPS / 2;
                    sky_vector_t color = {brush.even, brush.odd, brush.even, brush.odd};
                    do {
                        center[i] = center[-1 - (int)i] = color;
                    } while (++i < stop);
                    continue;
                }
#endif
                sky_span(row + (GROUPS / 2 + i) * 8, stop - i, brush);
                sky_span(row + (GROUPS / 2 - stop) * 8, stop - i, brush);
                i = stop;
            }
            continue;
        }
        for (int i = 0; i < GROUPS; ++i) {
            int j = i >= GROUPS / 2 ? i - GROUPS / 2 : GROUPS / 2 - 1 - i;
            int k = dy < HALO_RAD ? radial[dy][j] : 0;
            if ((int)y < lo_group[i] || (int)y > hi_group[i]) {
                unsigned first = (unsigned)i;
                if (!k && dy >= HALO_RAD) {
                    while (i + 1 < GROUPS && ((int)y < lo_group[i + 1] || (int)y > hi_group[i + 1]))
                        ++i;
                }
                sky_span(row + 8 * first, (unsigned)i + 1 - first,
                         k ? sky_brush(r + glow[k][0], g + glow[k][1], b + glow[k][2], d) : base);
                continue;
            }
            uint8_t weight[4];
            for (unsigned pair = 0; pair < 4; ++pair) {
                unsigned h = (unsigned)lane_h[i * 4 + pair];
                unsigned dist = (unsigned)abs((int)y - lane_c[i * 4 + pair]);
                weight[pair] = dist < h ? weights_by_distance[h][dist] : 0;
            }
            ribbon_group(row + 8 * i, y, r + glow[k][0], g + glow[k][1], b + glow[k][2], blue[i],
                         weight);
        }
    }
    /* Twinkling Starfield with horizontal orbit parallax */
    if (a->star_vis > 0.05f) {
        int shift = (int)(sim->cam.yaw * 150.0f);
        for (uint32_t i = 0; i < MTN_MAX_STARS; ++i) {
            const mtn_star_t *st = &sim->stars[i];
            int sx = (st->x - shift) % (int)(MOUNTAIN_WIDTH * 2U);
            if (sx < 0) sx += (int)(MOUNTAIN_WIDTH * 2U);
            if ((unsigned)sx >= MOUNTAIN_WIDTH) continue;
            int sy = st->y;
            float tw = 0.65f + 0.35f * sinf((float)sim->frame * 0.06f + (float)st->phase * 0.1f);
            float br = (float)st->bright * a->star_vis * tw;
            int cr = (int)br, cg = (int)br, cb = (int)br;
            if (st->tint == 1U) { cr = (int)(br * 1.0f); cg = (int)(br * 0.88f); cb = (int)(br * 0.72f); }
            else if (st->tint == 2U) { cr = (int)(br * 0.75f); cg = (int)(br * 0.88f); cb = (int)(br * 1.05f); }
            uint16_t *dst = &pixels[(size_t)sy * stride + (unsigned)sx];
            *dst = add565(*dst, cr, cg, cb);
            if (st->bright > 215U && sx + 1 < (int)MOUNTAIN_WIDTH && sy + 1 < (int)MOUNTAIN_HEIGHT) {
                pixels[(size_t)sy * stride + (unsigned)(sx + 1)] = add565(pixels[(size_t)sy * stride + (unsigned)(sx + 1)], cr >> 1, cg >> 1, cb >> 1);
                pixels[(size_t)(sy + 1) * stride + (unsigned)sx] = add565(pixels[(size_t)(sy + 1) * stride + (unsigned)sx], cr >> 1, cg >> 1, cb >> 1);
            }
        }
    }

    /* Shooting stars with multi-segment fading tails */
    for (uint32_t i = 0; i < MTN_MAX_METEORS; ++i) {
        const mtn_meteor_t *m = &sim->meteors[i];
        if (!m->active) continue;
        float env = clampf(m->life / (m->max_life + 0.01f), 0.0f, 1.0f);
        int x2 = (int)m->x, y2 = (int)m->y;
        int x1 = (int)(m->x - m->vx * 0.05f), y1 = (int)(m->y - m->vy * 0.05f);
        int x0 = (int)(m->x - m->vx * 0.11f), y0 = (int)(m->y - m->vy * 0.11f);
        draw_line_2d(pixels, stride, x0, y0, x1, y1, rgb565(190, 210, 255), (unsigned)(14.0f * env), 1);
        draw_line_2d(pixels, stride, x1, y1, x2, y2, rgb565(250, 252, 255), (unsigned)(28.0f * env), 2);
    }

    /* Smoothly fading Sun disk (zero sqrtf in glow ring!) */
    float sun_ang = (sim->day_time - 0.25f) * (float)(2.0 * M_PI);
    if (a->sun_vis > 0.02f) {
        float sun_sx = (float)MOUNTAIN_WIDTH * 0.5f + a->sun_offset;
        float sun_sy = 375.0f - sinf(sun_ang) * 265.0f;
        int cx = (int)sun_sx, cy = (int)sun_sy;
        const float rad = 22.0f;
        const int rad_in2 = 21 * 21, rad_out2 = 23 * 23;
        const int bound = 48, bound2 = bound * bound;
        static float glow_profile[48 * 48], edge_profile[23 * 23 + 1];
        static bool sun_ready;
        if (!sun_ready) {
            const float inv_b2 = 1.0f / (float)bound2;
            for (int d2 = 0; d2 < bound2; ++d2) {
                float g = 1.0f - (float)d2 * inv_b2;
                glow_profile[d2] = g * g * g * 105.0f;
            }
            for (int d2 = rad_in2 + 1; d2 <= rad_out2; ++d2)
                edge_profile[d2] = smoothstep(rad + 1.0f, rad - 1.0f, sqrtf((float)d2));
            sun_ready = true;
        }
        const uint16_t scol = rgb565(255, 248, 214);
        const unsigned full_a = (unsigned)(a->sun_vis * 32.0f + 0.5f);
        for (int dy = -bound; dy <= bound; ++dy) {
            int py = cy + dy;
            if ((unsigned)py >= MOUNTAIN_HEIGHT) continue;
            int dy2 = dy * dy;
            for (int dx = -bound; dx <= bound; ++dx) {
                int px = cx + dx;
                if ((unsigned)px >= MOUNTAIN_WIDTH) continue;
                int d2 = dx * dx + dy2;
                if (d2 >= bound2) continue;
                uint16_t *dst = &pixels[(size_t)py * stride + (unsigned)px];
                int glow = (int)(glow_profile[d2] * a->sun_vis);
                if (glow > 0) *dst = add565(*dst, glow, (glow * 3) >> 2, glow >> 2);
                if (d2 <= rad_in2) {
                    *dst = blend565(*dst, scol, full_a);
                } else if (d2 <= rad_out2) {
                    float disk = edge_profile[d2] * a->sun_vis;
                    if (disk > 0.02f) *dst = blend565(*dst, scol, (unsigned)(disk * 32.0f + 0.5f));
                }
            }
        }
    }

    /* Anti-Aliased, Shadow-Disk-Free Crescent Moon <-> Continuous Blood Moon (zero glow sqrtf!) */
    if (a->moon_vis > 0.02f) {
        float moon_sx = (float)MOUNTAIN_WIDTH * 0.5f + a->moon_offset;
        float moon_sy = 375.0f + sinf(sun_ang) * 265.0f;
        int cx = (int)moon_sx, cy = (int)moon_sy;
        float bm = a->blood;
        float rad = lerpf(16.0f, 23.0f, bm);
        int bound = (int)(rad * 2.35f);
        int bound2 = bound * bound;
        float inv_b2 = 1.0f / (float)bound2;
        float disk_lim2 = (rad + 1.2f) * (rad + 1.2f);
        uint16_t mcol = rgb565(
            (int)lerpf(236.0f, 238.0f, bm),
            (int)lerpf(244.0f,  58.0f, bm),
            (int)lerpf(255.0f,  48.0f, bm)
        );
        float cut_dx = lerpf(6.8f, 46.0f, bm);
        float cut_dy = lerpf(-3.2f, -18.0f, bm);
        float cut_r  = rad - 1.6f;
        bool has_cut = (bm < 0.90f);
        float gr_k = lerpf(32.0f, 108.0f, bm) * a->moon_vis;
        float gg_k = lerpf(42.0f,  16.0f, bm) * a->moon_vis;
        float gb_k = lerpf(62.0f,  18.0f, bm) * a->moon_vis;

        enum { MOON_SIDE = 37 };
        static float clear_edge[MOON_SIDE][MOON_SIDE], clear_glow[38 * 38];
        static bool clear_ready;
        if (bm == 0 && !clear_ready) {
            for (int d = 0; d < bound2; ++d) {
                float glow = 1.f - (float)d * inv_b2;
                clear_glow[d] = glow * glow * glow;
            }
            for (int yy = -18; yy <= 18; ++yy)
                for (int xx = -18; xx <= 18; ++xx) {
                    float outer = smoothstep(rad + 1, rad - .8f, sqrtf((float)(xx * xx + yy * yy)));
                    float u = xx - cut_dx, v = yy - cut_dy;
                    clear_edge[yy + 18][xx + 18] =
                        outer * smoothstep(cut_r - 1, cut_r + 1, sqrtf(u * u + v * v));
                }
            clear_ready = true;
        }
        for (int dy = -bound; dy <= bound; ++dy) {
            int py = cy + dy;
            if ((unsigned)py >= MOUNTAIN_HEIGHT) continue;
            int dy2 = dy * dy;
            for (int dx = -bound; dx <= bound; ++dx) {
                int px = cx + dx;
                if ((unsigned)px >= MOUNTAIN_WIDTH) continue;
                int d2 = dx * dx + dy2;
                if (d2 >= bound2) continue;
                uint16_t *dst = &pixels[(size_t)py * stride + (unsigned)px];

                /* Smooth continuous radial glow across ALL pixels including behind crescent (ZERO dark circle!) */
                float g = 1.0f - (float)d2 * inv_b2;
                float g3 = bm == 0 ? clear_glow[d2] : g * g * g;
                int gr = (int)(g3 * gr_k);
                int gg = (int)(g3 * gg_k);
                int gb = (int)(g3 * gb_k);
                if (gr | gg | gb) *dst = add565(*dst, gr, gg, gb);

                /* Anti-aliased lit crescent / full moon surface */
                if ((float)d2 <= disk_lim2) {
                    float shape;
                    if (bm == 0)
                        shape = clear_edge[dy + 18][dx + 18];
                    else {
                        float d = sqrtf((float)d2);
                        float outer = smoothstep(rad + 1.0f, rad - 0.8f, d);
                        float cres = 1.0f;
                        if (has_cut) {
                            float cdx = (float)dx - cut_dx;
                            float cdy = (float)dy - cut_dy;
                            cres = smoothstep(cut_r - 1.0f, cut_r + 1.0f,
                                              sqrtf(cdx * cdx + cdy * cdy));
                        }
                        shape = outer * cres;
                    }
                    float alpha = shape * a->moon_vis;
                    if (alpha > 0.02f) {
                        *dst = blend565(*dst, mcol, (unsigned)(alpha * 32.0f + 0.5f));
                    }
                }
            }
        }
    }
}

/* =========================================================================
 * Fast 3D Projection (Zero lrintf() Overhead) & Dual-Light Flat Shading
 * ========================================================================= */
static inline bool project_point(const cam_frame_t *c, mtn_vec3_t p,
                                 int32_t *ox, int32_t *oy, uint16_t *oz, float *ovz)
{
    float rx = p.x - c->eye.x;
    float ry = p.y - c->eye.y;
    float rz = p.z - c->eye.z;
    float vz = rx * c->fwd.x + ry * c->fwd.y + rz * c->fwd.z;
    if (vz < c->z_near || vz > c->z_far) return false;
    float vx = rx * c->right.x + ry * c->right.y + rz * c->right.z;
    float vy = rx * c->up.x    + ry * c->up.y    + rz * c->up.z;
    float inv_z = c->focal / vz;
    float sx = c->cx + vx * inv_z;
    float sy = c->cy - vy * inv_z;
    if (sx < -2000.0f || sx > 2480.0f || sy < -2000.0f || sy > 2854.0f) return false;
    /* Single-instruction RISC-V FPU cast instead of libm lrintf() call! */
    *ox = (int32_t)(sx * 16.0f);
    *oy = (int32_t)(sy * 16.0f);
    float zn = (1.0f - inv_z * (0.35f / 540.0f)) * (65534.0f * 26.0f / (26.0f - 0.35f));
    *oz = (uint16_t)(zn < 0.0f ? 0 : (zn > 65534.0f ? 65534 : (int)zn));
    if (ovz) *ovz = vz;
    return true;
}

typedef struct {
    cam_frame_t cam;
    atmo_t atmo;
    float fog_intensity;
    const mtn_surface_light_t *ray_map;
    float model_ambient, model_direct;
    int32_t top_q4, bottom_q4;
    uint32_t nv;
    uint32_t nt;
} batch_ctx_t;

/* Continuous Dual-Light Shading (Sun + Moon simultaneously -> buttery twilight transitions!) */
static inline uint16_t shade_face(const batch_ctx_t *ctx, uint8_t br, uint8_t bg, uint8_t bb,
                                  mtn_vec3_t n, float vz, float ao, float direct, uint8_t emissive)
{
    if (emissive) {
        return rgb565(br, bg, bb);
    }
    const atmo_t *a = &ctx->atmo;

    float ds = 0, dm = 0;
    if (a->sun_r > 0) {
        float dot = n.x * a->sun_dir.x + n.y * a->sun_dir.y + n.z * a->sun_dir.z;
        ds = clampf(dot * .72f + .28f, 0, 1);
        ds = (ds * ds * .55f + (dot > 0 ? dot * .55f : 0)) * direct;
    }
    if (a->moon_r > 0) {
        float dot = n.x * a->moon_dir.x + n.y * a->moon_dir.y + n.z * a->moon_dir.z;
        dm = clampf(dot * .72f + .28f, 0, 1);
        dm = (dm * dm * .55f + (dot > 0 ? dot * .55f : 0)) * direct;
    }
    float hemi = 0.5f + 0.5f * n.y;
    float hemi_sky = 0.50f + 0.55f * hemi;
    float hemi_rim = (1.0f - hemi) * 0.45f;

    float lr = (a->amb_r * hemi_sky + (a->sun_r * ds + a->moon_r * dm) * 0.92f + a->rim_r * hemi_rim) * ao;
    float lg = (a->amb_g * hemi_sky + (a->sun_g * ds + a->moon_g * dm) * 0.92f + a->rim_g * hemi_rim) * ao;
    float lb = (a->amb_b * hemi_sky + (a->sun_b * ds + a->moon_b * dm) * 0.92f + a->rim_b * hemi_rim * 1.2f) * ao;

    float fr = (float)br * lr;
    float fg = (float)bg * lg;
    float fb = (float)bb * lb;

    float fog = clampf((vz - 5.8f) * 0.030f + ctx->fog_intensity * 0.34f, 0.0f, 0.62f);
    fr = lerpf(fr, a->fog_r, fog);
    fg = lerpf(fg, a->fog_g, fog);
    fb = lerpf(fb, a->fog_b, fog);
    return rgb565((int)fr, (int)fg, (int)fb);
}

enum { Z_TILE = 8, Z_COLS = (MOUNTAIN_WIDTH + 7) / 8, Z_ROWS = (MOUNTAIN_HEIGHT + 7) / 8 };
static struct {
    uint16_t stamp, farthest;
} z_tiles[Z_ROWS][Z_COLS];
static uint16_t z_stamp;
static unsigned farthest_terrain(unsigned tx, unsigned ty)
{
    if (z_tiles[ty][tx].stamp == z_stamp)
        return z_tiles[ty][tx].farthest;
    unsigned x = tx * 8, y = ty * 8, far = 0;
    unsigned rows = MOUNTAIN_HEIGHT - y < 8 ? MOUNTAIN_HEIGHT - y : 8;
    const uint16_t *p = s_depth + y * MOUNTAIN_WIDTH + x;
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    aie_vuint16_t maximum = (aie_vuint16_t)_aie_lavh((aie_vint16_t *)p, 0);
    for (unsigned j = 1; j < rows; ++j)
        maximum = _aie_maxuh(maximum,
                             (aie_vuint16_t)_aie_lavh((aie_vint16_t *)(p + j * MOUNTAIN_WIDTH), 0));
    _Alignas(16) uint16_t lanes[8];
    _aie_savh(maximum, (aie_vint16_t *)lanes, 0);
    for (unsigned i = 0; i < 8; ++i)
        if (lanes[i] > far)
            far = lanes[i];
#else
    for (unsigned j = 0; j < rows; ++j)
        for (unsigned i = 0; i < 8; ++i)
            if (p[j * MOUNTAIN_WIDTH + i] > far)
                far = p[j * MOUNTAIN_WIDTH + i];
#endif
    z_tiles[ty][tx].stamp = z_stamp;
    z_tiles[ty][tx].farthest = (uint16_t)far;
    return far;
}
static bool terrain_covers_face(int xmin, int xmax, int ymin, int ymax, unsigned near)
{
    if (near <= 2 || xmin < 0 || ymin < 0 || xmax >= (int)MOUNTAIN_WIDTH * 16 ||
        ymax >= (int)MOUNTAIN_HEIGHT * 16)
        return false;
    int x = (xmin + xmax) >> 5, y = (ymin + ymax) >> 5;
    near -= 2;
    if (s_depth[y * MOUNTAIN_WIDTH + x] >= near)
        return false;
    unsigned l = (unsigned)xmin >> 7, r = (unsigned)xmax >> 7, t = (unsigned)ymin >> 7,
             b = (unsigned)ymax >> 7;
    for (unsigned ty = t; ty <= b; ++ty)
        for (unsigned tx = l; tx <= r; ++tx)
            if (farthest_terrain(tx, ty) >= near)
                return false;
    return true;
}

static inline bool visible_model_face(batch_ctx_t *ctx, int x0, int y0, int x1, int y1, int x2,
                                      int y2, uint8_t flags, unsigned z0, unsigned z1, unsigned z2)
{
    int64_t area = (int64_t)(x1 - x0) * (int64_t)(y2 - y0) - (int64_t)(y1 - y0) * (int64_t)(x2 - x0);
    if (area == 0 || (area < 0 && (flags & MTN_CLOSED_FACE)))
        return false;

    int32_t xmin = x0 < x1 ? x0 : x1, xmax = x0 > x1 ? x0 : x1, ymin = y0 < y1 ? y0 : y1,
            ymax = y0 > y1 ? y0 : y1;
    if (x2 < xmin)
        xmin = x2;
    if (x2 > xmax)
        xmax = x2;
    if (y2 < ymin)
        ymin = y2;
    if (y2 > ymax)
        ymax = y2;
    /* If no LCD pixel centre lies inside either axis, rasterization cannot
       contribute a sample. Skip normal calculation and batch traffic. */
    if ((((xmin + 7) & ~15) + 8) > xmax || (((ymin + 7) & ~15) + 8) > ymax || xmax < 8 ||
        ymax < 8 || xmin >= (int)MOUNTAIN_WIDTH * 16 || ymin >= (int)MOUNTAIN_HEIGHT * 16)
        return false;
    unsigned near = z0 < z1 ? z0 : z1;
    if (z2 < near)
        near = z2;
    if (terrain_covers_face(xmin, xmax, ymin, ymax, near))
        return false;
    if (ymin < ctx->top_q4)
        ctx->top_q4 = ymin;
    if (ymax > ctx->bottom_q4)
        ctx->bottom_q4 = ymax;
    return true;
}

/* Adjacent faces of boxes, crowns and cloud puffs use the same world vertices.
 * Cache projections within this camera frame, including vertices clipped by it. */
typedef struct {
    mtn_vec3_t point;
    uint32_t stamp;
    int32_t x, y;
    float vz;
    uint16_t depth, index;
    bool visible;
} model_projection_t;
static model_projection_t model_projection[128];
static uint32_t projection_stamp;

static bool project_model_vertex(const cam_frame_t *cam, mtn_vec3_t p, int32_t *x, int32_t *y,
                                 uint16_t *z, float *vz, model_projection_t **entry)
{
    uint32_t bits[3];
    memcpy(bits, &p, sizeof(bits));
    uint32_t h = bits[0] ^ (bits[1] >> 4) ^ (bits[2] << 3);
    model_projection_t *e = model_projection + ((h ^ (h >> 9) ^ (h >> 17)) & 127U);
    if (e->stamp != projection_stamp || memcmp(&e->point, &p, sizeof(p))) {
        e->index = UINT16_MAX;
        e->point = p;
        e->stamp = projection_stamp;
        e->visible = project_point(cam, p, &e->x, &e->y, &e->depth, &e->vz);
    }
    *entry = e;
    if (!e->visible)
        return false;
    *x = e->x;
    *y = e->y;
    *z = e->depth;
    *vz = e->vz;
    return true;
}

static uint16_t submit_model_vertex(batch_ctx_t *ctx, model_projection_t *entry, int x, int y,
                                    uint16_t z)
{
    bool matches = entry->visible && entry->x == x && entry->y == y && entry->depth == z;
    if (matches && entry->index != UINT16_MAX)
        return entry->index;
    uint16_t index = (uint16_t)ctx->nv++;
    s_verts[index] = (graphics3d_vertex_t){x, y, z, 0, 0, 255U, 0U};
    if (matches)
        entry->index = index;
    return index;
}

static void emit_model_tri(void *vctx, const mtn_tri3d_t *t)
{
    batch_ctx_t *ctx = (batch_ctx_t *)vctx;
    if (ctx->nv + 3U > MAX_BATCH_VERTS || ctx->nt + 1U > MAX_BATCH_TRIS)
        return;

    int32_t x0, y0, x1, y1, x2, y2;
    uint16_t z0, z1, z2;
    float vz0, vz1, vz2;
    model_projection_t *entry[3];
    if (!project_model_vertex(&ctx->cam, t->a, &x0, &y0, &z0, &vz0, &entry[0]) ||
        !project_model_vertex(&ctx->cam, t->b, &x1, &y1, &z1, &vz1, &entry[1]) ||
        !project_model_vertex(&ctx->cam, t->c, &x2, &y2, &z2, &vz2, &entry[2])) {
        return;
    }

    if (!visible_model_face(ctx, x0, y0, x1, y1, x2, y2, t->flags, z0, z1, z2))
        return;
    mtn_vec3_t e1 = {t->b.x - t->a.x, t->b.y - t->a.y, t->b.z - t->a.z};
    mtn_vec3_t e2 = {t->c.x - t->a.x, t->c.y - t->a.y, t->c.z - t->a.z};
    mtn_vec3_t n = {
        e1.y * e2.z - e1.z * e2.y,
        e1.z * e2.x - e1.x * e2.z,
        e1.x * e2.y - e1.y * e2.x
    };
    float nl2 = n.x * n.x + n.y * n.y + n.z * n.z;
    if (nl2 < 1e-12f) return;
    float inv_nl = 1.0f / sqrtf(nl2);
    n.x *= inv_nl; n.y *= inv_nl; n.z *= inv_nl;

    uint16_t col = shade_face(ctx, t->r, t->g, t->b_col, n, (vz0 + vz1 + vz2) * (1.0f / 3.0f),
                              ctx->model_ambient, ctx->model_direct, t->flags & MTN_EMISSIVE);
    uint16_t ia = submit_model_vertex(ctx, entry[0], x0, y0, z0);
    uint16_t ib = submit_model_vertex(ctx, entry[1], x1, y1, z1);
    uint16_t ic = submit_model_vertex(ctx, entry[2], x2, y2, z2);
    s_tris[ctx->nt++] = (graphics3d_indexed_triangle_t){
        .vertex = {ia, ib, ic}, .texture_index = GRAPHICS3D_INDEXED_SOLID, .color = col};
}

/* Landed rigid props have fixed world vertices and normals. Keep meshes per
 * occupied slot. Animated models, newly dropped objects, and a model exceeding
 * this cache's capacity always use the full procedural renderer. */
static bool terrain_hides(const cam_frame_t *cam, mtn_vec3_t center, float radius);

enum { PROP_VERTS = 224, PROP_FACES = 224 };
typedef struct {
    uint8_t v[3], r, g, b, flags;
    mtn_vec3_t normal;
} prop_face_t;
typedef struct {
    mtn_artefact_t pose;
    uint8_t night;
    bool initialized, overflow;
    uint16_t nv, nt;
    mtn_vec3_t bound_center;
    float bound_radius;
    mtn_vec3_t vertices[PROP_VERTS];
    prop_face_t faces[PROP_FACES];
} prop_mesh_t;
static prop_mesh_t prop_meshes[MTN_MAX_ARTEFACTS];

static void collect_prop_face(void *opaque, const mtn_tri3d_t *t)
{
    prop_mesh_t *mesh = opaque;
    if (mesh->overflow)
        return;
    if (mesh->nt == PROP_FACES) {
        mesh->overflow = true;
        return;
    }
    mtn_vec3_t e1 = {t->b.x - t->a.x, t->b.y - t->a.y, t->b.z - t->a.z};
    mtn_vec3_t e2 = {t->c.x - t->a.x, t->c.y - t->a.y, t->c.z - t->a.z};
    mtn_vec3_t n = {e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z,
                    e1.x * e2.y - e1.y * e2.x};
    float len = n.x * n.x + n.y * n.y + n.z * n.z;
    if (len < 1e-12f)
        return;
    float inv = 1.0f / sqrtf(len);
    prop_face_t *f = mesh->faces + mesh->nt;
    *f = (prop_face_t){.r = t->r,
                       .g = t->g,
                       .b = t->b_col,
                       .flags = t->flags,
                       .normal = {n.x * inv, n.y * inv, n.z * inv}};
    const mtn_vec3_t points[3] = {t->a, t->b, t->c};
    for (unsigned i = 0; i < 3; ++i) {
        unsigned j = 0;
        for (; j < mesh->nv; ++j) {
            const mtn_vec3_t *p = mesh->vertices + j;
            if (p->x == points[i].x && p->y == points[i].y && p->z == points[i].z)
                break;
        }
        if (j == PROP_VERTS) {
            mesh->overflow = true;
            return;
        }
        if (j == mesh->nv)
            mesh->vertices[mesh->nv++] = points[i];
        f->v[i] = (uint8_t)j;
    }
    ++mesh->nt;
}

static bool draw_rigid_prop(batch_ctx_t *ctx, unsigned slot, const mtn_artefact_t *a, float time_s)
{
    if (a->falling)
        return false;
    switch (a->kind) {
    case MTN_ART_CAR:
    case MTN_ART_PIANO:
    case MTN_ART_CABIN:
    case MTN_ART_TEACUP:
    case MTN_ART_ROCKET:
    case MTN_ART_CHAIR:
    case MTN_ART_TV:
    case MTN_ART_TENT:
    case MTN_ART_SNOWMAN:
        break;
    default:
        return false;
    }
    prop_mesh_t *m = prop_meshes + slot;
    const float night = ctx->atmo.night_amt;
    unsigned key = (night > .25f) + (night > .28f) + (night > .30f);
    if (!m->initialized || m->night != key || memcmp(&m->pose, a, sizeof(*a))) {
        m->pose = *a;
        m->night = key;
        m->initialized = true;
        m->overflow = false;
        m->nv = m->nt = 0;
        mountain_model_artefact(a, time_s, night, collect_prop_face, m);
        if (!m->overflow) {
            m->bound_center = (mtn_vec3_t){a->x, a->y, a->z};
            m->bound_radius = 0.0f;
            if (m->nv) {
                mtn_vec3_t lo = m->vertices[0], hi = lo;
                for (unsigned i = 1; i < m->nv; ++i) {
                    const mtn_vec3_t *p = m->vertices + i;
                    if (p->x < lo.x)
                        lo.x = p->x;
                    if (p->x > hi.x)
                        hi.x = p->x;
                    if (p->y < lo.y)
                        lo.y = p->y;
                    if (p->y > hi.y)
                        hi.y = p->y;
                    if (p->z < lo.z)
                        lo.z = p->z;
                    if (p->z > hi.z)
                        hi.z = p->z;
                }
                m->bound_center =
                    (mtn_vec3_t){(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
                float r2 = 0.0f;
                for (unsigned i = 0; i < m->nv; ++i) {
                    float ex = m->vertices[i].x - m->bound_center.x;
                    float ey = m->vertices[i].y - m->bound_center.y;
                    float ez = m->vertices[i].z - m->bound_center.z;
                    float d2 = ex * ex + ey * ey + ez * ez;
                    if (d2 > r2)
                        r2 = d2;
                }
                m->bound_radius = sqrtf(r2) + 0.001f;
            }
        }
    }
    if (m->overflow || ctx->nv + m->nv > MAX_BATCH_VERTS || ctx->nt + m->nt > MAX_BATCH_TRIS)
        return false;
    if (m->nv && terrain_hides(&ctx->cam, m->bound_center, m->bound_radius))
        return true;
    unsigned base = ctx->nv;
    float vz[PROP_VERTS];
    for (unsigned i = 0; i < m->nv; ++i) {
        int32_t x, y;
        uint16_t z;
        if (!project_point(&ctx->cam, m->vertices[i], &x, &y, &z, &vz[i])) {
            x = y = 0;
            z = GRAPHICS3D_DEPTH_FAR;
            vz[i] = 0;
        }
        s_verts[ctx->nv++] = (graphics3d_vertex_t){x, y, z, 0, 0, 255U, 0U};
    }
    for (unsigned i = 0; i < m->nt; ++i) {
        const prop_face_t *f = m->faces + i;
        unsigned ia = f->v[0], ib = f->v[1], ic = f->v[2];
        graphics3d_vertex_t *v = s_verts + base;
        if (v[ia].z == GRAPHICS3D_DEPTH_FAR || v[ib].z == GRAPHICS3D_DEPTH_FAR ||
            v[ic].z == GRAPHICS3D_DEPTH_FAR ||
            !visible_model_face(ctx, v[ia].x, v[ia].y, v[ib].x, v[ib].y, v[ic].x, v[ic].y, f->flags,
                                v[ia].z, v[ib].z, v[ic].z))
            continue;
        uint16_t col =
            shade_face(ctx, f->r, f->g, f->b, f->normal, (vz[ia] + vz[ib] + vz[ic]) * (1.0f / 3.0f),
                       ctx->model_ambient, ctx->model_direct, f->flags & MTN_EMISSIVE);
        s_tris[ctx->nt++] =
            (graphics3d_indexed_triangle_t){.vertex = {base + ia, base + ib, base + ic},
                                            .texture_index = GRAPHICS3D_INDEXED_SOLID,
                                            .color = col};
    }
    return true;
}

/* Reject a complete bounding sphere only if the current terrain depth is
 * in front of its nearest possible point at every covered pixel. Include
 * the perspective displacement of off-axis sphere centres in the bound. */
static bool terrain_hides(const cam_frame_t *cam, mtn_vec3_t center, float radius)
{
    int32_t sx, sy;
    uint16_t center_depth;
    float vz;
    if (!project_point(cam, center, &sx, &sy, &center_depth, &vz) || vz - radius <= cam->z_near)
        return false;
    int cx = sx >> 4, cy = sy >> 4;
    float off = fmaxf(fabsf(cx - cam->cx), fabsf(cy - cam->cy));
    int extent = (int)ceilf(radius * (cam->focal + off) / (vz - radius)) + 2;
    int l = cx - extent, r = cx + extent, t = cy - extent, b = cy + extent;
    if (r < 0 || b < 0 || l >= (int)MOUNTAIN_WIDTH || t >= (int)MOUNTAIN_HEIGHT)
        return true;
    if (l < 0 || t < 0 || r >= (int)MOUNTAIN_WIDTH || b >= (int)MOUNTAIN_HEIGHT)
        return false;
    int near = (int)((1.0f - cam->z_near / (vz - radius)) *
                     (65534.0f * cam->z_far / (cam->z_far - cam->z_near))) -
               2;
    if (s_depth[cy * MOUNTAIN_WIDTH + cx] >= near || s_depth[t * MOUNTAIN_WIDTH + l] >= near ||
        s_depth[t * MOUNTAIN_WIDTH + r] >= near || s_depth[b * MOUNTAIN_WIDTH + l] >= near ||
        s_depth[b * MOUNTAIN_WIDTH + r] >= near)
        return false;
    for (int ty = t / 8; ty <= b / 8; ++ty) {
        for (int tx = l / 8; tx <= r / 8; ++tx) {
            if ((int)farthest_terrain(tx, ty) < near)
                continue;
            int top = ty * 8 > t ? ty * 8 : t, bottom = ty * 8 + 7 < b ? ty * 8 + 7 : b;
            int left = tx * 8 > l ? tx * 8 : l, right = tx * 8 + 7 < r ? tx * 8 + 7 : r;
            for (int y = top; y <= bottom; ++y)
                for (int x = left; x <= right; ++x)
                    if (s_depth[y * MOUNTAIN_WIDTH + x] >= near)
                        return false;
        }
    }
    return true;
}
enum { GROUND_TONES = 64 };
static uint16_t ground_colors[GROUND_TONES * GROUND_TONES];
static const graphics3d_texture_t ground_material = {
    ground_colors, GROUND_TONES * GROUND_TONES, GROUND_TONES, GROUND_TONES, GROUND_TONES
};

/* Prefix counts of texels that differ from a left or upper neighbour. A zero
 * rectangle certifies that every possible sample in it has the same RGB565. */
enum { GROUND_ROWS = 1, GROUND_COLUMNS = GROUND_ROWS + GROUND_TONES,
       GROUND_TEXTURES = GROUND_COLUMNS + GROUND_TONES };
static graphics3d_texture_t ground_textures[GROUND_TEXTURES];
typedef uint16_t ground_prefix_t[GROUND_TONES + 1][GROUND_TONES + 1];
static ground_prefix_t ground_u_edges, ground_v_edges;


static void index_ground_colors(void)
{
    ground_textures[0] = ground_material;
    for (unsigned y = 0; y < GROUND_TONES; ++y) {
        ground_textures[GROUND_ROWS + y] = (graphics3d_texture_t){
            ground_colors + y * GROUND_TONES, GROUND_TONES, GROUND_TONES, 1, GROUND_TONES
        };
        ground_textures[GROUND_COLUMNS + y] = (graphics3d_texture_t){
            ground_colors + y, GROUND_TONES * GROUND_TONES - y, 1, GROUND_TONES, GROUND_TONES
        };
        unsigned u_edges = 0, v_edges = 0;
        for (unsigned x = 0; x < GROUND_TONES; ++x) {
            const uint16_t *p = ground_colors + y * GROUND_TONES + x;
            u_edges += x && *p != p[-1];
            v_edges += y && *p != p[-GROUND_TONES];
            ground_u_edges[y + 1][x + 1] = (uint16_t)(ground_u_edges[y][x + 1] + u_edges);
            ground_v_edges[y + 1][x + 1] = (uint16_t)(ground_v_edges[y][x + 1] + v_edges);
        }
    }
}

static unsigned ground_transitions(const ground_prefix_t table, int x0, int y0, int x1, int y1)
{
    return table[y1][x1] + table[y0][x0] - table[y0][x1] - table[y1][x0];
}

static inline bool similar_tinted_texels(unsigned a, unsigned b, unsigned tint, unsigned limit)
{
    int r = abs((int)(a >> 11) - (int)(b >> 11)) * (int)(tint >> 11);
    int g = abs((int)((a >> 5) & 63) - (int)((b >> 5) & 63)) * (int)((tint >> 5) & 63);
    int blue = abs((int)(a & 31) - (int)(b & 31)) * (int)(tint & 31);
    return (unsigned)r <= 31 * limit && (unsigned)g <= 126 * limit && (unsigned)blue <= 31 * limit;
}

static uint16_t ground_texture(const graphics3d_vertex_t *a, const graphics3d_vertex_t *b,
                               const graphics3d_vertex_t *c, uint16_t *color, unsigned limit)
{
    int min_w = a->inv_w;
    if (b->inv_w < min_w) min_w = b->inv_w;
    if (c->inv_w < min_w) min_w = c->inv_w;
    /* Graphics3D uses four fractional W bits and truncates each plane step
     * by less than one unit per pixel. Bound the UV drift before replacing
     * this material lookup, even on long, thin triangles. */
    int width = abs(a->x - b->x) + abs(a->x - c->x);
    int height = abs(a->y - b->y) + abs(a->y - c->y);
    int drift = (width + height) / 16 + 5;
    int divisor = min_w * 16 - drift;
    if (divisor <= 0) return 0;
    int margin = 1 + (GROUND_TONES * drift + 2) / divisor;
    int u0 = a->u, u1 = a->u, v0 = a->v, v1 = a->v;
    const graphics3d_vertex_t *other[2] = {b, c};
    for (unsigned k = 0; k < 2; ++k) {
        const graphics3d_vertex_t *p = other[k];
        if (p->u < u0) u0 = p->u;
        if (p->u > u1) u1 = p->u;
        if (p->v < v0) v0 = p->v;
        if (p->v > v1) v1 = p->v;
    }
    u0 = (u0 >> 16) - margin; v0 = (v0 >> 16) - margin;
    u1 = (u1 >> 16) + margin; v1 = (v1 >> 16) + margin;
    if (u0 < 0) u0 = 0;
    if (v0 < 0) v0 = 0;
    if (u1 >= GROUND_TONES) u1 = GROUND_TONES - 1;
    if (v1 >= GROUND_TONES) v1 = GROUND_TONES - 1;
    bool varies_u = ground_transitions(ground_u_edges, u0 + 1, v0, u1 + 1, v1 + 1) != 0;
    bool varies_v = ground_transitions(ground_v_edges, u0, v0 + 1, u1 + 1, v1 + 1) != 0;
    if (limit && varies_u && varies_v) {
        /* U blends two colors monotonically. Snow attenuates their difference
         * as V rises, so the bottom edge bounds U variation in this box. */
        unsigned low = ground_colors[v0 * GROUND_TONES + u0],
                 high = ground_colors[v0 * GROUND_TONES + u1];
        if (similar_tinted_texels(low, high, *color, limit))
            return (uint16_t)(GROUND_COLUMNS + (u0 + u1) / 2);
        if (similar_tinted_texels(low, ground_colors[v1 * GROUND_TONES + u0], *color, limit) &&
            similar_tinted_texels(high, ground_colors[v1 * GROUND_TONES + u1], *color, limit))
            return (uint16_t)(GROUND_ROWS + (v0 + v1) / 2);
    }
    if (varies_u) return varies_v ? 0 : (uint16_t)(GROUND_ROWS + v0);
    if (varies_v) return (uint16_t)(GROUND_COLUMNS + u0);
    unsigned texel = ground_colors[v0 * GROUND_TONES + u0], tint = *color;
    unsigned red = ((texel >> 11) * (tint >> 11) + 15) / 31;
    unsigned green = (((texel >> 5) & 63U) * ((tint >> 5) & 63U) + 31) / 63;
    unsigned blue = ((texel & 31U) * (tint & 31U) + 15) / 31;
    *color = (uint16_t)((red << 11) | (green << 5) | blue);
    return GRAPHICS3D_INDEXED_SOLID;
}


/* U blends rock into seasonal meadow. V blends either material into snow.
 * The material coordinates vary over each triangle; its rock normal and
 * stratum still determine the shape and colour of the exposed face. */
static void prepare_ground_material(float season)
{
    static const uint8_t meadow[4][3] = {
        {108, 170, 96}, {89, 156, 83}, {191, 139, 80}, {223, 231, 241}
    };
    static unsigned cached = UINT32_MAX;
    unsigned s = (unsigned)season & 3U, next = (s + 1U) & 3U;
    float t = season - floorf(season);
    unsigned grass[3];
    for (unsigned i = 0; i < 3; ++i)
        grass[i] = (unsigned)(lerpf(meadow[s][i], meadow[next][i], t) + .5f);
    unsigned key = (grass[0] << 16) | (grass[1] << 8) | grass[2];
    if (key == cached) return;
    cached = key;
    for (unsigned y = 0; y < GROUND_TONES; ++y) {
        float snow = smoothstep(.26f, .63f, y / (float)(GROUND_TONES - 1));
        for (unsigned x = 0; x < GROUND_TONES; ++x) {
            float turf = smoothstep(.02f, .96f, x / (float)(GROUND_TONES - 1));
            float r = lerpf(146, grass[0], turf), g = lerpf(137, grass[1], turf);
            float b = lerpf(139, grass[2], turf);
            ground_colors[y * GROUND_TONES + x] =
                rgb565((int)lerpf(r, 248, snow), (int)lerpf(g, 250, snow), (int)lerpf(b, 253, snow));
        }
    }
    index_ground_colors();
}

/* RT texels are centred on half cells. Interpolate irradiance at the mesh
 * vertices so adjacent slopes share the same large-scale shadow boundary. */
typedef struct {
    int32_t turf;
    float hold, lee, fx, fz;
    uint16_t cell;
} terrain_basis_t;
static terrain_basis_t terrain_basis[MTN_TOP_VERTS];

static void prepare_terrain_basis(const mountain_sim_t *sim)
{
    static uint32_t seed;
    static bool ready;
    if (ready && seed == sim->seed)
        return;
    for (unsigned i = 0; i < MTN_TOP_VERTS; ++i) {
        mtn_vec3_t p = sim->verts[i], n = sim->top_normals[i];
        float gx = clampf(31.5f + 8 * p.x, 0, 62.999f), gz = clampf(31.5f + 8 * p.z, 0, 62.999f);
        unsigned ix = (unsigned)gx, iz = (unsigned)gz;
        float turf =
            smoothstep(.34f, .78f, n.y) * (1 - smoothstep(.36f, .76f, p.y / sim->peak_height));
        terrain_basis[i] = (terrain_basis_t){(int32_t)((GROUND_TONES - 1) * 65536.f * turf),
                                             smoothstep(.18f, .74f, n.y),
                                             .13f * n.x - .09f * n.z,
                                             gx - ix,
                                             gz - iz,
                                             (uint16_t)(64 * iz + ix)};
    }
    seed = sim->seed;
    ready = true;
}
static float ground_visibility(const mtn_surface_light_t *map, const terrain_basis_t *basis)
{
    if (!map) return 1.0f;
    const mtn_surface_light_t *p = map + basis->cell;
    float v[4];
    for (unsigned k = 0; k < 4; ++k) {
        const mtn_surface_light_t *l = p + (k >> 1) * 64 + (k & 1);
        v[k] = (l->direct * .30f + l->ambient * .20f) * (1.0f / 255.0f) + .50f;
    }
    return lerpf(lerpf(v[0], v[1], basis->fx), lerpf(v[2], v[3], basis->fx), basis->fz);
}

static float vertex_visibility[MTN_TOP_VERTS];
static void prepare_vertex_visibility(const mountain_sim_t *sim, const mtn_surface_light_t *map)
{
    static uint32_t seed, generation;
    static bool initialized;
    if (!map)
        return;
    uint32_t published = mountain_rays_stats()->applied;
    if (initialized && generation == published && seed == sim->seed)
        return;
    for (unsigned i = 0; i < MTN_TOP_VERTS; ++i)
        vertex_visibility[i] = ground_visibility(map, terrain_basis + i);
    seed = sim->seed;
    generation = published;
    initialized = true;
}
static void ground_vertex(graphics3d_vertex_t *v, const mountain_sim_t *sim, unsigned i,
                          const mtn_surface_light_t *map, mtn_vec3_t key, float snowline, float vz)
{
    const mtn_vec3_t p = sim->verts[i], n = sim->top_normals[i];
    const terrain_basis_t *basis = terrain_basis + i;
    float pack = smoothstep(-.18f, .42f, p.y - snowline + basis->lee);
    float snow = clampf((pack + .80f * sim->snow_cover) * basis->hold, 0, 1);
    const float uv = (GROUND_TONES - 1) * 65536.f;
    v->u = basis->turf;
    v->v = (int32_t)(uv * snow);
    v->inv_w = (uint16_t)clampf(18000.0f / vz, 1, 65535);
    float facing = n.x * key.x + n.y * key.y + n.z * key.z;
    float form = .86f + .14f * clampf(.5f + facing * .5f, 0, 1);
    v->light = (uint8_t)(255 * form * (map ? vertex_visibility[i] : 1.f) + .5f);
}

static uint8_t terrain_lod[MTN_TOTAL_TRIS];
static int raster_batch(const graphics3d_target_t *target, const batch_ctx_t *ctx, bool terrain,
                        graphics3d_stats_t *stats)
{
    graphics3d_indexed_batch_t batch = {.vertices = s_verts,
                                        .vertex_count = ctx->nv,
                                        .textures = terrain ? ground_textures : NULL,
                                        .texture_count = terrain ? GROUND_TEXTURES : 0,
                                        .triangles = s_tris,
                                        .triangle_count = ctx->nt};
    if (terrain)
        return graphics3d_draw_indexed_lod(target, NULL, &batch, terrain_lod, ctx->nt, stats);
    return graphics3d_draw_indexed(target, NULL, &batch, GRAPHICS3D_INCREMENTAL, stats);
}
/* Lifted tree crowns and props receive gentler terrain shadows than their
   contacts. Emissive windows and materials still bypass this modulation. */
static inline void model_light(batch_ctx_t *ctx, float x, float z, bool grounded)
{
    ctx->model_ambient = ctx->model_direct = 1.0f;
    if (!ctx->ray_map || !grounded)
        return;
    int gx = (int)(32 + x * 8), gz = (int)(32 + z * 8);
    if ((unsigned)gx >= 64 || (unsigned)gz >= 64)
        return;
    const mtn_surface_light_t *l = ctx->ray_map + gz * 64 + gx;
    ctx->model_direct = .64f + l->direct * (.36f / 255.0f);
    ctx->model_ambient = .83f + l->ambient * (.17f / 255.0f);
}
static void draw_polished_ore(batch_ctx_t *ctx, mtn_vec3_t origin, float radius,
                              const uint16_t *colors)
{
    static mtn_vec3_t normal[RT_BANDS + 1][RT_SIDES];
    static bool built;
    if (!built) {
        for (unsigned b = 0; b <= RT_BANDS; ++b)
            for (unsigned a = 0; a < RT_SIDES; ++a) {
                float lat = ((float)b / RT_BANDS - .5f) * (float)M_PI;
                float az = (float)a * (2.0f * (float)M_PI / RT_SIDES);
                normal[b][a] = (mtn_vec3_t){cosf(lat) * cosf(az), sinf(lat), cosf(lat) * sinf(az)};
            }
        built = true;
    }
    mtn_vec3_t rings[2][RT_SIDES];
    for (unsigned b = 0; b <= RT_BANDS; ++b) {
        mtn_vec3_t *row = rings[b & 1], *prev = rings[(b + 1) & 1];
        for (unsigned a = 0; a < RT_SIDES; ++a) {
            mtn_vec3_t n = normal[b][a];
            row[a] = (mtn_vec3_t){origin.x + radius * n.x, origin.y + radius * n.y,
                                  origin.z + radius * n.z};
        }
        if (!b)
            continue;
        for (unsigned a = 0; a < RT_SIDES; ++a) {
            unsigned next = (a + 1) % RT_SIDES;
            uint16_t c = colors[(b - 1) * RT_SIDES + a];
            if (!c)
                c = 0x32ac;
            mtn_tri3d_t face = {prev[a],
                                row[a],
                                row[next],
                                (uint8_t)((c >> 11) * 8),
                                (uint8_t)(((c >> 5) & 63) * 4),
                                (uint8_t)((c & 31) * 8),
                                MTN_CLOSED_FACE | MTN_EMISSIVE};
            if (b < RT_BANDS)
                emit_model_tri(ctx, &face);
            face.b = row[next];
            face.c = prev[next];
            if (b > 1)
                emit_model_tri(ctx, &face);
        }
    }
}
/* Apply a soft contact only to the actual receiving terrain. Reconstruct the
 * surface from the terrain pass depth before props and weather are drawn. */
static inline uint16_t contact_color(uint16_t color, unsigned alpha)
{
    unsigned light = 32 - alpha;
    unsigned rb = (((unsigned)(color >> 11) << 16) | (color & 31U)) * light + 0x00100010U;
    unsigned g = ((color >> 5) & 63U) * light + 16U;
    return (uint16_t)(((rb >> 10) & 0xf800U) | (g & 0x07e0U) | ((rb >> 5) & 31U));
}

/* Linearize reciprocal depth over a single contact, in units of 1/32
 * of its world radius. The cross terms track the off-axis perspective.
 * Every LCD pixel tests the actual terrain depth, including silhouettes. */
typedef struct {
    int ref, kx, ky, kz, bz, near, far, step, strength;
} contact_metric_t;
static inline int contact_round(float f)
{
    return (int)(f + (f < 0 ? -.5f : .5f));
}
static inline void contact_pixel(uint16_t *p, int d, int x, int y, const contact_metric_t *m)
{
    if (d < m->near || d > m->far || d == GRAPHICS3D_DEPTH_FAR)
        return;
    int delta = d - m->ref;
    int a = (x + delta * m->kx) >> 8, b = (y + delta * m->ky) >> 8,
        z = (m->bz + delta * m->kz) >> 8;
    if (abs(a) > 32 || abs(b) > 32 || abs(z) > 32)
        return;
    int r = 1024 - a * a - b * b - z * z;
    if (r <= 0)
        return;
    int t = (r + 8) >> 4;
    unsigned alpha = (unsigned)(m->strength * t * t + 2048) >> 12;
    if (alpha)
        *p = contact_color(*p, alpha);
}

#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
static inline aie_vint16_t limit_metric(aie_vint16_t n)
{
    return _aie_maxsh(_aie_mfcpuh(-33), _aie_minsh(_aie_mfcpuh(33), n));
}
static inline void blend_contact8(uint16_t *color, aie_vuint16_t alpha, aie_vbool16_t change)
{
    aie_vuint16_t c = (aie_vuint16_t)_aie_lavh((aie_vint16_t *)(color), 0);
    aie_vint16_t light = _aie_subh(_aie_mfcpuh(32), (aie_vint16_t)alpha), bias = _aie_mfcpuh(16);
    aie_vint16_t r = (aie_vint16_t)_aie_srlih(c, 11);
    aie_vint16_t g = (aie_vint16_t)_aie_andh(_aie_srlih(c, 5), (aie_vuint16_t)_aie_mfcpuh(63));
    aie_vint16_t blue = (aie_vint16_t)_aie_andh(c, (aie_vuint16_t)_aie_mfcpuh(31));
    r = _aie_sllih(_aie_sraih(_aie_addh(_aie_mulh(r, light), bias), 5), 11);
    g = _aie_sllih(_aie_sraih(_aie_addh(_aie_mulh(g, light), bias), 5), 5);
    blue = _aie_sraih(_aie_addh(_aie_mulh(blue, light), bias), 5);
    _aie_savh_m(change, (aie_vuint16_t)_aie_addh(_aie_addh(r, g), blue), (aie_vint16_t *)(color),
                0);
}
static void contact_simd_row(uint16_t *color, const uint16_t *depth, int n, int x, int y,
                             const contact_metric_t *m)
{
    aie_vint16_t offsets = {0, 1, 2, 3, 4, 5, 6, 7};
    aie_vint16_t xx = _aie_addh(_aie_mfcpuh(x), _aie_mulh(offsets, _aie_mfcpuh(m->step)));
    aie_vint16_t step = _aie_mfcpuh(m->step * 8), yy = _aie_mfcpuh(y);
    aie_vuint16_t lo = (aie_vuint16_t)_aie_mfcpuh(m->near), hi = (aie_vuint16_t)_aie_mfcpuh(m->far);
    aie_vint16_t ref = _aie_mfcpuh(m->ref), kx = _aie_mfcpuh(m->kx), ky = _aie_mfcpuh(m->ky);
    aie_vint16_t kz = _aie_mfcpuh(m->kz), bz = _aie_mfcpuh(m->bz),
                 strength = _aie_mfcpuh(m->strength);
    for (int i = 0; i < n; i += 8, xx = _aie_addh(xx, step)) {
        aie_vuint16_t d = (aie_vuint16_t)_aie_lavh((aie_vint16_t *)(depth + i), 0);
        aie_vbool16_t eligible = _aie_pand_b16(_aie_pcleuh(lo, d), _aie_pcleuh(d, hi));
        if (!_aie_pcpop_b16(eligible))
            continue;
        aie_vint16_t delta = _aie_subh((aie_vint16_t)d, ref);
        aie_vint16_t a = limit_metric(_aie_sraih(_aie_addh(xx, _aie_mulh(delta, kx)), 8));
        aie_vint16_t b = limit_metric(_aie_sraih(_aie_addh(yy, _aie_mulh(delta, ky)), 8));
        aie_vint16_t z = limit_metric(_aie_sraih(_aie_addh(bz, _aie_mulh(delta, kz)), 8));
        aie_vint16_t sum = _aie_addh(_aie_addh(_aie_mulh(a, a), _aie_mulh(b, b)), _aie_mulh(z, z));
        aie_vint16_t t =
            _aie_sraih(_aie_maxsh(_aie_subh(_aie_mfcpuh(1032), sum), _aie_mfcpuh(0)), 4);
        aie_vuint16_t alpha = _aie_srlih(
            (aie_vuint16_t)_aie_addh(_aie_mulh(_aie_mulh(t, t), strength), _aie_mfcpuh(2048)), 12);
        aie_vbool16_t change =
            _aie_pand_b16(eligible, _aie_pcltuh((aie_vuint16_t)_aie_mfcpuh(0), alpha));
        if (!_aie_pcpop_b16(change))
            continue;
        blend_contact8(color + i, alpha, change);
    }
}
#endif
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
static inline aie_vuint16_t merge_contact_words(aie_vint32_t even, aie_vint32_t odd)
{
    return __builtin_shufflevector((aie_vuint16_t)even, (aie_vuint16_t)odd, 0, 8, 2, 10, 4, 12, 6,
                                   14);
}

/* A quadratic advances by two additions per group. Keep the ellipse and
 * receiver depth at the native location of each of the eight LCD samples. */
static void decal_span8(uint16_t *row, const uint16_t *depth, unsigned n, int q, int inc, int dd,
                        int pred, int ds, int tol, const contact_metric_t *m)
{
    aie_vint32_t qe =
        (aie_vint32_t){q, q + 2 * inc + dd, q + 4 * inc + 6 * dd, q + 6 * inc + 15 * dd};
    aie_vint32_t qo =
        (aie_vint32_t){q + inc, q + 3 * inc + 3 * dd, q + 5 * inc + 10 * dd, q + 7 * inc + 21 * dd};
    aie_vint32_t delta =
        (aie_vint32_t){8 * inc + 28 * dd, 8 * inc + 44 * dd, 8 * inc + 60 * dd, 8 * inc + 76 * dd};
    aie_vint32_t odd_delta = _aie_mfcpuw(8 * dd), delta2 = _aie_mfcpuw(64 * dd);
    aie_vint32_t ze = (aie_vint32_t){pred, pred + 2 * ds, pred + 4 * ds, pred + 6 * ds};
    aie_vint32_t z1 = _aie_mfcpuw(ds), z8 = _aie_mfcpuw(8 * ds), zero = _aie_liw(0);
    aie_vuint16_t lo = (aie_vuint16_t)_aie_mfcpuh(m->near), hi = (aie_vuint16_t)_aie_mfcpuh(m->far);
    aie_vuint16_t tolerance = (aie_vuint16_t)_aie_mfcpuh(tol);
    for (unsigned x = 0; x < n; x += 8) {
        aie_vuint16_t d = (aie_vuint16_t)_aie_lavh((aie_vint16_t *)(depth + x), 0);
        aie_vuint16_t z = merge_contact_words(_aie_sraiw(ze, 8), _aie_sraiw(_aie_addw(ze, z1), 8));
        aie_vuint16_t err = (aie_vuint16_t)_aie_subh((aie_vint16_t)_aie_maxuh(d, z),
                                                     (aie_vint16_t)_aie_minuh(d, z));
        aie_vbool16_t mask = _aie_pand_b16(_aie_pcleuh(lo, d), _aie_pcleuh(d, hi));
        mask = _aie_pand_b16(mask, _aie_pcleuh(err, tolerance));
        if (_aie_pcpop_b16(mask)) {
            aie_vuint16_t q6 = merge_contact_words(_aie_sraiw(_aie_maxsw(zero, qe), 10),
                                                   _aie_sraiw(_aie_maxsw(zero, qo), 10));
            aie_vint16_t t = _aie_subh(
                _aie_mfcpuh(64), (aie_vint16_t)_aie_minuh(q6, (aie_vuint16_t)_aie_mfcpuh(64)));
            aie_vuint16_t al = _aie_srlih(
                (aie_vuint16_t)_aie_addh(_aie_mulh(_aie_mulh(t, t), _aie_mfcpuh(m->strength)),
                                         _aie_mfcpuh(2048)),
                12);
            mask = _aie_pand_b16(mask, _aie_pcltuh((aie_vuint16_t)_aie_mfcpuh(0), al));
            if (_aie_pcpop_b16(mask)) {
                blend_contact8(row + x, al, mask);
            }
        }
        qe = _aie_addw(qe, delta);
        qo = _aie_addw(qo, _aie_addw(delta, odd_delta));
        delta = _aie_addw(delta, delta2);
        ze = _aie_addw(ze, z8);
    }
}
#endif
static inline int clipped_ceil(float x, int limit)
{
    if (x <= 0)
        return 0;
    if (x >= limit)
        return limit;
    int whole = (int)x;
    return whole + (x > whole);
}

/* A contact on a planar slope projects to an ellipse. Intersect each
 * scanline with that ellipse before touching the framebuffer. Inverse
 * depth of a plane is affine in screen coordinates, so the actual terrain
 * sample can still reject a different receiver at a ridge. */
static bool draw_contact_decal(uint16_t *pixels, uint32_t stride, const cam_frame_t *cam,
                               mtn_vec3_t normal, float vx, float vy, float vz, float cx, float cy,
                               float radius, const contact_metric_t *m)
{
    float nx = normal.x * cam->right.x + normal.y * cam->right.y + normal.z * cam->right.z;
    float ny = normal.x * cam->up.x + normal.y * cam->up.y + normal.z * cam->up.z;
    float nz = normal.x * cam->fwd.x + normal.y * cam->fwd.y + normal.z * cam->fwd.z;
    float rx = vx / vz, ry = vy / vz, facing = nx * rx + ny * ry + nz;
    if (fabsf(facing) < .16f)
        return false;
    float ax = -nx / facing, ay = ny / facing;
    float ux = 1 + rx * ax, uy = ry * ax, wx = rx * ay, wy = ry * ay - 1;
    float a = ux * ux + uy * uy + ax * ax, b = ux * wx + uy * wy + ax * ay,
          c = wx * wx + wy * wy + ay * ay;
    float shift = -b / a, height = c + b * shift;
    float r = radius * cam->focal / vz, r2 = r * r;
    if (height <= .001f || a <= .001f)
        return false;
    float extent = sqrtf(r2 / height);
    int top = clipped_ceil(cy - .5f - extent, MOUNTAIN_HEIGHT);
    int bottom = clipped_ceil(cy - .5f + extent, MOUNTAIN_HEIGHT);
    float depth_scale = 65534.f * cam->z_far * cam->z_near / ((cam->z_far - cam->z_near) * vz);
    float inv_radius = 256.f / r2;
    int zstep = contact_round(256.f * depth_scale * ax / cam->focal);
    int tol = 1 + (m->far - m->near) / 5;
    static uint8_t opacity[16][65];
    static bool initialized;
    if (!initialized) {
        for (unsigned k = 0; k < 16; ++k)
            for (unsigned q = 0; q <= 64; ++q)
                opacity[k][q] = (uint8_t)((k * (64 - q) * (64 - q) + 2048U) >> 12);
        initialized = true;
    }
    const uint8_t *alpha = opacity[m->strength];
    for (int y = top; y < bottom; ++y) {
        float dy = y + .5f - cy, axis = cx + shift * dy;
        float yy = height * dy * dy;
        float remaining = r2 - yy;
        if (remaining <= 0)
            continue;
        float half = sqrtf(remaining / a);
        int l = clipped_ceil(axis - half - .5f, MOUNTAIN_WIDTH);
        int end = clipped_ceil(axis + half - .5f, MOUNTAIN_WIDTH);
        if (l >= end)
            continue;
        float dx = l + .5f - axis;
        /* Keep eight fractional bits while advancing the squared distance.
         * The first two differences are evaluated analytically for a row. */
        int q = contact_round((a * dx * dx + yy) * inv_radius * 256);
        int inc = contact_round(a * (2 * dx + 1) * inv_radius * 256);
        int dd = contact_round(2 * a * inv_radius * 256);
        int pred =
            contact_round(256.f * (65534.f * cam->z_far / (cam->z_far - cam->z_near) - depth_scale +
                                   depth_scale * (ax * (l + .5f - cx) + ay * dy) / cam->focal));
        uint16_t *row = pixels + (size_t)y * stride;
        const uint16_t *depth = s_depth + (size_t)y * MOUNTAIN_WIDTH;
        int x = l;
        for (; x < end; ++x, q += inc, inc += dd, pred += zstep) {
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
            unsigned n = (unsigned)(end - x) & ~7U;
            if (n >= 8 && !(((uintptr_t)(depth + x) | (uintptr_t)(row + x)) & 15U)) {
                decal_span8(row + x, depth + x, n, q, inc, dd, pred, zstep, tol, m);
                /* n is at most one scanline. Evaluate the difference term
                 * in 64 bits because its separate products can exceed int. */
                q = (int)((int64_t)q + (int64_t)n * inc + ((int64_t)n * (n - 1) / 2) * dd);
                inc += (int)n * dd;
                pred += (int)n * zstep;
                x += (int)n;
                if (x == end)
                    break;
            }
#endif
            int d = depth[x];
            if (d < m->near || d > m->far || abs(d - (pred >> 8)) > tol)
                continue;
            unsigned index = (unsigned)(q > 0 ? q : 0) >> 10;
            if (index >= 64)
                continue;
            unsigned weight = alpha[index];
            if (weight)
                row[x] = contact_color(row[x], weight);
        }
    }
    return true;
}

static void ground_contact(uint16_t *pixels, uint32_t stride, const cam_frame_t *cam,
                           mtn_vec3_t foot, mtn_vec3_t normal, float radius, unsigned strength)
{
    int32_t sx, sy;
    uint16_t sz;
    float vz;
    if (!project_point(cam, foot, &sx, &sy, &sz, &vz) || vz <= radius + cam->z_near)
        return;
    float ex = foot.x - cam->eye.x, ey = foot.y - cam->eye.y, ez = foot.z - cam->eye.z;
    float vx = ex * cam->right.x + ey * cam->right.y + ez * cam->right.z;
    float vy = ex * cam->up.x + ey * cam->up.y + ez * cam->up.z;
    float projection = cam->focal / vz, cx = cam->cx + vx * projection,
          cy = cam->cy - vy * projection;
    float ext =
        radius * (cam->focal + fmaxf(fabsf(cx - cam->cx), fabsf(cy - cam->cy))) / (vz - radius) +
        1.f;
    int x0 = (int)clampf(floorf(cx - ext), 0, MOUNTAIN_WIDTH),
        x1 = (int)clampf(ceilf(cx + ext), 0, MOUNTAIN_WIDTH);
    int y0 = (int)clampf(floorf(cy - ext), 0, MOUNTAIN_HEIGHT),
        y1 = (int)clampf(ceilf(cy + ext), 0, MOUNTAIN_HEIGHT);
    if (x1 <= x0 || y1 <= y0)
        return;
    float scale = 65534.f * cam->z_far / (cam->z_far - cam->z_near), mul = scale * cam->z_near;
    float ref = scale - mul / vz, step = 8192.f / (projection * radius),
          kz = 8192.f * vz * vz / (mul * radius);
    contact_metric_t m;
    m.ref = contact_round(ref);
    m.kz = contact_round(kz);
    m.kx = contact_round(kz * vx / vz);
    m.ky = contact_round(kz * vy / vz);
    m.near = (int)clampf(scale - mul / (vz - radius) - 1, 0, 65534);
    m.far = (int)clampf(scale - mul / (vz + radius) + 1, 0, 65534);
    if (terrain_covers_face(x0 * 16, (x1 - 1) * 16, y0 * 16, (y1 - 1) * 16, (unsigned)m.near))
        return;
    m.step = contact_round(step);
    m.strength = (int)strength;
    /* Distant root and stone contacts occupy only a few LCD pixels. Taper
     * their penumbra continuously as their projected size decreases. */
    float projected = radius * projection;
    float footprint = .72f + .20f * smoothstep(6.f, 24.f, projected);
    if (draw_contact_decal(pixels, stride, cam, normal, vx, vy, vz, cx, cy, radius * footprint, &m))
        return;
    float frac = (float)m.ref - ref;
    m.bz = 128 + contact_round(frac * kz);
    int bx = 128 + contact_round((x0 + .5f - cx) * step + frac * m.kx);
    int by = 128 + contact_round((cy - y0 - .5f) * step + frac * m.ky);
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    int span = m.ref - m.near;
    if (m.far - m.ref > span)
        span = m.far - m.ref;
    bool vector = m.strength <= 15 && abs(bx) + span * abs(m.kx) < 32000 &&
                  abs(bx + (x1 - x0 - 1) * m.step) + span * abs(m.kx) < 32000 &&
                  abs(by) + span * abs(m.ky) < 32000 &&
                  abs(by - (y1 - y0 - 1) * m.step) + span * abs(m.ky) < 32000 &&
                  abs(m.bz) + span * m.kz < 32000 && !((uintptr_t)pixels & 15U) && !(stride & 7U);
#endif
    for (int y = y0; y < y1; ++y, by -= m.step) {
        uint16_t *color = pixels + (size_t)y * stride;
        const uint16_t *depth = s_depth + (size_t)y * MOUNTAIN_WIDTH;
        int x = x0, px = bx;
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
        if (vector) {
            for (; x < x1 && (x & 7); ++x, px += m.step)
                contact_pixel(color + x, depth[x], px, by, &m);
            int n = (x1 - x) & ~7;
            if (n)
                contact_simd_row(color + x, depth + x, n, px, by, &m);
            px += n * m.step;
            x += n;
        }
#endif
        for (; x < x1; ++x, px += m.step)
            contact_pixel(color + x, depth[x], px, by, &m);
    }
}

static void draw_ground_contacts(uint16_t *pixels, uint32_t stride, const cam_frame_t *cam,
                                 const mountain_sim_t *sim)
{
    if (sim->birth_t <= .45f) return;
    for (unsigned i = 0; i < MTN_MAX_TREES; ++i) {
        const mtn_tree_t *t = sim->trees + i;
        if (t->state && t->scale > .045f)
            ground_contact(pixels, stride, cam, (mtn_vec3_t){t->x, t->y, t->z},
                           (mtn_vec3_t){t->nx, t->ny, t->nz}, .016f + t->scale * .76f, 13);
    }
    for (unsigned i = 0; i < MTN_MAX_ROCKS; ++i) {
        const mtn_rock_t *r = sim->rocks + i;
        if (r->active)
            ground_contact(pixels, stride, cam, (mtn_vec3_t){r->x, r->y, r->z},
                           (mtn_vec3_t){r->nx, r->ny, r->nz}, r->scale * 1.30f, 12);
    }
    for (unsigned i = 0; i < MTN_MAX_ARTEFACTS; ++i) {
        const mtn_artefact_t *a = sim->artefacts + i;
        if (a->active && !a->falling)
            ground_contact(pixels, stride, cam, (mtn_vec3_t){a->x, a->y, a->z},
                           (mtn_vec3_t){a->nx, a->ny, a->nz}, a->scale * 1.10f, 14);
    }
}

/* For diffuse material with little hue variation, interpolate the brightness
 * at the three original vertices. Reject snowline bends and chromatic
 * transitions using the three edge midpoints and the interior sample. */
static inline unsigned material_luma(uint16_t p)
{
    return 2U * (p >> 11) + 2U * ((p >> 5) & 63U) + 2U * (p & 31U);
}
static inline uint16_t material_at(int u, int v)
{
    return ground_colors[((unsigned)v >> 16) * GROUND_TONES + ((unsigned)u >> 16)];
}
static inline bool material_matches(uint16_t sample, uint16_t anchor, unsigned value,
                                    unsigned limit, unsigned denominator)
{
    int r = (int)(sample >> 11) * (int)denominator - (int)(anchor >> 11) * (int)value;
    int g = (int)((sample >> 5) & 63) * (int)denominator - (int)((anchor >> 5) & 63) * (int)value;
    int b = (int)(sample & 31) * (int)denominator - (int)(anchor & 31) * (int)value;
    int tolerance = (int)(limit * denominator);
    return abs(r) <= tolerance && abs(b) <= tolerance && abs(g) <= tolerance * 2;
}
typedef struct {
    uint16_t color;
    uint8_t luma;
} ground_sample_t;
static ground_sample_t ground_samples[MTN_TOP_VERTS];

/* On a distant low-contrast facet the RGB565 output may span only
 * one or two display levels. Use the mean vertex illumination in that case
 * and keep the original three depths and edge equations. */
static inline uint16_t local_shade565(uint16_t color, unsigned light)
{
    unsigned r = ((color >> 11) * light + 127U) / 255U;
    unsigned g = (((color >> 5) & 63U) * light + 127U) / 255U;
    unsigned b = ((color & 31U) * light + 127U) / 255U;
    return (uint16_t)((r << 11) | (g << 5) | b);
}
static bool flat_ground_light(const uint16_t idx[3], uint16_t *color, float vz)
{
    unsigned a = s_verts[idx[0]].light, b = s_verts[idx[1]].light, c = s_verts[idx[2]].light;
    if (a == b && a == c)
        return false;
    unsigned lo = a < b ? a : b, hi = a > b ? a : b;
    if (c < lo)
        lo = c;
    if (c > hi)
        hi = c;
    uint16_t dark = local_shade565(*color, lo), bright = local_shade565(*color, hi);
    if (dark != bright) {
        if (vz < 4.6f || vz > 11.f)
            return false;
        unsigned dr = (bright >> 11) - (dark >> 11),
                 dg = ((bright >> 5) & 63U) - ((dark >> 5) & 63U);
        unsigned db = (bright & 31U) - (dark & 31U);
        unsigned limit = vz < 5.4f ? 1U : 2U;
        if (dr > limit || db > limit || dg > 2U * limit)
            return false;
    }
    *color = local_shade565(*color, (a + b + c + 1U) / 3U);
    return true;
}

static bool diffuse_ground(batch_ctx_t *ctx, const mtn_face_t *f, float vz, unsigned vbase,
                           uint16_t *color, uint16_t idx[3])
{
    if (ctx->nv + 3 > MAX_BATCH_VERTS)
        return false;
    const graphics3d_vertex_t *v[3] = {&s_verts[vbase + f->v[0]], &s_verts[vbase + f->v[1]],
                                       &s_verts[vbase + f->v[2]]};
    uint16_t material[3];
    unsigned lum[3], top = 0;
    for (unsigned i = 0; i < 3; ++i) {
        material[i] = ground_samples[f->v[i]].color;
        lum[i] = ground_samples[f->v[i]].luma;
        if (lum[i] > lum[top])
            top = i;
    }
    uint16_t anchor = material[top];
    unsigned den = lum[top], limit = vz < 4.6f ? 1U : (vz < 5.5f ? 2U : (vz < 6.2f ? 3U : 4U));
    if (!den)
        return false;
    for (unsigned i = 0; i < 3; ++i) {
        unsigned j = (i + 1) % 3;
        if (!material_matches(material[i], anchor, lum[i], limit, den))
            return false;
        uint16_t mid = material_at((v[i]->u + v[j]->u) / 2, (v[i]->v + v[j]->v) / 2);
        if (!material_matches(mid, anchor, (lum[i] + lum[j] + 1) / 2, limit, den))
            return false;
    }
    uint16_t mid =
        material_at((v[0]->u + v[1]->u + v[2]->u) / 3, (v[0]->v + v[1]->v + v[2]->v) / 3);
    if (!material_matches(mid, anchor, (lum[0] + lum[1] + lum[2] + 1) / 3, limit, den))
        return false;
    unsigned tint = *color;
    unsigned red = ((anchor >> 11) * (tint >> 11) + 15) / 31;
    unsigned green = (((anchor >> 5) & 63) * ((tint >> 5) & 63) + 31) / 63;
    unsigned blue = ((anchor & 31) * (tint & 31) + 15) / 31;
    *color = (uint16_t)((red << 11) | (green << 5) | blue);
    for (unsigned i = 0; i < 3; ++i) {
        idx[i] = (uint16_t)ctx->nv;
        s_verts[ctx->nv] = *v[i];
        s_verts[ctx->nv++].light = (uint8_t)((v[i]->light * lum[i] + den / 2) / den);
    }
    return true;
}

static void submit_mountain_mesh(batch_ctx_t *ctx, const mountain_sim_t *sim)
{
    float bt = sim->birth_t;
    float scale_y = 0.08f + 0.92f * (1.0f - (1.0f - bt) * (1.0f - bt));

    prepare_ground_material(sim->season_time);
    prepare_terrain_basis(sim);
    prepare_vertex_visibility(sim, ctx->ray_map);
    float snowline = lerpf(sim->peak_height * 0.60f, sim->peak_height * 0.08f, sim->snow_cover);

    const mtn_vec3_t key = ctx->atmo.sun_elev >= 0 ? ctx->atmo.sun_dir : ctx->atmo.moon_dir;
    static uint8_t vis[MTN_TOTAL_VERTS];
    static float v_vz[MTN_TOTAL_VERTS];
    uint16_t vbase = (uint16_t)ctx->nv;
    for (uint32_t i = 0; i < sim->vert_count; ++i) {
        mtn_vec3_t p = sim->verts[i];
        p.y *= scale_y;
        int32_t sx, sy;
        uint16_t sz;
        if (project_point(&ctx->cam, p, &sx, &sy, &sz, &v_vz[i])) {
            if (sy < ctx->top_q4)
                ctx->top_q4 = sy;
            if (sy > ctx->bottom_q4)
                ctx->bottom_q4 = sy;
            vis[i] = 1U;
            graphics3d_vertex_t *v = &s_verts[ctx->nv++];
            *v = (graphics3d_vertex_t){sx, sy, sz, 0, 0, 255U, 0U};
            if (i < MTN_TOP_VERTS) {
                ground_vertex(v, sim, i, ctx->ray_map, key, snowline, v_vz[i]);
                uint16_t sample = material_at(v->u, v->v);
                ground_samples[i] = (ground_sample_t){sample, (uint8_t)material_luma(sample)};
            }
        } else {
            vis[i] = 0U;
            s_verts[ctx->nv++] = (graphics3d_vertex_t){0, 0, 65535U, 0, 0, 255U, 0U};
        }
    }

    /* A second set of UVs permits affine mapping only where its deviation
     * from perspective stays below a fraction of one material texel. */
    const unsigned affine_base = ctx->nv;
    for (unsigned i = 0; i < MTN_TOP_VERTS && i < sim->vert_count; ++i) {
        s_verts[ctx->nv] = s_verts[vbase + i];
        s_verts[ctx->nv++].inv_w = 0;
    }

    const unsigned flat_base = ctx->nv;
    for (unsigned i = 0; i < MTN_TOP_VERTS && i < sim->vert_count; ++i) {
        s_verts[ctx->nv] = s_verts[vbase + i];
        s_verts[ctx->nv++].light = 255;
    }
    mtn_vec3_t halfv = {key.x - ctx->cam.fwd.x, key.y - ctx->cam.fwd.y, key.z - ctx->cam.fwd.z};
    float invh = 1.0f / sqrtf(1e-6f + halfv.x * halfv.x + halfv.y * halfv.y + halfv.z * halfv.z);
    halfv.x *= invh;
    halfv.y *= invh;
    halfv.z *= invh;
    const float wet = clampf(sim->rain_intensity + sim->snow_cover * 0.55f, 0.0f, 1.0f);
    for (uint32_t i = 0; i < sim->face_count; ++i) {
        const mtn_face_t *f = &sim->faces[i];
        if (!vis[f->v[0]] || !vis[f->v[1]] || !vis[f->v[2]]) continue;

        mtn_vec3_t va = sim->verts[f->v[0]];
        va.y *= scale_y;
        mtn_vec3_t to_eye = {ctx->cam.eye.x - va.x, ctx->cam.eye.y - va.y, ctx->cam.eye.z - va.z};
        if (to_eye.x * f->normal.x + to_eye.y * f->normal.y + to_eye.z * f->normal.z < -0.18f)
            continue;

        float jitter = ((float)f->noise - 128.0f) * 0.055f;
        float bed = (float)f->stratum;
        float r, g, b, reflectance = 0;
        if (f->is_under) {
            float depth_f = clampf(-f->avg_y * 0.40f, 0.0f, 1.0f);
            r = lerpf(94.0f, 52.0f, depth_f) + jitter + bed;
            g = lerpf(98.0f, 58.0f, depth_f) + jitter + bed * 0.60f;
            b = lerpf(114.0f, 76.0f, depth_f) + jitter + bed * 0.22f;
        } else {
            float facing = f->light_normal.x * key.x + f->light_normal.y * key.y +
                           f->light_normal.z * key.z;
            float shade = 1 - smoothstep(-.20f, .62f, facing);
            /* Warm lit stone gives way to blue skylight across shaded snow. */
            r = 253 + jitter + bed - 30 * shade;
            g = 253 + jitter + .60f * bed - 12 * shade;
            b = 255 + .35f * jitter;
            float snow = (s_verts[vbase + f->v[0]].v + s_verts[vbase + f->v[1]].v +
                          s_verts[vbase + f->v[2]].v) / (3.f * (GROUND_TONES - 1) * 65536.f);
            float grass = (s_verts[vbase + f->v[0]].u + s_verts[vbase + f->v[1]].u +
                           s_verts[vbase + f->v[2]].u) / (3.f * (GROUND_TONES - 1) * 65536.f);
            reflectance = (.04f + .32f * wet) * (1 - grass) + .12f * snow;
        }

        float vz = (v_vz[f->v[0]] + v_vz[f->v[1]] + v_vz[f->v[2]]) * (1.0f / 3.0f);
        float ao = f->ao * (1.0f / 255.0f);
        const mtn_surface_light_t *light =
            ctx->ray_map && !f->is_under ? ctx->ray_map + f->ground_cell : NULL;
        float direct = 1.0f;
        if (light) {
            ao *= .80f + light->ambient * (.20f / 255.0f);
            direct = .54f + light->direct * (.46f / 255.0f);
            g += light->green * 0.42f;
            r += light->green * 0.12f;
        }
        uint16_t col =
            shade_face(ctx, (uint8_t)clampf(r, 0.0f, 255.0f), (uint8_t)clampf(g, 0.0f, 255.0f),
                       (uint8_t)clampf(b, 0.0f, 255.0f), f->normal, vz, ao, direct, 0U);
        if (light && light->reflection && reflectance > 0.02f) {
            mtn_vec3_t n = f->light_normal;
            float view =
                clampf(-n.x * ctx->cam.fwd.x - n.y * ctx->cam.fwd.y - n.z * ctx->cam.fwd.z, 0, 1);
            float grazing = 1.0f - view;
            float fresnel = .42f + .58f * grazing * grazing;
            col = blend565(col, light->reflection, (unsigned)(32.0f * reflectance * fresnel));
            float h = n.x * halfv.x + n.y * halfv.y + n.z * halfv.z;
            if (h > .82f) {
                h *= h;
                h *= h;
                h *= h;
                h *= h;
                unsigned gleam = (unsigned)(h * h * reflectance * direct *
                                            (92.0f - 55.0f * ctx->atmo.night_amt));
                unsigned rr = (col >> 11) * 8 + gleam, gg = ((col >> 5) & 63) * 4 + gleam,
                         bb = (col & 31) * 8 + gleam;
                col = rgb565(rr > 255 ? 255 : rr, gg > 255 ? 255 : gg, bb > 255 ? 255 : bb);
            }
        }
        if (ctx->nt < MAX_BATCH_TRIS) {
            uint16_t texture =
                f->is_under ? GRAPHICS3D_INDEXED_SOLID
                            : ground_texture(&s_verts[vbase + f->v[0]], &s_verts[vbase + f->v[1]],
                                             &s_verts[vbase + f->v[2]], &col,
                                             sim->cam.dist < 7.1f ? (vz > 5.6f ? 2U : 1U) : 0U);
            unsigned base = vbase;
            if (texture != GRAPHICS3D_INDEXED_SOLID) {
                const graphics3d_vertex_t *a = &s_verts[vbase + f->v[0]],
                                          *b = &s_verts[vbase + f->v[1]],
                                          *c = &s_verts[vbase + f->v[2]];
                int wlo = a->inv_w, whi = wlo, ulo = a->u, uhi = ulo, vlo = a->v, vhi = vlo;
                const graphics3d_vertex_t *other[2] = {b, c};
                for (unsigned k = 0; k < 2; ++k) {
                    const graphics3d_vertex_t *v = other[k];
                    if (v->inv_w < wlo)
                        wlo = v->inv_w;
                    if (v->inv_w > whi)
                        whi = v->inv_w;
                    if (v->u < ulo)
                        ulo = v->u;
                    if (v->u > uhi)
                        uhi = v->u;
                    if (v->v < vlo)
                        vlo = v->v;
                    if (v->v > vhi)
                        vhi = v->v;
                }
                int urange = texture >= GROUND_COLUMNS ? 0 : uhi - ulo;
                int vrange = texture >= GROUND_ROWS && texture < GROUND_COLUMNS ? 0 : vhi - vlo;
                unsigned range = (unsigned)((urange > vrange ? urange : vrange) + 65535) >> 16;
                /* |cov(U,W)| / mean(W) <= range(U)*range(W)/(4*min(W)). */
                if (range * (unsigned)(whi - wlo) <= (unsigned)wlo)
                    base = affine_base;
            }
            uint16_t indices[3] = {(uint16_t)(base + f->v[0]), (uint16_t)(base + f->v[1]),
                                   (uint16_t)(base + f->v[2])};
            if (texture != GRAPHICS3D_INDEXED_SOLID && (base == affine_base || vz >= 4.95f) &&
                diffuse_ground(ctx, f, vz, vbase, &col, indices))
                texture = GRAPHICS3D_INDEXED_SOLID;
            if (!f->is_under && texture == GRAPHICS3D_INDEXED_SOLID &&
                flat_ground_light(indices, &col, vz))
                for (unsigned k = 0; k < 3; ++k)
                    indices[k] = (uint16_t)(flat_base + f->v[k]);
            terrain_lod[ctx->nt] =
                sim->cam.dist < 7.1f &&
                (vz > 4.8f || (texture != 0 && texture != GRAPHICS3D_INDEXED_SOLID && vz > 4.25f));
            s_tris[ctx->nt++] =
                (graphics3d_indexed_triangle_t){.vertex = {indices[0], indices[1], indices[2]},
                                                .texture_index = texture,
                                                .color = col};
        }
    }
}

/* =========================================================================
 * Weather Particles (Depth-Scaled), Forked Lightning, & Velocity-Aligned Trails
 * ========================================================================= */
static void draw_storm_bolt(uint16_t *pixels, uint32_t stride, const mountain_sim_t *sim,
                            const cam_frame_t *cam)
{
    if (sim->lightning < 0.22f) return;
    int32_t px, py;
    uint16_t pz;
    if (!project_point(cam, sim->verts[0], &px, &py, &pz, NULL)) return;
    int tx = px >> 4;
    int ty = py >> 4;
    uint32_t h = sim->bolt_seed;
    int cx = tx + (int)((h & 63U) - 32);
    int cy = 24;
    unsigned a32 = (unsigned)(sim->lightning * 32.0f);
    for (int seg = 0; seg < 7; ++seg) {
        h = h * 1664525U + 1013904223U;
        int nx = (seg == 6) ? tx : (cx + ((tx - cx) / (7 - seg)) + (int)(((h >> 16) % 41U) - 20));
        int ny = (seg == 6) ? ty : (cy + (ty - cy) / (7 - seg));
        draw_line_2d(pixels, stride, cx, cy, nx, ny, rgb565(175, 215, 255), a32 >> 1, 4);
        draw_line_2d(pixels, stride, cx, cy, nx, ny, rgb565(250, 252, 255), a32, 2);
        if (seg == 2 || seg == 4) {
            int bx = nx + ((seg == 2) ? 34 : -28);
            int by = ny + 44;
            draw_line_2d(pixels, stride, nx, ny, bx, by, rgb565(180, 218, 255), a32 >> 1, 2);
        }
        cx = nx;
        cy = ny;
    }
}

static void draw_fall_trail(uint16_t *pixels, uint32_t stride, const cam_frame_t *cam,
                            const mtn_artefact_t *a)
{
    const mtn_vec3_t head = {a->x, a->y, a->z};
    const mtn_vec3_t tail = {a->x - a->vx * 0.28f, a->y - a->vy * 0.28f, a->z - a->vz * 0.28f};
    int32_t tx, ty, hx, hy;
    uint16_t tz, hz;
    if (!project_point(cam, tail, &tx, &ty, &tz, NULL) ||
        !project_point(cam, head, &hx, &hy, &hz, NULL))
        return;

    /* project_point encodes reciprocal camera distance, so its depth is affine
       in screen space. Sample it at each pixel across the full trail width. */
    const float vx = (hx - tx) / 16.0f, vy = (hy - ty) / 16.0f;
    const float length2 = vx * vx + vy * vy;
    const bool one_pixel = (tx >> 4) == (hx >> 4) && (ty >> 4) == (hy >> 4);
    const float slope = one_pixel ? 0.0f : ((int)hz - (int)tz) / length2;
    const float dzdx = vx * slope, dzdy = vy * slope;
    const float near_z = tz < hz ? tz : hz, far_z = tz > hz ? tz : hz;
    const float origin_z = one_pixel ? near_z : tz;
    int x = tx >> 4, y = ty >> 4;
    const int end_x = hx >> 4, end_y = hy >> 4;
    const int dx = abs(end_x - x), dy = -abs(end_y - y);
    const int step_x = x < end_x ? 1 : -1, step_y = y < end_y ? 1 : -1;
    int err = dx + dy;
    const uint16_t color = rgb565(255, 244, 198);
    for (;;) {
        const float z = origin_z + (x + 0.5f - tx / 16.0f) * dzdx +
                                   (y + 0.5f - ty / 16.0f) * dzdy;
        for (int oy = 0; oy < 2; ++oy) {
            for (int ox = 0; ox < 2; ++ox) {
                const unsigned px = (unsigned)(x + ox), py = (unsigned)(y + oy);
                if (px >= MOUNTAIN_WIDTH || py >= MOUNTAIN_HEIGHT)
                    continue;
                const float depth = clampf(z + ox * dzdx + oy * dzdy, near_z, far_z);
                if (depth < s_depth[(size_t)py * MOUNTAIN_WIDTH + px]) {
                    uint16_t *dst = pixels + (size_t)py * stride + px;
                    *dst = blend565(*dst, color, 22U);
                }
            }
        }
        if (x == end_x && y == end_y)
            break;
        const int twice_err = 2 * err;
        if (twice_err >= dy) { err += dy; x += step_x; }
        if (twice_err <= dx) { err += dx; y += step_y; }
    }
}

static void draw_weather_fx(uint16_t *pixels, uint32_t stride,
                            const mountain_sim_t *sim, const cam_frame_t *cam)
{
    draw_storm_bolt(pixels, stride, sim, cam);

    /* True velocity-aligned cosmic entry trail for falling artefacts */
    for (uint32_t i = 0; i < MTN_MAX_ARTEFACTS; ++i) {
        const mtn_artefact_t *a = &sim->artefacts[i];
        if (a->active && a->falling)
            draw_fall_trail(pixels, stride, cam, a);
    }

    /* Depth-scaled 3D weather & ambient particles */
    for (uint32_t i = 0; i < MTN_MAX_PARTICLES; ++i) {
        const mtn_particle_t *p = &sim->particles[i];
        if (p->life == 0U) continue;
        int32_t sx, sy;
        uint16_t sz;
        float vz;
        if (!project_point(cam, (mtn_vec3_t){p->x, p->y, p->z}, &sx, &sy, &sz, &vz))
            continue;
        int px = sx >> 4, py = sy >> 4;
        if ((unsigned)px >= MOUNTAIN_WIDTH - 4U || (unsigned)py >= MOUNTAIN_HEIGHT - 16U)
            continue;
        if (sz > s_depth[(size_t)py * MOUNTAIN_WIDTH + (unsigned)px])
            continue;

        if (p->kind == 0U) {
            int rlen = vz < 7.5f ? 13 : (vz < 10.5f ? 9 : 6);
            unsigned ra = vz < 8.5f ? 20U : 13U;
            draw_line_2d(pixels, stride, px, py, px + 2, py + rlen, rgb565(188, 214, 240), ra, 1);
        } else if (p->kind == 1U) {
            int sz_px = vz < 7.2f ? 3 : (vz < 10.2f ? 2 : 1);
            unsigned sa = vz < 8.5f ? 28U : 20U;
            draw_rect_blend(pixels, stride, px, py, sz_px, sz_px, rgb565(244, 250, 255), sa);
        } else if (p->kind == 2U) {
            uint16_t lc = (p->seed & 1U) ? rgb565(232, 126, 48) : rgb565(218, 72, 54);
            draw_rect_blend(pixels, stride, px, py, 3, 2, lc, 28U);
        } else if (p->kind == 3U) {
            draw_rect_blend(pixels, stride, px, py, 3, 3, rgb565(255, 244, 134), 28U);
        } else if (p->kind == 4U) {
            draw_rect_blend(pixels, stride, px, py, 3, 3, rgb565(255, 210, 110), 28U);
        } else if (p->kind == 5U) {
            unsigned a32 = (unsigned)(p->life > 28U ? 13U : (p->life >> 1));
            draw_rect_blend(pixels, stride, px, py, 4, 4, rgb565(225, 230, 240), a32);
        }
    }

    static const uint16_t k_note_cols[8] = {
        0xfd20, 0xffe0, 0x87f0, 0x07ff, 0x64df, 0xb3ff, 0xf9df, 0xffff
    };
    for (uint32_t i = 0; i < MTN_MAX_RIPPLES; ++i) {
        const mtn_ripple_t *rp = &sim->ripples[i];
        if (!rp->active) continue;
        unsigned a32 = (unsigned)(rp->alpha * 26.0f);
        draw_circle_outline(pixels, stride, (int)rp->x, (int)rp->y, (int)rp->radius,
                            k_note_cols[rp->note & 7U], a32);
    }
}

/* =========================================================================
 * Minimalist Mountain UI, Thoughts, Piano Bar, & Drawing Questionnaire
 * ========================================================================= */
static void draw_questionnaire_mode(uint16_t *pixels, uint32_t stride, const mountain_sim_t *sim)
{
    uint16_t bg = rgb565(20, 22, 28);
    uint32_t pair = (uint32_t)bg | ((uint32_t)bg << 16);
    for (uint32_t y = 0; y < MOUNTAIN_HEIGHT; ++y) {
        uint32_t *row = (uint32_t *)(pixels + (size_t)y * stride);
        for (uint32_t x = 0; x < MOUNTAIN_WIDTH / 2U; ++x) row[x] = pair;
    }

    uint16_t border = rgb565(76, 82, 96);
    draw_rect_blend(pixels, stride, 28, 150, MOUNTAIN_WIDTH - 56, 2, border, 32U);
    draw_rect_blend(pixels, stride, 28, 700, MOUNTAIN_WIDTH - 56, 2, border, 32U);
    draw_rect_blend(pixels, stride, 28, 150, 2, 550, border, 32U);
    draw_rect_blend(pixels, stride, MOUNTAIN_WIDTH - 30, 150, 2, 550, border, 32U);

    draw_text_centered(pixels, stride, (int)(MOUNTAIN_WIDTH / 2U), 48, "MOUNTAIN", 3, 6,
                       rgb565(235, 238, 245), 32U);
    draw_text_centered(pixels, stride, (int)(MOUNTAIN_WIDTH / 2U), 96,
                       mountain_draw_prompt(sim->draw_step), 2, 4, rgb565(188, 204, 228), 32U);

    for (int i = 0; i < 3; ++i) {
        uint16_t dc = (i <= (int)sim->draw_step) ? rgb565(238, 242, 250) : rgb565(70, 76, 88);
        draw_rect_blend(pixels, stride, 212 + i * 24, 128, 10, 10, dc, 32U);
    }

    uint16_t ink = rgb565(245, 246, 250);
    for (uint16_t i = 0; i < sim->draw_pt_count; ++i) {
        const mtn_draw_pt_t *pt = &sim->draw_pts[i];
        if (pt->pen_down && i > 0U) {
            draw_line_2d(pixels, stride,
                         sim->draw_pts[i - 1U].x, sim->draw_pts[i - 1U].y,
                         pt->x, pt->y, ink, 32U, 4);
        } else {
            draw_rect_blend(pixels, stride, pt->x - 2, pt->y - 2, 4, 4, ink, 32U);
        }
    }

    draw_rect_blend(pixels, stride, 48, 742, 165, 56, rgb565(46, 52, 66), 32U);
    draw_text_centered(pixels, stride, 48 + 82, 762, "SKIP", 2, 3, rgb565(190, 198, 214), 32U);

    draw_rect_blend(pixels, stride, 267, 742, 165, 56, rgb565(225, 232, 245), 32U);
    draw_text_centered(pixels, stride, 267 + 82, 762, sim->draw_step < 2U ? "NEXT" : "CREATE",
                       2, 3, rgb565(22, 26, 36), 32U);
}

static void draw_live_ui(uint16_t *pixels, uint32_t stride, const mountain_sim_t *sim)
{
    if (sim->thought_text && sim->thought_alpha > 0.02f) {
        unsigned a32 = (unsigned)(sim->thought_alpha * 30.0f);
        draw_text_centered(pixels, stride, (int)(MOUNTAIN_WIDTH / 2U), 64,
                           sim->thought_text, 2, 3, rgb565(246, 248, 255), a32);
    }

    draw_rect_blend(pixels, stride, MOUNTAIN_WIDTH - 46, 18, 28, 28, rgb565(255, 255, 255),
                    sim->hud_visible ? 12U : 5U);
    draw_rect_blend(pixels, stride, MOUNTAIN_WIDTH - 38, 25, 12, 2, rgb565(240, 245, 255), 22U);
    draw_rect_blend(pixels, stride, MOUNTAIN_WIDTH - 38, 31, 12, 2, rgb565(240, 245, 255), 22U);
    draw_rect_blend(pixels, stride, MOUNTAIN_WIDTH - 38, 37, 12, 2, rgb565(240, 245, 255), 22U);

    if (sim->hud_visible) {
        draw_rect_blend(pixels, stride, 8, 12, 78, 30, rgb565(18, 24, 38), 20U);
        draw_text_centered(pixels, stride, 47, 22, sim->camera_hold ? "CAM STILL" : "CAM ORBIT", 1,
                           1, rgb565(236, 242, 252), 30U);
        draw_rect_blend(pixels, stride, 330, 12, 90, 30, rgb565(18, 24, 38), 20U);
        draw_text_centered(pixels, stride, 375, 22, sim->sound_muted ? "SOUND OFF" : "SOUND ON", 1,
                           1, rgb565(236, 242, 252), 30U);
        char info[48];
        int season = ((int)sim->season_time) & 3;
        snprintf(info, sizeof(info), "%s  %s  YR %u",
                 mountain_season_name((mountain_season_t)season),
                 mountain_weather_name(sim->weather),
                 (unsigned)sim->age_years);
        draw_text_centered(pixels, stride, (int)(MOUNTAIN_WIDTH / 2U) - 16, 26,
                           info, 1, 2, rgb565(224, 234, 248), 24U);

        static const char *const levels[] = {"RT OFF", "RT BASE", "RT HIGH"};
        draw_rect_blend(pixels, stride, 12, 89, 84, 29, rgb565(18, 24, 38), 20);
        draw_text_centered(pixels, stride, 54, 99, levels[mountain_rays_quality()], 1, 1,
                           rgb565(230, 240, 250), 30);
        draw_rect_blend(pixels, stride, 110, 89, 242, 29, rgb565(18, 24, 38), 20);
        draw_text_centered(pixels, stride, 134, 99, "SUN", 1, 1, rgb565(235, 238, 245), 28);
        draw_rect_blend(pixels, stride, 158, 102, 180, 2, rgb565(206, 217, 235), 22);
        draw_rect_blend(pixels, stride, 156 + (int)(179 * sim->day_time), 96, 6, 14,
                        rgb565(255, 235, 170), 30);
        int by = sim->piano_visible ? 718 : 788;
        static const char *const speed_lbl[4] = {"1X", "8X", "28X", "1/4X"};
        const char *labels[5] = {speed_lbl[sim->speed_idx % 4U], "WTHR", "DROP", "KEYS", "NEW"};
        for (int i = 0; i < 5; ++i) {
            int bx = 14 + i * 91;
            draw_rect_blend(pixels, stride, bx, by, 85, 44, rgb565(18, 24, 38), 20U);
            draw_rect_blend(pixels, stride, bx, by, 85, 1, rgb565(180, 198, 224), 14U);
            draw_text_centered(pixels, stride, bx + 42, by + 16, labels[i], 2, 2,
                               rgb565(236, 242, 252), 28U);
        }
    }

    if (sim->piano_visible) {
        static const char *const k_notes[8] = {"C", "D", "E", "G", "A", "C", "D", "E"};
        if (sim->discoveries) {
            const char *names[4] = {"SNOW", "RAIN", "MOON", "FALL"};
            for (unsigned j = 0; j < 4; ++j)
                if (sim->discoveries & (1U << j))
                    draw_text_centered(pixels, stride, 68 + 110 * (int)j, 690, names[j], 1, 2,
                                       rgb565(227, 238, 244), 27U);
        }
        int py = 776;
        for (int i = 0; i < 8; ++i) {
            int kx = 12 + i * 57;
            bool lit = (sim->last_note == (uint8_t)i && sim->last_note_flash > 0.05f);
            unsigned bg_a = lit ? 22U : 12U;
            uint16_t bg_c = lit ? rgb565(210, 232, 255) : rgb565(24, 32, 48);
            draw_rect_blend(pixels, stride, kx, py, 53, 62, bg_c, bg_a);
            draw_rect_blend(pixels, stride, kx, py, 53, 2, rgb565(200, 220, 245), 18U);
            draw_text_centered(pixels, stride, kx + 26, py + 24, k_notes[i], 2, 2,
                               rgb565(240, 246, 255), 26U);
        }
    }
}

int mountain_pick_artefact(const mountain_sim_t *sim, unsigned x, unsigned y)
{
    if (x >= MOUNTAIN_WIDTH || y >= MOUNTAIN_HEIGHT || sim->mode != MTN_MODE_LIVE || y < 90U ||
        y > (sim->piano_visible ? 710U : 765U))
        return -1;
    cam_frame_t c = build_camera(sim);
    int best = -1;
    float nearest = 1.0f;
    for (unsigned i = 0; i < MTN_MAX_ARTEFACTS; ++i) {
        const mtn_artefact_t *a = &sim->artefacts[i];
        if (!a->active || a->falling)
            continue;
        int32_t sx, sy;
        uint16_t depth;
        float vz;
        mtn_vec3_t center = {a->x, a->y + 0.85f * a->scale, a->z};
        if (!project_point(&c, center, &sx, &sy, &depth, &vz))
            continue;
        int px = sx / 16, py = sy / 16;
        if ((unsigned)px >= MOUNTAIN_WIDTH || (unsigned)py >= MOUNTAIN_HEIGHT)
            continue;
        if (depth > s_depth[py * MOUNTAIN_WIDTH + px] + 110U)
            continue;
        float radius = clampf(1.4f * a->scale * c.focal / vz, 14, 35);
        float dx = (float)x - px, dy = (float)y - py,
              score = (dx * dx + dy * dy) / (radius * radius);
        if (score < nearest) {
            nearest = score;
            best = (int)i;
        }
    }
    return best;
}

bool mountain_place_artefact(mountain_sim_t *sim, unsigned index, unsigned x, unsigned y)
{
    if (sim->mode != MTN_MODE_LIVE || index >= MTN_MAX_ARTEFACTS || !sim->artefacts[index].active ||
        sim->artefacts[index].falling || x >= MOUNTAIN_WIDTH || y >= MOUNTAIN_HEIGHT)
        return false;
    cam_frame_t c = build_camera(sim);
    float dx = ((float)x - c.cx) / c.focal, dy = (c.cy - (float)y) / c.focal;
    mtn_vec3_t ray = {c.fwd.x + dx * c.right.x + dy * c.up.x,
                      c.fwd.y + dx * c.right.y + dy * c.up.y,
                      c.fwd.z + dx * c.right.z + dy * c.up.z};
    float best = c.z_far;
    const mtn_face_t *hit = NULL;
    mtn_vec3_t pos = {0};
    for (unsigned i = 0; i < sim->face_count; ++i) {
        const mtn_face_t *f = &sim->faces[i];
        const mtn_vec3_t *v = &sim->verts[f->v[0]], *b = &sim->verts[f->v[1]],
                         *d = &sim->verts[f->v[2]];
        mtn_vec3_t n = f->normal;
        float denom = ray.x * n.x + ray.y * n.y + ray.z * n.z;
        if (denom >= -0.0001f)
            continue;
        float t =
            ((v->x - c.eye.x) * n.x + (v->y - c.eye.y) * n.y + (v->z - c.eye.z) * n.z) / denom;
        if (t < c.z_near || t >= best)
            continue;
        float px = c.eye.x + t * ray.x, pz = c.eye.z + t * ray.z;
        float ab = (b->x - v->x) * (pz - v->z) - (b->z - v->z) * (px - v->x);
        float bd = (d->x - b->x) * (pz - b->z) - (d->z - b->z) * (px - b->x);
        float dv = (v->x - d->x) * (pz - d->z) - (v->z - d->z) * (px - d->x);
        if ((ab < 0 || bd < 0 || dv < 0) && (ab > 0 || bd > 0 || dv > 0))
            continue;
        best = t;
        hit = f;
        pos = (mtn_vec3_t){px, c.eye.y + t * ray.y, pz};
    }
    if (!hit || hit->is_under || hit->slope > 0.52f)
        return false;
    for (unsigned i = 0; i < MTN_MAX_ARTEFACTS; ++i) {
        const mtn_artefact_t *other = &sim->artefacts[i];
        if (i == index || !other->active)
            continue;
        float ax = other->tx - pos.x, az = other->tz - pos.z, ay = other->ty - pos.y;
        if (ax * ax + ay * ay + az * az < 0.30f)
            return false;
    }
    for (unsigned i = 0; i < MTN_MAX_TREES; ++i) {
        const mtn_tree_t *tree = &sim->trees[i];
        float ax = tree->x - pos.x, az = tree->z - pos.z, ay = tree->y - pos.y;
        if (tree->state && ax * ax + ay * ay + az * az < 0.075f)
            return false;
    }
    mtn_artefact_t *a = &sim->artefacts[index];
    a->nx = hit->normal.x;
    a->ny = hit->normal.y;
    a->nz = hit->normal.z;
    a->x = a->tx = pos.x - a->nx * 0.045f;
    a->y = a->ty = pos.y - a->ny * 0.045f;
    a->z = a->tz = pos.z - a->nz * 0.045f;
    return true;
}

bool mountain_sun_drag(mountain_sim_t *sim, unsigned x, unsigned y, bool captured)
{
    if (sim->mode != MTN_MODE_LIVE || !sim->hud_visible)
        return false;
    if (!captured && (x < 110 || x > 352 || y < 84 || y > 123))
        return false;
    sim->day_time = clampf(((float)x - 158.0f) / 179.0f, 0.0f, .9999f);
    sim->cam.vel_yaw = sim->cam.vel_pitch = 0;
    sim->cam.idle_ticks = 0;
    sim->hud_hide_ticks = 300;
    return true;
}
bool mountain_ui_tap(mountain_sim_t *sim, unsigned x, unsigned y)
{
    if (sim->mode == MTN_MODE_DRAW) {
        if (y >= 736U && y <= 812U) {
            if (x >= 40U && x <= 220U) {
                mountain_sim_draw_skip(sim);
                return true;
            }
            if (x >= 260U && x <= 440U) {
                mountain_sim_draw_next(sim);
                return true;
            }
        }
        return false;
    }

    if (!sim->hud_visible && y > 160U && y < 650U && sim->mode == MTN_MODE_LIVE)
        sim->flock_lift = 1.0f;
    if (sim->hud_visible && x >= 12 && x <= 96 && y >= 84 && y <= 123) {
        mountain_rays_set((mountain_rays_quality() + 1) % 3);
        sim->hud_hide_ticks = 300;
        return true;
    }
    if (mountain_sun_drag(sim, x, y, false))
        return true;
    if (sim->hud_visible && x >= 330 && x < 420 && y < 54) {
        sim->sound_muted = !sim->sound_muted;
        sim->hud_hide_ticks = 300;
        return true;
    }
    if (sim->hud_visible && x < 90U && y < 54U) {
        sim->camera_hold = !sim->camera_hold;
        sim->cam.vel_yaw = sim->cam.vel_pitch = 0;
        sim->hud_hide_ticks = 300;
        return true;
    }
    if (x >= MOUNTAIN_WIDTH - 64U && y <= 64U) {
        sim->hud_visible = !sim->hud_visible;
        sim->hud_hide_ticks = 300U;
        return true;
    }

    if (sim->piano_visible && y >= 770U) {
        if (x >= 12U && x < 12U + 8U * 57U) {
            uint8_t note = (uint8_t)((x - 12U) / 57U);
            if (note < 8U) {
                mountain_sim_play_note(sim, note);
                sim->hud_hide_ticks = 300U;
                return true;
            }
        }
    }

    if (sim->hud_visible) {
        unsigned by = sim->piano_visible ? 718U : 788U;
        if (y >= by && y <= by + 50U && x >= 14U) {
            unsigned idx = (x - 14U) / 91U;
            if (idx < 5U) {
                sim->hud_hide_ticks = 300U;
                switch (idx) {
                    case 0U: mountain_sim_cycle_speed(sim); break;
                    case 1U: mountain_sim_cycle_weather(sim); break;
                    case 2U: mountain_sim_spawn_artefact(sim); break;
                    case 3U: sim->piano_visible = !sim->piano_visible; break;
                    case 4U: mountain_sim_enter_draw(sim); break;
                }
                return true;
            }
        }
    }

    return false;
}

int mountain_render(uint16_t *pixels, uint32_t stride, const mountain_sim_t *sim,
                    mountain_render_stats_t *stats)
{
    if (!pixels || !sim || stride < MOUNTAIN_WIDTH) return -1;
    mountain_render_stats_t local = {0};

    if (sim->mode == MTN_MODE_DRAW) {
        uint32_t t0 = mountain_now_us();
        draw_questionnaire_mode(pixels, stride, sim);
        local.ui_us = mountain_now_us() - t0;
        if (stats) *stats = local;
        return 0;
    }

    batch_ctx_t ctx;
    ctx.cam = build_camera(sim);
    compute_atmosphere(sim, &ctx.cam, &ctx.atmo);
    ctx.fog_intensity = sim->fog_intensity;
    ctx.top_q4 = MOUNTAIN_HEIGHT * 16;
    ctx.bottom_q4 = 0;
    ctx.model_ambient = ctx.model_direct = 1.0f;
    ctx.nv = 0;
    ctx.nt = 0;

    uint32_t t0 = mountain_now_us();
    uint8_t sky_low[3] = {ctx.atmo.mid_r, ctx.atmo.mid_g, ctx.atmo.mid_b};
    uint8_t sky_high[3] = {ctx.atmo.top_r, ctx.atmo.top_g, ctx.atmo.top_b};
    mtn_vec3_t key = ctx.atmo.sun_elev >= 0 ? ctx.atmo.sun_dir : ctx.atmo.moon_dir;
    mountain_rays_begin(sim, key, ctx.cam.eye, sky_low, sky_high,
                        255U - (unsigned)(ctx.atmo.night_amt * 192));
    draw_sky_and_cosmos(pixels, stride, sim, &ctx.atmo);
    ctx.ray_map = mountain_rays_collect();
    uint32_t t1 = mountain_now_us();

    graphics3d_target_t target = {
        .color = pixels,
        .depth = s_depth,
        .color_count = (size_t)stride * MOUNTAIN_HEIGHT,
        .depth_count = (size_t)MOUNTAIN_WIDTH * MOUNTAIN_HEIGHT,
        .width = MOUNTAIN_WIDTH,
        .height = MOUNTAIN_HEIGHT,
        .color_stride = stride,
        .depth_stride = MOUNTAIN_WIDTH
    };
    /* Only the previous frame's geometry wrote depth. Keep full-width
       contiguous AIE stores while avoiding clears in sky-only scanlines. */
    static graphics3d_rect_t dirty = {0, 0, MOUNTAIN_WIDTH, MOUNTAIN_HEIGHT};
    if (graphics3d_clear_depth(&target, &dirty, GRAPHICS3D_DEPTH_FAR) != GRAPHICS3D_OK)
        return -1;

    submit_mountain_mesh(&ctx, sim);
    uint32_t terrain_start = mountain_now_us();
    graphics3d_stats_t terrain = {0};
    if (raster_batch(&target, &ctx, true, &terrain) != GRAPHICS3D_OK)
        return -1;
    uint32_t terrain_end = mountain_now_us();
    if (++z_stamp == 0) {
        memset(z_tiles, 0, sizeof(z_tiles));
        ++z_stamp;
    }
    draw_ground_contacts(pixels, stride, &ctx.cam, sim);
    uint32_t terrain_us = mountain_now_us() - terrain_start;
    ctx.nv = ctx.nt = 0;
    if (++projection_stamp == 0) {
        memset(model_projection, 0, sizeof(model_projection));
        ++projection_stamp;
    }

    if (sim->birth_t > 0.45f) {
        mtn_vec3_t ore_pos;
        float ore_radius;
        const uint16_t *ore_colors;
        int polished = mountain_rays_ore(&ore_pos, &ore_radius, &ore_colors);
        if (polished >= 0)
            draw_polished_ore(&ctx, ore_pos, ore_radius, ore_colors);
        for (uint32_t i = 0; i < MTN_MAX_ROCKS; ++i) {
            const mtn_rock_t *r = sim->rocks + i;
            if ((int)i == polished || !r->active ||
                terrain_hides(&ctx.cam, (mtn_vec3_t){r->x, r->y, r->z}, r->scale * 1.5f + .04f))
                continue;
            model_light(&ctx, r->x, r->z, true);
            mountain_model_rock(&sim->rocks[i], sim->snow_cover, emit_model_tri, &ctx);
        }
        for (uint32_t i = 0; i < MTN_MAX_TREES; ++i) {
            const mtn_tree_t *t = sim->trees + i;
            if (!t->state || t->scale < .025f ||
                terrain_hides(&ctx.cam, (mtn_vec3_t){t->x, t->y + t->scale, t->z},
                              t->scale * 1.70f + .07f))
                continue;
            model_light(&ctx, t->x, t->z, true);
            mountain_model_tree(&sim->trees[i], sim->season_time, sim->snow_cover,
                                sim->wind_phase, emit_model_tri, &ctx);
        }
    }

    float time_s = (float)sim->frame * (1.0f / 30.0f);
    for (uint32_t i = 0; i < MTN_MAX_ARTEFACTS; ++i) {
        const mtn_artefact_t *a = sim->artefacts + i;
        if (!a->active)
            continue;
        model_light(&ctx, a->x, a->z, !a->falling);
        if (draw_rigid_prop(&ctx, i, a, time_s))
            continue;
        mountain_model_artefact(&sim->artefacts[i], time_s, ctx.atmo.night_amt,
                                emit_model_tri, &ctx);
    }

    ctx.model_ambient = ctx.model_direct = 1.0f;
    uint32_t visible_clouds = (uint32_t)(1.0f + sim->cloud_cover * (float)(MTN_MAX_CLOUDS - 1U) + 0.5f);
    if (visible_clouds > MTN_MAX_CLOUDS) visible_clouds = MTN_MAX_CLOUDS;
    float cloud_dark = clampf(sim->rain_intensity * 0.65f + ctx.atmo.night_amt * 0.50f, 0.0f, 0.85f);
    for (uint32_t i = 0; i < visible_clouds; ++i) {
        const mtn_cloud_t *cloud = sim->clouds + i;
        mtn_vec3_t center = {cosf(cloud->angle) * cloud->radius, cloud->height,
                             sinf(cloud->angle) * cloud->radius};
        if (terrain_hides(&ctx.cam, center, 1.9f * cloud->scale + .01f))
            continue;
        mountain_model_cloud(cloud, cloud_dark, ctx.atmo.cloud_r, ctx.atmo.cloud_g,
                             ctx.atmo.cloud_b, emit_model_tri, &ctx);
    }
    if (sim->birth_t > 0.8f && ctx.atmo.night_amt < 0.8f && sim->rain_intensity < 0.6f) {
        /* Alpine swifts bank around the ridge in a loose echelon. Use the
           terrain depth buffer for their silhouettes when they cross a crest. */
        for (unsigned i = 0; i < 6U; ++i) {
            float phase = sim->flock_phase - 0.09f * i;
            float x = cosf(phase), z = sinf(phase);
            float radius = 2.02f + 0.15f * (float)(i % 3U);
            float h = sim->peak_height * 0.65f + 0.18f * sinf(2.0f * phase) +
                      0.7f * sim->flock_lift + 0.03f * i;
            mtn_vec3_t body = {radius * x, h, radius * z};
            mtn_vec3_t tail = {body.x + 0.12f * z, h - 0.018f, body.z - 0.12f * x};
            float flap = 0.09f * sinf(phase * 54.0f + 2.0f * i);
            for (int side = -1; side <= 1; side += 2) {
                mtn_vec3_t wing = {body.x + side * 0.13f * x + 0.04f * z, h + flap + 0.022f * side,
                                   body.z + side * 0.13f * z - 0.04f * x};
                mtn_tri3d_t tri = {body, tail, wing, 63, 65, 74, 0};
                emit_model_tri(&ctx, &tri);
            }
        }
    }
    int top = ctx.top_q4 / 16 - 1, bottom = ctx.bottom_q4 / 16 + 2;
    if (top < 0)
        top = 0;
    if (top > (int)MOUNTAIN_HEIGHT)
        top = MOUNTAIN_HEIGHT;
    if (bottom > (int)MOUNTAIN_HEIGHT)
        bottom = MOUNTAIN_HEIGHT;
    dirty.y = (unsigned)top;
    dirty.height = bottom > top ? (unsigned)(bottom - top) : 0U;
    uint32_t t2 = mountain_now_us();

    if (raster_batch(&target, &ctx, false, &local.raster) != GRAPHICS3D_OK)
        return -1;
    local.raster.submitted_triangles += terrain.submitted_triangles;
    local.raster.rasterized_triangles += terrain.rasterized_triangles;
    local.raster.covered_pixels += terrain.covered_pixels;
    local.raster.depth_passed_pixels += terrain.depth_passed_pixels;
    uint32_t t3 = mountain_now_us();

    draw_weather_fx(pixels, stride, sim, &ctx.cam);
    uint32_t t4 = mountain_now_us();

    draw_live_ui(pixels, stride, sim);
    uint32_t t5 = mountain_now_us();

    local.sky_us = t1 - t0;
    local.geom_us = t2 - t1 - terrain_us;
    local.terrain_us = terrain_end - terrain_start;
    local.contacts_us = terrain_us - local.terrain_us;
    local.model_raster_us = t3 - t2;
    local.raster_us = local.model_raster_us + terrain_us;
    local.fx_us = t4 - t3;
    local.ui_us = t5 - t4;
    if (stats) *stats = local;
    return 0;
}
