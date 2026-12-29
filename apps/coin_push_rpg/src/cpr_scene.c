#include "cpr_scene.h"
#include "graphics3d.h"
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
#include <riscv_aie.h>
typedef aie_vuint16_t Pixel8 __attribute__((aligned(16), may_alias));
#define CPR_AIE 1
#endif

enum { DEPTH_PIXELS = CPR_SCENE_PITCH * VIEW_H };
#ifdef CPR_BOARD_G32S107
enum { CAP = 6144, ALIGN = 64 };
static int bounds_start, track_bounds;
#else
enum { CAP = 2048, ALIGN = 16 };
#endif
typedef struct {
    _Alignas(ALIGN) uint16_t color[DEPTH_PIXELS], z[DEPTH_PIXELS];
    int key;
} Terrain;
/* One replaceable pair irrespective of the number of chapters or cameras. */
static Terrain terrain;
_Static_assert(sizeof terrain <= 1660000, "single PSRAM terrain cache");
_Alignas(ALIGN) static uint16_t depth[DEPTH_PIXELS];
static const graphics3d_rect_t viewport = {0, 0, VIEW_W, VIEW_H};
static graphics3d_target_t target;
static const uint8_t coarse[CAP] = {0};
static graphics3d_vertex_t verts[CAP];
static graphics3d_indexed_triangle_t faces[CAP];
static int nv, nf;
int cpr_batches, cpr_triangles, cpr_bakes, cpr_errors;

#ifdef CPR_BOARD_G32S107
/* Flush a projected object bound before moving to a distant object.
 * reserve() may split a large mesh, so submission closes the last group
 * too. Canonical die vertices are never part of a live group. */
void cpr_bounds(void) {
    if (!track_bounds || bounds_start == nv)
        return;
    int l = VIEW_W * 16, r = 0, t = VIEW_H * 16, b = 0;
    for (int i = bounds_start; i < nv; ++i) {
        int x = verts[i].x, y = verts[i].y;
        if (x < l) l = x;
        if (x > r) r = x;
        if (y < t) t = y;
        if (y > b) b = y;
    }
    bounds_start = nv;
    cpr_mesh_bounds(l >> 4, t >> 4, (r >> 4) - (l >> 4) + 1, (b >> 4) - (t >> 4) + 1);
}
#endif

