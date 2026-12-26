#ifndef NPD_FONT_H
#define NPD_FONT_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 5 size tiers: 0=14px, 1=18px, 2=22px, 3=30px, 4=44px */
#define NPD_FONT_TIERS 5
typedef struct {
    uint32_t cp;        /* Unicode codepoint */
    uint16_t w, h;      /* bitmap dimensions in pixels */
    int16_t  xoff, yoff;/* offset from pen origin (top-left of line box) to bitmap top-left */
    uint16_t adv;       /* advance width in pixels */
    uint32_t data_off;  /* bit offset into npd_font_bits (1 bit per pixel, row-major, MSB-first, 1=ink) */
} npd_glyph_t;
typedef struct {
    const npd_glyph_t *glyphs;  /* sorted by cp ascending */
    uint16_t count;
    int16_t  line_h;            /* line height */
    int16_t  ascent;            /* baseline y from top of line box */
} npd_font_tier_t;
extern const npd_font_tier_t npd_font_tiers[NPD_FONT_TIERS];
int npd_font_tier_for_size(int px);         /* map arbitrary px to nearest tier 0..4 */
uint16_t npd_font_measure(int tier, const char *utf8);       /* pixel width */
uint16_t npd_font_measure_n(int tier, const char *utf8, int nbytes);
const npd_glyph_t *npd_font_find(int tier, uint32_t cp);     /* binary search; NULL if missing */
/* decode next UTF-8 codepoint from s, advancing *pos; returns 0 at end */
uint32_t npd_utf8_next(const char *s, int *pos);
/* number of UTF-8 codepoints with no glyph in `tier` */
int npd_font_missing_count(int tier, const char *utf8);
/* first missing codepoint (0 if none) */
uint32_t npd_font_first_missing(int tier, const char *utf8);
/* Extension used by the renderer: read one bit from the single concatenated
 * 1-bit bitmap. bit_index = glyph->data_off + y*w + x; row-major, MSB-first. */
uint8_t npd_font_bits_get(uint32_t bit_index);
#ifdef __cplusplus
}
#endif
#endif
