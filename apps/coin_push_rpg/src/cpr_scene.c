#include "cpr_scene.h"
#include "graphics3d.h"

enum { DEPTH_PIXELS = VIEW_W * VIEW_H };
#ifdef CPR_BOARD_G32S107
enum { CAP = 6144, ALIGN = 64 };
static int clean_sides;
#else
enum { CAP = 2048, ALIGN = 16 };
#endif
typedef struct {
    _Alignas(ALIGN) uint16_t color[DEPTH_PIXELS], z[DEPTH_PIXELS];
    int key;
} Terrain;
/* One replaceable pair irrespective of the number of chapters or cameras. */
static Terrain terrain;
_Static_assert(sizeof terrain <= 1640000, "single PSRAM terrain cache");
_Alignas(ALIGN) static uint16_t depth[DEPTH_PIXELS];
static const graphics3d_rect_t viewport = {0, 0, VIEW_W, VIEW_H};
static graphics3d_target_t target;
static uint8_t coarse[CAP];
static graphics3d_vertex_t verts[CAP];
static graphics3d_indexed_triangle_t faces[CAP];
static int nv, nf;
int cpr_batches, cpr_triangles, cpr_bakes, cpr_errors;

static void submit(const graphics3d_rect_t *clip) {
    if (nf) {
#ifdef CPR_BOARD_G32S107
        /* A tall stack near the lip can project beyond the normal band.
         * The retained sides are still pristine on entry, so draw the full
         * mesh, publish those tiles and restore them on the next frame. */
        if (clean_sides) {
            for (int i = 0; i < nv; ++i) {
                if ((unsigned)(verts[i].x - (MACHINE_LEFT - VIEW_X) * 16) >
                    (MACHINE_RIGHT - MACHINE_LEFT) * 16u) {
                    clean_sides = 0;
                    cpr_hud = HUD_ALL;
                    break;
                }
            }
        }
#endif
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
    float up = arcade ? .21f + t * .32f : .238f;
    lens = (Lens){arcade ? 1000 + 100 * t : 1200, arcade ? 830 + 550 * t : 896, up,
                  cpr_root(1 - up * up), arcade ? 103 - 177 * t : 62};
}
static inline float zoom(Vec p) {
    float d = lens.distance - lens.forward * p.y - lens.up * p.z;
    return lens.focal / cpr_clip(d, lens.focal * .47f, 2600);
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
    coarse[nf] = 0;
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
    for (int k = 0; k < 8; k++)
        vertex(vec(p.x + ((k & 1) ? .5f : -.5f) * w, p.y + ((k & 2) ? .5f : -.5f) * d,
                   p.z + ((k & 4) ? h : 0)),
               (k & 4) ? ((k & 1) ? 232 : 255) : 146);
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
        vertex(vec(p.x + x * taper, p.y + y * taper, p.z + h), 235 - (int)(20 * cx[k]));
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
/* Reuse the native Gouraud raster of an upright or resting 12-gon.
 * Each cell stores color AND depth. Placement translates reciprocal Z
 * per fragment, so overlapping layers, actors and guides still occlude it.
 * The close lens uses larger cells but only the arcade's gold material. */
enum {
    ROWS = 10,
    FINISHES = 3,
    DIES = ROWS * FINISHES * 3,
    SLOPE_ROWS = 5,
    ARCADE_DIES = ROWS * FINISHES + SLOPE_ROWS * 2,
    DIE_PIXELS = 56 * 48 * ARCADE_DIES
};
_Alignas(ALIGN) static uint16_t die_rgb[DIE_PIXELS], die_z[DIE_PIXELS];
static struct {
    int z, ready;
    uint8_t left[48], right[48];
} dies[DIES];
int cpr_instances, cpr_die_triangles;
typedef struct {
    int id, x, y, dz;
} Instance;
static Instance instances[CPR_MAX];
_Static_assert(32 * 28 * DIES <= DIE_PIXELS, "adventure coin tiles must fit");

static void bake_die(int id, int kind, int row, int finish, int tilt, int w, int h) {
    reserve();
    int base = nv, first = nf;
    // Use a canonical position, never the first coin encountered. Rendering
    // is therefore independent of frame history and coin submission order.
    Vec q = row ? vec(180, 38 + 36 * row, row == 1 ? 19 : 0) : vec(180, 21, 180);
    mint(q, CPR_RADIUS, 6, tilt, kind, finish * 38, 0, row != 0);
    Screen center = screen_at(q);
    int dy = h / 2 + (row ? 3 : 0);
    for (int j = base; j < nv; j++) {
        verts[j].x += (w / 2 - center.x) * 16;
        verts[j].y += (dy - center.y) * 16;
    }
    size_t area = (size_t)w * h;
    uint16_t *z = die_z + id * area;
    graphics3d_target_t tile = {die_rgb + id * area, z, area, area, w, h, w, w};
    graphics3d_indexed_batch_t batch = {verts, nv, NULL, 0, faces + first, nf - first};
    if (graphics3d_clear_depth(&tile, NULL, GRAPHICS3D_DEPTH_FAR) != GRAPHICS3D_OK ||
        graphics3d_draw_indexed_lod(&tile, NULL, &batch, coarse + first, nf - first, NULL) !=
            GRAPHICS3D_OK)
        ++cpr_errors;
    cpr_die_triangles += nf - first;
    nv = base;
    nf = first;
    dies[id].ready = 1;
    dies[id].z = (int)(65520 - 30000 * zoom(q));
    for (int j = 0; j < h; j++, z += w) {
        int l = 0, u = w;
        while (l < u && z[l] == GRAPHICS3D_DEPTH_FAR)
            l++;
        while (u > l && z[u - 1] == GRAPHICS3D_DEPTH_FAR)
            u--;
        dies[id].left[j] = (uint8_t)l;
        dies[id].right[j] = (uint8_t)u;
    }
}
void cpr_disc(Vec p, const Coin *a, int tilt) {
    int arcade = P.mode == ARCADE;
    // The ejector tips a burst of coins to the same shallow angle. Only
    // reuse that pose on the back shelf. Freely tumbling coins stay live.
    int row = tilt == 90 ? 0 : cpr_limit((int)((p.y - 20) / 36), 1, ROWS - 1);
    int slope = arcade && tilt == 9 && row <= SLOPE_ROWS;
    if (a->kind > GOLD || (arcade && a->kind != GOLD) || (tilt && tilt != 90 && !slope) ||
        a->z > 120) {
        medallion(p, a->radius, a->thickness, tilt, a->kind, a->spin);
        return;
    }
    int w = arcade ? 56 : 32, h = arcade ? 48 : 28;

    int finish = (a->spin / 21) % FINISHES;
    int id = ((arcade ? 0 : a->kind) * ROWS + row) * FINISHES + finish;
    if (slope) {
        finish &= 1;
        id = ROWS * FINISHES + 2 * (row - 1) + finish;
    }
    Screen s = screen_at(p);
    int x = s.x - w / 2, y = s.y - h / 2 - (row ? 3 : 0);
    if (x < 0 || x + w > VIEW_W || y < 0 || y + h > VIEW_H) {
        medallion(p, a->radius, a->thickness, tilt, a->kind, a->spin);
        return;
    }
    if (!dies[id].ready)
        bake_die(id, a->kind, row, finish, tilt, w, h);
#ifdef CPR_BOARD_G32S107
    if (clean_sides && (x < MACHINE_LEFT || x + w > MACHINE_RIGHT)) {
        clean_sides = 0;
        cpr_hud = HUD_ALL;
    }
#endif
    int dz = (int)(65520 - 30000 * zoom(p)) - dies[id].z;
    instances[cpr_instances++] = (Instance){id, x, y, dz};
}
// Draw all cached fragments after the last opaque mesh. At equal depths
// strict-less Z testing must not depend on the platform's batch capacity.
static void draw_instances(void) {
    int w = P.mode == ARCADE ? 56 : 32, h = P.mode == ARCADE ? 48 : 28;
    for (int k = 0; k < cpr_instances; k++) {
        Instance piece = instances[k];
        int id = piece.id, x = piece.x, y = piece.y, dz = piece.dz;
        for (int j = 0; j < h; j++) {
            int end = dies[id].right[j];
            int base = (id * h + j) * w;
            uint16_t *z = target.depth + (y + j) * target.depth_stride + x;
            uint16_t *dst = target.color + (y + j) * target.color_stride + x;
            for (int i = dies[id].left[j]; i < end; i++) {
                int d = die_z[base + i] + dz;
                if (d < z[i] && die_z[base + i] != GRAPHICS3D_DEPTH_FAR) {
                    z[i] = (uint16_t)d;
                    dst[i] = die_rgb[base + i];
                }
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
}
static void shields(unsigned active) {
    for (int i = 0; i < PARTY; i++) {
        if (!(active & (1u << i)))
            continue;
        Vec p = cpr_shield_center(i);
        Screen s = screen_at(p);
        float k = zoom(p);
        int z0 = (int)(65520 - 30000 * k);
        for (int y = 0; y < DIAM; y++) {
            int j = (s.y - RAD + y) * target.color_stride + s.x - RAD;
            int q = (s.y - RAD + y) * target.depth_stride + s.x - RAD;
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
                                   VIEW_W, VIEW_H, stride, VIEW_W};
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
    clean_sides = 0;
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
void cpr_prepare_scenes(uint16_t *scratch) {
    prepare(scratch, CPR_LAND_STRIDE);
}
#endif

void cpr_scene(uint16_t *pixels, int stride) {
    // Intermediate lens poses are used for just one frame. Draw those
    // directly to the live planes, preserving the last settled view.
    if (P.mode == ARCADE && M.view > 0 && M.view < 24) {
        terrain_pass(5, depth, pixels, stride);
    } else {
        prepare(pixels, stride);
        Terrain *t = &terrain;
        int narrow = 0;
#ifdef CPR_BOARD_G32S107
        narrow = clean_sides && P.mode == ARCADE && !(cpr_hud & HUD_SIDES);
        if (!narrow) {
            if (P.mode == ARCADE)
                cpr_hud = HUD_ALL;
            else
                cpr_hud |= HUD_SIDES;
        }
        clean_sides = P.mode == ARCADE;
#endif
        bind_view(pixels, stride, depth);
        cpr_restore(pixels, t->color, stride, narrow);
        cpr_restore_depth(depth, t->z, narrow);
    }
    static int die_view = -1;
    int view = P.mode == ARCADE ? M.view + 1 : 0;
    if (view != die_view) {
        __builtin_memset(dies, 0, sizeof dies);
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
