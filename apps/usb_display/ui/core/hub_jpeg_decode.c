#include "hub_jpeg_decode.h"
#include "hub_draw.h"
#include <string.h>

enum { HUB_JPG_W = 480, HUB_JPG_H = 854 };

static inline uint16_t yuv_to_rgb565(int y, int u, int v)
{
    int y256 = y * 256;
    int r = (y256 + 359 * v + 128) >> 8;
    int g = (y256 - 88 * u - 183 * v + 128) >> 8;
    int b = (y256 + 454 * u + 128) >> 8;
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

#if defined(__riscv) && defined(HUB_MUSIC_JPEGD)
#include "im_cache.h"
#include "im_jpegd.h"

bool hub_jpeg_decode_480x854_rgb565(const uint8_t *jpeg, uint32_t size, uint16_t *dst_rgb565)
{
    if (!jpeg || !size || !dst_rgb565) return false;
    enum { Y_BYTES = HUB_JPG_W * 864U, NV12_BYTES = Y_BYTES * 3U / 2U };
    uint8_t *nv12 = (uint8_t *)sys_cache_aligned_malloc(NV12_BYTES);
    if (!nv12) return false;

    error_code_t ret = im_jpegd_init(0U);
    bool owns = (ret == IM_OK);
    if (ret == IM_OK || ret == IM_ERR_BUSY) {
        im_jpegd_job_t job;
        im_jpegd_job_struct_init(&job);
        job.out_format = HAL_JPEGD_PIX_FMT_NV12;
        im_jpegd_frame_t frame = {
            .jpeg_addr = jpeg,
            .jpeg_size = size,
            .dst_y_addr = nv12,
            .dst_buf_size = NV12_BYTES,
        };
        ret = im_jpegd_decode(&job, &frame);
        if (ret == IM_OK &&
            (frame.width != HUB_JPG_W || frame.height != HUB_JPG_H || frame.output_size != NV12_BYTES)) {
            ret = IM_ERR_INVALID_PARAM;
        }
    }
    if (owns) (void)im_jpegd_deinit();

    if (ret == IM_OK) {
        for (unsigned y = 0; y < HUB_JPG_H; y += 2U) {
            const uint8_t *a = nv12 + y * HUB_JPG_W;
            const uint8_t *b = a + HUB_JPG_W;
            const uint8_t *uv = nv12 + Y_BYTES + (y / 2U) * HUB_JPG_W;
            uint16_t *out = dst_rgb565 + y * HUB_JPG_W;
            uint16_t *next = out + HUB_JPG_W;
            for (unsigned x = 0; x < HUB_JPG_W; x += 2U) {
                int u = (int)uv[x] - 128;
                int v = (int)uv[x + 1U] - 128;
                out[x] = yuv_to_rgb565(a[x], u, v);
                out[x + 1U] = yuv_to_rgb565(a[x + 1U], u, v);
                next[x] = yuv_to_rgb565(b[x], u, v);
                next[x + 1U] = yuv_to_rgb565(b[x + 1U], u, v);
            }
        }
    }
    sys_cache_free(nv12);
    return ret == IM_OK;
}

#else
/* Self-contained Baseline 4:2:0 JPEG decoder for host tests & non-JPEGD builds.
 * Supports SOF0, 8-bit 3-component YCbCr 4:2:0 (2x2 Y, 1x1 Cb, 1x1 Cr). */
#include <stdlib.h>

typedef struct {
    uint8_t bits[16];
    uint8_t vals[256];
    int32_t maxcode[17];
    int32_t valoffset[17];
    uint8_t fast_sym[256];
    uint8_t fast_len[256];
} huff_t;

typedef struct {
    const uint8_t *data;
    uint32_t size, pos;
    uint32_t bitbuf;
    int bitcnt;
    uint16_t qtab[4][64];
    huff_t dc[2], ac[2];
    uint8_t comp_id[3], comp_qt[3], comp_dc[3], comp_ac[3];
    uint16_t restart_interval;
} jdec_t;

static const uint8_t zz[64] = {
     0, 1, 8,16, 9, 2, 3,10,17,24,32,25,18,11, 4, 5,
    12,19,26,33,40,48,41,34,27,20,13, 6, 7,14,21,28,
    35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,
    58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63
};

static void build_huff(huff_t *h)
{
    memset(h->fast_len, 0, sizeof(h->fast_len));
    int code = 0, k = 0;
    for (int l = 1; l <= 16; l++) {
        int n = h->bits[l - 1];
        h->valoffset[l] = k - code;
        for (int i = 0; i < n; i++, k++, code++) {
            if (l <= 8) {
                int shift = 8 - l;
                int base = code << shift;
                int count = 1 << shift;
                for (int j = 0; j < count; j++) {
                    h->fast_sym[base + j] = h->vals[k];
                    h->fast_len[base + j] = (uint8_t)l;
                }
            }
        }
        h->maxcode[l] = n ? (code - 1) : -1;
        code <<= 1;
    }
}

static inline void fill_bits(jdec_t *j)
{
    while (j->bitcnt <= 24) {
        uint8_t b = 0;
        if (j->pos < j->size) {
            b = j->data[j->pos++];
            if (b == 0xFF) {
                if (j->pos < j->size && j->data[j->pos] == 0x00) {
                    j->pos++;
                } else {
                    if (j->pos > 0) j->pos--;
                    b = 0;
                }
            }
        }
        j->bitbuf |= (uint32_t)b << (24 - j->bitcnt);
        j->bitcnt += 8;
    }
}

static inline int get_bits(jdec_t *j, int n)
{
    if (n == 0) return 0;
    if (j->bitcnt < n) fill_bits(j);
    int v = (int)(j->bitbuf >> (32 - n));
    j->bitbuf <<= n;
    j->bitcnt -= n;
    return v;
}

static inline int extend_sign(int v, int n)
{
    if (n == 0) return 0;
    int vt = 1 << (n - 1);
    return v < vt ? v - (1 << n) + 1 : v;
}

static int decode_huff(jdec_t *j, const huff_t *h)
{
    if (j->bitcnt < 16) fill_bits(j);
    unsigned idx = j->bitbuf >> 24;
    unsigned fl = h->fast_len[idx];
    if (fl) {
        j->bitbuf <<= fl;
        j->bitcnt -= (int)fl;
        return h->fast_sym[idx];
    }
    int code = 0;
    for (int l = 1; l <= 16; l++) {
        code = (code << 1) | get_bits(j, 1);
        if (code <= h->maxcode[l]) {
            return h->vals[code + h->valoffset[l]];
        }
    }
    return -1;
}

static bool decode_block(jdec_t *j, int16_t out[64], const uint16_t q[64],
                         const huff_t *dc, const huff_t *ac, int *pred)
{
    memset(out, 0, 64 * sizeof(int16_t));
    int s = decode_huff(j, dc);
    if (s < 0 || s > 15) return false;
    int diff = extend_sign(get_bits(j, s), s);
    *pred += diff;
    out[0] = (int16_t)(*pred * (int)q[0]);

    for (int k = 1; k < 64; ) {
        int rs = decode_huff(j, ac);
        if (rs < 0) return false;
        if (rs == 0) break;
        int run = rs >> 4, sz = rs & 15;
        if (rs == 0xF0) { k += 16; continue; }
        k += run;
        if (k >= 64) return false;
        int val = extend_sign(get_bits(j, sz), sz);
        out[zz[k]] = (int16_t)(val * (int)q[k]);
        k++;
    }
    return true;
}

static inline uint8_t clamp8(int v)
{
    return v < 0 ? 0 : (v > 255 ? 255 : (uint8_t)v);
}

/* Loeffler integer 1D/2D IDCT (standard libjpeg precision). */
static void idct_8x8(const int16_t in[64], uint8_t out[64])
{
    int tmp[64];
    for (int i = 0; i < 8; i++) {
        int s0 = in[i + 0], s1 = in[i + 8], s2 = in[i + 16], s3 = in[i + 24];
        int s4 = in[i + 32], s5 = in[i + 40], s6 = in[i + 48], s7 = in[i + 56];
        if ((s1 | s2 | s3 | s4 | s5 | s6 | s7) == 0) {
            int dc = s0 * 4;
            for (int r = 0; r < 8; r++) tmp[r * 8 + i] = dc;
            continue;
        }
        int p2 = s2, p3 = s6;
        int p1 = (p2 + p3) * 2217;
        int t2 = p1 + p3 * -7567;
        int t3 = p1 + p2 * 3135;
        int t0 = (s0 + s4) * 4096;
        int t1 = (s0 - s4) * 4096;
        int x0 = t0 + t3 + 512, x3 = t0 - t3 + 512;
        int x1 = t1 + t2 + 512, x2 = t1 - t2 + 512;

        t0 = s7; t1 = s5; t2 = s3; t3 = s1;
        p1 = t0 + t3; p2 = t1 + t2; p3 = t0 + t2; int p4 = t1 + t3;
        int p5 = (p3 + p4) * 4816;
        t0 *= 1223; t1 *= 8410; t2 *= 12586; t3 *= 6149;
        p1 *= -3685; p2 *= -10497; p3 *= -8034; p4 *= -1597;
        p3 += p5; p4 += p5;
        t0 += p1 + p3; t1 += p2 + p4; t2 += p2 + p3; t3 += p1 + p4;

        tmp[0 * 8 + i] = (x0 + t3) >> 10; tmp[7 * 8 + i] = (x0 - t3) >> 10;
        tmp[1 * 8 + i] = (x1 + t2) >> 10; tmp[6 * 8 + i] = (x1 - t2) >> 10;
        tmp[2 * 8 + i] = (x2 + t1) >> 10; tmp[5 * 8 + i] = (x2 - t1) >> 10;
        tmp[3 * 8 + i] = (x3 + t0) >> 10; tmp[4 * 8 + i] = (x3 - t0) >> 10;
    }
    for (int r = 0; r < 8; r++) {
        const int *row = tmp + r * 8;
        uint8_t *dst = out + r * 8;
        int p2 = row[2], p3 = row[6];
        int p1 = (p2 + p3) * 2217;
        int t2 = p1 + p3 * -7567;
        int t3 = p1 + p2 * 3135;
        int t0 = (row[0] + row[4]) * 4096;
        int t1 = (row[0] - row[4]) * 4096;
        int x0 = t0 + t3 + 65536 + (128 << 17);
        int x3 = t0 - t3 + 65536 + (128 << 17);
        int x1 = t1 + t2 + 65536 + (128 << 17);
        int x2 = t1 - t2 + 65536 + (128 << 17);

        t0 = row[7]; t1 = row[5]; t2 = row[3]; t3 = row[1];
        p1 = t0 + t3; p2 = t1 + t2; p3 = t0 + t2; int p4 = t1 + t3;
        int p5 = (p3 + p4) * 4816;
        t0 *= 1223; t1 *= 8410; t2 *= 12586; t3 *= 6149;
        p1 *= -3685; p2 *= -10497; p3 *= -8034; p4 *= -1597;
        p3 += p5; p4 += p5;
        t0 += p1 + p3; t1 += p2 + p4; t2 += p2 + p3; t3 += p1 + p4;

        dst[0] = clamp8((x0 + t3) >> 17); dst[7] = clamp8((x0 - t3) >> 17);
        dst[1] = clamp8((x1 + t2) >> 17); dst[6] = clamp8((x1 - t2) >> 17);
        dst[2] = clamp8((x2 + t1) >> 17); dst[5] = clamp8((x2 - t1) >> 17);
        dst[3] = clamp8((x3 + t0) >> 17); dst[4] = clamp8((x3 - t0) >> 17);
    }
}

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }

