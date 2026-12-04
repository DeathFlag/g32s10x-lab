#ifndef CHAT_STORAGE_H
#define CHAT_STORAGE_H
#include "llm_storage.h"
#ifdef LLM_FILE_STORAGE
#include "llm_file.h"
#endif
typedef struct {
    llm_store store;
    uint64_t nand_base;
#ifdef LLM_FILE_STORAGE
    llm_file file;
    uint8_t *dual_scratch;
    uint32_t dual_pairs,dual_packed;
#endif
} chat_storage;
/* Zero-initialize. Quiesce inference before open/close. A nonempty file path
 * selects the mounted file exclusively; errors never silently choose NAND. */
int chat_storage_open(chat_storage *,uint64_t nand_base,uint64_t partition_end,const char *file_path);
int chat_storage_read(chat_storage *,uint64_t,uint8_t *,uint32_t);
void chat_storage_close(chat_storage *);
/* Called by the sole I/O owner. No inference profiling writes; cancellation
 * is checked between bounded backend transfers. Never overlap with read(). */
int chat_storage_read_background(chat_storage *,uint64_t,uint8_t *,uint32_t,int (*cancel)(void));
#endif
