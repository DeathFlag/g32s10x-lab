/**
 * @file chat_detok.c
 * @brief Token ids -> complete UTF-8, respecting byte-level BPE's bad manners.
 *
 * Design note on the boundary scan
 * ---------------------------------
 * Bytes arrive in token-sized lumps that do not align with characters. We keep
 * a pending buffer of at most a few bytes and, after every append, walk forward
 * only as far as we have a complete sequence. A truncated multi-byte lead stays
 * pending until its continuation arrives, which is what stops a label from
 * briefly showing half a glyph.
 *
 * The emitted text is kept in a separate "out" buffer because callers take it
 * once per UI frame; mixing pending and emitted bytes in one buffer would make
 * the boundary bookkeeping much harder to reason about.
 *
 * CCG:
 * 功能名: token 字节流解码
 * 生效条件: 先 init 选词表，再按序 feed
 * 子功能: 边界累积 / 标点映射 / 溢出强制释放
 * 执行: 见 chat_detok_feed
 * 验证方式: tools/test_detok.c
 * 不适用条件: 编码方向
 */
#include "chat_detok.h"

#include <string.h>

/* Characters with no glyph in the bundled CJK font, remapped to ASCII.
 * Kept here as a second line of defence even though the generated tables
 * already remap them: a vocab regenerated without remap must not regress into
 * blank boxes. */
struct detok_remap {
    unsigned int  cp;
    unsigned char ascii;
};

static const struct detok_remap k_remap[] = {
    { 0xFF1AU, ':' },   /* ： */
    { 0xFF1BU, ';' },   /* ； */
    { 0xFF1FU, '?' },   /* ？ */
};

static const chat_detok_vocab_t *s_vocab;

static void finish_sequence(void);
static void consume_byte(unsigned char b);

/* Bytes waiting for a completing continuation. Never more than 3 in practice. */
static unsigned char s_pending[8];
static uint32_t s_pending_len;

/* Text released and waiting for take(). */
static char s_out[CHAT_DETOK_MAX_PENDING + 8];
static uint32_t s_out_len;

/* Number of UTF-8 continuation bytes still required for the sequence that the
 * pending buffer currently ends with. 0 means nothing is outstanding. */
static uint32_t s_need;

/**
 * @brief How many continuation bytes a lead byte introduces.
 * @return 1..3 for a valid lead, 0 when @p b cannot start a sequence.
 */
static uint32_t lead_need(unsigned char b)
{
    if (b < 0x80U) {
        return 0U;
    }
    if (b >= 0xC2U && b <= 0xDFU) {
        return 1U;
    }
    if ((b & 0xF0U) == 0xE0U) {
        return 2U;
    }
    if (b >= 0xF0U && b <= 0xF4U) {
        return 3U;
    }
    return 0U;      /* a stray continuation byte: not a character start */
}

static void out_reset(void)
{
    s_out_len = 0U;
    s_out[0] = '\0';
}

static void pending_reset(void)
{
    s_pending_len = 0U;
    s_need = 0U;
}

/**
 * @brief Append one byte to the pending buffer and release complete chars.
 *
 * A stray continuation byte with nothing outstanding is dropped rather than
 * emitted: it can only come from a vocabulary entry that is not a character,
 * and passing it through would desynchronise every later boundary decision.
 */
static void consume_byte(unsigned char b)
{
    if (s_pending_len >= sizeof(s_pending)) {
        /* Defensive; with 8 bytes and s_need <= 3 this cannot normally happen. */
        pending_reset();
    }

    if (s_need == 0U) {
        uint32_t need = lead_need(b);

        if (need == 0U) {
            if (b > 0U && b < 0x80U) {
                if (s_out_len < sizeof(s_out) - 1U) {
                    s_out[s_out_len++] = (char)b;
                }
            }
            /* else: stray continuation, drop it */
            return;
        }
        s_pending[0] = b;
        s_pending_len = 1U;
        s_need = need;
        return;
    }

    /* Continuation expected. */
    if ((b & 0xC0U) != 0x80U) {
        /* Broken sequence: drop what we held and start over with this byte. */
        pending_reset();
        consume_byte(b);
        return;
    }

    s_pending[s_pending_len++] = b;
    s_need--;

    if (s_need == 0U) {
        finish_sequence();
    }
}

