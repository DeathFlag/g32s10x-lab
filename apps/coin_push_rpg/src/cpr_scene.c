#include "cpr_scene.h"
#include "graphics3d.h"

enum { PIXELS = CPR_W * CPR_H, CAP = 2048 };
_Alignas(16) static uint16_t static_color[PIXELS], static_depth[PIXELS], depth[PIXELS];
static graphics3d_target_t target;
static graphics3d_vertex_t verts[CAP];
static graphics3d_indexed_triangle_t faces[CAP];
static int nv, nf;
int cpr_batches, cpr_triangles, cpr_bakes, cpr_errors;

static void flush(void) {
    if (nf) {
        graphics3d_indexed_batch_t batch = {verts, nv, NULL, 0, faces, nf};
        if (graphics3d_draw_indexed(&target, NULL, &batch, GRAPHICS3D_INCREMENTAL, NULL) !=
            GRAPHICS3D_OK)
            cpr_errors++;
        cpr_batches++;
        cpr_triangles += nf;
    }
    nv = nf = 0;
}
static inline void reserve(void) {
    if (nv > CAP - 48 || nf > CAP - 48)
        flush();
}
static inline float zoom(Vec p) {
    return 950.f / cpr_clip(1200.f - .91f * p.y - .414f * p.z, 460.f, 2600.f);
}
Screen screen_at(Vec p) {
    float k = zoom(p);
    return (Screen){(int)(427.5f + (p.x - 180) * k),
                    (int)(240.5f + (28 + .414f * p.y - .91f * p.z) * k)};
}
// Inverse projection on a vertical plane for set dressing and actor anchors.
Vec anchor(float x, float y, float depth_y) {
    float t = (y - 240) / 950.f;
    float z = (28 + .414f * depth_y - t * (1200 - .91f * depth_y)) / (.91f - .414f * t);
    return vec(180 + (x - 427) * (1200 - .91f * depth_y - .414f * z) / 950.f, depth_y, z);
}
static inline int vertex(Vec p, int light) {
    float k = zoom(p);
    graphics3d_vertex_t *v = &verts[nv];
    v->x = (int)(6832 + (p.x - 180) * 16 * k);
    v->y = (int)(3840 + (28 + .414f * p.y - .91f * p.z) * 16 * k);
    // Reciprocal camera depth is linear in screen space.
    v->z = (uint16_t)(65520 - 30000 * k);
    v->light = (uint8_t)light;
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
static int shadow(float nx, float ny, float nz) {
    float diffuse = (-.53f * nx + .29f * ny + .79f * nz) / cpr_root(1 + nz * nz);
    return cpr_limit((int)(148 - 162 * diffuse), 9, 158);
}
void crystal(Vec p, float r, float d, float h, float taper, int n, Color color) {
    reserve();
    int i = nv;
    float skew = (1 - taper) * r / (h + .01f);
    for (int j = 0; j < n; j++) {
        int k = j * 12 / n;
        float x = cx[k] * r, y = cy[k] * d;
        vertex(vec(p.x + x, p.y + y, p.z), 222);
        vertex(vec(p.x + x * taper, p.y + y * taper, p.z + h), 255);
    }
    for (int j = 0; j < n; j++) {
        int a = i + j * 2, b = i + (j + 1) % n * 2, k = j * 12 / n;
        if (!front(a, b, a + 1))
            continue;
        int shade = shadow(cx[k], cy[k], skew);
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
static const float ring[10] = {1,           .70710678f, 0,          -.70710678f, -1,
                               -.70710678f, 0,          .70710678f, 1,           .70710678f};
void medallion(Vec p, float r, float thick, int tilt, int kind, int spin) {
    reserve();
    float sn = tilt ? cpr_sine(tilt) : 0, cs = tilt ? cpr_sine(90 - tilt) : 1;
    int start = nv;
    Color col = metal[kind];
    // Tilt around x, keeping the lower rim on its support. Octagonal cap
    // and a bevelled skirt with culling in projected space.
    if (tilt != 90)
        p.z += r * sn;
    float dr = r * .91f;
    int glint = 1 + ((spin & 255) * 6 >> 8);
    // On crowded beds, terminate the shallow end facets in a single
    // chamfer. Preserve the octagonal silhouette and full upper cap.
    int narrow = tilt == 0 && r == 14 && D.count >= 175;
    static const int shade[8] = {169, 126, 61, 97, 134, 181, 178, 175};
    for (int j = 0; j < 8; j++) {
        float x = ring[j], y = ring[(j + 6) & 7];
        vertex(vec(p.x + x * r, p.y + y * r * cs, p.z - y * r * sn), 224);
        vertex(vec(p.x + x * dr, p.y + y * dr * cs + thick * sn, p.z - y * dr * sn + thick * cs),
               255);
    }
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
    if (kind >= GIANT || tilt == 90 || (p.y > 245 && r == 14 && (spin & 3) == 1 && !narrow)) {
        Vec t = vec(p.x, p.y + (thick + .45f) * sn, p.z + (thick + .45f) * cs);
        int a = vertex(vec(t.x - r * .43f, t.y, t.z), 255);
        vertex(vec(t.x, t.y - r * .61f * cs, t.z + r * .61f * sn), 255);
        vertex(vec(t.x + r * .43f, t.y, t.z), 255);
        vertex(vec(t.x, t.y + r * .61f * cs, t.z - r * .61f * sn), 255);
        tri(a, a + 1, a + 3, WHITE);
        tri(a + 1, a + 2, a + 3, mix(col, INK, 125));
    }
}

// Draw translucent shells after opaque actors. Composite only the small
// bounding square of each depth-tested shield, retaining the near rim.
void bubble(Vec p, float r) {
    static uint16_t under[80 * 80];
    Screen s = screen_at(p);
    int x = cpr_limit(s.x - 40, 0, CPR_W - 80), y = cpr_limit(s.y - 40, 0, CPR_H - 80);
    flush();
    for (int j = 0; j < 80; j++)
        for (int i = 0; i < 80; i++)
            under[j * 80 + i] = target.color[(y + j) * target.color_stride + x + i];
    crystal(vec(p.x, p.y, p.z - r), r * .48f, r * .48f, r, 2, 6, 0x399aff);
    crystal(p, r, r, r, .45f, 6, 0x75deff);
    flush();
    for (int j = 0; j < 80; j++)
        for (int i = 0; i < 80; i++) {
            uint16_t *v = &target.color[(y + j) * target.color_stride + x + i],
                     u = under[j * 80 + i];
            if (*v != u) {
                int dx = i - 40, dy = j - 40;
                int rim = (int)(r * zoom(p) * .76f);
                if (dx * dx + dy * dy > rim * rim) {
                    *v = (uint16_t)(((*v & 0xf7de) >> 1) + 0x3bef);
                    continue;
                }
                unsigned m = ((u & 0xf7de) >> 1) + ((*v & 0xf7de) >> 1);
                *v = (uint16_t)(((u & 0xf7de) >> 1) + ((m & 0xf7de) >> 1));
            }
        }
}
void cpr_scene(uint16_t *pixels, int stride) {
    static int cached = -1;
    int scene = P.mode == ARCADE      ? 5
                : P.mode == TOWER     ? 4
                : P.mode == CHALLENGE ? P.challenge + 1
                                      : P.stage / 5;
    int key = scene + P.mode * 8;
    if (key != cached) {
        target = (graphics3d_target_t){static_color, static_depth, PIXELS, PIXELS,
                                       CPR_W,        CPR_H,        CPR_W,  CPR_W};
        cpr_surface(static_color, CPR_W);
        graphics3d_clear_depth(&target, NULL, GRAPHICS3D_DEPTH_FAR);
        cpr_terrain(scene);
        flush();
        cached = key;
        cpr_bakes++;
    }
    cpr_surface(pixels, stride);
    cpr_restore(pixels, static_color, stride);
    cpr_restore(depth, static_depth, CPR_W);
    target = (graphics3d_target_t){
        pixels, depth, (size_t)stride * (CPR_H - 1) + CPR_W, PIXELS, CPR_W, CPR_H, stride, CPR_W};
    cpr_batches = cpr_triangles = 0;
    cpr_reels();
    cpr_mechanism();
    cpr_actors();
    flush();
}
