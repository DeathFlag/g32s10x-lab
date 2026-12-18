#include "mechanisms.h"
#include "chronometer.h"
#include "materials.h"
#include "type.h"
#include "assets/steam_photo_data.h"
#include <stdio.h>
#include <stdlib.h>

enum { TOOTH_MS = 256, MECHANISM_PERIOD_MS = 12288, GAUGE_STEP_MS = 10, WHEEL_RADIUS = 25 };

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

static void draw_gear_masked(hub_canvas_t *canvas, hub_rect_t box, const uint8_t *mask,
                             int cx, int cy, int pitch, unsigned teeth, unsigned spokes,
                             unsigned angle, bool steel)
{
    int radius = pitch + (teeth ? 3 : 1);
    hub_canvas_t c = *canvas;
    if (!steam_clip(&c, (hub_rect_t){cx - radius, cy - radius, 2 * radius + 1, 2 * radius + 1})) return;
    if (!steam_clip(&c, box)) return;
    steam_map_t map = steam_map(&c);
    int rim = pitch * 16, root = rim - (teeth ? 24 : 0);
    int inside = root - (pitch >= 12 ? 36 : 28);
    int hub = pitch >= 12 ? 48 : 36;
    for (int y = c.y0; y < c.y1; y++) {
        int dy = y - cy;
        const uint8_t *mrow = mask ? (mask + (y - box.y) * box.w - box.x) : NULL;
        for (int x = c.x0; x < c.x1; x++) {
            if (mrow && !mrow[x]) continue;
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
            int spoke = 24 - (int)(distance_to_spoke(turn, spokes) * (unsigned)distance / (spokes * 10430U));
            int wall = ring > spoke ? ring : spoke;
            int bore = hub - distance;
            if (bore > wall) wall = bore;
            int boundary = outer < wall ? outer : wall;
            if (boundary <= -8) continue;
            int incident = -(dx * 26 + dy * 41) / (pitch > 0 ? pitch : 1);
            int bevel = boundary < 20 ? boundary * 5 - 31 : 54;
            int light = hub_clampi(82 + incident + bevel + face + (distance & 7) * 2, 0, 255);
            uint32_t color = steel ? steam_mix(0x3f4540, 0xded2b8, (unsigned)light) : steam_brass(light);
            if (distance < 22) color = steam_mix(color, 0x3b2a1c, 160);
            steam_put(&c, &map, x, y, steam_dither(color, x, y), (unsigned)hub_clampi(boundary * 16 + 128, 0, 256));
        }
    }
}

void steam_mechanisms_face(hub_canvas_t *c)
{
    (void)c;
    prepare_wheel_geometry();
}

