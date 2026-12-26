/* Safe A/B wear-leveled SFC NAND high-score persistence for G32S107 EVB.
 *
 * Uses two verified good blocks at the tail of Partition1 ("data":
 * 0x77E0000..0x7F60000 -> blocks 959..1018 on 128 KiB block NAND).
 * Never touches Partition0 ("uboot") or any SLT backup region.
 */
#include "npd_nand_store.h"

#include "board_sfc.h"
#include "im_error.h"
#include "im_log.h"
#include "im_sfc_device.h"
#include "im_sfc_nand.h"
#include "os/os.h"

#include <string.h>

#define NPD_SAVE_MAGIC       0x3144504EU /* "NPD1" */
#define NPD_SAVE_VERSION     1U
/* Partition1 ("data") is blocks 959..1018 (128 KiB/block). Use tail blocks. */
#define NPD_NAND_CAND_FIRST  1014U
#define NPD_NAND_CAND_LAST   1018U
#define NPD_NAND_PAGE_BYTES  2048U

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t seq;
    uint32_t high_score;
    uint32_t max_combo;
    uint32_t wins;
    uint32_t best_stage;
    uint32_t total_runs;
    uint32_t reserved[7];
    uint32_t crc32;
} npd_save_disk_t;

_Static_assert(sizeof(npd_save_disk_t) == 64U, "npd_save_disk_t must be 64 bytes");

static im_sfc_nand_t *s_nand;
static DEFINE_MUTEX(s_lock);
static bool s_ready;
static bool s_dirty;
static bool s_busy;
static uint32_t s_slot_blocks[2];
static uint32_t s_active_slot;
static int s_last_error;
static npd_highscore_t s_current;
static npd_highscore_t s_pending;
static uint8_t s_page_buf[NPD_NAND_PAGE_BYTES] __attribute__((aligned(64)));

static uint32_t crc32_ieee(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint32_t)p[i];
        for (int b = 0; b < 8; ++b) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1U));
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

static bool disk_valid(const npd_save_disk_t *d)
{
    if (d->magic != NPD_SAVE_MAGIC || d->version != NPD_SAVE_VERSION) {
        return false;
    }
    uint32_t expected = crc32_ieee(d, sizeof(*d) - sizeof(d->crc32));
    return expected == d->crc32;
}

static bool read_slot_block(uint32_t block, npd_save_disk_t *out)
{
    memset(s_page_buf, 0xFF, sizeof(s_page_buf));
    error_code_t rc = im_sfc_nand_read(s_nand, block, 0U, 0U,
                                       s_page_buf, sizeof(npd_save_disk_t), 0U);
    if (rc != IM_OK) {
        return false;
    }
    memcpy(out, s_page_buf, sizeof(*out));
    return disk_valid(out);
}

static int write_slot_block(uint32_t block, const npd_highscore_t *rec)
{
    npd_save_disk_t disk;
    memset(&disk, 0, sizeof(disk));
    disk.magic = NPD_SAVE_MAGIC;
    disk.version = NPD_SAVE_VERSION;
    disk.seq = rec->seq;
    disk.high_score = rec->high_score;
    disk.max_combo = rec->max_combo;
    disk.wins = rec->wins;
    disk.best_stage = rec->best_stage;
    disk.total_runs = rec->total_runs;
    disk.crc32 = crc32_ieee(&disk, sizeof(disk) - sizeof(disk.crc32));

    memset(s_page_buf, 0xFF, sizeof(s_page_buf));
    memcpy(s_page_buf, &disk, sizeof(disk));

    error_code_t rc = im_sfc_nand_erase(s_nand, block, 0U);
    if (rc != IM_OK) {
        IM_LOGE("NPD nand: erase blk=%u failed rc=%d", (unsigned)block, (int)rc);
        return -(int)rc;
    }

    uint32_t page_sz = s_nand->flash_info.page_size;
    if (page_sz == 0U || page_sz > sizeof(s_page_buf)) {
        page_sz = sizeof(s_page_buf);
    }

    rc = im_sfc_nand_write(s_nand, block, 0U, 0U, s_page_buf, page_sz, 0U);
    if (rc != IM_OK) {
        IM_LOGE("NPD nand: write blk=%u failed rc=%d", (unsigned)block, (int)rc);
        return -(int)rc;
    }

    /* Read-back verification */
    npd_save_disk_t verify;
    if (!read_slot_block(block, &verify) || verify.seq != disk.seq ||
        verify.high_score != disk.high_score || verify.crc32 != disk.crc32) {
        IM_LOGE("NPD nand: verify blk=%u failed", (unsigned)block);
        return -10;
    }
    return 0;
}

