#include "cpr_scene.h"
#include "graphics3d.h"

enum { DEPTH_PIXELS = VIEW_W * VIEW_H };
#ifdef CPR_BOARD_G32S107
/* PSRAM holds all six compact terrain pairs. The 4 MiB WASM host uses
 * one replaceable entry and shares the same full-detail bake path. */
enum { CAP = 6144, ALIGN = 64, TERRAIN_COUNT = 6 };
static int clean_sides;
#else
enum { CAP = 2048, ALIGN = 16, TERRAIN_COUNT = 1 };
#endif
typedef struct {
    _Alignas(ALIGN) uint16_t color[DEPTH_PIXELS], z[DEPTH_PIXELS];
    int key;
} Terrain;
static Terrain terrain[TERRAIN_COUNT];
_Alignas(ALIGN) static uint16_t depth[DEPTH_PIXELS];
static graphics3d_rect_t viewport = {132 - VIEW_X, 0, 590, VIEW_H};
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
                    cpr_hud |= HUD_SIDES;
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
    if (nv > CAP - 48 || nf > CAP - 48)
        flush();
}
typedef struct {
    float distance, focal, up, forward, offset;
} Lens;
static Lens lens;
static void set_view(int arcade, int step) {
    float t = step / 24.f;
    t = t * t * (3 - 2 * t);
    float up = arcade ? .30f + t * .27f : .245f;
    lens = (Lens){1200 - 100 * t, arcade ? 880 + 310 * t : 850,
                  up, cpr_root(1 - up * up), 87 - 157 * t};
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
               255);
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
        vertex(vec(p.x + x, p.y + y, p.z), 222);
        vertex(vec(p.x + x * taper, p.y + y * taper, p.z + h), 255);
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
static const Color metal[KINDS] = {0xff994b, 0xe3f4ff, 0xffdc38, 0xffba13, 0xff2359, 0xfd6b37,
                                   0x60ffb6, 0x25daff, 0xf99fff, 0xffdf33, 0x9a78ff};
/* Mirrored vertices have identical camera depth and projected Y even when
 * tilted. Project each X separately to preserve Q4 rounding at the edges. */