/* Top-left torn metal cutaway: photographic jagged rim over 48 FPS meshing gears. */
static void draw_tear_window(hub_canvas_t *c, hub_rect_t r, uint32_t phase)
{
    hub_canvas_t clip = *c;
    if (!steam_clip(&clip, r)) return;
    steam_map_t map = steam_map(&clip);
    uint16_t dark = hub_color(c->s, 0x0b0e0d);
    uint16_t strut = hub_color(c->s, 0x1c201b);
    for (int y = clip.y0; y < clip.y1; y++) {
        int sy = y - r.y;
        for (int x = clip.x0; x < clip.x1; x++) {
            int sx = x - r.x;
            unsigned at = (unsigned)(sy * STEAM_TEAR_W + sx);
            if (!steam_tear_inside[at]) continue;
            int d = abs((sx - 15) * 46 - (sy - 20) * 39);
            steam_put(&clip, &map, x, y, d < 220 ? strut : dark, 256U);
        }
    }

    int ax = r.x + 24, ay = r.y + 31;
    int bx = r.x + 46, by = r.y + 49;
    unsigned mesh = steam_bearing(bx - ax, by - ay);
    draw_gear_masked(&clip, r, steam_tear_inside, ax, ay, 16, 16, 4,
                     mesh + steam_gear_phase(phase, 16, false), false);
    draw_gear_masked(&clip, r, steam_tear_inside, bx, by, 12, 12, 3,
                     mesh + 32768U + steam_gear_phase(phase, 12, true), true);

    /* Composite the exact photographic torn metal rim over the moving cavity. */
    uint16_t red[32], green[64], blue[32];
    unsigned br = c->s->brightness;
    if (br != 100U) {
        for (unsigned i = 0; i < 64U; i++) {
            green[i] = (uint16_t)((i * br / 100U) << 5);
            if (i < 32U) {
                blue[i] = (uint16_t)(i * br / 100U);
                red[i] = (uint16_t)(blue[i] << 11);
            }
        }
    }
    for (int y = clip.y0; y < clip.y1; y++) {
        int sy = y - r.y;
        for (int x = clip.x0; x < clip.x1; x++) {
            int sx = x - r.x;
            unsigned at = (unsigned)(sy * STEAM_TEAR_W + sx);
            unsigned a = steam_tear_alpha[at];
            if (!a) continue;
            uint16_t v = steam_tear_rim[at];
            if (br != 100U) v = red[v >> 11] | green[(v >> 5) & 63U] | blue[v & 31U];
            steam_put(&clip, &map, x, y, v, a + 1U);
        }
    }
}

/* Bottom-right vintage flywheel & reciprocating connecting rod window (68x28, 48 FPS). */
static void draw_crank_window(hub_canvas_t *c, hub_rect_t r, uint32_t phase)
{
    hub_canvas_t clip = *c;
    if (!steam_clip(&clip, r)) return;

    /* Brass outer bezel, dark oil-bath recess, and machined piston track. */
    hub_round_rect(&clip, r, 4, 0x433a28, 0x6f5e3b, 1);
    hub_rect_t bay = {r.x + 2, r.y + 2, r.w - 4, r.h - 4};
    hub_round_rect(&clip, bay, 3, 0x101312, 0x1a1d19, 1);
    hub_round_rect(&clip, (hub_rect_t){r.x + 33, r.y + 7, 29, 14}, 2, 0x1b1f1d, 0x484635, 1);
    hub_line(&clip, r.x + 34, r.y + 8, r.x + 60, r.y + 8, 0x606254);
    hub_line(&clip, r.x + 34, r.y + 20, r.x + 60, r.y + 20, 0x060908);
    hub_line(&clip, r.x + 6, r.y + 3, r.x + 60, r.y + 3, 0x9d895f);

    /* Smooth 6-second continuous rotation in Q16 turns. */
    unsigned turn = (unsigned)((uint64_t)(phase % 6000U) * 65536ULL / 6000ULL);
    int fcx = r.x + 16, fcy = r.y + 14;
    draw_gear_masked(&clip, bay, NULL, fcx, fcy, 9, 12, 4, turn, false);

    /* Crank pin & slider kinematics (arm=6 px, rod=22 px). */
    int cos_q15 = hub_sin_q15(turn + 16384U);
    int sin_q15 = hub_sin_q15(turn);
    int dx_q8 = 6 * cos_q15 / 128;
    int dy_q8 = 6 * sin_q15 / 128;
    int px = fcx + (dx_q8 + (dx_q8 >= 0 ? 128 : -128)) / 256;
    int py = fcy + (dy_q8 + (dy_q8 >= 0 ? 128 : -128)) / 256;
    int dy_sq = (dy_q8 * dy_q8) >> 16;
    int reach = (int)hub_isqrt((uint32_t)(22 * 22 - dy_sq) * 65536U) >> 8;
    int sx = px + reach;

    /* Reciprocating crosshead block & brass piston shaft. */
    hub_round_rect(&clip, (hub_rect_t){sx - 3, r.y + 9, 8, 10}, 1, 0x6e7063, 0xa09e81, 1);
    hub_line_aa(&clip, sx + 5, r.y + 14, r.x + 60, r.y + 14, 512, 0x70603d);

    /* Shaded steel connecting rod with drop shadow & top highlight. */
    hub_line_aa(&clip, px + 1, py + 1, sx + 1, r.y + 15, 780, 0x040605);
    hub_line_aa(&clip, px, py, sx, r.y + 14, 620, 0x6d6751);
    hub_line_aa(&clip, px, py - 1, sx, r.y + 13, 210, 0xc1b48b);

    /* Crank & crosshead pivot pins. */
    hub_disk_aa(&clip, px, py, 440, 0x282f2b);
    hub_ring_aa(&clip, px, py, 440, 180, 0xad9a6c);
    hub_disk_aa(&clip, sx, r.y + 14, 440, 0x282f2b);
    hub_ring_aa(&clip, sx, r.y + 14, 440, 180, 0xad9a6c);
}

