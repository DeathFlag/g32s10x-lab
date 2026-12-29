#include "graphics565.h"
#include "graphics565_mask.h"

#include "graphics565_copy.h"
#include "image_accel.h"

#include <stdbool.h>
#include <string.h>

#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
#include <riscv_aie.h>
typedef aie_vuint16_t rgb565_lanes_t __attribute__((aligned(16), may_alias));
#endif

typedef struct {
    uintptr_t start, end;
} byte_range_t;

_Static_assert(GRAPHICS565_TILE_PIXELS <= IMAGE_ACCEL_BLEND_MAX, "V0 blend capacity");

static bool valid_surface(const void *pixels, size_t capacity, size_t element,
                          uint32_t width, uint32_t height, uint32_t stride)
{
    return pixels && (uintptr_t)pixels % element == 0U &&
           width && height && stride >= width && capacity >= width &&
           capacity <= (UINTPTR_MAX - (uintptr_t)pixels) / element &&
           height - 1U <= (capacity - width) / stride;
}

static bool fits(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                 uint32_t surface_width, uint32_t surface_height)
{
    return width && height && x <= surface_width && y <= surface_height &&
           width <= surface_width - x && height <= surface_height - y;
}

static byte_range_t range(const void *pixels, uint32_t stride, uint32_t x, uint32_t y,
                          uint32_t width, uint32_t height, unsigned element_size)
{
    const uintptr_t base = (uintptr_t)pixels;
    const size_t offset = (size_t)y * stride + x;
    const size_t span = (size_t)(height - 1U) * stride + width;
    return (byte_range_t){base + offset * element_size, base + (offset + span) * element_size};
}

static bool overlaps(byte_range_t a, byte_range_t b)
{
    return a.start < b.end && b.start < a.end;
}

static bool shares_grid(const graphics565_command_t *cmd)
{
    return cmd->src->pixels == cmd->dst->pixels && cmd->src->stride == cmd->dst->stride;
}

static bool grid_overlaps(const graphics565_command_t *cmd)
{
    const graphics565_rect_t r = cmd->rect;
    return r.x < cmd->src_x + r.width && cmd->src_x < r.x + r.width &&
           r.y < cmd->src_y + r.height && cmd->src_y < r.y + r.height;
}

static graphics565_rect_t output_rect(const graphics565_command_t *cmd)
{
    if (cmd->op != GRAPHICS565_SPRITE)
        return cmd->rect;
    const graphics565_sprite_t *sprite = &cmd->sprite;
    const int64_t left = sprite->x > 0 ? sprite->x : 0;
    const int64_t top = sprite->y > 0 ? sprite->y : 0;
    int64_t right = (int64_t)sprite->x + sprite->width;
    int64_t bottom = (int64_t)sprite->y + sprite->height;
    if (right > cmd->dst->width)
        right = cmd->dst->width;
    if (bottom > cmd->dst->height)
        bottom = cmd->dst->height;
    if (right <= left || bottom <= top)
        return (graphics565_rect_t){0};
    return (graphics565_rect_t){(uint32_t)left, (uint32_t)top,
                               (uint32_t)(right - left), (uint32_t)(bottom - top)};
}

static byte_range_t command_output(const graphics565_command_t *cmd)
{
    const graphics565_rect_t r = output_rect(cmd);
    const graphics565_surface_t *dst = cmd->dst;
    if (!r.width || !r.height)
        return (byte_range_t){0};
    return range(dst->pixels, dst->stride, r.x, r.y, r.width, r.height, 2U);
}

static uint32_t source_width(const graphics565_command_t *cmd)
{
    return cmd->op == GRAPHICS565_SPRITE ? cmd->sprite.src_width : cmd->rect.width;
}

static uint32_t source_height(const graphics565_command_t *cmd)
{
    return cmd->op == GRAPHICS565_SPRITE ? cmd->sprite.src_height : cmd->rect.height;
}