static void submit(const graphics3d_rect_t *clip) {
#ifdef CPR_BOARD_G32S107
    cpr_bounds();
    bounds_start = 0;
#endif
    if (nf) {
        graphics3d_indexed_batch_t batch = {verts, nv, NULL, 0, faces, nf};
        if (graphics3d_draw_indexed_lod(&target, clip, &batch, coarse, nf, NULL) !=
            GRAPHICS3D_OK)
            cpr_errors++;
        cpr_batches++;
        cpr_triangles += nf;
    }
    nv = nf = 0;
}
static void flush(void) { submit(&viewport); }
static inline void reserve(void) {
    if (nv > CAP - 128 || nf > CAP - 128)
        flush();
}
typedef struct {
    float distance, focal, up, forward, offset;
} Lens;
static Lens lens;
static void set_view(int arcade, int step) {
    float t = step / 24.f;
    t = t * t * (3 - 2 * t);
    // Frame the higher hinges without cropping the collector. Keep the
    // close lens unchanged at the far end of the camera transition.
    float up = arcade ? .245f + t * .285f : .278f;
    lens = (Lens){arcade ? 1000 + 100 * t : 1200, arcade ? 750 + 630 * t : 800, up,
                  cpr_root(1 - up * up), arcade ? 112 - 186 * t : 71};
}
static inline float zoom(Vec p) {
    float d = lens.distance - lens.forward * p.y - lens.up * p.z;
    float near_plane = lens.focal * .47f;
    return lens.focal / (d < near_plane ? near_plane : d > 2600 ? 2600 : d);
}
static inline float projected_y(Vec p) {
    return lens.offset + lens.up * p.y - lens.forward * p.z;
}
Screen screen_at(Vec p) {
    float k = zoom(p);
    return (Screen){(int)(427.5f + (p.x - 180) * k), (int)(240.5f + projected_y(p) * k)};
}
Vec anchor(float x, float y, float depth_y) {
    float t = (y - 240) / lens.focal;
    float d = lens.distance - lens.forward * depth_y;
    float z = (lens.offset + lens.up * depth_y - t * d) / (lens.forward - lens.up * t);
    return vec(180 + (x - 427) * (d - lens.up * z) / lens.focal, depth_y, z);
}
static inline int project_x(float x, float k) {
    return (int)(6832 + (x - 180) * 16 * k) - 16 * VIEW_X;
}
static inline float project(int index, Vec p, int light) {
    float k = zoom(p);
    graphics3d_vertex_t *v = &verts[index];
    v->x = project_x(p.x, k);
    v->y = (int)(3840 + projected_y(p) * 16 * k) - 16 * VIEW_Y;
    // Reciprocal camera depth is linear in screen space.
    v->z = (uint16_t)(65520 - 30000 * k);
    v->light = (uint8_t)light;
    return k;
}
static inline int vertex(Vec p, int light) {
    project(nv, p, light);
    return nv++;
}
static inline void tri(int a, int b, int c, Color col) {
    // Reject sub-pixel slivers before submitting tiny props or edge-on faces.
    graphics3d_vertex_t *u = verts + a, *v = verts + b, *w = verts + c;
    int area = (v->x - u->x) * (w->y - u->y) - (v->y - u->y) * (w->x - u->x);
    if (area > -160 && area < 160)
        return;
    uint16_t rgb = (uint16_t)(((col >> 8) & 0xf800) | ((col >> 5) & 0x7e0) | ((col >> 3) & 31));
    faces[nf++] = (graphics3d_indexed_triangle_t){{a, b, c}, GRAPHICS3D_INDEXED_SOLID, rgb};
}
static inline int front(int a, int b, int c) {
    const graphics3d_vertex_t *u = verts + a, *v = verts + b, *w = verts + c;
    return (v->x - u->x) * (w->y - u->y) > (v->y - u->y) * (w->x - u->x);
}
static void quad(int a, int b, int c, int d, Color color) {
    if (front(a, b, c)) {
        tri(a, b, c, color);
        tri(a, c, d, color);
    }
}
void facet(Vec a, Vec b, Vec c, Color col) {
    reserve();
    int i = vertex(a, 215);
    vertex(b, 255);
    vertex(c, 176);
    tri(i, i + 1, i + 2, col);
}
// Front, top and the two lateral faces. The camera never sees the back or underside.
void block(Vec p, float w, float d, float h, Color color) {
    reserve();
    int i = nv;
    for (int k = 0; k < 8; k += 2) {
        Vec left = vec(p.x - .5f * w, p.y + ((k & 2) ? .5f : -.5f) * d,
                       p.z + ((k & 4) ? h : 0));
        float scale = project(nv, left, k & 4 ? 255 : 146);
        verts[nv + 1] = verts[nv];
        verts[nv + 1].x = project_x(p.x + .5f * w, scale);
        verts[nv + 1].light = k & 4 ? 232 : 146;
        nv += 2;
    }
    quad(i + 4, i + 5, i + 7, i + 6, color);
    quad(i + 3, i + 2, i + 6, i + 7, mix(color, 0x19132a, 69));
    quad(i + 2, i, i + 4, i + 6, mix(color, 0x99eaff, 43));
    quad(i + 1, i + 3, i + 7, i + 5, mix(color, 0x100a30, 116));
}
// A tapered ring with flat side normals. Light arrives from upper left.
static const float cx[12] = {1,  .8660254f,  .5f,  0, -.5f, -.8660254f,
                             -1, -.8660254f, -.5f, 0, .5f,  .8660254f};
static const float cy[12] = {0, .5f,  .8660254f,  1,  .8660254f,  .5f,
                             0, -.5f, -.8660254f, -1, -.8660254f, -.5f};
// Incoming sun direction (-0.53, 0.29, 0.79). The face normal is
// proportional to (nx, ny, (base - top) / height).
static int shadow(float nx, float ny, float nz, float inv_len) {
    float diffuse = (-.53f * nx + .29f * ny + .79f * nz) * inv_len;
    return cpr_limit((int)(148 - 162 * diffuse), 9, 158);
}
void crystal(Vec p, float r, float d, float h, float taper, int n, Color color) {
    reserve();
    int i = nv;
    float skew = (1 - taper) * r / (h + .01f);
    float inv_len = 1.f / cpr_root(1 + skew * skew);
    /* The square and hexagonal rings divide the twelve sample directions. */
    int step = 12 / n;
    for (int j = 0; j < n; j++) {
        int k = j * step;
        float x = cx[k] * r, y = cy[k] * d;
        vertex(vec(p.x + x, p.y + y, p.z), 158 + (int)(30 * cy[k]));
        int light = 235 - (int)(20 * cx[k]);
        if (!taper && j) {
            verts[nv] = verts[i + 1];
            verts[nv++].light = (uint8_t)light;
        } else
            vertex(vec(p.x + x * taper, p.y + y * taper, p.z + h), light);
    }
    for (int j = 0; j < n; j++) {
        int a = i + j * 2, b = j + 1 == n ? i : a + 2, k = j * step;
        if (!front(a, b, a + 1))
            continue;
        int shade = shadow(cx[k], cy[k], skew, inv_len);
        Color side = mix(color, 0x100d32, shade);
        tri(a, b, a + 1, side);
        if (taper)
            tri(b, b + 1, a + 1, side);
    }
    if (taper)
        for (int j = 1; j < n - 1; j++)
            tri(i + 1, i + j * 2 + 1, i + j * 2 + 3, color);
}
void beam(Vec a, Vec b, float r, Color color) {
    // Extrude a diamond cross-section around the projected shaft.
    reserve();
    float x = b.x - a.x, z = b.z - a.z;
    float k = r / cpr_root(x * x + z * z + .01f);
    int j = nv;
    for (int i = 0; i < 2; i++) {
        Vec p = i ? b : a;
        vertex(vec(p.x - z * k, p.y, p.z + x * k), 255);
        vertex(vec(p.x, p.y + r, p.z), 236);
        vertex(vec(p.x + z * k, p.y, p.z - x * k), 190);
        vertex(vec(p.x, p.y - r, p.z), 255);
    }
    for (int i = 0; i < 4; i++) {
        int u = j + i, v = j + (i + 1) % 4;
        quad(u, u + 4, v + 4, v, i & 1 ? mix(color, 0x131738, 74) : color);
    }
    for (int i = j; i <= j + 4; i += 4) {
        tri(i, i + 1, i + 2, color);
        tri(i, i + 2, i + 3, color);
    }
}
/* A pair of staggered latitude rings and two poles. Shared lit vertices
 * keep the volume round while each facet retains a little of its own hue. */