/**
 * @brief Decode the completed pending sequence into s_out, applying remap.
 */
static void finish_sequence(void)
{
    unsigned int cp = 0U;
    unsigned int i;
    unsigned char mapped = 0U;
    int16_t ascii = -1;

    if (s_pending_len == 0U) {
        return;
    }

    if (s_pending_len == 1U) {
        cp = s_pending[0];
    } else if (s_pending_len == 2U) {
        cp = ((unsigned int)(s_pending[0] & 0x1FU) << 6)
           | (unsigned int)(s_pending[1] & 0x3FU);
    } else if (s_pending_len == 3U) {
        cp = ((unsigned int)(s_pending[0] & 0x0FU) << 12)
           | ((unsigned int)(s_pending[1] & 0x3FU) << 6)
           | (unsigned int)(s_pending[2] & 0x3FU);
    } else {
        cp = ((unsigned int)(s_pending[0] & 0x07U) << 18)
           | ((unsigned int)(s_pending[1] & 0x3FU) << 12)
           | ((unsigned int)(s_pending[2] & 0x3FU) << 6)
           | (unsigned int)(s_pending[3] & 0x3FU);
    }

    if ((s_pending_len == 2U && cp < 0x80U) ||
        (s_pending_len == 3U && cp < 0x800U) ||
        (s_pending_len == 4U && cp < 0x10000U) ||
        (cp >= 0xD800U && cp <= 0xDFFFU) || cp > 0x10FFFFU) {
        pending_reset(); return;
    }

    for (i = 0U; i < (unsigned int)(sizeof(k_remap) / sizeof(k_remap[0])); i++) {
        if (k_remap[i].cp == cp) {
            ascii = (int16_t)k_remap[i].ascii;
            mapped = 1U;
            break;
        }
    }

    if (mapped != 0U) {
        if (s_out_len < sizeof(s_out) - 1U) {
            s_out[s_out_len++] = (char)ascii;
        }
    } else {
        unsigned int j;
        if (s_out_len + s_pending_len < sizeof(s_out) - 1U) {
            for (j = 0U; j < s_pending_len; j++) {
                s_out[s_out_len++] = (char)s_pending[j];
            }
        }
    }

    pending_reset();
}

void chat_detok_init(const chat_detok_vocab_t *vocab)
{
    s_vocab = vocab;
    pending_reset();
    out_reset();
}

uint32_t chat_detok_feed(uint32_t token_id)
{
    unsigned long off;
    unsigned short len;
    uint32_t i;
    uint32_t before = s_out_len;

    if ((s_vocab == NULL) || (token_id >= s_vocab->count)) {
        return 0U;
    }

    off = s_vocab->off[token_id];
    len = s_vocab->len[token_id];

    for (i = 0U; i < (uint32_t)len; i++) {
        consume_byte(s_vocab->bytes[off + i]);
    }

    /*
     * A pending multi-byte character must not stall the display forever. Once
     * enough text has accumulated, emit the pending bytes as-is; a replacement
     * glyph is better than a quietly growing buffer.
     */
    if ((s_pending_len > 0U) && (s_out_len >= CHAT_DETOK_MAX_PENDING)) {
        if (s_out_len < sizeof(s_out) - 1U) {
            s_out[s_out_len++] = '?';
        }
        pending_reset();
    }

    return s_out_len - before;
}

const char *chat_detok_take(void)
{
    /* Snapshot first, then clear. Clearing before the copy read back an empty
     * buffer and made every caller see "" -- the text vanished silently. */
    static char snapshot[CHAT_DETOK_MAX_PENDING + 8];

    if (s_out_len == 0U) {
        return "";
    }
    s_out[s_out_len] = '\0';
    memcpy(snapshot, s_out, s_out_len + 1U);
    s_out_len = 0U;
    s_out[0] = '\0';
    return snapshot;
}

void chat_detok_reset(void)
{
    pending_reset();
    out_reset();
}

uint32_t chat_detok_pending_bytes(void)
{
    return s_pending_len;
}