static byte_range_t command_input(const graphics565_command_t *cmd)
{
    const graphics565_surface_t *src = cmd->src;
    return range(src->pixels, src->stride, cmd->src_x, cmd->src_y,
                 source_width(cmd), source_height(cmd), 2U);
}

static byte_range_t command_coverage(const graphics565_command_t *cmd)
{
    const graphics565_alpha_t *mask = cmd->mask;
    return range(mask->pixels, mask->stride, cmd->mask_x, cmd->mask_y,
                 source_width(cmd), source_height(cmd), 1U);
}

static bool valid_command(const graphics565_command_t *cmd)
{
    const graphics565_surface_t *dst = cmd->dst;
    const graphics565_rect_t r = cmd->rect;
    const bool sprite = cmd->op == GRAPHICS565_SPRITE;
    if (!dst || !valid_surface(dst->pixels, dst->pixel_count, sizeof(*dst->pixels),
                               dst->width, dst->height, dst->stride))
        return false;
    if (!sprite && !fits(r.x, r.y, r.width, r.height, dst->width, dst->height))
        return false;
    if (cmd->op == GRAPHICS565_CLEAR)
        return true;
    if (cmd->op != GRAPHICS565_BLIT && cmd->op != GRAPHICS565_BLEND && !sprite)
        return false;
    if (sprite && (!cmd->sprite.width || !cmd->sprite.height ||
        (unsigned)cmd->sprite.rotation > GRAPHICS565_ROTATE_270 ||
        (cmd->sprite.flags & ~(GRAPHICS565_SPRITE_FLIP_X | GRAPHICS565_SPRITE_FLIP_Y |
                               GRAPHICS565_SPRITE_KEY))))
        return false;

    const graphics565_surface_t *src = cmd->src;
    if (!src || !valid_surface(src->pixels, src->pixel_count, sizeof(*src->pixels),
                               src->width, src->height, src->stride) ||
        !fits(cmd->src_x, cmd->src_y, source_width(cmd), source_height(cmd),
              src->width, src->height))
        return false;
    const byte_range_t output = command_output(cmd);
    if (!sprite && shares_grid(cmd)) {
        if (cmd->op == GRAPHICS565_BLEND && grid_overlaps(cmd) &&
            (r.x != cmd->src_x || r.y != cmd->src_y))
            return false;
    } else if (overlaps(command_input(cmd), output)) {
        if (!sprite || !shares_grid(cmd))
            return false;
        const graphics565_rect_t clip = output_rect(cmd);
        if (clip.x < cmd->src_x + source_width(cmd) && cmd->src_x < clip.x + clip.width &&
            clip.y < cmd->src_y + source_height(cmd) && cmd->src_y < clip.y + clip.height)
            return false;
    }
    if (cmd->op == GRAPHICS565_BLIT)
        return true;
    if (cmd->opacity > 32U)
        return false;
    const graphics565_alpha_t *mask = cmd->mask;
    if (!mask)
        return true;
    return valid_surface(mask->pixels, mask->pixel_count, sizeof(*mask->pixels),
                         mask->width, mask->height, mask->stride) &&
           fits(cmd->mask_x, cmd->mask_y, source_width(cmd), source_height(cmd),
                mask->width, mask->height) &&
           !overlaps(output, command_coverage(cmd));
}

static bool partial_blend(const graphics565_command_t *cmd)
{
    return cmd->op == GRAPHICS565_BLEND && cmd->opacity && (cmd->mask || cmd->opacity < 32U);
}