void gem(Vec p, float rx, float ry, float rz, Color c) {
    reserve();
    int i = vertex(vec(p.x, p.y, p.z - rz), 104);
    vertex(vec(p.x, p.y, p.z + rz), 255);
    for (int j = 0; j < 12; j++) {
        float nx = cx[j], ny = cy[j];
        int intensity = (j & 1 ? 215 : 163) + (int)(ny * 28 - nx * 39);
        vertex(vec(p.x + rx * nx, p.y + ry * ny, p.z + (j & 1 ? .42f : -.42f) * rz),
               cpr_limit(intensity, 75, 255));
    }
    for (int j = 0; j < 12; j += 2) {
        int a = i + 2 + j, b = i + 2 + (j + 2) % 12;
        Color tint = mix(c, 0x201838, j == 0 ? 58 : 18);
        if (front(i, b, a))
            tri(i, b, a, tint);
        if (front(a, b, a + 1))
            tri(a, b, a + 1, c);
        if (front(a + 1, b, b + 1))
            tri(a + 1, b, b + 1, tint);
        if (front(i + 1, a + 1, b + 1))
            tri(i + 1, a + 1, b + 1, c);
    }
}

static const Color metal[KINDS] = {0xff924b, 0xe1efff, 0xffca38, 0xffb425, 0xff345c, 0xf88247,
                                   0x5cffb3, 0x32d6ff, 0xfc9afa, 0xffd741, 0x996aff};
static inline Vec coin_point(Vec p, float u, float v, float h, float sn, float cs, int side) {
    return side ? vec(p.x + u * cs + side * h * sn, p.y + v, p.z - side * u * sn + h * cs)
                : vec(p.x + u, p.y + v * cs + h * sn, p.z - v * sn + h * cs);
}
/* The contact patch is actually depth-tested against the supporting
 * surface. Never draw a hovering shadow on the pegboard or in the chute. */
