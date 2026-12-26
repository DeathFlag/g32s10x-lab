#ifndef CPR_DRAW_H
#define CPR_DRAW_H
#include "cpr_game.h"
#include "cpr_art.h"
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
extern const Color quality[5], classes[HEROES];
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
void hero_sprite(int x, int y, int id, int scale);
void coin_icon(int x, int y, int r, int kind, int spin);
enum { DECK_TOP = 315, DECK_END = 677 };
int cpr_wall(int y);
void cpr_landscape(int scene);
void cpr_panel(void (*paint)(void));
void cpr_beam(int x, int upper);
void cpr_sprite(int index, int x, int y, int scale, int flash);
void cpr_token(int index, int x, int y, int sweep, int clip);
void cpr_pay_lights(void);
typedef struct {
    int x, y, scale, width;
} Caption;
Caption cpr_caption(int slot, int column, int life, int amount, int critical);
void cpr_stage(void);
void cpr_coin_layer(void);
void cpr_machine(void);
void cpr_controls(void);
#endif
