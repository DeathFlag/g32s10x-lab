#ifndef CPR_PUSHER_H
#define CPR_PUSHER_H
#include "cpr_math.h"
enum { CPR_MAX = 220, CPR_WIDTH = 360, CPR_EDGE = 360, CPR_SHELF = 19 };
enum { COPPER, SILVER, GOLD, GIANT, RUBY, CHEST, TICKET, ORB, STAR, INGOT, PRISM, KINDS };
typedef struct {
    float x, y, z, vx, vy, vz, radius, thickness, mass;
    uint8_t kind, tier, spin, bonus;
} Coin;
typedef struct {
    Coin coins[CPR_MAX];
    int count, phase, gate_phase, rail, fallen, leaked;
    struct {
        int x, kind, tier, gate, bonus;
    } hits[CPR_MAX];
} Pusher;
int cpr_add(Pusher *p, int kind, int tier, float x, float y, float z);
float cpr_front(const Pusher *p);
int cpr_gate(const Pusher *p);
void cpr_step(Pusher *p, int speed, int gate_radius);
void cpr_shake(Pusher *p);
#endif
