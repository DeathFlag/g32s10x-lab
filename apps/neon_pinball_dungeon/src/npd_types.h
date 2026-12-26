/* Neon Pinball Dungeon — shared data contract.
 *
 * Pure C11, no libc allocation, no libm. All game state lives in npd_sim_t
 * (static storage in npd_game.c on device, caller-owned in tests).
 *
 * Screen: 480 x 854, RGB565. Table coordinates are in screen pixels.
 */
#ifndef NPD_TYPES_H
#define NPD_TYPES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Screen / table geometry                                             */
/* ------------------------------------------------------------------ */
#define NPD_W 480
#define NPD_H 854
#define NPD_HUD_H 64
#define NPD_PLAY_L 16.0f
#define NPD_PLAY_R 430.0f
#define NPD_PLAY_T 68.0f
#define NPD_PLAY_B 838.0f

/* Top dome orbit: circle centre (242, 320).
 * Outer wall arc: R_OUT=226 (left 16, top 94, right 468).
 * Inner arc (top of main playfield): R_IN=184 (left 58, top 136, right 426).
 * Orbit channel is the 42 px ring between the two arcs.
 * Right launch lane: x 435..467 (divider capsule centerline x=432 r=3,
 * outer wall centerline x=469 r=2), floor ball-center y=802, launch x=451. */
#define NPD_DOME_CX 242.0f
#define NPD_DOME_CY 320.0f
#define NPD_DOME_R_OUT 226.0f
#define NPD_DOME_R_IN 184.0f
#define NPD_LANE_X 452.0f
#define NPD_LANE_FLOOR_Y 806.0f
#define NPD_LANE_REST_Y 796.0f
#define NPD_LANE_PULL 22.0f
#define NPD_GATE_Y 344.0f
#define NPD_DRAIN_Y 832.0f
#define NPD_PLAY_SPEED_MAX 1600.0f

#define NPD_BALL_R 8.5f
#define NPD_BUMPER_R 18.f
#define NPD_ROLL_X 242.f
#define NPD_ROLL_Y 148.f
#define NPD_ROLL_PITCH 40.f
#define NPD_SPINNER_X 38.f
#define NPD_SPINNER_Y 300.f
#define NPD_STAND_X 416.f
#define NPD_STAND_Y 420.f
#define NPD_KICK_Y 766.f
#define NPD_SAUCER_HOLD .45f

/* Flippers. Left: rest +27deg, raised -30deg.
 * Right: rest 153deg, raised 210deg (screen coordinates: +y is down). */
#define NPD_FLIP_L_X 120.0f
#define NPD_FLIP_L_Y 766.0f
#define NPD_FLIP_R_X 326.0f
#define NPD_FLIP_R_Y 766.0f
#define NPD_FLIP_LEN 78.5f
#define NPD_FLIP_THICK 14.0f
#define NPD_FLIP_REST_DEG 27.0f
#define NPD_FLIP_UP_DEG 30.0f
#define NPD_FLIP_SPEED_UP 24.0f
#define NPD_FLIP_SPEED_DOWN 15.0f

/* ------------------------------------------------------------------ */
/* Entity limits                                                       */
/* ------------------------------------------------------------------ */
#define NPD_MAX_BALLS 6
#define NPD_MAX_ENEMIES 16
#define NPD_MAX_EMPS 8
#define NPD_MAX_PARTICLES 256
#define NPD_MAX_SHOCKS 20
#define NPD_MAX_FLOATERS 32
#define NPD_MAX_CHAINS 10
#define NPD_MAX_LIGHTS 12
#define NPD_CHAIN_MAX 8
#define NPD_TRAIL 12
#define NPD_MAX_TOUCH 4

/* ------------------------------------------------------------------ */
/* Enums                                                               */
/* ------------------------------------------------------------------ */
enum {
    NPD_ST_TITLE = 0,
    NPD_ST_PLAY,
    NPD_ST_CLEAR,
    NPD_ST_CARD,
    NPD_ST_PAUSE,
    NPD_ST_RESULT
};