int graphics565_submit(graphics565_context_t *ctx, const graphics565_command_t *commands,
                       size_t count, graphics565_engine_t engine,
                       graphics565_scratch_t *scratch, uint32_t *fence)
{
    if (!ctx || !commands || !fence || !count || count > GRAPHICS565_MAX_COMMANDS ||
        (engine != GRAPHICS565_CPU && engine != GRAPHICS565_V0))
        return GRAPHICS565_INVALID;
    if (ctx->commands)
        return GRAPHICS565_BUSY;
    bool device_open = false;
    for (size_t i = 0; i < count; ++i) {
        if (!valid_command(&commands[i]))
            return GRAPHICS565_INVALID;
        device_open |= engine == GRAPHICS565_V0 && partial_blend(&commands[i]);
    }
    if (device_open) {
        if (!scratch)
            return GRAPHICS565_INVALID;
        const byte_range_t tile = {(uintptr_t)scratch, (uintptr_t)scratch + sizeof(*scratch)};
        if (tile.end < tile.start)
            return GRAPHICS565_INVALID;
        for (size_t i = 0; i < count; ++i) {
            const graphics565_command_t *cmd = commands + i;
            if (overlaps(tile, command_output(cmd)) ||
                (cmd->op != GRAPHICS565_CLEAR && overlaps(tile, command_input(cmd))) ||
                ((cmd->op == GRAPHICS565_BLEND || cmd->op == GRAPHICS565_SPRITE) &&
                 cmd->mask && overlaps(tile, command_coverage(cmd))))
                return GRAPHICS565_INVALID;
        }
        const int result = image_accel_open();
        if (result)
            return result;
    }
    if (++ctx->fence == 0U)
        ++ctx->fence;
    ctx->commands = commands;
    ctx->scratch = scratch;
    ctx->count = count;
    ctx->pixel_offset = 0;
    ctx->device_ticket = 0;
    ctx->terminal = GRAPHICS565_PENDING;
    ctx->device_open = device_open;
    ctx->stats = (graphics565_stats_t){0};
    *fence = ctx->fence;
    return GRAPHICS565_OK;
}

static int finish(graphics565_context_t *ctx, int result)
{
    ctx->terminal = result;
    if (ctx->device_open) {
        const int closed = image_accel_close();
        if (closed)
            return closed;
        ctx->device_open = 0;
    }
    ctx->commands = NULL;
    ctx->scratch = NULL;
    return result;
}

static uint16_t *destination(const graphics565_command_t *cmd, uint32_t x, uint32_t y)
{
    const graphics565_surface_t *dst = cmd->dst;
    return dst->pixels + (size_t)(y + cmd->rect.y) * dst->stride + x + cmd->rect.x;
}

static const uint16_t *source(const graphics565_command_t *cmd, uint32_t x, uint32_t y)
{
    const graphics565_surface_t *src = cmd->src;
    return src->pixels + (size_t)(y + cmd->src_y) * src->stride + x + cmd->src_x;
}

static const uint8_t *coverage(const graphics565_command_t *cmd, uint32_t x, uint32_t y)
{
    const graphics565_alpha_t *mask = cmd->mask;
    if (!mask)
        return NULL;
    return mask->pixels + (size_t)(y + cmd->mask_y) * mask->stride + x + cmd->mask_x;
}

static void fill_span(uint16_t *dst, uint16_t color, uint32_t count)
{
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    if (count >= 16U) {
        while ((uintptr_t)dst & 15U) {
            *dst++ = color;
            --count;
        }
        const uint32_t pair = ((uint32_t)color << 16) | color;
        const rgb565_lanes_t packed = (rgb565_lanes_t)(aie_vuint32_t){pair, pair, pair, pair};
        while (count >= 32U) {
            rgb565_lanes_t *block = (rgb565_lanes_t *)dst;
            block[0] = packed;
            block[1] = packed;
            block[2] = packed;
            block[3] = packed;
            dst += 32;
            count -= 32U;
        }
        while (count >= 8U) {
            *(rgb565_lanes_t *)dst = packed;
            dst += 8;
            count -= 8U;
        }
    }
#endif
    if (count && ((uintptr_t)dst & 3U)) {
        *dst++ = color;
        --count;
    }
    const uint32_t pair = (uint32_t)color << 16 | color;
    const uint32_t quad[] = {pair, pair, pair, pair};
    while (count >= 8U) {
        __builtin_memcpy(__builtin_assume_aligned(dst, 4), quad, sizeof(quad));
        dst += 8;
        count -= 8U;
    }
    while (count >= 2U) {
        /* Using the fixed-size builtin avoids both widened aliasing and the
         * SDK's byte-oriented libc under -fno-builtin. */
        __builtin_memcpy(__builtin_assume_aligned(dst, 4), &pair, sizeof(pair));
        dst += 2;
        count -= 2U;
    }
    if (count)
        *dst = color;
}

