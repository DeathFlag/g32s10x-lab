#include "graphics_ops_bench.h"

#include <stdint.h>

/*
 * Portable board-side entry: no stdio, no heap, no SDK headers.
 * The integrator supplies a microsecond clock (uint32_t wrap is fine) and a
 * line sink (e.g. shell/UART). Output schema matches host_main.c exactly.
 */

typedef struct {
    graphics_ops_text_fn text;
    void *user;
    graphics_ops_clock_us_fn clock_us;
    char line[512];
    unsigned len;
} board_sink_t;

static uint32_t board_clock(void *ctx)
{
    const board_sink_t *s = (const board_sink_t *)ctx;
    return s->clock_us(s->user);
}

static void put_char(board_sink_t *s, char c)
{
    if (s->len + 1U >= sizeof(s->line)) {
        s->line[s->len] = '\0';
        s->text(s->user, s->line);
        s->len = 0U;
    }
    s->line[s->len++] = c;
}

static void put_uint(board_sink_t *s, uint32_t v)
{
    char buf[10];
    unsigned n = 0U;
    do {
        buf[n++] = (char)('0' + (v % 10U));
        v /= 10U;
    } while (v);
    while (n)
        put_char(s, buf[--n]);
}

static void put_str(board_sink_t *s, const char *t)
{
    while (*t)
        put_char(s, *t++);
}

static void put_hex32(board_sink_t *s, uint32_t v)
{
    static const char digits[] = "0123456789abcdef";
    for (int shift = 28; shift >= 0; shift -= 4)
        put_char(s, digits[(v >> shift) & 0x0fU]);
}

static void put_uint_field(board_sink_t *s, uint32_t v)
{
    put_uint(s, v);
    put_char(s, ',');
}

static void board_emit(void *user, const graphics_ops_result_t *r)
{
    board_sink_t *s = (board_sink_t *)user;
    put_uint_field(s, r->sample);
    put_str(s, r->phase);
    put_char(s, ',');
    put_str(s, r->case_id);
    put_char(s, ',');
    put_str(s, r->op);
    put_char(s, ',');
    put_str(s, r->backend);
    put_char(s, ',');
    put_uint_field(s, r->width);
    put_uint_field(s, r->height);
    put_uint_field(s, r->pitch);
    put_uint_field(s, r->src_pitch);
    put_uint_field(s, r->x);
    put_uint_field(s, r->y);
    put_uint_field(s, r->rect_w);
    put_uint_field(s, r->rect_h);
    put_uint_field(s, r->align_bytes);
    put_uint_field(s, r->effective_bytes);
    put_uint_field(s, r->elapsed_us);
    put_hex32(s, r->checksum);
    put_char(s, ',');
    put_uint(s, (uint32_t)r->check_ok);
    put_char(s, '\n');
    if (s->len) {
        s->line[s->len] = '\0';
        s->text(s->user, s->line);
        s->len = 0U;
    }
}

int graphics_ops_board_run(uint32_t samples, graphics_ops_clock_us_fn clock_us,
                           graphics_ops_text_fn text, void *user)
{
    board_sink_t sink;
    if (!text)
        return -1;
    sink.text = text;
    sink.user = user;
    sink.clock_us = clock_us;
    sink.len = 0U;
    text(user, "sample,phase,case_id,op,backend,width,height,pitch,src_pitch,x,y,rect_w,rect_h,"
               "align_bytes,effective_bytes,elapsed_us,checksum,check_ok");
    return graphics_ops_run(samples, clock_us ? board_clock : NULL, board_emit, &sink);
}
