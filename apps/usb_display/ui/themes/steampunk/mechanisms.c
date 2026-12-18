#include "mechanisms.h"
#include "chronometer.h"
#include "materials.h"
#include "type.h"
#include "assets/steam_photo_data.h"
#include <stdio.h>
#include <stdlib.h>

enum { TOOTH_MS = 220, MECHANISM_PERIOD_MS = 12288, GAUGE_STEP_MS = 10, WHEEL_RADIUS = 28 };

static int gauge_target(const hub_ui_t *s, unsigned index)
{
    switch (index) {
    case 0: return s->cpu_valid ? (int)(s->cpu_x10 > 1000U ? 1000U : s->cpu_x10) : 0;
    case 1: return s->heap_valid ? (int)((s->heap_free >> 15) > 1000U ? 1000U : s->heap_free >> 15) : 0;
    default: return s->rates_valid ? (int)(s->payload_bytes_s > 32000000U ? 1000U : s->payload_bytes_s / 32000U) : 0;
    }
}

void steam_motion_update(steam_motion_t *motion, const hub_ui_t *s, uint32_t now)
{
    uint32_t elapsed = now - motion->last_ms;
    motion->phase_ms = (motion->phase_ms + elapsed % MECHANISM_PERIOD_MS) % MECHANISM_PERIOD_MS;
    motion->last_ms = now;
    if (!motion->initialized || elapsed > 250U) {
        for (unsigned i = 0; i < STEAM_GAUGES; i++) {
            motion->position[i] = gauge_target(s, i) * 256;
            motion->velocity[i] = 0;
        }
        motion->gauge_remainder_ms = 0;
        motion->initialized = true;
        return;
    }
    elapsed += motion->gauge_remainder_ms;
    unsigned steps = (unsigned)(elapsed / GAUGE_STEP_MS);
    motion->gauge_remainder_ms = elapsed % GAUGE_STEP_MS;
    for (unsigned i = 0; i < STEAM_GAUGES; i++) {
        int target = gauge_target(s, i) * 256;
        for (unsigned j = 0; j < steps; j++) {
            motion->velocity[i] += (target - motion->position[i]) / 160 - motion->velocity[i] / 12;
            motion->position[i] += motion->velocity[i];
        }
    }
}

unsigned steam_gear_phase(uint32_t ms, unsigned teeth, bool driven)
{
    unsigned period = TOOTH_MS * teeth;
    unsigned angle = ((ms % period) * 256U) / teeth;
    return driven ? (32768U / teeth - angle) & 65535U : angle;
}

typedef struct { uint16_t radius, turn; } wheel_sample_t;
static wheel_sample_t polar[WHEEL_RADIUS + 1][WHEEL_RADIUS + 1];
static bool polar_ready;

static void prepare_wheel_geometry(void)
{
    if (polar_ready) return;
    for (int y = 0; y <= WHEEL_RADIUS; y++) {
        for (int x = 0; x <= WHEEL_RADIUS; x++) {
            polar[y][x] = (wheel_sample_t){
                (uint16_t)hub_isqrt((uint32_t)(x * x + y * y) * 256U),
                (uint16_t)steam_bearing(x, -y)
            };
        }
    }
    polar_ready = true;
}

static unsigned distance_to_spoke(unsigned angle, unsigned count)
{
    unsigned t = (angle * count) & 65535U;
    return t < 32768U ? t : 65536U - t;
}

static void draw_gear_circle_clip(hub_canvas_t *canvas, int clip_cx, int clip_cy, int clip_r2,
                                  int cx, int cy, int pitch, unsigned teeth, unsigned spokes,
                                  unsigned angle, bool steel)
{
    int radius = pitch + (teeth ? 3 : 1);
    hub_canvas_t c = *canvas;
    if (!steam_clip(&c, (hub_rect_t){cx - radius, cy - radius, 2 * radius + 1, 2 * radius + 1})) return;
    steam_map_t map = steam_map(&c);
    int rim = pitch * 16, root = rim - (teeth ? 24 : 0);
    int inside = root - (pitch >= 15 ? 42 : 30);
    int hub = pitch >= 15 ? 58 : 42;
    for (int y = c.y0; y < c.y1; y++) {
        int dy = y - cy;
        int cdy = y - clip_cy;
        for (int x = c.x0; x < c.x1; x++) {
            int cdx = x - clip_cx;
            if (cdx * cdx + cdy * cdy > clip_r2) continue;
            int dx = x - cx;
            if (abs(dx) > WHEEL_RADIUS || abs(dy) > WHEEL_RADIUS) continue;
            wheel_sample_t p = polar[abs(dy)][abs(dx)];
            if (p.radius > (unsigned)(radius * 16)) continue;
            unsigned turn = dy > 0 ? 32768U - p.turn : p.turn;
            if (dx < 0) turn = 65536U - turn;
            turn -= angle;
            int face = 0, edge = 0;
            int distance = p.radius;
            if (teeth) {
                int tooth = (int)distance_to_spoke(turn, teeth);
                edge = hub_clampi((17700 - tooth) / 93, 0, 56);
                face = hub_clampi((13200 - tooth) / 190, -27, 42);
            }
            int outer = root + edge - distance;
            int ring = distance - inside;
            int spoke = 26 - (int)(distance_to_spoke(turn, spokes) * (unsigned)distance / (spokes * 10430U));
            int wall = ring > spoke ? ring : spoke;
            int bore = hub - distance;
            if (bore > wall) wall = bore;
            int boundary = outer < wall ? outer : wall;
            if (boundary <= -8) continue;
            int incident = -(dx * 28 + dy * 42) / (pitch > 0 ? pitch : 1);
            int bevel = boundary < 20 ? boundary * 5 - 26 : 58;
            int light = hub_clampi(88 + incident + bevel + face + (distance & 7) * 2, 0, 255);
            /* Swiss champagne gold vs brushed rhodium steel */
            uint32_t color = steel ? steam_mix(0x3a4352, 0xd8e0ec, (unsigned)light)
                                   : steam_mix(0x5c492a, 0xf2dba4, (unsigned)light);
            if (distance < 24) color = steam_mix(color, 0x161a22, 160);
            steam_put(&c, &map, x, y, steam_dither(color, x, y),
                      (unsigned)hub_clampi(boundary * 16 + 128, 0, 256));
        }
    }
}