static void save_worker(void *unused)
{
    (void)unused;
    for (;;) {
        bool do_save = false;
        npd_highscore_t job;
        uint32_t target_slot = 0U;
        uint32_t target_block = 0U;

        os_mutex_lock(&s_lock);
        if (s_ready && s_dirty) {
            job = s_pending;
            s_dirty = false;
            s_busy = true;
            target_slot = s_active_slot ^ 1U;
            target_block = s_slot_blocks[target_slot];
            do_save = true;
        }
        os_mutex_unlock(&s_lock);

        if (!do_save) {
            os_msleep(80);
            continue;
        }

        int rc = write_slot_block(target_block, &job);

        os_mutex_lock(&s_lock);
        s_last_error = rc;
        if (rc == 0) {
            s_active_slot = target_slot;
        }
        s_busy = false;
        os_mutex_unlock(&s_lock);
    }
}

int npd_nand_store_init(void)
{
    os_mutex_init(&s_lock);
    memset(&s_current, 0, sizeof(s_current));
    memset(&s_pending, 0, sizeof(s_pending));
    s_ready = false;
    s_dirty = false;
    s_busy = false;
    s_last_error = 0;

    error_code_t rc = board_sfc_register_devices();
    if (rc != IM_OK && rc != IM_ERR_ALREADY_REGISTERED && rc != IM_ERR_ALREADY_EXISTS) {
        IM_LOGW("NPD nand: board_sfc_register_devices rc=%d", (int)rc);
    }
    rc = im_sfc_device_start(IM_SFC_DEVICE_ID_DEFAULT);
    if (rc != IM_OK) {
        IM_LOGW("NPD nand: im_sfc_device_start failed rc=%d", (int)rc);
        s_last_error = -(int)rc;
        return -1;
    }
    s_nand = im_sfc_device_nand_get(IM_SFC_DEVICE_ID_DEFAULT);
    if (!s_nand) {
        IM_LOGW("NPD nand: no NAND device handle");
        s_last_error = -2;
        return -1;
    }

    uint32_t block_count = s_nand->flash_info.block_count;
    if (block_count <= NPD_NAND_CAND_LAST) {
        IM_LOGW("NPD nand: unexpected block_count=%u", (unsigned)block_count);
        s_last_error = -3;
        return -1;
    }

    /* Select 2 guaranteed good blocks from tail of Partition1 ("data": 1016, 1017 preferred). */
    const uint32_t pref[5] = {1016U, 1017U, 1015U, 1018U, 1014U};
    unsigned found = 0U;
    for (unsigned i = 0; i < 5U && found < 2U; ++i) {
        bool is_bad = true;
        if (im_sfc_nand_is_bad_block(s_nand, pref[i], &is_bad) == IM_OK && !is_bad) {
            s_slot_blocks[found++] = pref[i];
        }
    }
    if (found < 2U) {
        IM_LOGE("NPD nand: fewer than 2 good blocks in data tail");
        s_last_error = -4;
        return -1;
    }

    npd_save_disk_t rec_a, rec_b;
    bool ok_a = read_slot_block(s_slot_blocks[0], &rec_a);
    bool ok_b = read_slot_block(s_slot_blocks[1], &rec_b);

    if (ok_a && (!ok_b || (int32_t)(rec_a.seq - rec_b.seq) >= 0)) {
        s_active_slot = 0U;
        s_current.high_score = rec_a.high_score;
        s_current.max_combo = rec_a.max_combo;
        s_current.wins = rec_a.wins;
        s_current.best_stage = rec_a.best_stage;
        s_current.total_runs = rec_a.total_runs;
        s_current.seq = rec_a.seq;
    } else if (ok_b) {
        s_active_slot = 1U;
        s_current.high_score = rec_b.high_score;
        s_current.max_combo = rec_b.max_combo;
        s_current.wins = rec_b.wins;
        s_current.best_stage = rec_b.best_stage;
        s_current.total_runs = rec_b.total_runs;
        s_current.seq = rec_b.seq;
    } else {
        s_active_slot = 1U; /* first write lands in slot 0 */
    }
    s_pending = s_current;
    s_ready = true;

    if (!os_thread_create("npd-save", 6144U, save_worker, NULL)) {
        IM_LOGW("NPD nand: background worker creation failed (sync only)");
    }

    IM_LOGI("NPD nand: ready slots=[%u,%u] active=%u seq=%u high_score=%u max_combo=%u wins=%u",
            (unsigned)s_slot_blocks[0], (unsigned)s_slot_blocks[1],
            (unsigned)s_active_slot, (unsigned)s_current.seq,
            (unsigned)s_current.high_score, (unsigned)s_current.max_combo,
            (unsigned)s_current.wins);
    return 0;
}