static inline void coin_pair(int i, int mirror, Vec p, float dx, int light) {
    float k = project(i, vec(p.x + dx, p.y, p.z), light);
    if (i != mirror) {
        verts[mirror].x = project_x(p.x - dx, k);
        verts[mirror].y = verts[i].y;
        verts[mirror].z = verts[i].z;
        verts[mirror].light = (uint8_t)light;
    }
}
void medallion(Vec p, float r, float thick, int tilt, int kind, int spin) {
    reserve();
    float sn = tilt ? cpr_sine(tilt) : 0, cs = tilt ? cpr_sine(90 - tilt) : 1;
    int start = nv;
    Color col = metal[kind];
    // The far bed projects to only a few pixels in height. At capacity
    // reserve octagons for the foreground, tumbling discs and large prizes.
    if (!tilt && r == CPR_RADIUS && p.y < 282 && D.count > 232 && kind <= GOLD &&
        (P.mode != ARCADE || M.view < 12)) {
        for (int j = 0; j < 6; j++) {
            float x = p.x + cx[2*j] * r, y = p.y + cy[2*j] * r;
            vertex(vec(x, y, p.z), 210);
            vertex(vec(x, y, p.z + thick), 255);
        }
        for (int j = 0; j < 6; j++) {
            int a = start + 2*j, b = j == 5 ? start : a + 2;
            quad(a, b, b+1, a+1, mix(col, INK, j == 1 ? 67 : 125));
            if (j && j < 5)
                tri(start+1, a+1, b+1, j == 4 ? mix(col, WHITE, 112) : col);
        }
        return;
    }
    // Tilt around x, keeping the lower rim on its support. Octagonal cap
    // and a bevelled skirt with culling in projected space.
    if (tilt != 90)
        p.z += r * sn;
    float dr = r * .91f;
    int glint = 1 + ((spin & 255) * 6 >> 8);
    // On crowded beds, terminate the shallow end facets in a single
    // chamfer. Preserve the octagonal silhouette and full upper cap.
    int narrow = tilt == 0 && r == CPR_RADIUS && D.count >= 100;
    static const int shade[8] = {169, 126, 61, 97, 134, 181, 178, 175};
    static const float ring[] = {1, .70710678f, 0, -.70710678f, -1, -.70710678f, 0, .70710678f};
    for (int row = 0; row < 5; ++row) {
        int j = (row + 6) & 7, mirror = 6 - row;
        int a = start + 2 * j, b = start + 2 * mirror;
        float x = ring[j], y = ring[(row + 4) & 7];
        coin_pair(a, b, vec(p.x, p.y + y * r * cs, p.z - y * r * sn), x * r, 224);
        coin_pair(a + 1, b + 1, vec(p.x, p.y + y * dr * cs + thick * sn,
                                     p.z - y * dr * sn + thick * cs), x * dr, 255);
    }
    nv += 16;
    for (int j = 0; j < 8; j++) {
        int a = start + 2 * j, b = start + ((j + 1) & 7) * 2;
        if (front(a, b, a + 1)) {
            Color edge = mix(col, 0x35112b, j == glint ? 32 : shade[j]);
            if (narrow && (j == 0 || j == 3))
                tri(j == 0 ? b : a, b + 1, a + 1, edge);
            else {
                tri(a, b, a + 1, edge);
                tri(b, b + 1, a + 1, edge);
            }
        }
    }
    int h = start + 1;
    for (int j = 1; j < 7; j++) {
        Color c = j == glint ? mix(col, WHITE, 165)
                  : j == 1   ? mix(col, WHITE, 82)
                  : j == 6   ? mix(col, 0x9d4315, 73)
                             : col;
        tri(h, h + j * 2, h + j * 2 + 2, c);
    }
    /* Keep the existing cap engraving independent of the skirt threshold. */
    if (kind >= GIANT || tilt == 90 ||
        (p.y > 245 && r == CPR_RADIUS && (spin & 3) == 1 && (tilt || D.count < 175))) {
        Vec t = vec(p.x, p.y + (thick + .45f) * sn, p.z + (thick + .45f) * cs);
        int a = nv;
        coin_pair(a, a + 2, t, -r * .43f, 255);
        project(a + 1, vec(t.x, t.y - r * .61f * cs, t.z + r * .61f * sn), 255);
        project(a + 3, vec(t.x, t.y + r * .61f * cs, t.z - r * .61f * sn), 255);
        nv += 4;
        tri(a, a + 1, a + 3, WHITE);
        tri(a + 1, a + 2, a + 3, mix(col, INK, 125));
    }
}

// Free rotation about the lip, with the side gutters rotating about Y.
// The coin centre follows the ballistic trajectory (no support offset).
void cpr_chute_coin(const Coin *a) {
    reserve();
    float sn = cpr_sine(a->tilt), cs = cpr_sine(90 - a->tilt);
    float dir = a->chute == LEFT_CHUTE ? -1.f : 1.f;
    int start = nv;
    Color c = metal[a->kind];
    for (int j = 0; j < 8; j++) {
        float u = a->radius * cpr_sine(j * 45 + 90), v = a->radius * cpr_sine(j * 45);
        for (int k = 0; k < 2; k++) {
            float h = k * a->thickness;
            Vec p = a->chute == FRONT
                ? vec(a->x + u, a->y + v * cs + h * sn, a->z - v * sn + h * cs)
                : vec(a->x + u * cs + dir * h * sn, a->y + v, a->z - dir * u * sn + h * cs);
            vertex(p, k ? 255 : 190);
        }
    }
    for (int j = 0; j < 8; j++) {
        int u = start + 2 * j, v = start + 2 * ((j + 1) & 7);
        quad(u, v, v + 1, u + 1, mix(c, INK, j & 1 ? 90 : 130));
        if (j && j < 7) {
            tri(start + 1, u + 1, v + 1, j == 2 ? mix(c, WHITE, 135) : c);
            tri(start, v, u, mix(c, INK, 92));
        }
    }
}