enum {
    NPD_MOD_FIRE = 0,     /* 烈焰爆裂 */
    NPD_MOD_CHAIN,        /* 链式雷电 */
    NPD_MOD_PRISM,        /* 棱镜分裂 */
    NPD_MOD_TITAN,        /* 重装泰坦 */
    NPD_MOD_SHIELD,       /* 激光护盾 */
    NPD_MOD_CRIT,         /* 超频暴击 */
    NPD_MOD_MAGNET,       /* 磁力核心 */
    NPD_MOD_CANNON,       /* 双板电磁炮 */
    NPD_MOD_COUNT
};
#define NPD_MOD_MAX_LEVEL 3

enum {
    NPD_EK_NONE = 0,
    NPD_EK_DRONE,           /* 悬浮巡逻无人机 */
    NPD_EK_TURRET,          /* 前装甲护盾炮台 */
    NPD_EK_BARREL,          /* 等离子炸药桶 */
    NPD_EK_WALKER,          /* 重装行者 */
    NPD_EK_ELITE,           /* 双子护盾机甲精英 */
    NPD_EK_BOSS_SHOULDER_L, /* Boss 左肩护盾核心 */
    NPD_EK_BOSS_SHOULDER_R, /* Boss 右肩护盾核心 */
    NPD_EK_BOSS_CORE,       /* Boss 中央装甲核心眼 */
    NPD_EK_REPAIR           /* 修复无人机 */
};

enum {
    NPD_SPR_NORMAL = 0,
    NPD_SPR_FIRE = 1,
    NPD_SPR_LIGHTNING = 2,
    NPD_SPR_TITAN = 3,
    NPD_SPR_CRIT = 4,
    NPD_SPR_TITAN_SMALL = 5,
    NPD_SPR_COUNT = 6
};

/* Particle kinds: 0 spark (additive), 1 ember/smoke (alpha), 2 debris (opaque) */
/* Shock kinds:   0 neon ring, 1 fire ring, 2 crit ring, 3 explosion ring */
/* Chain kinds:   0 lightning arc */

/* ------------------------------------------------------------------ */
/* Core entity structs                                                 */
/* ------------------------------------------------------------------ */
typedef struct {
    float x, y;
    float vx, vy;
    float r;            /* collision radius: 8.5 base, titan 9.8..11.0 */
    float perfect_t;    /* next direct hit pierces armour */
    float lock_t;       /* mechanically captive in the saucer */
    uint8_t rollover;   /* switch currently depressed, independent of lamp mask */
    uint8_t outlane;    /* 1 left, 2 right, committed beyond guide */
    float crit_t;       /* >0 while overloaded platinum crit ball (seconds) */
    float elec_t;       /* >0 while lightning-tinted (seconds) */
    float flame_t;      /* >0 while fire-tinted (seconds) */
    float still_t;      /* anti-stuck low-speed accumulator (seconds) */
    float hit_cd;       /* prevents repeated strikes on the same swing */
    float trail_t;      /* time since last trail sample */
    float trail_x[NPD_TRAIL];
    float trail_y[NPD_TRAIL];
    uint8_t trail_n;
    uint8_t trail_head; /* index of newest trail sample */
    uint8_t active;
    uint8_t held;       /* 1 while waiting on the plunger */
    uint8_t ghost;      /* prism shadow ball (render slightly dim) */
    uint8_t id;
    uint8_t pad[2];
} npd_ball_t;

typedef struct {
    float px, py;       /* pivot */
    float len;          /* 78.5 */
    float thick;        /* 14 */
    float rest_angle;   /* radians, screen coords */
    float up_angle;     /* radians, screen coords */
    float angle;        /* current angle */
    float omega;        /* signed angular velocity, rad/s */
    float recovery;     /* coil recovery after repeated short pulses */
    float stroke;       /* available coil travel at the rising edge */
    float glow;         /* 0..1 visual feedback */
    uint8_t pressed;    /* held by player / AI */
    uint8_t lifting;    /* moving toward up_angle */
    uint8_t dir;        /* +1 if up_angle > rest_angle else -1 */
    uint8_t pad;
} npd_flipper_t;

typedef struct {
    float x, y;
    float r;            /* collision radius 18 */
    float flash;        /* 0..1 hit flash, decays */
    float pulse;        /* visual elastic deformation timer */
    float anim_t;
    uint8_t active;
    uint8_t pad[3];
} npd_bumper_t;