static void mint(Vec p, float r, float thick, int tilt, int kind, int spin, int side,
                 int supported) {
    reserve();
    float sn = cpr_sine(tilt), cs = cpr_sine(90 - tilt);
    Color col = metal[kind], dark = kind == SILVER ? 0x242640 : 0x451821;
    if (supported && tilt < 46) {
        int i = nv;
        for (int j = 0; j < 12; j++)
            vertex(vec(p.x + r * (.095f + cx[j] * 1.10f), p.y + r * (.10f + cy[j] * 1.10f),
                       p.z + .56f),
                   185);
        for (int j = 1; j < 11; j++)
            tri(i, i + j, i + j + 1, kind == SILVER ? 0x33263f : 0x492031);
        p.z += sn * r;
    }
    int start = nv;
    int phase = (spin & 255) * 12 >> 8;
    for (int j = 0; j < 12; j++) {
        float x = cx[j] * r, y = cy[j] * r;
        int l = (int)(221 - 27 * cx[j] - 7 * cy[j]);
        vertex(coin_point(p, x, y, 0, sn, cs, side), 131);
        vertex(coin_point(p, x, y, thick, sn, cs, side), l);
        vertex(coin_point(p, x * .74f, y * .74f, thick, sn, cs, side), 255);
        vertex(coin_point(p, x * .65f, y * .65f, thick * .84f, sn, cs, side), l);
    }
    int center = vertex(coin_point(p, 0, 0, thick * .84f, sn, cs, side), 238);
    for (int j = 0; j < 12; j++) {
        int a = start + 4 * j, b = start + 4 * ((j + 1) % 12);
        int glint = (j + phase) % 6;
        if (front(a, b, a + 1)) {
            Color edge = mix(col, dark, glint == 1 ? 52 : ((j & 1) ? 130 : 101));
            tri(a, b, a + 1, edge);
            tri(b, b + 1, a + 1, glint == 1 ? col : mix(edge, col, 75));
            // A narrow bevel across each reeded segment catches the key light.
            Vec flute =
                coin_point(p, cx[j] * r * 1.045f, cy[j] * r * 1.045f, thick * .62f, sn, cs, side);
            int ridge = vertex(flute, 252);
            tri(a, ridge, b + 1, glint == 1 ? mix(col, WHITE, 85) : mix(col, dark, 69));
        }
        if (!supported && j > 0 && j < 11 && front(start, b, a))
            tri(start, b, a, mix(col, dark, 93));
        if (!front(center, a + 1, b + 1))
            continue;
        Color rim = mix(col, 0xfffbd0, glint < 2 ? 246 : j < 6 ? 53 : 135);
        tri(a + 1, b + 1, a + 2, rim);
        tri(a + 2, b + 1, b + 2, rim);
        Color groove = j < 6 ? mix(col, WHITE, 68) : mix(col, dark, 141);
        tri(a + 2, b + 2, a + 3, groove);
        tri(a + 3, b + 2, b + 3, groove);
        tri(center, a + 3, b + 3, mix(col, dark, glint == 0 ? 13 : 42));
    }
    if (front(center, start + 1, start + 5)) {
        float h = thick * .94f;
        int a = nv;
        for (int i = 0; i < 4; i++) {
            int k = (i * 3 + (spin >> 5)) % 12;
            vertex(coin_point(p, cx[k] * r * .32f, cy[k] * r * .45f, h, sn, cs, side),
                   i == 1 ? 195 : 255);
        }
        tri(a, a + 1, a + 3, mix(col, dark, 109));
        tri(a + 1, a + 2, a + 3, mix(col, WHITE, 160));
    }
}
void medallion(Vec p, float r, float thick, int tilt, int kind, int spin) {
    mint(p, r, thick, tilt, kind, spin, 0, tilt != 90);
}
/* A key identifies the complete canonical mesh. Resolve it only when
 * drawing an instance: the small WASM atlas can evict a die mid-frame
 * without invalidating queued instances or changing their Z order. */
enum {
    FINISHES = 3, ROWS = 10, UPRIGHT = 46, ANGLES = UPRIGHT + 1, MAX_HEIGHT = 64,
#ifdef CPR_BOARD_G32S107
    DIE_PIXELS = 512 * 64 * MAX_HEIGHT, DIES = 512,
#else
    DIE_PIXELS = 107520, DIES = DIE_PIXELS / (32 * 40),
#endif
    KEYS = KINDS * ROWS * ANGLES * FINISHES
};
_Alignas(ALIGN) static uint16_t die_rgb[DIE_PIXELS], die_z[DIE_PIXELS];
typedef struct {
    int key, z, lo, hi;
    uint8_t top, bottom, xmin, xmax;
    uint8_t left[MAX_HEIGHT], right[MAX_HEIGHT];
} Die;
static Die dies[DIES];
static uint16_t directory[KEYS];
static int next_die, die_width, die_height;
#ifdef CPR_BOARD_G32S107
/* Keep every die used in this frame resident until the next frame.
 * Replacing a hit early in a dense burst would re-bake it on replay. */
_Static_assert((int)DIES > (int)CPR_MAX, "one free slot after pinning a full table");
static uint8_t pinned[DIES];
#endif
int cpr_instances, cpr_die_triangles;
typedef struct {
    int key, x, y, z;
} Instance;
static Instance instances[CPR_MAX];

