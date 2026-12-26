#ifndef CPR_DRAW_H
#define CPR_DRAW_H
#include "cpr_game.h"
typedef uint32_t Color;
#define INK 0x11142e
#define NAVY 0x202445
#define STEEL 0x39456a
#define WHITE 0xfff5df
#define AMBER 0xffce5e
#define PEACH 0xff8d50
#define MINT 0x60f5ce
#define PINK 0xff6581
#define ICE 0x8ce6ff
#define LILAC 0xc6abff
#define MUTED 0xafbedc
#define G cpr
#define P cpr.p
#define D cpr.table
#define B cpr.b
#define M cpr.m
#define U cpr.ui
/* The wheel stops for the final 20 ticks. Keep the HUD cache and both
 * prize indicators on exactly the same integer angle and sector. */
static inline int wheel_angle(void) {
    int t = M.wheel > 20 ? M.wheel - 20 : 0;
    return (M.prize * 45 + t * t / 5) % 360;
}
static inline int wheel_slot(void) { return wheel_angle() / 45; }
extern const Color quality[5], classes[HEROES];
enum { VIEW_X = 0, VIEW_Y = 0, VIEW_W = 854, VIEW_H = 480 };
_Static_assert(VIEW_W == CPR_W && VIEW_H == CPR_H, "full landscape canvas required");
void plate(int x, int y, int w, int h, int cut, Color edge, Color face);
void stud(int x, int y);
void tint(int x, int y, int w, int h, Color color, int opacity);
void caption(int x, int y, const char *s, Color color, int scale, int alpha);
const char *decimal(char buf[12], int n);
#ifdef CPR_BOARD_G32S107
enum { CPR_SCENE_PITCH = CPR_LAND_STRIDE };
extern unsigned cpr_hud;
void cpr_prepare_scenes(uint16_t *scratch);
unsigned cpr_render_cached(uint16_t *pixels);
#else
enum { CPR_SCENE_PITCH = CPR_W };
#define cpr_hud HUD_ALL
#endif
Color mix(Color a, Color b, int t);
void rect(int x, int y, int w, int h, Color c);
void shade(int y, int h);
void grad(int x, int y, int w, int h, Color a, Color b);
void line(int x, int y, int u, int v, int width, Color c);
void oval(int x, int y, int w, int h, Color c);
void box(int x, int y, int w, int h, Color edge, Color face);
void bar(int x, int y, int w, int h, int v, int max, Color c);
void spark(int x, int y, int size, Color c);
int label(int x, int y, const char *s, Color c);
void center(int x, int y, const char *s, Color c);
void big(int x, int y, const char *s, Color c);
int number(int x, int y, int n, Color c);
void digits(int x, int y, int n, int scale, Color c);
void cpr_capture_terrain(uint16_t *out, const uint16_t *in, int stride);
void cpr_restore(uint16_t *out, const uint16_t *in, int stride, int narrow);
void cpr_restore_depth(uint16_t *out, const uint16_t *in, int narrow);
void cpr_surface(uint16_t *pixels, int stride);
void cpr_scene(uint16_t *pixels, int stride);
void cpr_controls(void);
void cpr_machine(void);
void cpr_reels(void);
void emblem(int x, int y, int type);
void portrait(int x, int y, int id);
extern int cpr_instances, cpr_die_triangles;
extern int cpr_batches, cpr_triangles, cpr_bakes, cpr_errors;
#endif
