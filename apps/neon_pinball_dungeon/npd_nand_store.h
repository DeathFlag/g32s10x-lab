#ifndef NPD_NAND_STORE_H
#define NPD_NAND_STORE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t high_score;
    uint32_t max_combo;
    uint32_t wins;
    uint32_t best_stage; /* 1..3 */
    uint32_t total_runs;
    uint32_t seq;
} npd_highscore_t;

typedef struct {
    bool ready;
    bool busy;
    uint32_t slot_blocks[2];
    uint32_t active_slot;
    int last_error;
    npd_highscore_t data;
} npd_nand_store_info_t;

int npd_nand_store_init(void);
void npd_nand_store_get(npd_highscore_t *out);
void npd_nand_store_info(npd_nand_store_info_t *out);

/* Update in-memory record if improved and schedule non-blocking NAND persist.
 * Returns true if the record improved and a save was queued. */
bool npd_nand_store_record_run(uint32_t score, uint32_t max_combo,
                               uint32_t stage_1based, bool win, bool completed_run);

/* Synchronous save / reset helpers for shell diagnostics. */
int npd_nand_store_save_sync(const npd_highscore_t *rec);
int npd_nand_store_reset_sync(void);
int npd_nand_store_flush(uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* NPD_NAND_STORE_H */