static int bake_die(int key, int w, int h) {
    int area = w * h;
#ifdef CPR_BOARD_G32S107
    while (pinned[next_die])
        next_die = (next_die + 1) % DIES;
    int id = next_die;
    next_die = (next_die + 1) % DIES;
#else
    int id = next_die++;
    if (next_die == DIES || next_die * area > DIE_PIXELS - area)
        next_die = 0;
#endif
    Die *die = dies + id;
    if (directory[die->key] == id + 1)
        directory[die->key] = 0;
    directory[key] = (uint16_t)(id + 1);
    die->key = key;
    int finish = key % FINISHES, angle = key / FINISHES % ANGLES;
    int row = key / (FINISHES * ANGLES) % ROWS, kind = key / (FINISHES * ANGLES * ROWS);
    int upright = angle == UPRIGHT;
    // Deck rows start at one. Use row zero for an airborne die without
    // the contact shadow or deck-height correction, in the same atlas.
    Vec q = upright ? vec(180, 21, row ? 310 : 180)
            : !row ? vec(180, 70, CPR_SPOUT_Z)
                   : vec(180, 38 + 36 * row, row == 1 ? 19 : 0);
    mint(q, CPR_RADIUS, 6, upright ? 90 : angle, kind, finish * 38, 0, !upright && row);
    Screen center = screen_at(q);
    int dy = upright ? h / 2 : h * 5 / 8;
    for (int j = 0; j < nv; ++j) {
        verts[j].x += (w / 2 - center.x) * 16;
        verts[j].y += (dy - center.y) * 16;
    }
    uint16_t *z = die_z + id * area;
    graphics3d_target_t tile = {die_rgb + id * area, z, area, area, w, h, w, w};
    graphics3d_indexed_batch_t batch = {verts, nv, NULL, 0, faces, nf};
    if (graphics3d_clear_depth(&tile, NULL, GRAPHICS3D_DEPTH_FAR) != GRAPHICS3D_OK ||
        graphics3d_draw_indexed_lod(&tile, NULL, &batch, coarse, nf, NULL) != GRAPHICS3D_OK)
        ++cpr_errors;
    cpr_die_triangles += nf;
    nv = nf = 0;
    die->z = (int)(65520 - 30000 * zoom(q));
    die->top = h;
    die->bottom = die->xmax = 0;
    die->xmin = w;
    die->lo = GRAPHICS3D_DEPTH_FAR;
    die->hi = 0;
    for (int j = 0; j < h; ++j, z += w) {
        int l = 0, u = w;
        while (l < u && z[l] == GRAPHICS3D_DEPTH_FAR)
            ++l;
        while (u > l && z[u - 1] == GRAPHICS3D_DEPTH_FAR)
            --u;
        die->left[j] = (uint8_t)l;
        die->right[j] = (uint8_t)u;
        if (l == u)
            continue;
        if (j < die->top) die->top = j;
        die->bottom = j + 1;
        if (l < die->xmin) die->xmin = l;
        if (u > die->xmax) die->xmax = u;
        for (int i = l; i < u; ++i) {
            if (z[i] < die->lo) die->lo = z[i];
            if (z[i] > die->hi && z[i] != GRAPHICS3D_DEPTH_FAR) die->hi = z[i];
        }
    }
    return id;
}

void cpr_disc(Vec p, const Coin *a, int tilt) {
    int arcade = P.mode == ARCADE;
    int flying = a->state == STATE_FALLING && a->bonus;
    if (a->kind == GIANT || a->kind == CHEST ||
        (tilt != 90 && ((unsigned)tilt > 45 || a->z > 120))) {
        mint(p, a->radius, a->thickness, tilt, a->kind, a->spin, 0, !flying && tilt != 90);
        cpr_bounds();
        return;
    }
    /* The deck already caps landings at 45 degrees in cpr_mechanism.
     * Keep every intermediate angle, including the long 9-degree slide. */
    int row = (int)((p.y - 20) / 36);
    row = tilt == 90 ? (a->z > 240) : flying ? 0 : row < 1 ? 1 : row >= ROWS ? ROWS - 1 : row;
    int finish = (a->spin / 21) % FINISHES;
    if (arcade && tilt == 9 && row <= 5)
        finish &= 1;
    int key = ((a->kind * ROWS + row) * ANGLES + (tilt == 90 ? UPRIGHT : tilt)) * FINISHES + finish;
    float k = zoom(p);
    int x = (int)(427.5f + (p.x - 180) * k);
    int y = (int)(240.5f + projected_y(p) * k);
    int h = die_height;
    instances[cpr_instances++] = (Instance){key, x - die_width / 2,
        y - (tilt == 90 ? h / 2 : h * 5 / 8), (int)(65520 - 30000 * k)};
}

#ifdef CPR_AIE
/* The surface and each atlas row are aligned, but the projected centre
 * need not be. Assemble the matching source lanes from aligned loads.
 * Do not issue unaligned lavh/savh instructions on the device. */
static inline Pixel8 shifted(const uint16_t *p, int phase) {
    const Pixel8 *aligned = (const Pixel8 *)(p - phase);
    Pixel8 a = aligned[0];
    if (!phase)
        return a;
    Pixel8 b = aligned[1];
#define SHIFT(n) case n: return __builtin_shufflevector(a,b,n,n+1,n+2,n+3,n+4,n+5,n+6,n+7)
    switch (phase) {
        SHIFT(1); SHIFT(2); SHIFT(3); SHIFT(4); SHIFT(5); SHIFT(6); SHIFT(7);
    }
#undef SHIFT
    return a;
}
#endif