static uint16_t mix_pixel(uint16_t base, uint16_t tint, unsigned alpha)
{
    /* Same per-channel round-down as image_accel_blend_cpu(). */
    return graphics565_mix_q5(base, tint, alpha);
}

int graphics565_dim(const graphics565_surface_t *surface, unsigned scale)
{
    if (!surface || scale > 32U ||
        !valid_surface(surface->pixels, surface->pixel_count, sizeof(uint16_t),
                       surface->width, surface->height, surface->stride))
        return GRAPHICS565_INVALID;
    if (scale == 32U)
        return GRAPHICS565_OK;

    const uint32_t width = surface->width, height = surface->height, stride = surface->stride;
    uint16_t *const pixels = surface->pixels;
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    const rgb565_lanes_t factor = {scale, scale, scale, scale, scale, scale, scale, scale};
#endif
    for (uint32_t y = 0; y < height; ++y) {
        uint16_t *row = pixels + (size_t)y * stride;
        if (!scale) {
            fill_span(row, 0, width);
            continue;
        }
        uint32_t x = 0;
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
        for (; x < width && ((uintptr_t)(row + x) & 15U); ++x)
            row[x] = mix_pixel(row[x], 0, 32U - scale);
        for (; width - x >= 8U; x += 8U) {
            rgb565_lanes_t *block = (rgb565_lanes_t *)(row + x);
            const rgb565_lanes_t color = *block;
            const rgb565_lanes_t red = (((color >> 11) * factor) >> 5) << 11;
            const rgb565_lanes_t green = ((((color >> 5) & 63) * factor) >> 5) << 5;
            const rgb565_lanes_t blue = ((color & 31) * factor) >> 5;
            *block = red | green | blue;
        }
#endif
        for (; x < width; ++x)
            row[x] = mix_pixel(row[x], 0, 32U - scale);
    }
    return GRAPHICS565_OK;
}

static void cpu_span(const graphics565_command_t *cmd, uint32_t x, uint32_t y, uint32_t count)
{
    uint16_t *dst = destination(cmd, x, y);
    if (cmd->op == GRAPHICS565_CLEAR) {
        fill_span(dst, cmd->color, count);
        return;
    }
    if (cmd->op == GRAPHICS565_BLEND && !cmd->opacity)
        return;
    const uint16_t *src = source(cmd, x, y);
    if (dst == src)
        return;
    if (!partial_blend(cmd)) {
        const uintptr_t a = (uintptr_t)dst;
        const uintptr_t b = (uintptr_t)src;
        const size_t bytes = (size_t)count * sizeof(*dst);
        if ((a < b ? b - a : a - b) >= bytes)
            graphics565_copy_disjoint(dst, src, count);
        else
            memmove(dst, src, bytes);
        return;
    }
    const uint8_t *mask = coverage(cmd, x, y);
    if (!mask) {
        const unsigned value = cmd->opacity;
        uint32_t i = 0;
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
        if (count >= 16U && (((uintptr_t)dst ^ (uintptr_t)src) & 15U) == 0U) {
            for (; i < count && ((uintptr_t)(dst + i) & 15U); ++i)
                dst[i] = mix_pixel(dst[i], src[i], value);
            const uint16_t inv = (uint16_t)(32U - value);
            const uint16_t alp = (uint16_t)value;
            const rgb565_lanes_t v_inv = {inv, inv, inv, inv, inv, inv, inv, inv};
            const rgb565_lanes_t v_alp = {alp, alp, alp, alp, alp, alp, alp, alp};
            for (; count - i >= 8U; i += 8U) {
                rgb565_lanes_t *d = (rgb565_lanes_t *)(dst + i);
                const rgb565_lanes_t b = *d;
                const rgb565_lanes_t t = *(const rgb565_lanes_t *)(src + i);
                const rgb565_lanes_t r = ((((b >> 11) * v_inv + (t >> 11) * v_alp) >> 5) << 11);
                const rgb565_lanes_t g = (((((b >> 5) & 63) * v_inv + ((t >> 5) & 63) * v_alp) >> 5) << 5);
                const rgb565_lanes_t bl = (((b & 31) * v_inv + (t & 31) * v_alp) >> 5);
                *d = r | g | bl;
            }
        }
#endif
        for (; i < count; ++i)
            dst[i] = mix_pixel(dst[i], src[i], value);
    } else {
        graphics565_mask_blend_a8(dst, src, mask, count, cmd->opacity);
    }
}

