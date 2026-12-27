#ifndef CPR_PUSHER_H
#define CPR_PUSHER_H
#include "cpr_math.h"
enum {
    CPR_MAX = 288,
    CPR_WIDTH = 360,
    CPR_EDGE = 360,
    CPR_SHELF = 19,
    CPR_PIVOT_Z = 395,
    CPR_HALF_GAP = 39,
    CPR_BLADE = 69,
    CPR_ROOT = 6,
    CPR_RELEASE = CPR_PIVOT_Z + 3,
    CPR_SPOUT_Y = 62,
    CPR_SPOUT_Z = 68,
    CPR_BAY_X = 202,
    CPR_ABYSS = -110,
    CPR_RADIUS = 11,
    CPR_PINS = 14,
    CPR_GUIDES = 14,
    CPR_GATE_Z = 91,
    CPR_LANE_Z = 58,
    CPR_WALL_Y = 21
};
enum { COPPER, SILVER, GOLD, GIANT, RUBY, CHEST, TICKET, ORB, STAR, INGOT, PRISM, KINDS };
enum { STATE_DECK, STATE_FALLING, STATE_DROPPING };
enum { FRONT, LEFT_CHUTE, RIGHT_CHUTE };
enum { STUD, WEDGE, GEAR };
typedef struct {
    // x lateral, y depth towards the collector, z elevation from the lower bed.
    float x, y, z, vx, vy, vz, radius, thickness, mass;
    uint8_t kind, tier, spin, bonus, state, tilt, crossed, chute;
} Coin;
typedef struct {
    int x, z, type, radius;
} Pin;
typedef struct {
    float px, pz, dx, dz; // hinge and unit vector towards the tip
} Blade;
extern const Pin cpr_pins[CPR_PINS], cpr_guides[CPR_GUIDES];
typedef struct {
    Coin coins[CPR_MAX];
    int count, phase, gate_phase, extension, blocked, rail, fallen, leaked;
    int arcade, gates, lanes[8], clang, impact_x, impact_z, landed, retired, impacts;
    float baffle_target, baffle_deg, baffle_omega; // degrees, degrees, degrees/tick
    int blade_hits;
    struct {
        int x, kind, tier, bonus;
    } hits[CPR_MAX];
} Pusher;
int cpr_add(Pusher *p, int kind, int tier, float x, float y, float z);
int cpr_release(Pusher *p, int kind, int tier, float jitter);
static inline int cpr_max_angle(int arcade) { return arcade ? 46 : 54; }
Blade cpr_blade(float degrees, int side);
float cpr_front(const Pusher *p);
int cpr_gate(const Pusher *p);
void cpr_step(Pusher *p, int speed, int gate_radius);
void cpr_shake(Pusher *p);
#endif
