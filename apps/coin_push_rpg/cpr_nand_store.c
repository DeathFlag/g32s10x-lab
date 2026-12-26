/* G32S107 SFC NAND. data = [0x77e0000,0x7f60000), blocks 959..1018.
 * Reserve 1009..1013 exclusively for CPR. NPD owns 1014..1018.
 * All media operations are in this file, never under the game/queue mutex. */
#include "cpr_nand_store.h"
#include "cpr_game.h"

#include "board_sfc.h"
#include "im_error.h"
#include "im_log.h"
#include "im_sfc_device.h"
#include "im_sfc_nand.h"
#include "os/os.h"
#include <string.h>

enum { FIRST = 1009, LAST = 1013, PAGE = 2048, PAGES = 64, FRAME = 2 * PAGE };
#define MAGIC 0x31525043U /* CPR1, little endian */
_Static_assert(FIRST * PAGE * PAGES >= 0x77e0000U &&
               (LAST + 1) * PAGE * PAGES <= 0x7f60000U && LAST < 1014,
               "CPR blocks outside reserved data range");

typedef struct {
    uint32_t magic, version, seq, length, crc, header_crc;
} Header;
typedef struct {
    Header h;
    uint8_t payload[FRAME - sizeof(Header)];
} Record;
_Static_assert(sizeof(Header) == 24 && sizeof(Record) == FRAME &&
               CPR_SAVE_BYTES <= FRAME - sizeof(Header), "unexpected NAND layout");

static im_sfc_nand_t *nand;
static DEFINE_MUTEX(lock);
static cpr_nand_store_info_t state;
static bool pending, writing;
/* Each buffer has a single owner. The worker takes ownership of a copy
 * before issuing any SFC command. The game may coalesce further snapshots. */
static Record slots[2] __attribute__((aligned(64)));
static Record io __attribute__((aligned(64)));
static uint8_t snapshot[CPR_SAVE_BYTES], queued[CPR_SAVE_BYTES];
static uint32_t queued_length;

uint32_t cpr_nand_crc32(const uint8_t *data, uint32_t size)
{
    uint32_t c = ~0U;
    while (size--) {
        c ^= *data++;
        for (unsigned i = 0; i < 8; ++i)
            c = (c >> 1) ^ ((0U - (c & 1U)) & 0xedb88320U);
    }
    return ~c;
}

static uint32_t header_crc(const Header *h)
{
    return cpr_nand_crc32((const uint8_t *)h, offsetof(Header, header_crc));
}

/* The outer NAND journal is still CPR1/version 1. Its payload has its own
 * little-endian version and CRC. Reject portrait saves before ranking seq:
 * v1 and v2 use the same 3228 bytes and can both have valid outer CRCs.
 * Zero-length journal entries remain authoritative reset markers. */
static bool valid(const Record *r)
{
    const Header *h = &r->h;
    const uint8_t *p = r->payload;
    return h->magic == MAGIC && h->version == 1 &&
           (h->length == 0 || (h->length == CPR_SAVE_BYTES && !memcmp(p, "CPR1", 4) &&
            (p[4] | (p[5] << 8)) == CPR_SAVE_VERSION && (p[6] | (p[7] << 8)) == CPR_SAVE_BYTES)) &&
           h->header_crc == header_crc(h) &&
           h->crc == cpr_nand_crc32(r->payload, h->length);
}

static bool good(uint32_t block)
{
    bool bad = true;
    return block >= FIRST && block <= LAST &&
           im_sfc_nand_is_bad_block(nand, block, &bad) == IM_OK && !bad;
}

static bool read_record(uint32_t block)
{
    uint8_t *bytes = (uint8_t *)&io;
    for (unsigned page = 0; page < FRAME / PAGE; ++page)
        if (im_sfc_nand_read(nand, block, page, 0U, bytes + page * PAGE, PAGE, 0U) != IM_OK)
            return false;
    return true;
}

static bool erased(const uint8_t *p, unsigned n)
{
    while (n--)
        if (*p++ != 0xff)
            return false;
    return true;
}

