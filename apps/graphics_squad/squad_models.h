#ifndef GRAPHICS_SQUAD_MODELS_H
#define GRAPHICS_SQUAD_MODELS_H

#include <stdint.h>

#define SQUAD_MODEL_MAX_VERTICES 2304U
#define SQUAD_MODEL_MAX_FACES 4096U

typedef enum {
    SQUAD_MODEL_VANGUARD,
    SQUAD_MODEL_SCOUT,
    SQUAD_MODEL_MEDIC,
    SQUAD_MODEL_ARTIFICER,
    SQUAD_MODEL_RIDER,
    SQUAD_MODEL_GANG_LEADER,
    SQUAD_MODEL_SHIELD_GUARD,
    SQUAD_MODEL_ARMORED_BOSS,
    SQUAD_MODEL_COUNT
} squad_model_id_t;

typedef enum {
    SQUAD_BONE_ROOT,
    SQUAD_BONE_BODY,
    SQUAD_BONE_HEAD,
    SQUAD_BONE_ARM_L,
    SQUAD_BONE_FOREARM_L,
    SQUAD_BONE_ARM_R,
    SQUAD_BONE_FOREARM_R,
    SQUAD_BONE_THIGH_L,
    SQUAD_BONE_SHIN_L,
    SQUAD_BONE_THIGH_R,
    SQUAD_BONE_SHIN_R,
    SQUAD_BONE_TOOL,
    SQUAD_BONE_HAIR,
    SQUAD_BONE_COUNT
} squad_model_bone_t;

enum {
    SQUAD_FACE_PORTRAIT = 8U,
    SQUAD_FACE_TWO_SIDED = 1U << 0,
    SQUAD_FACE_EMISSIVE = 1U << 1,
    SQUAD_FACE_SOFT_LIGHT = 1U << 2, /* Broad lighting response for skin and eye details. */
};

/* Neutral-space positions and joint pivots in mm. Y up, Z forward. */
typedef struct {
    int16_t x, y, z;
    uint8_t bone, u, v;
} squad_model_vertex_t;

typedef struct {
    uint16_t vertex[3];
    uint16_t color;
    uint8_t flags;
} squad_model_face_t;

typedef struct {
    int16_t x, y, z;
    int8_t parent;
} squad_model_joint_t;

typedef struct {
    const squad_model_vertex_t *vertices;
    const squad_model_face_t *faces;
    const squad_model_joint_t *joints;
    uint16_t vertex_count, face_count;
    uint8_t joint_count;
} squad_model_t;

typedef struct { float pitch, yaw, roll; } squad_model_angles_t;
typedef struct { float x, y, z; } squad_model_point_t;

/* Call once per model from the scene's owning thread before use. The returned
 * mesh has static lifetime. Invalid ids or assets above capacity return NULL. */
const squad_model_t *squad_opponent_get(squad_model_id_t id);
const squad_model_t *squad_model_get(squad_model_id_t id);

/* Right-handed local joint rotations in radians. NULL angles selects the bind
 * pose. out must have space for model->vertex_count points in model units. */
void squad_model_skin(const squad_model_t *model, const squad_model_angles_t *angles,
                      squad_model_point_t *out);

#endif
