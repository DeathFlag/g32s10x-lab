#include "squad_models.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>

#include "assets/students.inc"
#include "assets/opponents.inc"

const squad_model_t *squad_opponent_get(squad_model_id_t id)
{
    return (unsigned)id>=SQUAD_MODEL_RIDER && (unsigned)id<SQUAD_MODEL_COUNT ? &opponents[id-SQUAD_MODEL_RIDER] : NULL;
}

const squad_model_t *squad_model_get(squad_model_id_t id)
{
    if ((unsigned)id >= SQUAD_MODEL_COUNT) return NULL;
    if (id < SQUAD_MODEL_RIDER) return &students[id];
    return &opponents[id-SQUAD_MODEL_RIDER];
}

typedef struct {
    float r[3][3];
    squad_model_point_t offset;
} transform_t;

static squad_model_point_t rotated(const transform_t *m, squad_model_point_t p)
{
    return (squad_model_point_t){
        m->r[0][0] * p.x + m->r[0][1] * p.y + m->r[0][2] * p.z,
        m->r[1][0] * p.x + m->r[1][1] * p.y + m->r[1][2] * p.z,
        m->r[2][0] * p.x + m->r[2][1] * p.y + m->r[2][2] * p.z,
    };
}

static squad_model_point_t transformed(const transform_t *m, squad_model_point_t p)
{
    const squad_model_point_t rotated_p = rotated(m, p);
    return (squad_model_point_t){
        rotated_p.x + m->offset.x, rotated_p.y + m->offset.y, rotated_p.z + m->offset.z,
    };
}

static transform_t joint_rotation(squad_model_angles_t a, const squad_model_joint_t *joint)
{
    const float cp = cosf(a.pitch), sp = sinf(a.pitch);
    const float cy = cosf(a.yaw), sy = sinf(a.yaw);
    const float cr = cosf(a.roll), sr = sinf(a.roll);
    transform_t local = {
        .r = {
            {cy * cr + sy * sp * sr, -cy * sr + sy * sp * cr, sy * cp},
            {cp * sr, cp * cr, -sp},
            {-sy * cr + cy * sp * sr, sy * sr + cy * sp * cr, cy * cp},
        },
    };
    const squad_model_point_t pivot = {joint->x, joint->y, joint->z};
    const squad_model_point_t moved = rotated(&local, pivot);
    local.offset = (squad_model_point_t){pivot.x - moved.x, pivot.y - moved.y, pivot.z - moved.z};
    return local;
}

static transform_t compose(const transform_t *parent, const transform_t *child)
{
    transform_t result = {.offset = transformed(parent, child->offset)};
    for (unsigned row = 0; row < 3; ++row) {
        for (unsigned col = 0; col < 3; ++col) {
            result.r[row][col] = parent->r[row][0] * child->r[0][col]
                               + parent->r[row][1] * child->r[1][col]
                               + parent->r[row][2] * child->r[2][col];
        }
    }
    return result;
}

void squad_model_skin(const squad_model_t *model, const squad_model_angles_t *angles,
                      squad_model_point_t *out)
{
    if (!model || !out || model->joint_count > SQUAD_BONE_COUNT)
        return;

    static const transform_t identity = {.r = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    transform_t world[SQUAD_BONE_COUNT];
    bool changed[SQUAD_BONE_COUNT];
    for (unsigned i = 0; angles && i < model->joint_count; ++i) {
        const squad_model_joint_t *joint = &model->joints[i];
        const int parent = joint->parent;
        const bool inherited = parent >= 0 && changed[parent];
        const squad_model_angles_t a = angles[i];
        if (a.pitch != 0.0f || a.yaw != 0.0f || a.roll != 0.0f) {
            transform_t local = joint_rotation(a, joint);
            world[i] = inherited ? compose(&world[parent], &local) : local;
            changed[i] = true;
        } else {
            world[i] = inherited ? world[parent] : identity;
            changed[i] = inherited;
        }
    }
    for (unsigned i = 0; i < model->vertex_count; ++i) {
        const squad_model_vertex_t *v = &model->vertices[i];
        const squad_model_point_t p = {v->x, v->y, v->z};
        out[i] = angles && changed[v->bone] ? transformed(&world[v->bone], p) : p;
    }
}
