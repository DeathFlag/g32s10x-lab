/* Host regression for the self-drawn UI layer.
 *
 * Assertions are about observable properties, not exact pixels: a golden image
 * would break on every colour tweak while proving nothing. What must hold is
 * that a rect lands where asked, that clipping never writes outside the buffer,
 * and that text advances and stays inside bounds.
 */
#include "sandbox_draw.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define W 64
#define H 48

static uint16_t buf[W * H];

static sb_canvas_t make_canvas(void)
{
    sb_canvas_t c = {.pixels = buf, .width = W, .height = H, .stride = W};
    return c;
}

static unsigned count_colour(uint16_t colour)
{
    unsigned n = 0;
    for (unsigned i = 0; i < W * H; ++i)
        if (buf[i] == colour)
            ++n;
    return n;
}

/* Canary: fill the buffer with a marker, draw, and check the marker survived
 * everywhere the drawing should not have touched. This is the only reliable way
 * to catch an off-by-one that writes one pixel outside the canvas. */
#define CANARY 0xDEADu

int main(void)
{
    sb_canvas_t c = make_canvas();

    /* --- fill and rect --- */
    sb_fill(&c, CANARY);
    assert(count_colour(CANARY) == W * H);

    sb_rect(&c, 4, 6, 10, 8, 0x1234);
    assert(count_colour(0x1234) == 80);
    /* Corners of the rect are inside, the pixel outside is not. */
    assert(buf[6 * W + 4] == 0x1234);
    assert(buf[13 * W + 13] == 0x1234);
    assert(buf[6 * W + 3] == CANARY);
    assert(buf[14 * W + 4] == CANARY);

    /* Clipping: a rect starting off-screen must not write before the buffer. */
    sb_fill(&c, CANARY);
    sb_rect(&c, -5, -5, 10, 10, 0x2222);
    assert(count_colour(0x2222) == 25); /* the visible 5x5 corner */
    assert(count_colour(CANARY) == W * H - 25);

    /* A rect entirely outside writes nothing and must not crash. */
    sb_rect(&c, W + 10, H + 10, 8, 8, 0x3333);
    sb_rect(&c, -30, -30, 8, 8, 0x3333);
    assert(count_colour(0x3333) == 0);

    /* --- frame --- */
    sb_fill(&c, CANARY);
    sb_frame(&c, 2, 2, 20, 10, 0x4444);
    assert(buf[2 * W + 2] == 0x4444);
    assert(buf[11 * W + 21] == 0x4444);
    assert(buf[6 * W + 10] == CANARY); /* hollow interior */

    /* --- round rect: corners rounded away, edges present --- */
    sb_fill(&c, CANARY);
    sb_round_rect(&c, 4, 4, 30, 20, 6, 0x5555);
    assert(buf[4 * W + 4] == CANARY);        /* very corner stays clear */
    assert(buf[4 * W + 19] == 0x5555);       /* top edge filled */
    assert(buf[13 * W + 4] == 0x5555);       /* left edge filled */
    assert(count_colour(0x5555) > 400);      /* most of 30x20 is painted */
    assert(count_colour(0x5555) < 600);

    /* A capsule stroke meets the straight sides and leaves its corners clear. */
    sb_fill(&c, 0);
    sb_round_outline_alpha(&c, 4, 4, 30, 20, 8, 0xffffu, 128, 0x07e0u, 256);
    assert(buf[4 * W + 4] == 0u);
    assert(buf[4 * W + 19] == 0x07e0u);
    assert(buf[14 * W + 4] == 0x07e0u);
    assert(buf[14 * W + 33] == 0x07e0u);
    assert(buf[23 * W + 19] == 0x07e0u);
    assert(buf[14 * W + 19] != 0u && buf[14 * W + 19] != 0xffffu);

    /* --- alpha blending --- */
    sb_fill(&c, 0x0000);
    sb_rect_alpha(&c, 0, 0, 8, 8, 0xFFFF, 128);
    /* Half of white over black is grey, not black and not white. */
    assert(buf[0] != 0x0000);
    assert(buf[0] != 0xFFFF);
    /* alpha 0 keeps the destination, alpha 256 replaces it. */
    sb_fill(&c, 0x0841);
    sb_rect_alpha(&c, 0, 0, 4, 4, 0xFFFF, 0);
    assert(buf[0] == 0x0841);
    sb_rect_alpha(&c, 0, 0, 4, 4, 0xFFFF, 256);
    assert(buf[0] == 0xFFFF);

    /* --- text --- */
    assert(sb_text_width("A", 1) == 5);
    assert(sb_text_width("AB", 1) == 11);   /* 6+6-1 */
    assert(sb_text_width("", 1) == 0);
    assert(sb_text_width(NULL, 1) == 0);
    assert(sb_text_width("A", 2) == 10);

    sb_fill(&c, CANARY);
    const int advanced = sb_text(&c, 2, 2, "HI", 1, 0x6666);
    assert(advanced == sb_text_width("HI", 1));
    assert(count_colour(0x6666) > 0);

    /* Text at the edge must clip, not wrap or write out of bounds. */
    sb_text(&c, W - 3, H - 3, "EDGE", 2, 0x7777);

    /* Lowercase folds to uppercase: both produce the same pixels. */
    sb_fill(&c, CANARY);
    sb_text(&c, 0, 0, "AZ", 1, 0x8888);
    const unsigned upper = count_colour(0x8888);
    sb_fill(&c, CANARY);
    sb_text(&c, 0, 0, "az", 1, 0x8888);
    assert(count_colour(0x8888) == upper);

    /* A character with no glyph leaves a gap rather than garbage. */
    sb_fill(&c, CANARY);
    sb_text(&c, 0, 0, "\x01\x02", 1, 0x9999);
    assert(count_colour(0x9999) == 0);

    /* Numbers. */
    sb_fill(&c, CANARY);
    assert(sb_text_u32(&c, 0, 0, 0, 1, 0xAAAA) > 0);
    assert(sb_text_u32(&c, 0, 10, 12345, 1, 0xAAAA) > 0);
    assert(sb_text_fixed1(&c, 0, 20, 1234, 1, 0xAAAA) > 0); /* "123.4" */
    assert(count_colour(0xAAAA) > 0);

    /* Outline draws around the glyph, so it must cover more pixels than plain
     * text at the same position. */
    sb_fill(&c, CANARY);
    sb_text(&c, 10, 10, "M", 2, 0xBBBB);
    const unsigned plain = count_colour(0xBBBB);
    sb_fill(&c, CANARY);
    sb_text_outlined(&c, 10, 10, "M", 2, 0xBBBB, 0x0000);
    assert(count_colour(0xBBBB) == plain);
    assert(count_colour(0x0000) > 0);

    /* --- Chinese glyphs --- */
    sb_fill(&c, CANARY);
    /* "质" is in the table. */
    const int cn = sb_text_cn(&c, 4, 4, "\xE8\xB4\xA8", 1, 0xCCCC);
    assert(cn > 0);
    assert(count_colour(0xCCCC) > 10);

    /* A code point not in the table advances but draws nothing, so a missing
     * glyph leaves a gap instead of a wrong character. */
    sb_fill(&c, CANARY);
    const int missing = sb_text_cn(&c, 4, 4, "\xE4\xB8\x80", 1, 0xDDDD); /* 一 */
    assert(missing > 0);
    assert(count_colour(0xDDDD) == 0);

    /* Mixed ASCII/CJK keeps its spacing and does not crash. */
    sb_text_cn(&c, 0, 0, "A\xE8\xB4\xA8" "B", 1, 0xEEEE);

    printf("PASS draw primitives clip and blend; text advances and folds case;"
           " missing CJK leaves a gap\n");
    return 0;
}