typedef struct {
    float x, y;         /* centre when up */
    float half_w, half_h;
    float flash;
    float down_t;       /* >0 while knocked down (reset countdown) */
    uint8_t up;
    uint8_t pad[3];
} npd_target_t;

typedef struct {
    float x1, y1, x2, y2, x3, y3; /* triangle vertices */
    float cx, cy;                 /* centroid */
    float flash;                  /* 0..1 */
    float cd;                     /* hit cooldown seconds */
} npd_slingshot_t;

typedef struct {
    float x, y;
    float flash;
    float cd;
} npd_pad_t;

typedef struct {
    float x, y;
    float r;            /* 100 */
    float angle;        /* visual rotation, rad */
    float strength;     /* 1 normally, 1.65 during the Eye fight */
    uint8_t active;
    uint8_t pad[3];
} npd_vortex_t;

typedef struct {
    float x, y;          /* current position */
    float hx, hy;        /* home / anchor position */
    float vx, vy;
    float r;             /* collision radius */
    float hp, max_hp;
    float flash;         /* hit flash 0..1 */
    float shield_flash;  /* blocked-by-shield flash 0..1 */
    float angle;         /* facing (turret) or shield arc centre (elite) */
    float angle0;        /* base facing / phase anchor */
    float age;           /* lifetime (repair drones) */
    float emp_cd;        /* boss EMP launch cooldown */
    float move_t;        /* patrol motion timer */
    float anim_t;        /* per-enemy animation phase */
    float hit_cd;        /* collision cooldown with last_ball */
    int8_t last_ball;    /* id of ball that last hit, -1 none */
    uint8_t kind;        /* NPD_EK_* */
    uint8_t active;
} npd_enemy_t;

typedef struct {
    float x, y, vx, vy;
    float life;          /* seconds remaining */
    float hit_cd;        /* collision cooldown with last_ball */
    float flash;
    int8_t last_ball;
    uint8_t active;
    uint8_t pad;
} npd_emp_t;

/* ------------------------------------------------------------------ */
/* FX structs (persist between frames; renderer draws them)            */
/* ------------------------------------------------------------------ */
typedef struct {
    float x, y, vx, vy;
    float life, max_life;
    float size;
    uint16_t color;
    uint8_t kind;        /* 0 spark, 1 ember, 2 debris */
    uint8_t active;
    uint8_t pad[2];
} npd_particle_t;

typedef struct {
    float x, y;
    float r;             /* current radius */
    float r0, r1;        /* start / end radius */
    float life, max_life;
    float width;
    uint16_t color;
    uint8_t kind;        /* 0 neon, 1 fire, 2 crit, 3 explosion */
    uint8_t active;
    uint8_t pad[2];
} npd_shock_t;

typedef struct {
    float x, y, vy;
    float life, max_life;
    float scale;         /* unused multiplier (1.0) */
    uint16_t color;
    uint8_t tier;        /* font tier: 1,2,3 */
    uint8_t active;
    uint8_t pad[2];
    char text[24];       /* ASCII arcade text, e.g. "CRIT 540!" */
} npd_floater_t;

typedef struct {
    float x[NPD_CHAIN_MAX];
    float y[NPD_CHAIN_MAX];
    float life, max_life;
    uint8_t n;           /* number of points, 2..NPD_CHAIN_MAX */
    uint8_t seed;
    uint8_t active;
    uint8_t pad;
} npd_chain_t;

typedef struct {
    float x, y;
    float radius;
    float strength;      /* 0..1 fading */
    float life, max_life;
    uint16_t color;
    uint8_t active;
    uint8_t pad;
} npd_light_t;

/* ------------------------------------------------------------------ */
/* Per-tick input (built by game.c from touch / keys / AI)             */
/* ------------------------------------------------------------------ */
typedef struct {
    uint8_t left;          /* left flipper held */
    uint8_t right;         /* right flipper held */
    uint8_t launch;        /* 1 -> launch held ball with launch_charge */
    float launch_charge;   /* 0..1 */
    uint8_t nudge;         /* 1 -> one-shot nudge */
    float nudge_dir;       /* -1..1 */
} npd_sim_input_t;