static inline void stamp(uint16_t *dst, uint16_t *z, const uint16_t *color, const uint16_t *depths,
                         int l, int r, int dz, int w, int vector) {
    int i = l;
#ifdef CPR_AIE
    if (vector) {
        int phase = (int)(-(uintptr_t)z >> 1) & 7;
        int begin = ((l - phase + 7) & ~7) + phase;
        int end = ((r - phase) & ~7) + phase;
        /* Round out to whole vectors where the atlas contains transparent
         * padding. Keep scalar edges at the cell boundary. */
        if (begin > l && begin >= 8)
            begin -= 8;
        if (end < r && end + 8 <= w)
            end += 8;
        for (; i < begin && i < r; ++i) {
            int d = depths[i] + dz;
            if (d < z[i] && depths[i] != GRAPHICS3D_DEPTH_FAR) {
                z[i] = (uint16_t)d;
                dst[i] = color[i];
            }
        }
        Pixel8 delta = (Pixel8)_aie_mfcpuh((int16_t)dz);
        Pixel8 far_z = (Pixel8)_aie_mfcpuh(-1);
        for (i = begin; i < end; i += 8) {
            Pixel8 raw = shifted(depths + i, phase);
            Pixel8 d = raw + delta;
            aie_vbool16_t visible = _aie_pand_b16(_aie_pcltuh(raw, far_z),
                                                   _aie_pcltuh(d, *(Pixel8 *)(z + i)));
            _aie_savh_m(visible, d, (aie_vint16_t *)(z + i), 0);
            _aie_savh_m(visible, shifted(color + i, phase), (aie_vint16_t *)(dst + i), 0);
        }
    }
#else
    (void)w;
    (void)vector;
#endif
    for (; i < r; ++i) {
        int d = depths[i] + dz;
        if (d < z[i] && depths[i] != GRAPHICS3D_DEPTH_FAR) {
            z[i] = (uint16_t)d;
            dst[i] = color[i];
        }
    }
}

/* Strict-less testing after the last opaque batch gives equal-depth
 * fragments the same owner for every mesh buffer capacity. */
static void draw_instances(void) {
    int w = die_width, h = die_height;
#ifdef CPR_BOARD_G32S107
    __builtin_memset(pinned, 0, sizeof pinned);
#endif
    for (int k = 0; k < cpr_instances; ++k) {
        Instance a = instances[k];
        int id = directory[a.key] - 1;
        if (id < 0)
            id = bake_die(a.key, w, h);
#ifdef CPR_BOARD_G32S107
        pinned[id] = 1;
#endif
        const Die *die = dies + id;
        int x = a.x, y = a.y, dz = a.z - die->z;
        if (!die->bottom)
            continue;
        cpr_mesh_bounds(x + die->xmin, y + die->top, die->xmax - die->xmin, die->bottom - die->top);
        /* Clip the row range once. Fully visible spans need no per-row
         * horizontal clamps. Preserve source order and the scalar edge path. */
        int top = die->top, bottom = die->bottom;
        if (y + top < 0) top = -y;
        if (y + bottom > VIEW_H) bottom = VIEW_H - y;
#ifdef CPR_AIE
        if (x >= 0 && x + w <= VIEW_W && die->lo + dz >= 0 && die->hi + dz <= 65535 &&
            !((target.color_stride | target.depth_stride) & 7) &&
            !(((uintptr_t)target.color | (uintptr_t)target.depth) & 15u)) {
            for (int j = top; j < bottom; ++j) {
                int l = die->left[j], r = die->right[j];
                if (r <= l) continue;
                int base = (id * h + j) * w;
                stamp(target.color + (y + j) * target.color_stride + x,
                      target.depth + (y + j) * target.depth_stride + x,
                      die_rgb + base, die_z + base, l, r, dz, w, 1);
            }
            continue;
        }
#endif
        for (int j = top; j < bottom; ++j) {
            int l = die->left[j], r = die->right[j], base = (id * h + j) * w;
            if (l + x < 0) l = -x;
            if (r + x > VIEW_W) r = VIEW_W - x;
            if (r <= l)
                continue;
            uint16_t *z = target.depth + (y + j) * target.depth_stride;
            uint16_t *dst = target.color + (y + j) * target.color_stride;
            if (x < 0) {
                stamp(dst, z, die_rgb + base - x, die_z + base - x, l + x, r + x, dz, w, 0);
            } else {
                stamp(dst + x, z + x, die_rgb + base, die_z + base, l, r, dz, w, 0);
            }
        }
    }
}
void cpr_chute_coin(const Coin *a) {
    int side = a->chute == FRONT ? 0 : a->chute == LEFT_CHUTE ? -1 : 1;
    mint(vec(a->x, a->y, a->z), a->radius, a->thickness, a->tilt, a->kind, a->spin, side, 0);
}

