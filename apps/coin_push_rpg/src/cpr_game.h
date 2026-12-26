#ifndef CPR_GAME_H
#define CPR_GAME_H
#include "cpr_pusher.h"
#include <stddef.h>
#define CPR_SAVE_VERSION 3U
#define CPR_SAVE_BYTES 4064U
/* Physical padding only. Six visible pixels occupy the final 16-pixel tile. */
#define CPR_LAND_STRIDE ((CPR_W + 15) & ~15)
/* Tile-aligned, half-open active band of the arcade machine. */
enum { MACHINE_LEFT = 208, MACHINE_RIGHT = 656 };
enum {
    CPR_W = 854,
    CPR_H = 480,
    HEROES = 12,
    PARTY = 6,
    BAG = 48,
    NODES = 24,
    BUILDINGS = 6,
    MONSTERS = 3,
    MAG = 13
};
enum {
    HUD_MAG = 1, HUD_TICKET = 2, HUD_STATUS = 4, HUD_BAG = 8,
    HUD_TOP = 16, HUD_BOTTOM = 32, HUD_FUNDS = 64, HUD_REWARDS = 128,
    HUD_SIDES = 256, HUD_CARD0 = 512, HUD_PARTY = ((1 << PARTY) - 1) * HUD_CARD0,
    HUD_ALL = (HUD_CARD0 << PARTY) - 1,
    PARTY_Y = 97, CARD_H = 46, TICKET_Y = 380
};
/* A 16-pixel tile or a 9-pixel spark intersects at most two cards. The
 * last card also owns the gap down to the ticket dispenser. */
static inline unsigned cpr_card_at(int y) {
    if (y < PARTY_Y || y >= TICKET_Y)
        return 0;
    int i = (y - PARTY_Y) / CARD_H;
    return HUD_CARD0 << (i < PARTY ? i : PARTY - 1);
}
enum { REELS, CHASE, MULTIPLIER };
enum { PAY_COINS, PAY_TOWER, PAY_JP1, PAY_JP2, PAY_JP3, PAY_ALL, PAY_CHASE, PAY_MULTI };
enum { ADVENTURE, CHALLENGE, TOWER, ARCADE };
enum { RAIN, GUARD, RAGE, LOOT, WHEEL, JACKPOT, GEMS, CAPSULE };
enum { ATK, DISCOUNT, CRIT, POWER, VENOM, LUCK, BARRIER, VALUE, HUNT, AFFIXES };
enum { DOWN, MOVE, UP };
enum {
    S_DROP = 1,
    S_WIN = 2,
    S_HIT = 4,
    S_PRIZE = 8,
    S_JP = 16,
    S_REEL = 32,
    S_TICK = 64,
    S_CRIT = 128,
    S_COIN = 256,
    S_COUNT = 4096,
    S_CLANG = 65536,
    S_JP1 = 131072,
    S_JP2 = 262144,
    S_JP3 = 524288
};
enum {
    AUTO,
    MOTOR,
    RAIL,
    QUAKE,
    NOZZLE,
    GIANTS,
    ROSTER,
    WAGES,
    MIGHT,
    HEALTH,
    ARMOR,
    MEDIC,
    PRECISION,
    BRUTAL,
    TOXIN,
    FIND,
    BOUNTY,
    MINT,
    GATE,
    MATCH,
    FORTUNE,
    POOL,
    STORM,
    FEVER
};
typedef struct {
    uint8_t slot, grade, level, owner, affix[3];
} Gear; // grade 0 = empty, owner 1..12
typedef struct {
    int star, trait, hp, shield, pay, combo;
} Hero;
typedef struct {
    int gold, gems, tickets, dust;
    int cleared, stage, challenge, trophies, floor, best, mode;
    int talent[NODES], town[BUILDINGS], team[PARTY], recycle;
    Hero hero[HEROES];
    Gear bag[BAG];
} Profile;
typedef struct {
    int hp[MONSTERS], max, charge, wave, turn, poison, burn, frost, angry, rest;
} Battle;
typedef struct {
    int jp, slots[9], spinning, spins, wheel, wheels, prize, rain, chests, flood, rage;
    int quake, cooldown, aim, multi, automatic, muted;
    int paid, record;
    int ammo[MAG], loaded, reload, swing, arm, fast, ticket, issued;
    int lanes[8], lines, lamp, spin_index, stack, combo, combo_time;
    int bank, pools[4], payout_queue, award_total, award, outlet, display_time;
    int camera, view, game, round, arcade_spins, collection, trigger_lock, rescue;
    int line_time, chase_prize, ball_lane, ball_y, ball_v, balls, get;
} Machine;
typedef struct {
    int id, target, amount, life, critical, ultimate, cell;
} Effect;
typedef struct {
    int paused, held, drag, shake, tab, slide, page, selected, position, item, branch,
        target;
    int clang, cx, cz, flash_gate, paper, prize_time, lightning;
    int banner, sound, shock, flashing;
    const char *notice;
    Effect fx[24];
    struct {
        int x, id[2], life;
    } flights[CPR_MAX];
    int next, flight, recipient;
    int hit[HEROES], heal[HEROES], healed[HEROES], enemy_hit[MONSTERS];
    int quake_total, rail_total, new_gear;
} Interface;
typedef struct {
    Pusher table;
    Profile p;
    Battle b;
    Machine m;
    Interface ui;
    uint32_t rng, frame;
} Game;
extern Game cpr;
extern const char *const hero_names[HEROES], *const skills[HEROES];
extern const char *const backgrounds[6], *const traits[6], *const affixes[AFFIXES];
extern const char *const towns[BUILDINGS], *const passives[BUILDINGS], *const talents[NODES];
extern const char *const bosses[9], *const regions[5], *const prizes[8];
extern const int rarity[HEROES], multipliers[4];
int cpr_roll(int n);
void cpr_gain(int *value, int n);
void cpr_note(const char *s);
int cpr_limit_party(void);
int cpr_in_team(int id);
int cpr_recruit(int id);
int cpr_swap(int id, int pos);
int cpr_origin(int id);
int cpr_stat(int id, int stat);
int cpr_hp(int id);
int cpr_wage(int id);
int cpr_drop(int grade);
int cpr_equip(int id, int item);
int cpr_best(int id);
unsigned cpr_hints(void);
int cpr_forge(int item, int action);
int cpr_study(int node);
int cpr_build(int town);
int cpr_boss(void);
int cpr_enemy_count(void);
void cpr_encounter(void);
void cpr_setup_table(int arcade);
void cpr_mode(int mode, int index);
void cpr_pay(int amount, int x);
void cpr_pay_material(int kind, int tier, int x);
void cpr_battle(void);
void cpr_clear_wave(void);
void cpr_reward(int prize);
void cpr_giant_prize(void);
void cpr_collect(int kind, int tier, int x, int gate);
int cpr_shoot(void);
void cpr_game_init(uint32_t seed);
void cpr_game_tick(void);
int cpr_drop_zone(int x, int y);
void cpr_game_touch(int event, int x, int y);
void cpr_game_key(int key);
void cpr_game_render(uint16_t *pixels, int stride);
size_t cpr_game_save_encode(uint8_t *buf, size_t cap);
int cpr_game_save_decode(const uint8_t *buf, size_t len);
#endif