/* ------------------------------------------------------------------ */
/* Complete simulation state                                           */
/* ------------------------------------------------------------------ */
typedef struct npd_sim {
    /* ---- flow ---- */
    uint8_t state;         /* NPD_ST_* */
    uint8_t stage;         /* 0..2 */
    uint8_t loop;          /* endless loop counter (0 in main run) */
    uint8_t win;           /* result: 1 victory */
    uint8_t attract;       /* 1 while ST_TITLE background attract runs */
    uint8_t demo;          /* 1 when AI demo is playing */
    uint8_t cards[3];      /* offered module ids in ST_CARD */
    uint8_t card_count;
    uint8_t boss_alive;
    uint8_t pad0;
    float state_t;         /* seconds in current state */
    float clear_t;         /* countdown / duration for ST_CLEAR */
    float slowmo_t;        /* remaining slow-motion real seconds */
    float time_scale;      /* 0.22..1.0 */
    float time;            /* simulated gameplay seconds */
    float fx_time;         /* animation clock (real seconds, never frozen except pause) */
    uint32_t frame;        /* fixed ticks elapsed */
    uint32_t rng;          /* xorshift32 state */

    /* ---- score / player ---- */
    uint32_t score;
    uint16_t combo;
    uint16_t max_combo;
    float combo_t;         /* combo timeout remaining (4.0) */
    uint16_t kills;
    uint16_t total_hits;   /* impacts counted for shield recharge / stats */
    uint8_t lives;         /* 3 at run start */
    uint8_t auto_shield;   /* reserved for status ABI, always zero */
    float ball_save_t;     /* launch ball-save protection (2.5 s) */
    float base_mult;       /* persistent lane bonuses for this stage */
    float mult;            /* base plus temporary combo */
    float mult_pop;        /* visual pulse on multiplier increase */

    /* ---- roguelike modules ---- */
    uint8_t mods[NPD_MOD_COUNT]; /* level 0..3 */
    uint8_t cannon_charge;
    uint8_t cannon_need;   /* 10 - (level-1) */
    uint8_t cannon_lock;   /* 1 until both flippers released after a shot */
    float cannon_beam_t;   /* >0 while beam visual is active */
    uint8_t cannon_ready_flash; /* one-shot visual ping when charge completes */
    uint8_t hits_window;   /* impacts counted toward the next cannon charge */
    uint8_t shield_charges;
    uint8_t shield_max;
    uint8_t shield_recharging;
    uint8_t shield_hits;   /* hits accumulated while recharging */
    uint16_t shield_base;  /* total_hits at last recharge boundary */
    float shield_flash;    /* 0..1 barrier hit visual */
    float shield_cd;       /* short cooldown between barrier saves */

    /* ---- physics helpers ---- */
    float hitstop;         /* seconds of frozen physics remaining */
    float shake;           /* current shake amplitude px */
    float nudge_cd;
    float launch_charge;   /* 0..1 current plunger pull (rendered) */
    float launch_flash;
    uint16_t launches;
    uint16_t prism_ball_spawned;
    float respawn_t;       /* >0 while waiting to respawn a lost ball */
    float chain_cd;        /* global cooldown for lightning-chain procs */
    float ai_hold[2];      /* AI flipper hold timers (demo / attract) */
    float ai_launch_t;     /* AI plunger hold accumulator */
    uint8_t ai_launch_phase;
    uint8_t prev_launch;   /* previous tick launch button state */
    float lane_gate_t;     /* time since last launch (gate pass window) */
    float gate_cd;         /* cooldown for gate bounce feedback */
    float demo_save_cd;    /* demo/attract-only rescue cooldown */
    uint8_t launch_release_req; /* host requests a plunger release edge */
    uint8_t pad_rel[3];

    /* ---- table mechanisms ---- */
    uint8_t lanes, standups;     /* bits from left to right / top to bottom */
    uint8_t lock_count, spinner_charge;
    uint8_t emp_side, lane_buttons;
    float spinner_rate, spinner_phase; /* half turns per second, half turns */
    float flip_jam_t[2];
    float saucer_x, saucer_y;
    float kick_flash;
    npd_ball_t balls[NPD_MAX_BALLS];
    npd_flipper_t flip[2];        /* 0 = left, 1 = right */
    npd_bumper_t bumpers[3];
    npd_target_t targets[3];
    float target_reset_t;
    npd_slingshot_t slings[2];    /* 0 = left, 1 = right */
    npd_pad_t pads[3];            /* orbit speed pads */
    npd_vortex_t vortex;
    uint8_t ball_id_seq;
    uint8_t pad2[3];

    /* ---- hostiles ---- */
    npd_enemy_t enemies[NPD_MAX_ENEMIES];
    npd_emp_t emps[NPD_MAX_EMPS];
    float boss_eye_open_t;        /* >0 while core eye vulnerable (8 s) */
    uint8_t boss_phase;
    uint8_t boss_started;         /* remains set during the death sequence */
    float wave_hp;                /* initial HP, excluding boss reinforcements */
    float boss_barrel_t;
    float boss_emp_t;             /* timer to next EMP launch */
    float boss_repair_t;          /* timer to next repair drone */
    float boss_death_t;           /* boss death sequence timer (visual) */
    float boss_eye_cd;            /* countdown to re-open the core eye */
    float spawn_delay;            /* brief delay before stage-clear is evaluated */

    /* ---- fx pools ---- */
    npd_particle_t particles[NPD_MAX_PARTICLES];
    npd_shock_t shocks[NPD_MAX_SHOCKS];
    npd_floater_t floaters[NPD_MAX_FLOATERS];
    npd_chain_t chains[NPD_MAX_CHAINS];
    npd_light_t lights[NPD_MAX_LIGHTS];
    uint16_t particle_cursor;
    uint16_t shock_cursor;
    uint16_t floater_cursor;
    uint16_t chain_cursor;
    uint16_t light_cursor;
    uint16_t pad3;

    /* ---- persistent stats for result screen ---- */
    uint32_t damage_dealt;
    uint16_t impacts;
    uint16_t crits;
    uint16_t barrels_popped;
    uint16_t shields_saved;
    float run_time;
    uint16_t fire_procs;
    uint16_t chain_procs;
    uint16_t stuck_rescues;
    uint16_t emps_destroyed;
    uint16_t multiballs;
    uint16_t target_banks;
} npd_sim_t;

