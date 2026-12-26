#ifndef CPR_MATH_H
#define CPR_MATH_H
#include <stdint.h>
int cpr_limit(int n, int lo, int hi);
float cpr_clip(float n, float lo, float hi);
float cpr_root(float n);
float cpr_sine(int degrees);
uint32_t cpr_rand(uint32_t *state);
#endif
