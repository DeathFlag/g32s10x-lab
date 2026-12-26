/* Neon Pinball Dungeon — freestanding wasm32 libc shim + JS export layer.
 *
 * Compiled with: clang --target=wasm32 -O2 -nostdlib -Iout/host/wasm_include
 * No libc, no malloc. Exports the npd_game_* API for app.js / smoke tests.
 */
#include <stdint.h>
#include <stddef.h>
#include "npd_game.h"

/* ---- minimal <string.h> implementation (wasm_include/string.h) ------- */
void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char v = (unsigned char)c;
    while (n--) *d++ = v;
    return dst;
}
void *memcpy(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n--) *d++ = *s++;
    return dst;
}
void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (d < s) { while (n--) *d++ = *s++; }
    else { d += n; s += n; while (n--) *--d = *--s; }
    return dst;
}
int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = (const unsigned char *)a, *y = (const unsigned char *)b;
    while (n--) { if (*x != *y) return (int)*x - (int)*y; ++x; ++y; }
    return 0;
}
void *memchr(const void *p, int c, size_t n)
{
    const unsigned char *s = (const unsigned char *)p;
    while (n--) { if (*s == (unsigned char)c) return (void *)s; ++s; }
    return 0;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) ++n; return n; }
int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n)
{
    while (n && *a && *a == *b) { ++a; ++b; --n; }
    if (!n) return 0;
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
char *strcpy(char *dst, const char *src)
{
    char *d = dst; while ((*d++ = *src++) != '\0') {} return dst;
}
char *strncpy(char *dst, const char *src, size_t n)
{
    char *d = dst; size_t i = 0;
    for (; i < n && src[i]; ++i) d[i] = src[i];
    for (; i < n; ++i) d[i] = '\0';
    return dst;
}

/* ---- exported ABI ---------------------------------------------------- */
#define NPD_EXPORT __attribute__((visibility("default")))

static npd_status_t g_status_slot;
static uint64_t g_clock_us;

NPD_EXPORT void npd_wasm_init(uint32_t now_ms)
{
    g_clock_us = (uint64_t)now_ms * 1000u;
    npd_game_init(g_clock_us);
}

NPD_EXPORT void npd_wasm_tick(uint32_t now_ms)
{
    /* accept ms; monotonically extend if caller passes 0/small values */
    uint64_t t = (uint64_t)now_ms * 1000u;
    if (t < g_clock_us) t = g_clock_us;
    g_clock_us = t;
    npd_game_tick(t);
}

NPD_EXPORT void npd_wasm_advance(void) { npd_game_advance_frame(); }
NPD_EXPORT void npd_wasm_touch(int32_t id, int32_t x, int32_t y, int32_t down)
{
    npd_game_touch_ex(g_clock_us, (int)id, (int)x, (int)y, (int)down);
}
NPD_EXPORT void npd_wasm_key(int32_t key, int32_t down)
{
    npd_game_key((int)key, (int)down);
}
NPD_EXPORT void npd_wasm_hover(int32_t x, int32_t y) { npd_game_hover((int)x, (int)y); }
NPD_EXPORT void npd_wasm_set_demo(int32_t on) { npd_game_set_demo((int)on); }
NPD_EXPORT void npd_wasm_start(void) { npd_game_start(); }
NPD_EXPORT void npd_wasm_restart(void) { npd_game_restart(); }
NPD_EXPORT void npd_wasm_to_title(void) { npd_game_to_title(); }
NPD_EXPORT void npd_wasm_pause(int32_t on) { npd_game_pause((int)on); }
NPD_EXPORT void npd_wasm_select_card(int32_t idx) { npd_game_select_card((int)idx); }
NPD_EXPORT void npd_wasm_continue_loop(void) { npd_game_continue_loop(); }

/* Render the current frame into the static framebuffer and return its pointer. */
NPD_EXPORT uint32_t npd_wasm_render(void)
{
    npd_game_render((uint16_t *)npd_game_fb(), NPD_W);
    const uint16_t *fb = npd_game_fb();
    return (uint32_t)(uintptr_t)fb;
}

NPD_EXPORT uint32_t npd_wasm_fb_ptr(void)
{
    return (uint32_t)(uintptr_t)npd_game_fb();
}
NPD_EXPORT int32_t npd_wasm_width(void) { return NPD_W; }
NPD_EXPORT int32_t npd_wasm_height(void) { return NPD_H; }

/* Status lives in wasm linear memory; JS reads the fields via DataView. */
NPD_EXPORT uint32_t npd_wasm_status(void)
{
    npd_game_status(&g_status_slot);
    return (uint32_t)(uintptr_t)&g_status_slot;
}
NPD_EXPORT int32_t npd_wasm_status_field(int32_t idx)
{
    npd_game_status(&g_status_slot);
    const int32_t *p = (const int32_t *)&g_status_slot;
    if (idx < 0 || idx >= (int32_t)(sizeof(npd_status_t) / sizeof(int32_t))) return 0;
    return p[idx];
}

/* FNV-1a 32-bit hash of the whole framebuffer (for smoke tests). */
NPD_EXPORT uint32_t npd_wasm_fb_hash(void)
{
    const uint16_t *fb = npd_game_fb();
    uint32_t h = 2166136261u;
    const uint32_t n = (uint32_t)NPD_W * (uint32_t)NPD_H;
    for (uint32_t i = 0; i < n; ++i) {
        h ^= (uint32_t)(fb[i] & 0xFFu);
        h *= 16777619u;
        h ^= (uint32_t)(fb[i] >> 8);
        h *= 16777619u;
    }
    return h;
}

NPD_EXPORT int32_t npd_wasm_nonzero_pixels(void)
{
    const uint16_t *fb = npd_game_fb();
    const uint32_t n = (uint32_t)NPD_W * (uint32_t)NPD_H;
    int32_t c = 0;
    for (uint32_t i = 0; i < n; ++i) if (fb[i] != 0) ++c;
    return c;
}

/* Heap bump allocator (not used by the game; exposed for host tooling). */
extern unsigned char __heap_base;
static uint32_t g_heap_top;
NPD_EXPORT uint32_t npd_wasm_alloc(uint32_t bytes)
{
    if (g_heap_top == 0u) g_heap_top = ((uint32_t)(uintptr_t)&__heap_base + 15u) & ~15u;
    const uint32_t p = g_heap_top;
    g_heap_top += (bytes + 15u) & ~15u;
    return p;
}