/* Do not adopt a foreign block just because its first two pages are blank. */
static bool unused_block(uint32_t block)
{
    if (!erased((uint8_t *)&io, FRAME))
        return false;
    for (unsigned p = FRAME / PAGE; p < PAGES; ++p)
        if (im_sfc_nand_read(nand, block, p, 0U, (uint8_t *)&io, PAGE, 0U) != IM_OK ||
            !erased((uint8_t *)&io, PAGE))
            return false;
    return true;
}

static bool newer(uint32_t a, uint32_t b)
{
    return a != b && (a - b) < 0x80000000U;
}

static void select_slot(unsigned index)
{
    const Header *h = &slots[index].h;
    state.active_slot = index;
    state.seq = h->seq;
    state.length = h->length;
    state.crc = h->crc;
}

/* Scan all candidates, including after a prior bad-block substitution.
 * Keep the newest two valid generations ahead of blank or torn blocks. */
static unsigned discover(void)
{
    uint32_t spare[2] = {0};
    unsigned free_count = 0, count = 0;
    for (uint32_t b = LAST; b >= FIRST; --b) {
        if (!good(b) || !read_record(b))
            continue;
        if (!valid(&io)) {
            if (free_count < 2 && (io.h.magic == MAGIC || unused_block(b)))
                spare[free_count++] = b;
            continue;
        }
        unsigned i = count < 2 ? count :
            (newer(slots[0].h.seq, slots[1].h.seq) ? 1U : 0U);
        if (count == 2 && !newer(io.h.seq, slots[i].h.seq))
            continue;
        slots[i] = io;
        state.slot_blocks[i] = b;
        if (count < 2)
            ++count;
    }
    if (count)
        select_slot(count == 2 && newer(slots[1].h.seq, slots[0].h.seq) ? 1U : 0U);
    else
        state.active_slot = 1; /* first write goes to A */
    for (unsigned i = 0; i < free_count && count < 2; ++i)
        state.slot_blocks[count++] = spare[i];
    /* Keep A/B numbering stable after a torn A or a legacy record in A. */
    if (count == 2 && state.slot_blocks[0] < state.slot_blocks[1]) {
        uint32_t b = state.slot_blocks[0];
        state.slot_blocks[0] = state.slot_blocks[1];
        state.slot_blocks[1] = b;
        io = slots[0];
        slots[0] = slots[1];
        slots[1] = io;
        state.active_slot ^= 1U;
    }
    return count;
}

static int program(uint32_t block, Record *r)
{
    Header *h = &r->h;
    h->crc = cpr_nand_crc32(r->payload, h->length);
    h->header_crc = header_crc(h);
    memset(r->payload + h->length, 0xff, sizeof(r->payload) - h->length);
    if (!good(block))
        return -5;
    if (im_sfc_nand_erase(nand, block, 0U) != IM_OK)
        return -6;
    uint8_t *bytes = (uint8_t *)r;
    for (unsigned p = 0; p < FRAME / PAGE; ++p)
        if (im_sfc_nand_write(nand, block, p, 0U, bytes + p * PAGE, PAGE, 0U) != IM_OK)
            return -7;
    if (!read_record(block) || !valid(&io) || memcmp(&io, r, FRAME) != 0)
        return -8;
    return 0;
}

static bool process_pending(void)
{
    os_mutex_lock(&lock);
    if (!pending) {
        os_mutex_unlock(&lock);
        return false;
    }
    unsigned target = state.active_slot ^ 1U;
    uint32_t block = state.slot_blocks[target];
    uint32_t active = state.slot_blocks[state.active_slot];
    Record *r = &slots[target];
    r->h = (Header){MAGIC, 1U, state.seq + 1U, queued_length, 0U, 0U};
    memcpy(r->payload, queued, queued_length);
    pending = false;
    writing = true;
    os_mutex_unlock(&lock);

    /* A block can become bad after startup. Replace only the inactive
     * slot, and only with a verified empty block in the same reservation.
     * A partial write or readback failure is reported to the caller. */
    if (!good(block)) {
        for (uint32_t b = LAST; b >= FIRST; --b) {
            if (b != active && b != block && good(b) && read_record(b) && unused_block(b)) {
                block = b;
                break;
            }
        }
    }
    int rc = program(block, r);

    os_mutex_lock(&lock);
    if (!rc) {
        state.slot_blocks[target] = block;
        select_slot(target);
        ++state.writes;
    }
    state.last_error = rc;
    writing = false;
    os_mutex_unlock(&lock);
    if (rc)
        IM_LOGE("CPR NAND block=%u rc=%d", (unsigned)block, rc);
    return true;
}

