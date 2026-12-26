#ifndef CPR_NAND_STORE_H
#define CPR_NAND_STORE_H

#include <stdbool.h>
#include <stdint.h>

#define CPR_SAVE_BYTES 3228U

typedef struct {
    bool ready, busy;
    uint32_t slot_blocks[2], active_slot;
    uint32_t seq, length, crc, writes;
    int last_error;
} cpr_nand_store_info_t;

/* Initialize and load once before the render loop. A missing save leaves
 * the caller's freshly initialized game intact. */
int cpr_nand_store_init(void);
bool cpr_nand_store_load(void);
/* Called under the game lock. Only snapshot/queue takes place on this path. */
int cpr_nand_store_save_async(void);
int cpr_nand_store_save_sync(void);
int cpr_nand_store_reset_sync(void);
int cpr_nand_store_flush(uint32_t timeout_ms);
void cpr_nand_store_info(cpr_nand_store_info_t *out);
uint32_t cpr_nand_crc32(const uint8_t *data, uint32_t size);

#endif