static void sprite_span(const graphics565_command_t *cmd, uint32_t destination_x,
                        uint32_t destination_y, uint32_t count)
{
    const graphics565_sprite_t *sp = &cmd->sprite;
    const bool vertical = sp->rotation == GRAPHICS565_ROTATE_90 ||
                          sp->rotation == GRAPHICS565_ROTATE_270;
    const uint32_t width = vertical ? sp->src_height : sp->src_width;
    const uint32_t height = vertical ? sp->src_width : sp->src_height;
    const uint32_t x = (uint32_t)((int64_t)destination_x - sp->x);
    const uint32_t y = (uint32_t)((int64_t)destination_y - sp->y);
    uint16_t *dst = cmd->dst->pixels + (size_t)destination_y * cmd->dst->stride + destination_x;
    if (sp->rotation == GRAPHICS565_ROTATE_0 && !sp->flags && !cmd->mask &&
        cmd->opacity == 32U && width == sp->width && height == sp->height) {
        graphics565_copy_disjoint(dst, source(cmd, x, y), count);
        return;
    }

    uint32_t v = (uint32_t)(((uint64_t)y * height) / sp->height);
    if (sp->flags & GRAPHICS565_SPRITE_FLIP_Y)
        v = height - 1U - v;
    const bool flip_x = (sp->flags & GRAPHICS565_SPRITE_FLIP_X) != 0;
    const uint32_t u = flip_x ? width - 1U : 0U;
    uint32_t sx, sy;
    bool backward = flip_x;
    switch (sp->rotation) {
    case GRAPHICS565_ROTATE_90:  sx = v; sy = sp->src_height - 1U - u; backward = !backward; break;
    case GRAPHICS565_ROTATE_180: sx = sp->src_width - 1U - u; sy = sp->src_height - 1U - v;
                               backward = !backward; break;
    case GRAPHICS565_ROTATE_270: sx = sp->src_width - 1U - v; sy = u; break;
    default:                     sx = u; sy = v; break;
    }

    const uint16_t *src = source(cmd, sx, sy);
    const uint8_t *mask = coverage(cmd, sx, sy);
    const size_t src_step = vertical ? cmd->src->stride : 1U;
    const size_t mask_step = vertical && mask ? cmd->mask->stride : 1U;
    const bool keyed = (sp->flags & GRAPHICS565_SPRITE_KEY) != 0;
    const uint64_t start = (uint64_t)x * width;
    uint32_t sample = (uint32_t)(start / sp->width);
    uint32_t error = (uint32_t)(start % sp->width);
    const uint32_t step = width / sp->width;
    const uint32_t rem = width % sp->width;
    const uint32_t rollover = sp->width - rem;
    const ptrdiff_t s_unit = backward ? -(ptrdiff_t)src_step : (ptrdiff_t)src_step;
    const ptrdiff_t s_step = s_unit * (ptrdiff_t)step;
    const uint16_t *s_ptr = src + s_unit * (ptrdiff_t)sample;
    const ptrdiff_t m_unit = backward ? -(ptrdiff_t)mask_step : (ptrdiff_t)mask_step;
    const ptrdiff_t m_step = m_unit * (ptrdiff_t)step;
    const uint8_t *m_ptr = mask ? mask + m_unit * (ptrdiff_t)sample : NULL;
    const unsigned base_op = cmd->opacity;
    const uint16_t key_color = sp->key;
    for (uint32_t i = 0; i < count; ++i) {
        const uint16_t color = *s_ptr;
        if (!keyed || color != key_color) {
            const unsigned value = m_ptr ? graphics565_scale_alpha(base_op, *m_ptr) : base_op;
            if (value)
                dst[i] = value == 32U ? color : mix_pixel(dst[i], color, value);
        }
        s_ptr += s_step;
        if (m_ptr)
            m_ptr += m_step;
        if (error >= rollover) {
            s_ptr += s_unit;
            if (m_ptr)
                m_ptr += m_unit;
            error -= rollover;
        } else {
            error += rem;
        }
    }
}