/* Pad positions and camera are fixed. Rasterize all six shells into disjoint
 * atlas cells in one batch at startup. Their Z values stay in camera space:
 * heroes, projectiles and overlapping shields still occlude per pixel. */
enum { CELL = 80, SHELL_PIXELS = PARTY * CELL * CELL };
_Alignas(ALIGN) static uint16_t shell_rgb[SHELL_PIXELS], shell_z[SHELL_PIXELS],
                               shell_rim[SHELL_PIXELS];
static struct {
    int x, y;
    uint8_t left[CELL], right[CELL];
} shell[PARTY];

static void bake_shields(void) {
    const float r = 33;
    target = (graphics3d_target_t){shell_rgb, shell_z, SHELL_PIXELS, SHELL_PIXELS,
                                  CELL, PARTY * CELL, CELL, CELL};
    if (graphics3d_clear_depth(&target, NULL, GRAPHICS3D_DEPTH_FAR) != GRAPHICS3D_OK)
        ++cpr_errors;
    for (int slot = 0; slot < PARTY; ++slot) {
        Vec p = cpr_shield_center(slot);
        Screen s = screen_at(p);
        int x = shell[slot].x = (s.x - VIEW_X - CELL / 2 + 4) & ~7;
        int y = shell[slot].y = s.y - VIEW_Y - CELL / 2;
        int rim = (int)(r * zoom(p) * .76f);
        int first = nv;
        crystal(vec(p.x, p.y, p.z - r), r * .48f, r * .48f, r, 2, 6, 0x399aff);
        crystal(p, r, r, r, .45f, 6, 0x75deff);
        for (int k = first; k < nv; ++k) {
            verts[k].x -= x * 16;
            verts[k].y -= y * 16;
            if ((unsigned)verts[k].x >= CELL * 16 || (unsigned)verts[k].y >= CELL * 16)
                ++cpr_errors;
            verts[k].y += slot * CELL * 16;
        }
        for (int j = 0; j < CELL; ++j)
            for (int i = 0; i < CELL; ++i) {
                int dx = x + i + VIEW_X - s.x, dy = j - CELL / 2;
                shell_rim[(slot * CELL + j) * CELL + i] =
                    dx * dx + dy * dy > rim * rim ? 0xffff : 0;
            }
    }
    submit(NULL);
    for (int slot = 0; slot < PARTY; ++slot)
        for (int j = 0; j < CELL; ++j) {
            const uint16_t *z = shell_z + (slot * CELL + j) * CELL;
            int l = 0, h = CELL;
            while (l < h && z[l] == GRAPHICS3D_DEPTH_FAR)
                ++l;
            while (l < h && z[h-1] == GRAPHICS3D_DEPTH_FAR)
                --h;
            shell[slot].left[j] = (uint8_t)(l & ~1);
            shell[slot].right[j] = (uint8_t)((h + 1) & ~1);
        }
}

static inline uint32_t aligned_pair(const uint16_t *p) {
    uint32_t word;
    __builtin_memcpy(&word, __builtin_assume_aligned(p, 4), sizeof word);
    return word;
}

/* Blend two RGB565 pixels per word. The mask excludes occluded or unchanged
 * lanes. Read the live background in place so adjacent shells blend in order. */
