#ifndef MOUNTAIN_SIM_H
#define MOUNTAIN_SIM_H

#include <stdbool.h>
#include <stdint.h>

#define MOUNTAIN_WIDTH   480U
#define MOUNTAIN_HEIGHT  854U

/* High-detail polar-ring floating mountain mesh (16 upper rings and 6 underside rings) */
#define MTN_SEGMENTS 44U
#define MTN_TOP_RINGS 16U
#define MTN_BOT_RINGS 6U
#define MTN_TOP_VERTS    (1U + MTN_TOP_RINGS * MTN_SEGMENTS)
#define MTN_BOT_VERTS    (MTN_BOT_RINGS * MTN_SEGMENTS + 1U)
#define MTN_TOTAL_VERTS  (MTN_TOP_VERTS + MTN_BOT_VERTS)
#define MTN_TOP_TRIS     (MTN_SEGMENTS + (MTN_TOP_RINGS - 1U) * MTN_SEGMENTS * 2U)
#define MTN_BOT_TRIS     (MTN_BOT_RINGS * MTN_SEGMENTS * 2U + MTN_SEGMENTS)
#define MTN_TOTAL_TRIS   (MTN_TOP_TRIS + MTN_BOT_TRIS)

#define MTN_MAX_TREES       60U
#define MTN_MAX_ROCKS       26U
#define MTN_MAX_CLOUDS       8U
#define MTN_MAX_ARTEFACTS   16U
#define MTN_MAX_PARTICLES  200U
#define MTN_MAX_STARS      180U
#define MTN_MAX_METEORS      6U
#define MTN_MAX_RIPPLES      8U
#define MTN_DRAW_MAX_PTS   256U

typedef enum {
    MTN_MODE_LIVE = 0,
    MTN_MODE_DRAW = 1
} mountain_mode_t;

typedef enum {
    MTN_SEASON_SPRING = 0,
    MTN_SEASON_SUMMER = 1,
    MTN_SEASON_AUTUMN = 2,
    MTN_SEASON_WINTER = 3
} mountain_season_t;

typedef enum {
    MTN_WEATHER_CLEAR  = 0,
    MTN_WEATHER_CLOUDY = 1,
    MTN_WEATHER_RAIN   = 2,
    MTN_WEATHER_SNOW   = 3,
    MTN_WEATHER_STORM  = 4,
    MTN_WEATHER_FOG    = 5,
    MTN_WEATHER_COUNT  = 6
} mountain_weather_t;

typedef enum {
    MTN_ART_CAR = 0,
    MTN_ART_PIANO,
    MTN_ART_CAMPFIRE,
    MTN_ART_CABIN,
    MTN_ART_TEACUP,
    MTN_ART_ROCKET,
    MTN_ART_LIGHTHOUSE,
    MTN_ART_CHAIR,
    MTN_ART_AIRPLANE,
    MTN_ART_TV,
    MTN_ART_WINDMILL,
    MTN_ART_BALLOON,
    MTN_ART_TENT,
    MTN_ART_SNOWMAN,
    MTN_ART_COUNT
} mountain_artefact_kind_t;

typedef struct {
    float x, y, z;
} mtn_vec3_t;

typedef struct {
    uint16_t v[3];
    mtn_vec3_t normal;
    mtn_vec3_t light_normal;
    uint16_t ground_cell;
    float avg_y;
    float slope;      /* 0 = flat, 1 = vertical/overhang */
    uint8_t ao;       /* 155..255 baked ambient occlusion */
    uint8_t is_under; /* 1 = underside floating rock */
    int8_t stratum;   /* Baked variation along exposed rock beds */
    uint8_t noise;    /* 0..255 facet variation */
} mtn_face_t;

typedef struct {
    float x, y, z;
    float nx, ny, nz;
    float scale;
    float max_scale;
    float age;
    float lifespan;
    uint8_t kind;      /* 0 = alpine pine, 1 = deciduous broadleaf, 2 = birch */
    uint8_t state;     /* 0 = empty, 1 = growing, 2 = mature, 3 = withering */
    uint8_t tint;
} mtn_tree_t;

typedef struct {
    float x, y, z;
    float nx, ny, nz;
    float scale;
    float yaw;
    uint8_t tint;
    uint8_t active;
} mtn_rock_t;

typedef struct {
    float angle;
    float radius;
    float height;
    float speed;
    float scale;
    uint8_t puffs;
} mtn_cloud_t;

typedef struct {
    uint8_t active;
    uint8_t kind;
    uint8_t falling;   /* 1 = drifting in from space, 0 = embedded */
    float x, y, z;     /* current world position */
    float sx, sy, sz;  /* exact start position in sky (outward from landing slope) */
    float tx, ty, tz;  /* exact landing target embedded on mountain */
    float vx, vy, vz;  /* instantaneous velocity for true trajectory trail */
    float nx, ny, nz;  /* landing surface normal */
    float yaw;
    float target_yaw;
    float spin;
    float scale;
    float fall_t;      /* 0..1 exact parametric fall progress */
} mtn_artefact_t;

