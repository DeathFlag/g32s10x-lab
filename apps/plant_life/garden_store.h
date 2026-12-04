/**
 * @file garden_store.h
 * @brief 存档：双文件交替提交 + 序号 + 完整性校验。
 *
 * 提交顺序固定为：写新文件 -> 读回校验 -> 更新序号。因此任意时刻掉电，
 * 至少有一个文件是可解析的完整版本，读档取序号最大的有效版本。
 */
#ifndef PLANT_GARDEN_STORE_H
#define PLANT_GARDEN_STORE_H

#include <stddef.h>
#include <stdint.h>
#include "life_sim.h"

#include "world.h"

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t serial;
    uint32_t payload_bytes;
    uint32_t checksum;
    uint32_t reserved;
} garden_store_header_t;

#define GARDEN_STORE_MAGIC 0x4E54504Cu   /* 'LPTN' */

typedef struct {
    uint8_t  valid;
    uint32_t serial;
    uint32_t day;
    uint8_t  hour;
    uint32_t coins;
    uint8_t  slot;         /* 来自哪个文件：0 = a, 1 = b */
} garden_store_info_t;

/** 初始化：确保目录存在，扫描两个存档文件，返回可用的最新序号（0 表示没有）。 */
uint32_t garden_store_scan(garden_store_info_t *info);

/** 保存世界到下一个槽位；返回 0 成功，负值为错误。 */
int garden_store_save(const world_t *world, uint32_t seed, uint32_t serial);

/** 读档：把最新有效版本写入 world；返回 0 成功，1 表示没有存档，负值为错误。 */
int garden_store_load(world_t *world);

/** 删除两个存档文件（新游戏重置用）。 */
int garden_store_reset(void);

/** 上一次错误的可读描述，供串口日志使用。 */
const char *garden_store_last_error(void);

/** 存档路径（调试与导出用）。 */
const char *garden_store_path(uint8_t slot);

int garden_store_save_in(const char *dir, const world_t *world);
int garden_store_load_in(const char *dir, world_t *world);

typedef struct {
    uint32_t seed;
    uint16_t grid;
    uint8_t mode, preset, steps;
    uint8_t reserved[3];
} garden_seed_t;

/* Seeds store initialization parameters separately from world saves. */
int garden_store_seed(const char *dir, garden_seed_t *seed, int save);
int garden_store_bmp(const char *dir, const uint16_t *pixels, unsigned width,
                     unsigned height, uint32_t tag, char *output, size_t length);

#endif /* PLANT_GARDEN_STORE_H */
