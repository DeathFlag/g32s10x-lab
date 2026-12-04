#ifndef SQUAD_STUDENTS_H
#define SQUAD_STUDENTS_H
#include "graphics3d.h"

typedef struct { float axis[3][3], offset[3], focal, center_y; } squad_student_view_t;
enum { STUDENT_FORMATION, STUDENT_IDLE, STUDENT_ATTACK, STUDENT_MOVE, STUDENT_WIN_START, STUDENT_WIN, STUDENT_SKILL };
int squad_students_init(void);
int squad_student_draw(const graphics3d_target_t *target, unsigned student, unsigned clip,
                       uint32_t milliseconds, const squad_student_view_t *view,
                       graphics3d_stats_t *stats);
#endif
