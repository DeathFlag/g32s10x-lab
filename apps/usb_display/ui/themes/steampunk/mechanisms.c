#include "mechanisms.h"
#include "chronometer.h"
#include "materials.h"
#include "type.h"
#include "assets/steam_photo_data.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TOOTH_MS = 220, MESH_MS = 36 * TOOTH_MS, BEAT_MS = 750, ESCAPE_MS = 4800, GAUGE_STEP_MS = 10, WHEEL_RADIUS = 28 };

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
    /* 36 teeth = two revolutions of A and three of B. On theme entry
     * seed from extended uptime, including wraps spent in the other theme. */
    if (!motion->initialized) {
        uint64_t stamp = hub_ui_uptime_ms(s,now);
        motion->mesh_ms = stamp % MESH_MS;
        motion->beat_ms = stamp % BEAT_MS;
        motion->escape_ms = stamp % ESCAPE_MS;
    } else {
        motion->mesh_ms = (motion->mesh_ms + elapsed % MESH_MS) % MESH_MS;
        motion->beat_ms = (motion->beat_ms + elapsed % BEAT_MS) % BEAT_MS;
        motion->escape_ms = (motion->escape_ms + elapsed % ESCAPE_MS) % ESCAPE_MS;
    }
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
    unsigned angle = ((ms % period) * 65536U + period/2) / period;
    return driven ? (32768U / teeth - angle) & 65535U : angle;
}

typedef struct { uint16_t radius, turn; } wheel_sample_t;
static wheel_sample_t polar[WHEEL_RADIUS + 1][WHEEL_RADIUS + 1];
static bool polar_ready;
static uint16_t wheel_metal[2][256];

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
    for (unsigned i=0;i<256;++i) {
        uint32_t colors[]={steam_mix(0x564127,0xd7b983,i),steam_mix(0x262d36,0x9ca7b2,i)};
        for (unsigned j=0;j<2;j++) {
            uint32_t v=colors[j];
            wheel_metal[j][i]=(uint16_t)(((v>>8)&0xf800)|((v>>5)&0x7e0)|((v>>3)&31));
        }
    }
    polar_ready = true;
}

static unsigned distance_to_spoke(unsigned angle, unsigned count)
{
    unsigned t = (angle * count) & 65535U;
    return t < 32768U ? t : 65536U - t;
}

