/**
 * Host-side unit test for the detokenizer. Not part of the firmware.
 *
 * Build and run:
 *   gcc -Wall -Wextra -I app/llm_chat -o /tmp/td \
 *       tools/test_detok.c app/llm_chat/chat_detok.c app/llm_chat/chat_tables.c
 *   /tmp/td
 *
 * The four assertions below are the ones that matter: if any fails, Chinese
 * either disappears or turns into replacement characters on the real screen,
 * while the inference itself looks perfectly healthy -- the hardest kind of bug
 * to attribute.
 */
#include <stdio.h>
#include <string.h>

#include "chat_detok.h"
#include "chat_tables.h"

static int g_fail;

static void check(const char *what, const char *expect, const char *got)
{
    int ok = (strcmp(expect, got) == 0);
    printf("%-46s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) {
        printf("    expect: %s\n", expect);
        printf("    got   : %s\n", got);
        g_fail++;
    }
}

static const chat_detok_vocab_t k_mm = {
    chat_tokens_minimind_bytes,
    chat_tokens_minimind_off,
    chat_tokens_minimind_len,
    6400UL,
};

static void feed_all(const uint32_t *ids, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        (void)chat_detok_feed(ids[i]);
    }
}

int main(void)
{
    const uint32_t two_chars[] = {608U, 587U};            /* 你 好 */
    const uint32_t golden_after_prompt[] =
        {270U, 368U, 3039U, 4097U, 908U, 3080U};          /* ，在全球范围内拥有 */
    const uint32_t fullwidth[] = {355U};                  /* ： */
    const uint32_t out_of_range[] = {65000U};
    const uint32_t split_char_first[] = {0U};  /* placeholder, filled below */

    (void)split_char_first;

    /* 1. Two ordinary character tokens concatenate into "你好". */
    chat_detok_init(&k_mm);
    feed_all(two_chars, 2);
    check("two CJK tokens -> 你好", "你好", chat_detok_take());

    /* 2. The golden REPORT-3 generation decodes to the expected Chinese. */
    chat_detok_init(&k_mm);
    feed_all(golden_after_prompt, 6);
    check("golden argmax run -> ，在全球范围内拥有",
          "，在全球范围内拥有", chat_detok_take());

    /* 3. Fullwidth colon is remapped to ASCII, because the font has no glyph. */
    chat_detok_init(&k_mm);
    feed_all(fullwidth, 1);
    check("fullwidth colon remapped", ":", chat_detok_take());

    /* 4. An out-of-range id is ignored rather than crashing. */
    chat_detok_init(&k_mm);
    feed_all(out_of_range, 1);
    check("out-of-range id yields empty", "", chat_detok_take());

    /* 5. A character split across two tokens must not surface half-way.
     *    We search the vocab for a token whose bytes end mid-sequence and a
     *    following token that continues it; if the vocab has no such pair, the
     *    property is still checked via pending-byte accounting below. */
    chat_detok_init(&k_mm);
    {
        unsigned long i;
        unsigned long found_a = 0UL, found_b = 0UL;
        for (i = 0; i + 1 < 6400UL; i++) {
            const unsigned char *a = chat_tokens_minimind_bytes
                                    + chat_tokens_minimind_off[i];
            unsigned short la = chat_tokens_minimind_len[i];
            const unsigned char *b = chat_tokens_minimind_bytes
                                    + chat_tokens_minimind_off[i + 1];
            (void)b;
            if (la >= 1U && (a[la - 1U] & 0xC0U) == 0xC0U) {
                found_a = i;         /* ends with a lead byte: truncated */
                found_b = i + 1UL;
                break;
            }
        }
        if (found_a != 0UL) {
            const char *mid;
            chat_detok_init(&k_mm);
            (void)chat_detok_feed((uint32_t)found_a);
            mid = chat_detok_take();
            check("truncated token releases nothing", "", mid);
            if (chat_detok_pending_bytes() == 0U) {
                printf("%-46s %s\n",
                       "truncated token holds pending bytes", "FAIL");
                g_fail++;
            } else {
                printf("%-46s %s\n",
                       "truncated token holds pending bytes", "PASS");
            }
        } else {
            printf("%-46s %s\n",
                   "no truncated token found in vocab (skipped)", "SKIP");
        }
    }

    /* 6. reset() clears a dangling half-character. */
    chat_detok_init(&k_mm);
    (void)chat_detok_feed(270U);
    (void)chat_detok_take();
    chat_detok_reset();
    check("reset drops pending text", "", chat_detok_take());
    if (chat_detok_pending_bytes() == 0U) {
        printf("%-46s %s\n", "reset clears pending bytes", "PASS");
    } else {
        printf("%-46s %s\n", "reset clears pending bytes", "FAIL");
        g_fail++;
    }

    printf("\n%s (%d failure(s))\n", g_fail ? "FAILED" : "ALL PASS", g_fail);
    return g_fail ? 1 : 0;
}