void cpr_shields(unsigned active) {
    flush();
    const uint32_t even = 0xf7def7deu;
    for (int slot = 0; slot < PARTY; ++slot) {
        if (!(active & (1u << slot)))
            continue;
        for (int j = 0; j < CELL; ++j) {
            int y = shell[slot].y + j, x = shell[slot].x;
            uint16_t *dst = target.color + y * target.color_stride + x;
            uint16_t *z = target.depth + y * target.depth_stride + x;
            for (int i = shell[slot].left[j]; i < shell[slot].right[j]; i += 2) {
                int k = (slot * CELL + j) * CELL + i;
                uint32_t old = aligned_pair(z + i), front = aligned_pair(shell_z + k);
                uint32_t mask = ((uint16_t)front < (uint16_t)old ? 0xffffu : 0) |
                                ((front >> 16) < (old >> 16) ? 0xffff0000u : 0);
                if (!mask)
                    continue;
                uint32_t nearest = (front & mask) | (old & ~mask);
                __builtin_memcpy(__builtin_assume_aligned(z + i, 4), &nearest, 4);
                uint32_t a, b = aligned_pair(shell_rgb + k), rim = aligned_pair(shell_rim + k);
                if ((uintptr_t)dst & 3)
                    __builtin_memcpy(&a, dst + i, 4);
                else
                    a = aligned_pair(dst + i);
                if ((uint16_t)a == (uint16_t)b)
                    mask &= 0xffff0000u;
                if ((a >> 16) == (b >> 16))
                    mask &= 0xffffu;
                uint32_t base = (a & even) >> 1, light = (b & even) >> 1;
                uint32_t inner = base + (((base + light) & even) >> 1);
                uint32_t result = (a & ~mask) | (inner & mask & ~rim) |
                                  ((light + 0x3bef3befu) & mask & rim);
                if ((uintptr_t)dst & 3)
                    __builtin_memcpy(dst + i, &result, 4);
                else
                    __builtin_memcpy(__builtin_assume_aligned(dst + i, 4), &result, 4);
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

static void bake(int scene, Terrain *t, uint16_t *scratch, int stride) {
    if (!cpr_bakes) {
        __builtin_memset(coarse, 1, sizeof coarse);
        set_view(0, 0);
        bake_shields();
    }
#ifdef CPR_BOARD_G32S107
    clean_sides = 0;
    cpr_hud = HUD_ALL;
#endif
    set_view(scene == 5, scene == 5 ? M.view : 0);
    viewport.height = VIEW_H;
    bind_view(scratch, stride, t->z);
    if (graphics3d_clear_depth(&target, NULL, GRAPHICS3D_DEPTH_FAR) != GRAPHICS3D_OK)
        ++cpr_errors;
    cpr_terrain(scene);
    flush();
    cpr_capture_terrain(t->color, scratch, stride);
    t->key = scene + 1 + (scene == 5 ? M.view : 0);
    ++cpr_bakes;
}

#ifdef CPR_BOARD_G32S107
void cpr_prepare_scenes(uint16_t *scratch) {
    for (int i = 0; i < TERRAIN_COUNT; ++i)
        if (!terrain[i].key)
            bake(i, &terrain[i], scratch, CPR_LAND_STRIDE);
}
#endif

void cpr_scene(uint16_t *pixels, int stride) {
    int scene = P.mode == ARCADE      ? 5
                : P.mode == TOWER     ? 4
                : P.mode == CHALLENGE ? P.challenge + 1
                                      : P.stage / 5;
    Terrain *t = &terrain[TERRAIN_COUNT == 1 ? 0 : scene];
    int view = scene == 5 ? M.view : 0;
    if (t->key != scene + 1 + view)
        bake(scene, t, pixels, stride);
    set_view(scene == 5, view);
    viewport.height = scene == 5 ? VIEW_H : 430 - VIEW_Y;
    int narrow = 0;
#ifdef CPR_BOARD_G32S107
    narrow = clean_sides && P.mode == ARCADE && !(cpr_hud & HUD_SIDES);
    if (!narrow)
        cpr_hud |= HUD_SIDES;
    clean_sides = P.mode == ARCADE;
#endif
    bind_view(pixels, stride, depth);
    cpr_restore(pixels, t->color, stride, narrow);
    cpr_restore_depth(depth, t->z, narrow);
    cpr_batches = cpr_triangles = 0;
    cpr_reels();
    cpr_mechanism();
    cpr_actors();
    flush();
}
