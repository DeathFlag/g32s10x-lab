#ifndef GRAPHICS_SQUAD_ARENA_H
#define GRAPHICS_SQUAD_ARENA_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float x, y, z;
} squad_arena_point_t;

enum {
    SQUAD_ARENA_EMISSIVE = 1U,
    SQUAD_ARENA_DOUBLE_SIDED = 2U,
};

typedef struct {
    squad_arena_point_t vertices[4];
    uint16_t color;
    uint8_t count, flags;
} squad_arena_face_t;

typedef void (*squad_arena_emit_face_t)(void *context, const squad_arena_face_t *face);

/*
 * Ground is y=0, and the squad advances in +Z. Faces have 3 or 4 vertices
 * in outward winding. The callback consumes each face before returning.
 * Camera position limits fine floor seams to distances where they resolve.
 */
void squad_arena_emit(float camera_x, float camera_z, uint32_t frame,
                      squad_arena_emit_face_t emit, void *context);

#ifdef __cplusplus
}
#endif

#endif