/* Camera-space sphere. Store a single radial falloff table shared by
 * all six bubbles. The near hemisphere participates in the live Z test. */
enum { RAD = 31, DIAM = RAD * 2 + 1 };
static uint8_t shell_alpha[DIAM][DIAM];
static int16_t shell_dz[DIAM][DIAM];
#ifdef CPR_AIE
/* Hero pads and the adventure lens are fixed. Pre-align hemisphere
 * fragments to landscape columns and pre-multiply the constant tint. */
enum { SHELL_PITCH = 72 };
static struct {
    _Alignas(16) uint16_t z[SHELL_PITCH], weight[SHELL_PITCH];
    uint16_t red[SHELL_PITCH], green[SHELL_PITCH], blue[SHELL_PITCH];
} bubbles[PARTY][DIAM];
static void shield_row(int slot, int row, uint16_t *dst, uint16_t *depth_row) {
    for (int x = 0; x < SHELL_PITCH; x += 8) {
        Pixel8 z = *(Pixel8 *)(bubbles[slot][row].z + x);
        aie_vbool16_t pass = _aie_pcltuh(z, *(Pixel8 *)(depth_row + x));
        Pixel8 src = *(Pixel8 *)(dst + x);
        Pixel8 weight = *(Pixel8 *)(bubbles[slot][row].weight + x);
        Pixel8 r = (src >> 11) * weight + *(Pixel8 *)(bubbles[slot][row].red + x);
        Pixel8 g = ((src >> 5) & 63) * weight + *(Pixel8 *)(bubbles[slot][row].green + x);
        Pixel8 b = (src & 31) * weight + *(Pixel8 *)(bubbles[slot][row].blue + x);
        Pixel8 rgb = ((r >> 5) << 11) | (g & 0x7e0) | (b >> 5);
        _aie_savh_m(pass, z, (aie_vint16_t *)(depth_row + x), 0);
        _aie_savh_m(pass, rgb, (aie_vint16_t *)(dst + x), 0);
    }
}
#endif
static void bake_shields(void) {
    for (int y = -RAD; y <= RAD; y++)
        for (int x = -RAD; x <= RAD; x++) {
            int d = RAD * RAD - x * x - y * y;
            if (d < 0)
                continue;
            float nz = cpr_root(d) / RAD, f = 1 - nz;
            int highlight = (x + 12) * (x + 12) + (y + 21) * (y + 21) < 15;
            shell_alpha[y + RAD][x + RAD] = (uint8_t)(highlight ? 25 : 2 + f * f * 27);
            shell_dz[y + RAD][x + RAD] = (int16_t)(30 * RAD * nz);
        }
#ifdef CPR_AIE
    for (int i = 0; i < PARTY; ++i) {
        Vec p = cpr_shield_center(i);
        int phase = (screen_at(p).x - RAD) & 7;
        float k = zoom(p);
        int z0 = (int)(65520 - 30000 * k);
        for (int y = 0; y < DIAM; ++y) {
            __builtin_memset(bubbles[i][y].z, 255, sizeof bubbles[i][y].z);
            for (int x = 0; x < DIAM; ++x) {
                int a = shell_alpha[y][x], j = x + phase;
                if (!a)
                    continue;
                int c = a > 16 ? 0xcfff : 0x353f;
                bubbles[i][y].z[j] = (uint16_t)(z0 - (int)(k * shell_dz[y][x]));
                bubbles[i][y].weight[j] = 32 - a;
                bubbles[i][y].red[j] = (c >> 11) * a;
                bubbles[i][y].green[j] = ((c >> 5) & 63) * a;
                bubbles[i][y].blue[j] = (c & 31) * a;
            }
        }
    }
#endif
}
static void shields(unsigned active) {
    for (int i = 0; i < PARTY; i++) {
        if (!(active & (1u << i)))
            continue;
        Vec p = cpr_shield_center(i);
        Screen s = screen_at(p);
        float k = zoom(p);
        int z0 = (int)(65520 - 30000 * k);
        cpr_mesh_bounds(s.x - RAD, s.y - RAD, DIAM, DIAM);
        for (int y = 0; y < DIAM; y++) {
            int j = (s.y - RAD + y) * target.color_stride + s.x - RAD;
            int q = (s.y - RAD + y) * target.depth_stride + s.x - RAD;
#ifdef CPR_AIE
            if (!((target.color_stride | target.depth_stride) & 7) &&
                !((uintptr_t)target.color & 15u)) {
                shield_row(i, y, target.color + (j & ~7), target.depth + (q & ~7));
                continue;
            }
#endif
            for (int x = 0; x < DIAM; x++) {
                int a = shell_alpha[y][x];
                if (!a)
                    continue;
                int z = z0 - (int)(k * shell_dz[y][x]);
                if (z >= target.depth[q + x])
                    continue;
                target.depth[q + x] = (uint16_t)z;
                uint32_t src = target.color[j + x], dst = a > 16 ? 0xcfff : 0x353f;
                src = (src | src << 16) & 0x07e0f81fu;
                dst = (dst | dst << 16) & 0x07e0f81fu;
                uint32_t v = (src + (((dst - src) * a) >> 5)) & 0x07e0f81fu;
                target.color[j + x] = (uint16_t)(v | v >> 16);
            }
        }
    }
}
static void bind_view(uint16_t *pixels, int stride, uint16_t *z) {
    /* Local Q4 coordinates keep depth compact. The color plane is a view
     * directly into the final framebuffer, so there is no compositing copy. */
    target = (graphics3d_target_t){pixels + VIEW_Y * stride + VIEW_X, z,
                                   (size_t)(VIEW_H - 1) * stride + VIEW_W, DEPTH_PIXELS,
                                   VIEW_W, VIEW_H, stride, CPR_SCENE_PITCH};
    cpr_surface(pixels, stride);
}