static void draw_gear(hub_canvas_t *canvas,
                                  int cx, int cy, int pitch, unsigned teeth, unsigned spokes,
                                  unsigned angle, bool steel)
{
    int radius = pitch + (teeth ? 3 : 1);
    hub_canvas_t c = *canvas;
    if (!steam_clip(&c, (hub_rect_t){cx - radius, cy - radius, 2 * radius + 1, 2 * radius + 1})) return;
    steam_map_t map = steam_map(&c);
    int inv_pitch = 1024/pitch;
    int rim = pitch * 16, root = rim - 22;
    int inside = root - (pitch >= 15 ? 42 : 30);
    int hub = pitch >= 15 ? 58 : 42;
    for (int y = c.y0; y < c.y1; y++) {
        int dy = y - cy;
        for (int x = c.x0; x < c.x1; x++) {
            int dx = x - cx;
            if (abs(dx) > WHEEL_RADIUS || abs(dy) > WHEEL_RADIUS) continue;
            wheel_sample_t p = polar[abs(dy)][abs(dx)];
            if (p.radius > (unsigned)(rim+28)) continue;
            unsigned turn = dy > 0 ? 32768U - p.turn : p.turn;
            if (dx < 0) turn = 65536U - turn;
            turn -= angle;
            int face = 0, edge = 0;
            int distance = p.radius;
            if (distance >= root-20) {
                int tooth = (int)distance_to_spoke(turn, teeth);
                edge = hub_clampi((21300 - tooth) / 265, 0, 42);
                face = hub_clampi((16000 - tooth) / 440, -12, 20);
            }
            int outer = root + edge - distance;
            int ring = distance - inside;
            /* 1/(spokes * 10430) in Q24. Only inner holes need spokes. */
            int spoke = -9;
            if (distance < inside+20 && distance > hub-20)
                spoke = 26 - (int)((distance_to_spoke(turn,spokes) * (unsigned)distance *
                                     (spokes == 5 ? 322U : 402U)) >> 24);
            int wall = ring > spoke ? ring : spoke;
            int bore = hub - distance;
            if (bore > wall) wall = bore;
            int boundary = outer < wall ? outer : wall;
            if (boundary <= -8) continue;
            int incident = -((dx * 28 + dy * 42) * inv_pitch >> 10);
            int bevel = boundary < 20 ? boundary * 5 - 26 : 58;
            int light = hub_clampi(88 + incident + bevel + face + (distance & 7) * 2, 0, 255);
            /* The jewel covers the bore. Quantize the light once per pixel,
             * with a stationary low-amplitude dither on the cut edges. */
            uint16_t ink = wheel_metal[steel][hub_clampi(light+(int)hub_bayer4(x,y)-8,0,255)];
            steam_put(&c, &map, x, y, ink,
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

/* Ten o’clock meshing pair. */
static void draw_gear_window(hub_canvas_t *c, hub_rect_t r, uint32_t phase)
{
    hub_canvas_t clip = *c;
    if (!steam_clip(&clip, r)) return;
    bool land = (c->s->rotation & 1) != 0;
    /* Both centre vectors are 3:4:5 triangles. The pitch radii sum
     * to 35 / 40 px exactly and have the same ratio as 18:12 teeth. */
    int ax = land ? 149 : 166, ay = land ? 154 : 170;
    int bx = ax + (land ? 28 : 32), by = ay + (land ? 21 : 24);
    int pa = land ? 21 : 24, pb = land ? 14 : 16;
    unsigned mesh = steam_bearing(bx - ax, by - ay);

    /* Interlocking primary champagne-gold wheel + driven rhodium-steel escape wheel. */
    draw_gear(&clip, ax, ay, pa, 18, 5,
                          mesh + steam_gear_phase(phase, 18, false), false);
    draw_gear(&clip, bx, by, pb, 12, 4,
                          mesh + 32768U + steam_gear_phase(phase, 12, true), true);
    draw_ruby_pivot(&clip, ax, ay, land ? 620 : 760);
    draw_ruby_pivot(&clip, bx, by, land ? 480 : 580);
}

unsigned steam_balance_turn(const steam_motion_t *m)
{
    int swing = hub_sin_q15((uint32_t)m->beat_ms * 65536U / BEAT_MS);
    return (unsigned)(swing * 22755 / 32768) & 65535U;
}

/* Archimedean spring, Q8 radius and continuous strain. The same stud
 * terminates the last segment at every beat. Bilinear splats avoid
 * rounding a moving coil to a staircase of integer radii. */
static void hairspring(hub_canvas_t *c, int x, int y, int radius, int swing)
{
    steam_map_t map = steam_map(c);
    uint16_t ink = hub_color(c->s,0x96bdd1);
    enum { N = 384 };
    for (int i=0; i<=N; i++) {
        int r = 4*256 + i*(radius-4)*256/N;
        unsigned a = (unsigned)(i*4*65536/N + swing*(N-i)/N - 5400);
        int u = x*256 + hub_sin_q15(a)*r/32768;
        int v = y*256 - hub_sin_q15(a+16384U)*r/32768;
        int fx = u&255, fy = v&255;
        u >>= 8;
        v >>= 8;
        if (u < c->x0 || v < c->y0 || u+1 >= c->x1 || v+1 >= c->y1) continue;
        steam_put(c,&map,u,v,ink,(256-fx)*(256-fy)>>8);
        steam_put(c,&map,u+1,v,ink,fx*(256-fy)>>8);
        steam_put(c,&map,u,v+1,ink,(256-fx)*fy>>8);
        steam_put(c,&map,u+1,v+1,ink,fx*fy>>8);
    }
}

static void draw_balance_window(hub_canvas_t *c, hub_rect_t r, const steam_motion_t *m)
{
    hub_canvas_t clip = *c;
    if (!steam_clip(&clip, r)) return;
    bool land = (c->s->rotation & 1) != 0;
    int cx = r.x+r.w/2, cy = r.y+r.h/2, outer_r = land ? 37 : 41;
    unsigned esc_turn = (uint32_t)m->escape_ms * 65536U / ESCAPE_MS;
    draw_gear(&clip,cx,cy,land?20:22,15,5,esc_turn,true);
    unsigned bal_turn = steam_balance_turn(m);
    hairspring(&clip,cx,cy,land?18:20,(int16_t)bal_turn);
    for (unsigned i=0; i<3; ++i) {
        unsigned a = bal_turn + i*65536U/3;
        hub_point_q8_t tip = steam_polar(cx,cy,outer_r-3,a);
        int dx = hub_sin_q15(a+16384U)*450/32768, dy = hub_sin_q15(a)*450/32768;
        hub_point_q8_t bar[] = {{cx*256-dx,cy*256-dy},{tip.x-dx,tip.y-dy},
                               {tip.x+dx,tip.y+dy},{cx*256+dx,cy*256+dy}};
        hub_polygon_aa(&clip,bar,4,0x87633e);
        bar[2] = tip;
        bar[3] = (hub_point_q8_t){cx*256,cy*256};
        hub_polygon_aa(&clip,bar,4,0xd6b075);
    }
    for (unsigned w=0; w<8; ++w) {
        unsigned a = bal_turn+w*8192U;
        hub_point_q8_t p = steam_polar(cx,cy,outer_r-2,a);
        int u = hub_sin_q15(a)*620/32768, v = -hub_sin_q15(a+16384U)*620/32768;
        hub_point_q8_t weight[] = {{p.x-u-v,p.y-v+u},{p.x+u-v,p.y+v+u},
                                    {p.x+u+v,p.y+v-u},{p.x-u+v,p.y-v-u}};
        hub_polygon_aa(&clip,weight,4,steam_mix(0xb08b59,0xffe8b8,128-(u+v)/7));
    }

    /* Central polished champagne-gold collet & gleaming synthetic ruby jewel! */
    draw_ruby_pivot(&clip, cx, cy, land ? 825 : 920);
}

void steam_mechanisms_draw(hub_canvas_t *c, const steam_motion_t *motion)
{
    const steam_layout_t *l = steam_layout(c->s);
    prepare_wheel_geometry();
    draw_gear_window(c, l->mechanism, motion->mesh_ms);
    draw_balance_window(c, l->crank, motion);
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
    int half = land ? 54 : 59;
    return (hub_rect_t){l->gauge_x[i]-half,l->gauges.y+21,half*2,l->gauges.h-25};
}

void steam_gauge_draw(hub_canvas_t *c, unsigned i, uint32_t value)
{
    const steam_layout_t *l = steam_layout(c->s);
    int half = (c->s->rotation&1) ? 52 : 57;
    int x = l->gauge_x[i]-half, y = l->gauges.y+l->gauges.h-10;
    unsigned reading = value >> 8;
    char text[16];
    if (!value) strcpy(text,"--");
    else if (i==1) snprintf(text,sizeof(text),"%u",reading);
    else snprintf(text,sizeof(text),"%u.%u",reading/10U,reading%10U);
    uint32_t tint = i==2 ? 0x91c8d4 : 0xdfbf87;
    int end = steam_reading(c,x,y-16,text,0xf1f0e9);
    if (!value) return;
    steam_caption(c,end+7,y-14,i==2 ? " MB/s" : i==1 ? " MiB" : " %",tint);
    int fill = ((value&255U)-1U)*2*half/100;
    if (fill) hub_rect(c,x,y,fill,3,tint);
}