static void draw_ruby_pivot(hub_canvas_t *c, int cx, int cy, int r_q8)
{
    hub_disk_aa(c, cx, cy, r_q8 + 220, 0x0a0d12);
    hub_disk_aa(c, cx, cy, r_q8 + 120, 0xc4a66e);
    hub_disk_aa(c, cx, cy, r_q8, 0xc81f4d);
    hub_disk_aa(c, cx, cy, r_q8 * 65 / 100, 0xec3c6c);
    hub_pixel(c, cx - 1, cy - 1, 0xffa8c2);
}

void steam_mechanisms_face(hub_canvas_t *c)
{
    (void)c;
    prepare_wheel_geometry();
}

/* Zone 1 (10 o'clock inside openworked dial): 60 FPS interlocking champagne-gold & rhodium gears. */
static void draw_gear_window(hub_canvas_t *c, hub_rect_t r, uint32_t phase)
{
    hub_canvas_t clip = *c;
    if (!steam_clip(&clip, r)) return;
    bool land = (c->s->rotation & 1) != 0;
    int cx = r.x + r.w / 2;
    int cy = r.y + r.h / 2;
    int clip_r = (r.w / 2) - 2;
    int clip_r2 = clip_r * clip_r;

    int ax = cx - (land ? 9 : 12);
    int ay = cy - (land ? 7 : 9);
    int bx = cx + (land ? 13 : 17);
    int by = cy + (land ? 10 : 12);
    int pa = land ? 17 : 22;
    int pb = land ? 11 : 14;
    unsigned mesh = steam_bearing(bx - ax, by - ay);

    /* Interlocking primary champagne-gold wheel + driven rhodium-steel escape wheel. */
    draw_gear_circle_clip(&clip, cx, cy, clip_r2, ax, ay, pa, 18, 5,
                          mesh + steam_gear_phase(phase, 18, false), false);
    draw_gear_circle_clip(&clip, cx, cy, clip_r2, bx, by, pb, 12, 4,
                          mesh + 32768U + steam_gear_phase(phase, 12, true), true);
    draw_ruby_pivot(&clip, ax, ay, land ? 620 : 760);
    draw_ruby_pivot(&clip, bx, by, land ? 480 : 580);
}