typedef struct {
    float x, y, z;
    float vx, vy, vz;
    uint8_t kind;      /* 0=rain, 1=snow, 2=leaf, 3=firefly, 4=spark/ember, 5=smoke/steam */
    uint8_t life;
    uint8_t seed;
} mtn_particle_t;

typedef struct {
    int16_t x, y;
    uint8_t bright;
    uint8_t phase;
    uint8_t tint;
} mtn_star_t;

typedef struct {
    float x, y, vx, vy;
    float life;
    float max_life;
    uint8_t active;
} mtn_meteor_t;

typedef struct {
    float x, y;
    float radius;
    float alpha;
    uint8_t note;
    uint8_t active;
} mtn_ripple_t;

typedef struct {
    int16_t x, y;
    uint8_t pen_down;
} mtn_draw_pt_t;

typedef struct {
    float yaw;
    float pitch;
    float dist;
    float target_dist;
    float vel_yaw;
    float vel_pitch;
    uint32_t idle_ticks;
    uint8_t zoom_preset; /* 0 = normal, 1 = close, 2 = wide */
} mtn_camera_t;

typedef struct {
    uint32_t seed;
    uint32_t rng;
    uint32_t frame;
    mountain_mode_t mode;

    /* Procedural mountain mesh */
    mtn_vec3_t verts[MTN_TOTAL_VERTS];
    mtn_vec3_t top_normals[MTN_TOP_VERTS];
    mtn_face_t faces[MTN_TOTAL_TRIS];
    uint16_t vert_count;
    uint16_t face_count;
    float peak_height;
    float birth_t;
    float flock_phase;
    float flock_lift;

    /* Time, seasons & atmosphere */
    float day_time;       /* 0..1 (0=midnight, 0.25=dawn, 0.5=noon, 0.75=dusk) */
    float season_time;    /* 0..4 continuous (0 Spring, 1 Summer, 2 Autumn, 3 Winter) */
    float age_years;
    uint8_t speed_idx; /* 0=1x, 1=8x, 2=28x, 3=quarter speed */

    /* Weather & cosmic events */
    mountain_weather_t weather;
    float weather_timer;
    float snow_cover;
    float cloud_cover;
    float rain_intensity;
    float snow_intensity;
    float fog_intensity;
    float lightning;
    uint32_t bolt_seed;
    float aurora;
    float blood_moon;     /* 0..1 smooth continuous eclipse/blood moon blend */
    float blood_timer;
    float wind_phase;

    /* Entities */
    mtn_tree_t trees[MTN_MAX_TREES];
    mtn_rock_t rocks[MTN_MAX_ROCKS];
    mtn_cloud_t clouds[MTN_MAX_CLOUDS];
    mtn_artefact_t artefacts[MTN_MAX_ARTEFACTS];
    mtn_particle_t particles[MTN_MAX_PARTICLES];
    mtn_star_t stars[MTN_MAX_STARS];
    mtn_meteor_t meteors[MTN_MAX_METEORS];
    mtn_ripple_t ripples[MTN_MAX_RIPPLES];
    float artefact_timer;
    uint32_t artefacts_landed;

    /* Mountain existential thoughts */
    const char *thought_text;
    float thought_alpha;
    float thought_timer;
    float thought_cooldown;

    /* Camera & UI */
    mtn_camera_t cam;
    bool camera_hold, sound_muted;
    uint8_t discoveries;
    bool hud_visible;
    uint32_t hud_hide_ticks;
    bool piano_visible;
    uint8_t note_history[4];
    uint8_t note_hist_len;
    uint32_t note_sequence;
    uint8_t last_note;
    float last_note_flash;

    /* Psychological Drawing Questionnaire state */
    uint8_t draw_step;
    uint32_t draw_hash;
    uint16_t draw_pt_count;
    mtn_draw_pt_t draw_pts[MTN_DRAW_MAX_PTS];
} mountain_sim_t;

void mountain_sim_init(mountain_sim_t *sim, uint32_t seed);
void mountain_sim_generate(mountain_sim_t *sim, uint32_t seed);
void mountain_sim_step(mountain_sim_t *sim);

/* Interaction API */
void mountain_sim_orbit(mountain_sim_t *sim, float dyaw, float dpitch);
void mountain_sim_cycle_zoom(mountain_sim_t *sim);
void mountain_sim_cycle_speed(mountain_sim_t *sim);
void mountain_sim_set_weather(mountain_sim_t *sim, mountain_weather_t w);
void mountain_sim_cycle_weather(mountain_sim_t *sim);
void mountain_sim_set_season(mountain_sim_t *sim, mountain_season_t s);
void mountain_sim_spawn_artefact(mountain_sim_t *sim);
void mountain_sim_trigger_blood_moon(mountain_sim_t *sim);
void mountain_sim_play_note(mountain_sim_t *sim, uint8_t note_idx);
void mountain_sim_enter_draw(mountain_sim_t *sim);
void mountain_sim_draw_point(mountain_sim_t *sim, int16_t x, int16_t y, bool pen_down);
void mountain_sim_draw_next(mountain_sim_t *sim);
void mountain_sim_draw_skip(mountain_sim_t *sim);

const char *mountain_season_name(mountain_season_t s);
const char *mountain_weather_name(mountain_weather_t w);
const char *mountain_draw_prompt(uint8_t step);

#endif