bool hub_jpeg_decode_480x854_rgb565(const uint8_t *jpeg, uint32_t size, uint16_t *dst_rgb565)
{
    if (!jpeg || size < 16 || jpeg[0] != 0xFF || jpeg[1] != 0xD8 || !dst_rgb565) return false;
    jdec_t *j = (jdec_t *)calloc(1, sizeof(*j));
    if (!j) return false;
    j->data = jpeg;
    j->size = size;
    j->pos = 2;

    bool got_sof = false, ok = false;
    while (j->pos + 4 <= size) {
        if (jpeg[j->pos++] != 0xFF) goto done;
        while (j->pos < size && jpeg[j->pos] == 0xFF) j->pos++;
        if (j->pos >= size) goto done;
        uint8_t marker = jpeg[j->pos++];
        if (marker == 0xD9) break;
        if (j->pos + 2 > size) goto done;
        uint16_t len = rd16(jpeg + j->pos);
        if (len < 2 || j->pos + len > size) goto done;
        const uint8_t *seg = jpeg + j->pos + 2;
        uint32_t seg_end = j->pos + len;

        if (marker == 0xDB) { /* DQT */
            const uint8_t *p = seg, *end = jpeg + seg_end;
            while (p < end) {
                uint8_t info = *p++;
                int prec = info >> 4, id = info & 15;
                if (id > 3 || prec != 0 || p + 64 > end) goto done;
                for (int i = 0; i < 64; i++) j->qtab[id][i] = p[i];
                p += 64;
            }
        } else if (marker == 0xC4) { /* DHT */
            const uint8_t *p = seg, *end = jpeg + seg_end;
            while (p < end) {
                if (p + 17 > end) goto done;
                uint8_t tc_th = *p++;
                int tc = tc_th >> 4, th = tc_th & 15;
                if (tc > 1 || th > 1) goto done;
                huff_t *h = tc ? &j->ac[th] : &j->dc[th];
                int sum = 0;
                for (int i = 0; i < 16; i++) { h->bits[i] = p[i]; sum += p[i]; }
                p += 16;
                if (sum > 256 || p + sum > end) goto done;
                memcpy(h->vals, p, (size_t)sum);
                p += sum;
                build_huff(h);
            }
        } else if (marker == 0xDD) { /* DRI */
            if (len != 4) goto done;
            j->restart_interval = rd16(seg);
        } else if (marker == 0xC0) { /* SOF0 */
            if (len != 17 || seg[0] != 8 || rd16(seg + 1) != HUB_JPG_H ||
                rd16(seg + 3) != HUB_JPG_W || seg[5] != 3) goto done;
            for (int c = 0; c < 3; c++) {
                j->comp_id[c] = seg[6 + c * 3];
                uint8_t hv = seg[7 + c * 3];
                if ((c == 0 && hv != 0x22) || (c > 0 && hv != 0x11)) goto done;
                j->comp_qt[c] = seg[8 + c * 3] & 3U;
            }
            got_sof = true;
        } else if (marker == 0xDA) { /* SOS */
            if (!got_sof || len != 12 || seg[0] != 3) goto done;
            for (int c = 0; c < 3; c++) {
                uint8_t id = seg[1 + c * 2], td_ta = seg[2 + c * 2];
                int idx = (id == j->comp_id[0]) ? 0 : (id == j->comp_id[1]) ? 1 : 2;
                j->comp_dc[idx] = (td_ta >> 4) & 1U;
                j->comp_ac[idx] = td_ta & 1U;
            }
            j->pos = seg_end;
            int pred[3] = {0, 0, 0};
            int mcu_w = (HUB_JPG_W + 15) / 16, mcu_h = (HUB_JPG_H + 15) / 16;
            int mcu_count = 0;
            for (int my = 0; my < mcu_h; my++) {
                for (int mx = 0; mx < mcu_w; mx++) {
                    if (j->restart_interval && mcu_count && (mcu_count % j->restart_interval) == 0) {
                        j->bitbuf = 0; j->bitcnt = 0;
                        pred[0] = pred[1] = pred[2] = 0;
                        if (j->pos + 2 <= size && jpeg[j->pos] == 0xFF &&
                            jpeg[j->pos + 1] >= 0xD0 && jpeg[j->pos + 1] <= 0xD7) {
                            j->pos += 2;
                        }
                    }
                    int16_t coeff[64];
                    uint8_t yblk[4][64], cb[64], cr[64];
                    for (int b = 0; b < 4; b++) {
                        if (!decode_block(j, coeff, j->qtab[j->comp_qt[0]],
                                          &j->dc[j->comp_dc[0]], &j->ac[j->comp_ac[0]], &pred[0])) goto done;
                        idct_8x8(coeff, yblk[b]);
                    }
                    if (!decode_block(j, coeff, j->qtab[j->comp_qt[1]],
                                      &j->dc[j->comp_dc[1]], &j->ac[j->comp_ac[1]], &pred[1])) goto done;
                    idct_8x8(coeff, cb);
                    if (!decode_block(j, coeff, j->qtab[j->comp_qt[2]],
                                      &j->dc[j->comp_dc[2]], &j->ac[j->comp_ac[2]], &pred[2])) goto done;
                    idct_8x8(coeff, cr);

                    int base_x = mx * 16, base_y = my * 16;
                    for (int py = 0; py < 16; py++) {
                        int dy = base_y + py;
                        if (dy >= HUB_JPG_H) break;
                        uint16_t *row = dst_rgb565 + dy * HUB_JPG_W + base_x;
                        int by = py >> 3, sy = py & 7, cy = py >> 1;
                        for (int px = 0; px < 16; px++) {
                            int dx = base_x + px;
                            if (dx >= HUB_JPG_W) break;
                            int bx = px >> 3, sx = px & 7, cx = px >> 1;
                            int yv = yblk[by * 2 + bx][sy * 8 + sx];
                            int u = (int)cb[cy * 8 + cx] - 128;
                            int v = (int)cr[cy * 8 + cx] - 128;
                            row[px] = yuv_to_rgb565(yv, u, v);
                        }
                    }
                    mcu_count++;
                }
            }
            ok = true;
            goto done;
        }
        j->pos = seg_end;
    }
done:
    free(j);
    return ok;
}
#endif