/* Zone 2 (6 o'clock grand openworked aperture): 60 FPS harmonic oscillating flying balance wheel. */
static void draw_balance_window(hub_canvas_t *c, hub_rect_t r, uint32_t phase)
{
    hub_canvas_t clip = *c;
    if (!steam_clip(&clip, r)) return;
    bool land = (c->s->rotation & 1) != 0;
    int cx = r.x + r.w / 2;
    int cy = r.y + r.h / 2;
    int outer_r = land ? 33 : 42;
    int clip_r2 = (r.w / 2 - 2) * (r.w / 2 - 2);

    /* Background slowly-advancing 5-spoke rhodium escapement wheel peeking under balance. */
    unsigned esc_turn = (unsigned)((uint64_t)(phase % 4800U) * 65536ULL / 4800ULL);
    draw_gear_circle_clip(&clip, cx, cy, clip_r2, cx, cy, land ? 15 : 19, 15, 5, esc_turn, true);

    /* Harmonic sinusoidal watchmaker oscillation (period = 750ms -> brisk hypnotic beat, +/-125 deg). */
    unsigned beat_arg = (unsigned)((uint64_t)(phase % 750U) * 65536ULL / 750ULL);
    int swing_q15 = hub_sin_q15(beat_arg);
    unsigned bal_turn = (unsigned)(swing_q15 * 22755 / 32768) & 65535U;

    /* Breathing blued-steel / glacier-cyan hairspring coils in the center. */
    int coil_breath = (swing_q15 / 16384); /* -2..+2 px radial breath */
    hub_ring_aa(&clip, cx, cy, (land ? 11 : 14) * 256 + coil_breath * 90, 210, 0x52b6d4);
    hub_ring_aa(&clip, cx, cy, (land ? 15 : 19) * 256 + coil_breath * 140, 190, 0x3b8ea8);

    /* 3-spoke chamfered champagne-gold balance wheel arms with soft drop shadow. */
    for (unsigned s = 0; s < 3U; s++) {
        unsigned ang = (bal_turn + s * 21845U) & 65535U;
        hub_point_q8_t tip = steam_polar(cx, cy, outer_r - 2, ang);
        int tx = (tip.x + 128) / 256, ty = (tip.y + 128) / 256;
        hub_line_aa(&clip, cx + 1, cy + 2, tx + 1, ty + 2, 620, 0x05070a);
        hub_line_aa(&clip, cx, cy, tx, ty, 520, 0xb89658);
        hub_line_aa(&clip, cx, cy - 1, tx, ty - 1, 200, 0xf2dba4);
    }

    /* Main champagne-gold balance rim (shadow + beveled gold ring + top specular catch-light). */
    hub_ring_aa(&clip, cx + 1, cy + 2, outer_r * 256, 720, 0x040609);
    hub_ring_aa(&clip, cx, cy, outer_r * 256, 680, 0xc9a86c);
    hub_ring_aa(&clip, cx, cy, (outer_r - 1) * 256, 260, 0xf5e0ae);

    /* 8 gleaming golden inertia poise weights oscillating around the balance wheel perimeter! */
    for (unsigned w = 0; w < 8U; w++) {
        unsigned ang = (bal_turn + w * 8192U) & 65535U;
        hub_point_q8_t p = steam_polar(cx, cy, outer_r + 1, ang);
        int px = (p.x + 128) / 256, py = (p.y + 128) / 256;
        hub_disk_aa(&clip, px, py, land ? 360 : 440, 0xf5e0ae);
    }

    /* Central polished champagne-gold collet & gleaming synthetic ruby jewel! */
    draw_ruby_pivot(&clip, cx, cy, land ? 980 : 1220);
}

void steam_mechanisms_draw(hub_canvas_t *c, const steam_motion_t *motion)
{
    const steam_layout_t *l = steam_layout(c->s);
    prepare_wheel_geometry();
    draw_gear_window(c, l->mechanism, motion->phase_ms);
    draw_balance_window(c, l->crank, motion->phase_ms);
}

void steam_gauges_face(hub_canvas_t *c)
{
    /* Sleek recessed obsidian-and-champagne telemetry bar wells are baked at 4x SSAA. */
    (void)c;
}

uint32_t steam_gauge_value(const hub_ui_t *s, const steam_motion_t *motion, unsigned i)
{
    const bool valid[] = {s->cpu_valid, s->heap_valid, s->rates_valid};
    if (!valid[i]) return 0;
    const unsigned value[] = {s->cpu_x10, s->heap_free / 1048576U, s->payload_bytes_s / 100000U};
    unsigned fill = (unsigned)hub_clampi(motion->position[i], 0, 256000) * 100U / 256000U;
    unsigned reading = i == 0 && value[i] > 1000U ? 1000U : value[i];
    return (reading << 8) | (fill + 1U);
}

hub_rect_t steam_gauge_rect(const hub_ui_t *s, unsigned i)
{
    const steam_layout_t *l = steam_layout(s);
    bool land = (s->rotation & 1) != 0;
    int half = land ? 56 : 60;
    return (hub_rect_t){l->gauge_x[i] - half, l->gauges.y + 3, half * 2, 31};
}

void steam_gauge_draw(hub_canvas_t *c, unsigned i, uint32_t value)
{
    const steam_layout_t *l = steam_layout(c->s);
    bool land = (c->s->rotation & 1) != 0;
    int x = l->gauge_x[i], y = l->gauges.y;
    int half = land ? 53 : 57;
    unsigned reading = value >> 8;
    char text[16];
    if (!value) snprintf(text, sizeof(text), "--");
    else if (i == 0) snprintf(text, sizeof(text), "%u.%u%%", reading / 10U, reading % 10U);
    else if (i == 1) snprintf(text, sizeof(text), "%uM", reading);
    else snprintf(text, sizeof(text), "%u.%u", reading / 10U, reading % 10U);
    steam_engrave(c, x + (land ? 28 : 30), y + 11, text, 13, 1, 0, 0xf0daa8);
    if (value) {
        int pct = (int)((value & 255U) - 1U);
        int bar_w = (half * 2) * pct / 100;
        if (bar_w < 2 && pct > 0) bar_w = 2;
        uint32_t col = (i == 2) ? 0x5cc6e0 : 0xdfc286;
        uint32_t hi  = (i == 2) ? 0xa8e6f6 : 0xfff0c8;
        if (bar_w > 0) {
            hub_rect(c, x - half, y + 25, bar_w, 4, col);
            hub_line(c, x - half, y + 25, x - half + bar_w - 1, y + 25, hi);
        }
    }
}
