#ifndef CPR_PUSHER_H
#define CPR_PUSHER_H
#include "cpr_math.h"
enum {
    CPR_MAX = 220,
    CPR_WIDTH = 360,
    CPR_EDGE = 360,
    CPR_SHELF = 19,
    CPR_RELEASE = 234,
    CPR_GATE_Z = 90,
    CPR_LANE_Z = 58,
    CPR_WALL_Y = 21
};
enum { COPPER, SILVER, GOLD, GIANT, RUBY, CHEST, TICKET, ORB, STAR, INGOT, PRISM, KINDS };
enum { STATE_DECK, STATE_FALLING };
typedef struct {
    // x lateral, y depth towards the collector, z elevation from the lower bed.
    float x, y, z, vx, vy, vz, radius, thickness, mass;
    uint8_t kind, tier, spin, bonus, state, tilt, crossed;
} Coin;
typedef struct {
    int x, z, triangle;
} Pin;
extern const Pin cpr_pins[4];
typedef struct {
    Coin coins[CPR_MAX];
    int count, phase, gate_phase, rail, fallen, leaked;
    int arcade, gates, lanes[8], clang, impact_x, impact_z, landed;
    struct {
        int x, kind, tier, bonus;
    } hits[CPR_MAX];
} Pusher;
int cpr_add(Pusher *p, int kind, int tier, float x, float y, float z);
int cpr_release(Pusher *p, int kind, int tier, int x);
float cpr_front(const Pusher *p);
int cpr_gate(const Pusher *p);
void cpr_step(Pusher *p, int speed, int gate_radius);
void cpr_shake(Pusher *p);
#endif
