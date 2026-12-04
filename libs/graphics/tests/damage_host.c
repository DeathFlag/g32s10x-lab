#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "graphics565_damage.h"

enum {
    WIDTH = 16,
    HEIGHT = 12,
    SRC_STRIDE = 19,
    DST_STRIDE = 20,
    SENTINEL = 0xa6df,
};

static bool inside(graphics565_rect_t rect, uint32_t x, uint32_t y)
{
    return x >= rect.x && x - rect.x < rect.width &&
           y >= rect.y && y - rect.y < rect.height;
}

static void verify(const graphics565_surface_t *dst, const graphics565_surface_t *src,
                   const graphics565_damage_t *damage, size_t restored)
{
    size_t expected = 0;
    for (uint32_t y = 0; y < dst->height; ++y) {
        for (uint32_t x = 0; x < dst->stride; ++x) {
            bool copied = !damage;
            if (damage) {
                for (size_t i = 0; i < damage->count; ++i)
                    copied |= inside(damage->rects[i], x, y);
            }
            copied &= x < dst->width;
            const uint16_t value = copied ? src->pixels[y * src->stride + x] : SENTINEL;
            assert(dst->pixels[y * dst->stride + x] == value);
            expected += copied;
        }
    }
    assert(restored == expected);
}

int main(void)
{
    uint16_t input[HEIGHT * SRC_STRIDE], output[HEIGHT * DST_STRIDE];
    for (size_t i = 0; i < sizeof(input) / sizeof(input[0]); ++i)
        input[i] = (uint16_t)(i + 1U);
    const graphics565_surface_t src = {input, HEIGHT * SRC_STRIDE, WIDTH, HEIGHT, SRC_STRIDE};
    const graphics565_surface_t dst = {output, HEIGHT * DST_STRIDE, WIDTH, HEIGHT, DST_STRIDE};
    size_t restored;
    graphics565_damage_t damage = {0};

    enum { CAPACITY_TEST_HEIGHT = (GRAPHICS565_DAMAGE_MAX_RECTS / 4U + 1U) * 4U };
    for (size_t i = 0; i < GRAPHICS565_DAMAGE_MAX_RECTS + 1U; ++i) {
        const uint32_t x = (uint32_t)(i % 4U) * 4U;
        const uint32_t y = (uint32_t)(i / 4U) * 4U;
        graphics565_damage_add(&damage, (graphics565_rect_t){x, y, 1, 1}, WIDTH, CAPACITY_TEST_HEIGHT);
    }
    assert(damage.count == 1U);
    assert(damage.rects[0].x == 0U && damage.rects[0].y == 0U &&
           damage.rects[0].width == 13U &&
           damage.rects[0].height == CAPACITY_TEST_HEIGHT - 3U);

    damage = (graphics565_damage_t){0};
    graphics565_damage_add(&damage, (graphics565_rect_t){2, 1, 4, 3}, WIDTH, HEIGHT);
    graphics565_damage_add(&damage, (graphics565_rect_t){6, 2, 4, 3}, WIDTH, HEIGHT);
    assert(damage.count == 1U);
    assert(damage.rects[0].x == 2U && damage.rects[0].y == 1U &&
           damage.rects[0].width == 8U && damage.rects[0].height == 4U);
    graphics565_damage_add(&damage, (graphics565_rect_t){12, 9, UINT32_MAX, UINT32_MAX}, WIDTH, HEIGHT);
    graphics565_damage_add(&damage, (graphics565_rect_t){WIDTH, HEIGHT, 1, 1}, WIDTH, HEIGHT);
    assert(damage.count == 2U && damage.rects[1].width == 4U && damage.rects[1].height == 3U);

    for (size_t i = 0; i < sizeof(output) / sizeof(output[0]); ++i)
        output[i] = SENTINEL;
    assert(graphics565_damage_copy(&dst, &src, &damage, &restored) == GRAPHICS565_OK);
    verify(&dst, &src, &damage, restored);
    assert(graphics565_damage_copy(&dst, &src, NULL, &restored) == GRAPHICS565_OK);
    verify(&dst, &src, NULL, restored);

    for (size_t i = 0; i < sizeof(output) / sizeof(output[0]); ++i)
        output[i] = SENTINEL;
    damage.count = GRAPHICS565_DAMAGE_MAX_RECTS + 1U;
    assert(graphics565_damage_copy(&dst, &src, &damage, &restored) == GRAPHICS565_INVALID);
    const graphics565_damage_t empty = {0};
    assert(graphics565_damage_copy(&dst, &dst, &empty, &restored) == GRAPHICS565_INVALID);
    graphics565_surface_t undersized = dst;
    undersized.pixel_count = WIDTH * HEIGHT;
    assert(graphics565_damage_copy(&undersized, &src, NULL, &restored) == GRAPHICS565_INVALID);
    assert(graphics565_damage_copy(&dst, &src, &empty, &restored) == GRAPHICS565_OK);
    verify(&dst, &src, &empty, restored);

    puts("graphics565 damage regions passed");
    return 0;
}