void npd_nand_store_get(npd_highscore_t *out)
{
    if (!out) return;
    os_mutex_lock(&s_lock);
    *out = s_current;
    os_mutex_unlock(&s_lock);
}

void npd_nand_store_info(npd_nand_store_info_t *out)
{
    if (!out) return;
    os_mutex_lock(&s_lock);
    out->ready = s_ready;
    out->busy = s_busy || s_dirty;
    out->slot_blocks[0] = s_slot_blocks[0];
    out->slot_blocks[1] = s_slot_blocks[1];
    out->active_slot = s_active_slot;
    out->last_error = s_last_error;
    out->data = s_current;
    os_mutex_unlock(&s_lock);
}

bool npd_nand_store_record_run(uint32_t score, uint32_t max_combo,
                               uint32_t stage_1based, bool win, bool completed_run)
{
    bool changed = false;
    os_mutex_lock(&s_lock);
    if (!s_ready) {
        os_mutex_unlock(&s_lock);
        return false;
    }
    if (score > s_current.high_score) {
        s_current.high_score = score;
        changed = true;
    }
    if (max_combo > s_current.max_combo) {
        s_current.max_combo = max_combo;
        changed = true;
    }
    if (stage_1based > s_current.best_stage) {
        s_current.best_stage = stage_1based;
        changed = true;
    }
    if (completed_run) {
        s_current.total_runs++;
        if (win) {
            s_current.wins++;
        }
        changed = true;
    }
    if (changed) {
        s_current.seq++;
        s_pending = s_current;
        s_dirty = true;
    }
    os_mutex_unlock(&s_lock);
    return changed;
}

int npd_nand_store_flush(uint32_t timeout_ms)
{
    uint32_t waited = 0U;
    while (waited < timeout_ms) {
        os_mutex_lock(&s_lock);
        bool done = !s_busy && !s_dirty;
        int err = s_last_error;
        os_mutex_unlock(&s_lock);
        if (done) {
            return err;
        }
        os_msleep(20);
        waited += 20U;
    }
    return -11;
}

int npd_nand_store_save_sync(const npd_highscore_t *rec)
{
    if (!rec) return -1;
    os_mutex_lock(&s_lock);
    if (!s_ready) {
        os_mutex_unlock(&s_lock);
        return -2;
    }
    uint32_t next_seq = s_current.seq + 1U;
    s_current = *rec;
    s_current.seq = next_seq;
    s_pending = s_current;
    s_dirty = true;
    os_mutex_unlock(&s_lock);
    return npd_nand_store_flush(2000U);
}

int npd_nand_store_reset_sync(void)
{
    npd_highscore_t zero;
    memset(&zero, 0, sizeof(zero));
    return npd_nand_store_save_sync(&zero);
}