static void sprite_tile(const graphics565_command_t *cmd, graphics565_rect_t clip,
                        size_t offset, uint32_t count)
{
    if (!count || !cmd->opacity)
        return;
    uint32_t x = (uint32_t)(offset % clip.width);
    uint32_t y = (uint32_t)(offset / clip.width);
    while (count) {
        uint32_t span = clip.width - x;
        if (span > count)
            span = count;
        sprite_span(cmd, clip.x + x, clip.y + y, span);
        count -= span;
        ++y;
        x = 0;
    }
}

static void cpu_tile(const graphics565_command_t *cmd, size_t offset, uint32_t count)
{
    const graphics565_rect_t r = cmd->rect;
    const bool reverse = cmd->op == GRAPHICS565_BLIT && shares_grid(cmd) &&
                         grid_overlaps(cmd) &&
                         (r.y > cmd->src_y || (r.y == cmd->src_y && r.x > cmd->src_x));
    if (reverse) {
        const size_t cursor = (size_t)r.width * r.height - offset - 1U;
        uint32_t x = (uint32_t)(cursor % r.width);
        uint32_t y = (uint32_t)(cursor / r.width);
        while (count) {
            const uint32_t n = x < count ? x + 1U : count;
            cpu_span(cmd, x + 1U - n, y, n);
            count -= n;
            x = r.width - 1U;
            --y;
        }
    } else {
        uint32_t x = (uint32_t)(offset % r.width);
        uint32_t y = (uint32_t)(offset / r.width);
        while (count) {
            const uint32_t n = r.width - x < count ? r.width - x : count;
            cpu_span(cmd, x, y, n);
            count -= n;
            x = 0U;
            ++y;
        }
    }
}

static void copy_tile(const graphics565_command_t *cmd, size_t offset, uint32_t count,
                      graphics565_scratch_t *tile, bool scatter)
{
    const uint32_t width = cmd->rect.width;
    uint32_t x = (uint32_t)(offset % width);
    uint32_t y = (uint32_t)(offset / width);
    uint32_t done = 0;
    while (done < count) {
        const uint32_t remaining = count - done;
        const uint32_t n = width - x < remaining ? width - x : remaining;
        uint16_t *dst = destination(cmd, x, y);
        if (scatter) {
            graphics565_copy_disjoint(dst, tile->out + done, n);
        } else {
            const uint16_t *src = source(cmd, x, y);
            const uint8_t *mask = coverage(cmd, x, y);
            graphics565_copy_disjoint(tile->base + done, dst, n);
            graphics565_copy_disjoint(tile->tint + done, src, n);
            if (mask) {
                const unsigned op = cmd->opacity;
                for (uint32_t i = 0; i < n; ++i)
                    tile->alpha[done + i] = (uint8_t)graphics565_scale_alpha(op, mask[i]);
            } else {
                memset(tile->alpha + done, cmd->opacity, n);
            }
        }
        done += n;
        x = 0U;
        ++y;
    }
}

