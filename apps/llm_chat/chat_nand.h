/**
 * @file chat_nand.h
 * @brief Shared NAND access for the chat firmware.
 *
 * Both engine adapters need the same two things: open the SPI NAND, and read a
 * linear byte range at an arbitrary offset. This used to live inside main.c,
 * which was fine for a one-model firmware but not for one that loads either of
 * two models from different offsets.
 *
 * The three constraints that shape nand_read_linear are documented on it; they
 * were all learned by hitting them.
 *
 * CCG:
 * 功能名: 共享 NAND 打开与线性读
 * 生效条件: 先 chat_nand_open，再按任意偏移读
 * 子功能: 打开设备 / 逐页线性读 / 64 字节对齐检查
 * 执行: 见 chat_nand_read
 * 验证方式: 真机 magic 校验 + 模型加载字节数
 * 不适用条件: 写入、擦除
 */
#ifndef CHAT_NAND_H
#define CHAT_NAND_H

#include <stdint.h>

#include "im_error.h"

#ifdef __cplusplus
extern "C" {
#endif

/** NAND page size and block geometry for the FS35SQA001G on this board. */
#define CHAT_NAND_PAGE         (2048U)
#define CHAT_NAND_PAGES_BLOCK  (64U)

/** @brief Open the board SPI NAND. Idempotent. */
error_code_t chat_nand_open(void);

/**
 * @brief Read a linear byte range starting at @p abs_offset.
 *
 * @param abs_offset absolute byte offset in the whole device
 * @param dst        destination; must be 64-byte aligned (DMA requirement)
 * @param length     byte count
 *
 * @note A single middleware read cannot cross a page, so this loops per page.
 * @note @p dst must not alias any internal bounce buffer.
 */
error_code_t chat_nand_read(uint64_t abs_offset, uint8_t *dst, uint32_t length);
/* Same single-owner read, without touching inference profiling counters. */
error_code_t chat_nand_read_unprofiled(uint64_t abs_offset,uint8_t *dst,uint32_t length);

/** Readable device extent after open; zero before a successful open. */
uint64_t chat_nand_capacity(void);

/**
 * @brief Size of one flat model in bytes, derived from its descriptor table.
 *
 * Parses the header already read into memory and walks every descriptor to
 * find max(offset + bytes). Used to size the allocation for a resident model.
 *
 * @param hdr      start of the flat header
 * @param hdr_len  bytes available in @p hdr
 * @param out_size receives the computed size
 * @return 0 on success, -1 on bad magic or an overflowing descriptor table.
 */
int chat_flat_size(const uint8_t *hdr, uint32_t hdr_len, uint32_t *out_size);

/** @brief Magic of a flat model file ("3GB1" little endian). */
#define CHAT_FLAT_MAGIC 0x31424733U

/* Modes: 0 legacy, 1 batch prepare, 2 IRQ continuation. Change only
 * while all storage readers are quiescent. Returns previous mode or -1. */
int chat_nand_batch_mode(int enabled);

#ifdef __cplusplus
}
#endif

#endif /* CHAT_NAND_H */
