/* Flat v1 (Q4_0, 2048 alignment) / v2 (native quant, 64 alignment) validation. */
#ifndef FLAT_MODEL_H
#define FLAT_MODEL_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "flat_quant.h"

#define FLAT_DESC_BYTES 56U
static inline uint32_t flat_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static inline uint64_t flat_offset(const uint8_t *d)
{
    return flat_u32(d + 38) | (uint64_t)flat_u32(d + 42) << 32;
}
static inline uint64_t flat_bytes(const uint8_t *d)
{
    return fq_bytes(d[24],flat_u32(d + 46));
}
static inline int flat_shape(const uint8_t *h, const char *name,
                              uint8_t type, uint32_t x, uint32_t y)
{
    uint32_t i, n = flat_u32(h + 8);
    for (i = 0; i < n; ++i) {
        const uint8_t *d = h + 64 + i * FLAT_DESC_BYTES;
        if (strncmp((const char *)d, name, 24) == 0)
            return (type==255 ? d[24]!=0 && fq_block(d[24])!=0 : d[24]==type) && d[25] == (y ? 2 : 1) &&
                   flat_u32(d + 26) == x && flat_u32(d + 30) == y;
    }
    return 0;
}
/* file_bytes=0 validates a header before streaming; nonzero also bounds data. */
static inline int flat_validate(const uint8_t *h, uint32_t header_bytes,
                                 uint32_t max_tensors, uint32_t file_bytes,
                                 uint32_t *span)
{
    uint32_t n, layers, dim, ff, heads, kvheads, vocab, hd, i, j;
    uint64_t end;
    float rope, eps;
    if (!h || header_bytes < 64 || flat_u32(h) != 0x31424733U ||
        (flat_u32(h + 4) != 1U && flat_u32(h + 4) != 2U)) return -1;
    n = flat_u32(h + 8);
    if (!n || n > max_tensors || n > (header_bytes - 64) / FLAT_DESC_BYTES)
        return -1;
    layers = flat_u32(h + 16); dim = flat_u32(h + 20);
    ff = flat_u32(h + 24); heads = flat_u32(h + 28);
    kvheads = flat_u32(h + 32); vocab = flat_u32(h + 36);
    hd = flat_u32(h + 40);
    memcpy(&rope, h + 48, 4); memcpy(&eps, h + 52, 4);
    if (!layers || layers > (max_tensors - 2) / 9 || n != layers * 9 + 2 ||
        !dim || !ff || !heads || !kvheads || !vocab || !hd || hd % 2 ||
        heads % kvheads || (uint64_t)heads * hd != dim ||
        dim % 32 || ff % 32 || !isfinite(rope) || rope <= 0 ||
        !isfinite(eps) || eps <= 0) return -1;
    end = 64U + n * FLAT_DESC_BYTES;
    for (i = 0; i < n; ++i) {
        const uint8_t *d = h + 64 + i * FLAT_DESC_BYTES;
        uint32_t x = flat_u32(d + 26), y = flat_u32(d + 30);
        uint64_t off = flat_offset(d), bytes = flat_bytes(d);
        if (!d[0] || !fq_block(d[24]) || (flat_u32(h+4)==1 && d[24]!=0 && d[24]!=2) ||
            (d[25] != 1 && d[25] != 2) || !x ||
            (d[25] == 1 ? y != 0 : y == 0) || flat_u32(d + 34) != 0 ||
            (uint64_t)x * (d[25] == 2 ? y : 1) != flat_u32(d + 46) ||
            x % fq_block(d[24]) || !bytes || bytes > UINT32_MAX ||
            off < 64U + n * FLAT_DESC_BYTES || off % (flat_u32(h+4)==2 ? 64U : 2048U) ||
            off > UINT32_MAX - bytes ||
            (file_bytes && off + bytes > file_bytes)) return -1;
        for (j = 0; j < i; ++j) {
            const uint8_t *prev = h + 64 + j * FLAT_DESC_BYTES;
            uint64_t a = flat_offset(prev), b = a + flat_bytes(prev);
            if (strncmp((const char *)d, (const char *)prev, 24) == 0 ||
                (off < b && a < off + bytes)) return -1;
        }
        if (off + bytes > end) end = off + bytes;
    }
    if (!flat_shape(h, "token_embd.weight", 255, dim, vocab) ||
        !flat_shape(h, "output_norm.weight", 0, dim, 0)) return -1;
    for (i = 0; i < layers; ++i) {
        static const char *const suffix[] = {
            "attn_norm.weight", "attn_q.weight", "attn_k.weight",
            "attn_v.weight", "attn_output.weight", "ffn_norm.weight",
            "ffn_gate.weight", "ffn_up.weight", "ffn_down.weight"};
        uint32_t xs[] = {dim, dim, dim, dim, dim, dim, dim, dim, ff};
        uint32_t ys[] = {0, dim, kvheads * hd, kvheads * hd, dim, 0, ff, ff, dim};
        for (j = 0; j < 9; ++j) {
            char name[48];
            snprintf(name, sizeof(name), "blk.%u.%s", (unsigned)i, suffix[j]);
            if (!flat_shape(h, name, ys[j] ? 255 : 0, xs[j], ys[j])) return -1;
        }
    }
    if (span) *span = (uint32_t)end;
    return 0;
}
#endif