void steam_mechanisms_draw(hub_canvas_t *c, const steam_motion_t *motion)
{
    const steam_layout_t *l = steam_layout(c->s);
    prepare_wheel_geometry();
    draw_tear_window(c, l->mechanism, motion->phase_ms);
    draw_crank_window(c, l->crank, motion->phase_ms);
}

static const char *const gauge_label[] = {"V1", "RAM", "USB MB/S"};

void steam_gauges_face(hub_canvas_t *c)
{
    const steam_layout_t *l = steam_layout(c->s);
    int y = l->gauges.y;
    for (unsigned i = 0; i < STEAM_GAUGES; i++) {
        int x = l->gauge_x[i];
        steam_engrave(c, x - 23, y + 10, gauge_label[i], 13, 1, 0, 0xdac297);
        hub_line(c, x - 45, y + 25, x + 53, y + 25, 0x89653e);
        hub_line(c, x - 45, y + 26, x + 53, y + 26, 0x080b0b);
        for (int j = 0; j <= 20; j++) {
            int u = x - 45 + j * 98 / 20;
            hub_line(c, u, y + (j % 5 ? 23 : 20), u, y + 24, j % 5 ? 0x69553c : 0xab8956);
        }
    }
}

uint32_t steam_gauge_value(const hub_ui_t *s, const steam_motion_t *motion, unsigned i)
{
    const bool valid[] = {s->cpu_valid, s->heap_valid, s->rates_valid};
    if (!valid[i]) return 0;
    const unsigned value[] = {s->cpu_x10, s->heap_free / 1048576U, s->payload_bytes_s / 100000U};
    unsigned tick = (unsigned)hub_clampi(motion->position[i], 0, 256000) * 94U / 256000U;
    unsigned reading = i == 0 && value[i] > 1000U ? 1000U : value[i];
    return (reading << 8) | (tick + 1U);
}

hub_rect_t steam_gauge_rect(const hub_ui_t *s, unsigned i)
{
    const steam_layout_t *l = steam_layout(s);
    return (hub_rect_t){l->gauge_x[i] - 47, l->gauges.y, 122, 30};
}

void steam_gauge_draw(hub_canvas_t *c, unsigned i, uint32_t value)
{
    const steam_layout_t *l = steam_layout(c->s);
    int x = l->gauge_x[i], y = l->gauges.y;
    unsigned reading = value >> 8;
    char text[16];
    if (!value) snprintf(text, sizeof(text), "--");
    else if (i == 0) snprintf(text, sizeof(text), "%u.%u%%", reading / 10U, reading % 10U);
    else if (i == 1) snprintf(text, sizeof(text), "%uM", reading);
    else snprintf(text, sizeof(text), "%u.%u", reading / 10U, reading % 10U);
    steam_engrave(c, x + 36, y + 11, text, 16, 1, 0, 0xffdfa8);
    if (value) {
        int stop = x - 45 + (int)(value & 255U);
        hub_line_aa(c, stop, y + 20, stop, y + 27, 440, 0xf6bd68);
        hub_pixel(c, stop, y + 21, 0xffefb9);
    }
}
