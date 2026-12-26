#ifndef CPR_MEMORY_H
#define CPR_MEMORY_H
#include <stddef.h>
void *memset(void *dst, int byte, size_t len);
void *memcpy(void *dst, const void *src, size_t len);
#endif