static int v0_tile(graphics565_context_t *ctx, const graphics565_command_t *cmd, uint32_t count)
{
    graphics565_scratch_t *tile = ctx->scratch;
    if (ctx->device_ticket) {
        const int result = image_accel_poll(ctx->device_ticket, NULL);
        if (result == IMAGE_ACCEL_PENDING)
            return result;
        ctx->device_ticket = 0;
        if (result)
            return result;
        copy_tile(cmd, ctx->pixel_offset, count, tile, true);
        ++ctx->stats.v0_tiles;
        return GRAPHICS565_OK;
    }
    copy_tile(cmd, ctx->pixel_offset, count, tile, false);
    const image_accel_job_t job = {
        .engine = IMAGE_ACCEL_V0, .operation = IMAGE_ACCEL_BLEND565,
        .work.blend = {tile->base, tile->tint, tile->alpha, tile->out, count},
    };
    const int result = image_accel_submit(&job, &ctx->device_ticket);
    if (result)
        return result;
    return GRAPHICS565_PENDING;
}

int graphics565_poll(graphics565_context_t *ctx, uint32_t fence)
{
    if (!ctx || !fence || fence != ctx->fence)
        return GRAPHICS565_INVALID;
    if (!ctx->commands)
        return ctx->terminal;
    if (ctx->terminal != GRAPHICS565_PENDING)
        return finish(ctx, ctx->terminal);
    if (ctx->device_open) {
        const int ready = image_accel_ready(IMAGE_ACCEL_V0);
        if (ready)
            return ready == GRAPHICS565_PENDING ? ready : finish(ctx, ready);
    }
    const graphics565_command_t *cmd = ctx->commands + ctx->stats.completed_commands;
    const graphics565_rect_t draw = output_rect(cmd);
    const size_t total = (size_t)draw.width * draw.height;
    const size_t remaining = total - ctx->pixel_offset;
    const uint32_t count = remaining < GRAPHICS565_TILE_PIXELS ? (uint32_t)remaining : GRAPHICS565_TILE_PIXELS;
    if (ctx->device_open && partial_blend(cmd)) {
        const int result = v0_tile(ctx, cmd, count);
        if (result)
            return result == GRAPHICS565_PENDING ? result : finish(ctx, result);
    } else if (count) {
        if (cmd->op == GRAPHICS565_SPRITE)
            sprite_tile(cmd, draw, ctx->pixel_offset, count);
        else
            cpu_tile(cmd, ctx->pixel_offset, count);
        ++ctx->stats.cpu_tiles;
    }
    ctx->pixel_offset += count;
    if (ctx->pixel_offset == total) {
        ctx->pixel_offset = 0;
        if (++ctx->stats.completed_commands == ctx->count)
            return finish(ctx, GRAPHICS565_OK);
    }
    return GRAPHICS565_PENDING;
}

int graphics565_discard(graphics565_context_t *ctx, uint32_t fence)
{
    if (!ctx || !fence || fence != ctx->fence)
        return GRAPHICS565_INVALID;
    if (!ctx->commands)
        return GRAPHICS565_OK;
    if (ctx->device_ticket) {
        const int result = image_accel_discard(ctx->device_ticket);
        if (result)
            return result;
        ctx->device_ticket = 0;
    }
    const int result = finish(ctx, GRAPHICS565_CANCELLED);
    return result == GRAPHICS565_CANCELLED ? GRAPHICS565_OK : result;
}

/* Single hardware session. graphics565_submit acquires image_accel before
 * touching the private staging tile. No second context may alias it. */
int graphics565_submit_managed(graphics565_context_t *ctx,const graphics565_command_t *cmd,
                               size_t n,graphics565_engine_t engine,uint32_t *fence)
{
    graphics565_scratch_t *tile=NULL;
    if (engine==GRAPHICS565_V0) {
#ifdef IMAGE_ACCEL_ENABLE_V0
        static graphics565_scratch_t gfx_v0_workspace;
        _Static_assert(sizeof(gfx_v0_workspace)==28U*1024U,"workspace budget");
        tile=&gfx_v0_workspace;
#else
        return GRAPHICS565_UNAVAILABLE;
#endif
    }
    return graphics565_submit(ctx,cmd,n,engine,tile,fence);
}
