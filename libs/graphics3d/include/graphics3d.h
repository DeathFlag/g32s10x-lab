#ifndef GRAPHICS3D_H
#define GRAPHICS3D_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GRAPHICS3D_MAX_TARGET_EDGE 2048U
#define GRAPHICS3D_MAX_TEXTURE_EDGE 1024U
#define GRAPHICS3D_SUBPIXEL_BITS 4
#define GRAPHICS3D_TEXEL_BITS 16
#define GRAPHICS3D_DEPTH_FAR UINT16_MAX
#define GRAPHICS3D_INDEXED_SOLID UINT16_MAX

typedef enum {
    GRAPHICS3D_INCREMENTAL,
    GRAPHICS3D_REFERENCE,
    /* Treat RGB565 0xf81f in a source texture as transparent, including depth. */
    GRAPHICS3D_INCREMENTAL_CUTOUT,
    GRAPHICS3D_REFERENCE_CUTOUT
} graphics3d_mode_t;

typedef enum {
    GRAPHICS3D_OK = 0,
    GRAPHICS3D_INVALID = -1
} graphics3d_status_t;

typedef struct {
    uint16_t *color, *depth;
    size_t color_count, depth_count;
    uint32_t width, height, color_stride, depth_stride;
} graphics3d_target_t;

typedef struct {
    const uint16_t *pixels;
    size_t pixel_count;
    uint32_t width, height, stride;
} graphics3d_texture_t;

typedef struct {
    int32_t x, y;     /* Projected Q4 pixel coordinates. */
    uint16_t z;       /* Normalized depth. Smaller values are nearer. */
    int32_t u, v;     /* Q16 texel coordinates. */
    uint8_t light;    /* Linear intensity, 0–255. */
    uint16_t inv_w;   /* Relative inverse W. All zero selects affine. */
} graphics3d_vertex_t;

typedef struct {
    graphics3d_vertex_t v[3];
    const graphics3d_texture_t *texture; /* NULL draws a filled colored triangle. */
    uint16_t color;   /* RGB565 diffuse color. Use 0xffff for an untinted texture. */
} graphics3d_triangle_t;

typedef struct {
    uint16_t vertex[3];      /* Indices into the projected vertex buffer. */
    uint16_t texture_index;  /* GRAPHICS3D_INDEXED_SOLID or an index into textures. */
    uint16_t color;          /* RGB565 diffuse color or texture modulation. */
} graphics3d_indexed_triangle_t;

typedef struct {
    const graphics3d_vertex_t *vertices;
    size_t vertex_count;
    const graphics3d_texture_t *textures;
    size_t texture_count;
    const graphics3d_indexed_triangle_t *triangles;
    size_t triangle_count;
} graphics3d_indexed_batch_t;

/* Three consecutive uint16_t indices per triangle. All use one material.
 * first_index maps index values to zero-based positions in vertices. */
typedef struct {
    const graphics3d_vertex_t *vertices;
    size_t vertex_count;
    const uint16_t *indices;
    size_t index_count;
    uint32_t first_index;
    const graphics3d_texture_t *texture;
    uint16_t color;
} graphics3d_mesh_batch_t;

typedef struct {
    uint32_t x, y, width, height;
} graphics3d_rect_t;

typedef struct {
    uint32_t submitted_triangles, rasterized_triangles, covered_pixels, depth_passed_pixels;
} graphics3d_stats_t;

/*
 * Strides and extents are in uint16_t elements. Color/depth planes are disjoint.
 * Framebuffers can directly share the pixels of a graphics565 surface.
 * Scissor NULL uses the whole target.
 */
int graphics3d_clear_depth(const graphics3d_target_t *target,
                           const graphics3d_rect_t *scissor, uint16_t value);

/*
 * Draw an ordered list synchronously. Culling/projection/near-plane clipping
 * are caller operations. Rasterization accepts either winding, applies top-left
 * sample coverage at pixel centers, and clips to the requested scissor.
 * Texture lookup clamps at edges. RGB565 diffuse color and vertex light both
 * modulate the sampled texture. A fragment passes only when it is strictly
 * nearer than the stored depth.
 *
 * Projected x/y must be within ±4096 pixels, u/v within ±1024 texels.
 * A textured triangle uses all-zero inverse W (affine) or three nonzero
 * inverse W values (perspective). Use a common inverse W scale across a mesh.
 * All commands and bounds are validated before writing the target.
 */
int graphics3d_draw(const graphics3d_target_t *target, const graphics3d_rect_t *scissor,
                    const graphics3d_triangle_t *triangles, size_t count,
                    graphics3d_mode_t mode, graphics3d_stats_t *stats);

/*
 * Draw an ordered index buffer over reusable projected vertices and textures.
 * Vertex, texture and triangle storage remains caller-owned. Keep the batch
 * and source buffers immutable for the duration of this synchronous call.
 * There may be up to UINT16_MAX + 1 vertices and UINT16_MAX textures. Vertex
 * attribute rules are the same as graphics3d_draw for each referenced vertex.
 * Validate all texture descriptors once and all indices before drawing. An
 * empty batch may supply NULL arrays. The driver does not expand the indices
 * into a second triangle buffer or reorder fragments at equal depth.
 */
int graphics3d_draw_indexed(const graphics3d_target_t *target,
                            const graphics3d_rect_t *scissor,
                            const graphics3d_indexed_batch_t *batch,
                            graphics3d_mode_t mode, graphics3d_stats_t *stats);

/* Optional coarse material sampling for opaque indexed draws. Supply one byte
 * per triangle. A nonzero byte allows small diffuse textures and smooth lighting to share
 * a shade across up to four adjacent covered pixels. Coverage, depth and
 * draw order retain full resolution. A zero byte uses native shading. */
int graphics3d_draw_indexed_lod(const graphics3d_target_t *target, const graphics3d_rect_t *scissor,
                                const graphics3d_indexed_batch_t *batch, const uint8_t *coarse,
                                size_t coarse_count, graphics3d_stats_t *stats);

/* Draw a packed mesh in index order. index_count must be a multiple of three.
 * As with the indexed list, referenced inputs and target are validated before
 * writing pixels, and source storage must stay immutable during the call. */
int graphics3d_draw_mesh(const graphics3d_target_t *target,
                         const graphics3d_rect_t *scissor,
                         const graphics3d_mesh_batch_t *mesh,
                         graphics3d_mode_t mode, graphics3d_stats_t *stats);

#ifdef __cplusplus
}
#endif

#endif