static void save_worker(void *arg)
{
    (void)arg;
    for (;;)
        if (!process_pending())
            os_msleep(30);
}

int cpr_nand_store_init(void)
{
    os_mutex_init(&lock);
    state = (cpr_nand_store_info_t){0};
    pending = writing = false;
    memset(slots, 0, sizeof(slots));
    error_code_t rc = board_sfc_register_devices();
    if (rc != IM_OK && rc != IM_ERR_ALREADY_REGISTERED && rc != IM_ERR_ALREADY_EXISTS)
        return state.last_error = -1;
    if (im_sfc_device_start(IM_SFC_DEVICE_ID_DEFAULT) != IM_OK ||
        !(nand = im_sfc_device_nand_get(IM_SFC_DEVICE_ID_DEFAULT)))
        return state.last_error = -2;
    if (nand->flash_info.page_size != PAGE || nand->flash_info.pages_per_block != PAGES ||
        nand->flash_info.block_count < 1019U)
        return state.last_error = -3;
    if (discover() < 2)
        return state.last_error = -4;
    thread_ptr_t worker = os_thread_create("cpr-save", 6144U, save_worker, NULL);
    if (!worker)
        return state.last_error = -9;
    os_thread_set_priority(worker, OS_priority_low);
    state.ready = true;
    return 0;
}

bool cpr_nand_store_load(void)
{
    /* Startup only. Even one remaining readable block permits recovery. */
    for (unsigned i = 0; i < 2; ++i) {
        unsigned index = state.active_slot ^ i;
        Record *r = &slots[index];
        if (!valid(r))
            continue;
        if (!r->h.length) {
            select_slot(index);
            return false;
        }
        if (cpr_game_save_decode(r->payload, r->h.length)) {
            select_slot(index);
            return true;
        }
    }
    state.seq = state.length = state.crc = 0;
    return false;
}

static int enqueue(uint32_t len)
{
    os_mutex_lock(&lock);
    if (!state.ready) {
        os_mutex_unlock(&lock);
        return -2;
    }
    memcpy(queued, snapshot, len);
    queued_length = len;
    pending = true;
    os_mutex_unlock(&lock);
    return 0;
}

int cpr_nand_store_save_async(void)
{
    if (cpr_game_save_encode(snapshot, sizeof(snapshot)) != sizeof(snapshot))
        return -10;
    return enqueue(sizeof(snapshot));
}

void cpr_nand_store_info(cpr_nand_store_info_t *out)
{
    os_mutex_lock(&lock);
    *out = state;
    out->busy = writing || pending;
    os_mutex_unlock(&lock);
}

int cpr_nand_store_flush(uint32_t timeout_ms)
{
    for (;;) {
        cpr_nand_store_info_t info;
        cpr_nand_store_info(&info);
        if (!info.busy)
            return info.last_error;
        if (timeout_ms < 10)
            return -11;
        os_msleep(10);
        timeout_ms -= 10;
    }
}

int cpr_nand_store_save_sync(void)
{
    int rc = cpr_nand_store_save_async();
    return rc ? rc : cpr_nand_store_flush(3000);
}

int cpr_nand_store_reset_sync(void)
{
    /* Retire both copies, always committing the inactive one first. */
    for (unsigned i = 0; i < 2; ++i) {
        int rc = enqueue(0);
        if (!rc)
            rc = cpr_nand_store_flush(3000);
        if (rc)
            return rc;
    }
    return 0;
}