static void terrain_pass(int scene, uint16_t *z, uint16_t *scratch, int stride) {
    static int initialized;
    if (!initialized) {
        initialized = 1;
        set_view(0, 0);
        bake_shields();
    }
#ifdef CPR_BOARD_G32S107
    track_bounds = 0;
    cpr_hud = HUD_ALL;
#endif
    set_view(scene == 5, scene == 5 ? M.view : 0);
    bind_view(scratch, stride, z);
    if (graphics3d_clear_depth(&target, NULL, GRAPHICS3D_DEPTH_FAR) != GRAPHICS3D_OK)
        ++cpr_errors;
    cpr_terrain(scene);
    flush();
}
static void bake(int scene, Terrain *t, uint16_t *scratch, int stride) {
    terrain_pass(scene, t->z, scratch, stride);
    cpr_capture_terrain(t->color, scratch, stride);
    t->key = scene + 1 + (scene == 5 ? M.view : 0);
    ++cpr_bakes;
}

static void prepare(uint16_t *pixels, int stride) {
    int scene = P.mode == ARCADE      ? 5
                : P.mode == TOWER     ? 4
                : P.mode == CHALLENGE ? P.challenge + 1
                                      : P.stage / 5;
    Terrain *t = &terrain;
    int view = scene == 5 ? M.view : 0;
    if (t->key != scene + 1 + view)
        bake(scene, t, pixels, stride);
    set_view(scene == 5, view);
}
#ifdef CPR_BOARD_G32S107
/* The square KO tint extends outside its opaque circular portrait. A
 * neighbouring tile can trigger repaint without clearing all four corners.
 * Recover bare terrain there, preserving any nearer live fragments. */
void cpr_portrait_base(int x, int y) {
    if (cpr_hud == HUD_ALL)
        return;
    for (int j = 0; j < 31; ++j) {
        int p = (y + j) * CPR_SCENE_PITCH + x;
        for (int i = p; i < p + 31; ++i)
            if (depth[i] == terrain.z[i])
                target.color[i] = terrain.color[i];
    }
}
void cpr_prepare_scenes(uint16_t *scratch) {
    prepare(scratch, CPR_LAND_STRIDE);
}
#endif

void cpr_scene(uint16_t *pixels, int stride) {
    // Intermediate lens poses are used for just one frame. Draw those
    // directly to the live planes, preserving the last settled view.
    if (P.mode == ARCADE && M.view > 0 && M.view < 24) {
        terrain_pass(5, depth, pixels, stride);
#ifdef CPR_BOARD_G32S107
        cpr_damage_begin();
#endif
    } else {
        prepare(pixels, stride);
        Terrain *t = &terrain;
        bind_view(pixels, stride, depth);
        cpr_restore(pixels, t->color, stride, depth, t->z);
    }
#ifdef CPR_BOARD_G32S107
    track_bounds = 1;
#endif
    static int die_view = -1;
    int view = P.mode == ARCADE ? M.view + 1 : 0;
    if (view != die_view) {
        __builtin_memset(directory, 0, sizeof directory);
        next_die = 0;
        die_width = !view ? 32 : view == 1 ? 40 : 64;
        die_height = !view ? 40 : view == 1 ? 48 : 64;
        die_view = view;
    }
    cpr_batches = cpr_triangles = cpr_instances = cpr_die_triangles = 0;
    cpr_reels();
    cpr_mechanism();
    unsigned active = cpr_actors();
    flush();
    draw_instances();
    if (active)
        shields(active);
}