/* ------------------------------------------------------------------ */
/* UI animation state (owned by game.c, rendered by npd_ui.c)          */
/* ------------------------------------------------------------------ */
typedef struct {
    float time;           /* UI animation clock */
    float page_t;         /* seconds in current page */
    float hover[3];       /* card hover smoothing 0..1 */
    float card_in[3];     /* card reveal 0..1 */
    int hover_card;       /* -1 or 0..2 */
    int press_card;       /* -1 or 0..2 (visual) */
    float button_pulse;   /* primary button pulse 0..1 */
    float result_t;       /* seconds since result opened */
    float pause_t;
    float flash_alpha;    /* global white flash overlay 0..1 */
    int hover_button;     /* 0 none, 1 primary, 2 secondary, 3 pause, 4 resume, 5 restart, 6 title, 7 endless */
    float touch_x[NPD_MAX_TOUCH];  /* active touch dots for visual feedback */
    float touch_y[NPD_MAX_TOUCH];
    float touch_a[NPD_MAX_TOUCH];
    float flip_glow[2];   /* smoothed left/right touch glow 0..1 */
    float clear_glow;     /* stage-clear overlay intensity */
} npd_ui_t;

/* ------------------------------------------------------------------ */
/* Public status snapshot (WASM / device host)                          */
/* ------------------------------------------------------------------ */
typedef struct {
    int32_t state;
    int32_t stage;          /* 0..2 */
    int32_t loop;
    int32_t score;
    int32_t combo;
    int32_t max_combo;
    int32_t mult_x10;
    int32_t lives;
    int32_t kills;
    int32_t mods_mask;      /* bit i set if mods[i] > 0 */
    int32_t demo;
    int32_t win;
    int32_t cards[3];
    int32_t card_count;
    int32_t shield_charges;
    int32_t cannon_charge;
    int32_t boss_core_hp;
    int32_t boss_core_max;
    int32_t enemies_alive;
    int32_t balls_active;
    int32_t auto_shield;
    int32_t stage_progress; /* 0..100 */
    int32_t frame;
} npd_status_t;

#ifdef __cplusplus
}
#endif

#endif /* NPD_TYPES_H */
