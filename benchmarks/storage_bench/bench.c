/**
 * @file bench.c
 * @brief 存储顺序读带宽摸底实现。
 *
 * 设计要点:
 *
 * 1. **全程只读**。不调用 write/erase/mkfs,不对卡做任何格式化,
 *    不需要 FAT 卷。卡上原来有什么都无所谓,读出来的内容丢弃。
 *
 * 2. **走裸块接口** `im_msc_blk_read()`,不经过 DFS/elmfat。
 *    这正是将来 diskinfer 要用的路径(按 LBA 定位读),所以测出来
 *    的带宽就是将来每 token 读盘速度的直接参考。
 *
 * 3. **避开介质首尾**。从介质 1/8 处开始扫,到 7/8 处结束,跳过
 *    开头的分区表/SPL 区域和结尾的备份 GPT。
 *
 * 4. **逐档块大小**。4/16/32/64/128/256KiB 各测一轮,可以看出
 *    块大小对带宽的影响 —— 对固件设计有直接指导意义(块太小
 *    则每次读取的固定开销占比高)。
 *
 * 5. **读一致性检查**。同一块连续读两次比对,确认读通路没有静默
 *    错误。只读不写,所以不需要保存/回写任何原始数据。
 *
 * 单位说明: 全部用 **MiB/s** 与 MiB,和 GGUF 模型体积口径一致。
 */

#include "bench.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "board_msc.h"
#include "driver_console.h"
#include "im_msc.h"
#include "im_msc_device.h"
#include "im_time.h"

#if defined(CONFIG_DFS) && defined(CONFIG_DFS_MSC_ADAPTER)
#include "dfs_fs.h"
#include "dfs_posix.h"
#include "filesystem_init.h"
#include "im_dfs_msc.h"
#include "im_storage_block_device.h"
#endif

/** @brief 一 MiB 的字节数。 */
#define BENCH_MIB (1024ULL * 1024ULL)

/** @brief 读缓冲:正常 / 校验用,放在 BSS。 */
static uint8_t s_buf[BENCH_BUF_BYTES];
static uint8_t s_buf2[BENCH_BUF_BYTES];

/** @brief 参与测试的块大小档位(字节)。 */
static const uint32_t s_chunk_bytes[] = {
    4U * 1024U,
    16U * 1024U,
    32U * 1024U,
    64U * 1024U,
    128U * 1024U,
    256U * 1024U,
};

#define BENCH_CHUNK_COUNT \
    (sizeof(s_chunk_bytes) / sizeof(s_chunk_bytes[0]))

/**
 * @brief 典型 GGUF 体积,用于把带宽换算成每 token 的下界时间。
 *
 * 这几个数字是选模型的现实参考:
 *   SmolLM2-135M Q4  ~90 MiB
 *   Qwen2.5-0.5B Q4  ~400 MiB
 *   Llama-3.2-1B Q4  ~800 MiB
 */
static const struct {
    const char *name;
    uint32_t mib;
} s_models[] = {
    { "SmolLM2-135M Q4", 90U  },
    { "Qwen2.5-0.5B Q4", 400U },
    { "Llama-3.2-1B Q4", 800U },
};

#define BENCH_MODEL_COUNT \
    (sizeof(s_models) / sizeof(s_models[0]))

/** @brief 带格式化的串口输出。 */
static void bench_printf(const char *format, ...)
{
    char buffer[512];
    va_list args;
    int length;

    va_start(args, format);
    length = vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    if (length <= 0) {
        return;
    }
    if ((size_t)length >= sizeof(buffer)) {
        length = (int)sizeof(buffer) - 1;
    }

    (void)driver_console_write_buffer((const uint8_t *)buffer, (size_t)length);
}

/**
 * @brief 把 MiB 数与带宽(0.01 MiB/s)换算成耗时(0.01 秒)。
 *
 * 计算在整数里做,先放大后除,避免"先除后乘"丢精度:
 *   t(s) = mib / (mibps_x100 / 100) = mib * 100 / mibps_x100
 *   t_x100 = mib * 10000 / mibps_x100
 *
 * 上界检查: mib 最大 800,乘 10000 得 8e6,uint64 富余。
 */
static uint32_t bench_sec_x100(uint32_t mib, uint32_t mibps_x100)
{
    if (mibps_x100 == 0U) {
        return 0U;
    }

    return (uint32_t)(((uint64_t)mib * 10000ULL) / (uint64_t)mibps_x100);
}

/** @brief 打印 0.01 单位的耗时,形如 "12.34"。 */
static void bench_print_sec_x100(uint32_t sec_x100)
{
    bench_printf("%lu.%02lu",
                 (unsigned long)(sec_x100 / 100U),
                 (unsigned long)(sec_x100 % 100U));
}

/** @brief 打印 0.01 单位的带宽,形如 "12.34 MiB/s"。 */
static void bench_print_rate(uint32_t mibps_x100)
{
    bench_printf("%lu.%02lu MiB/s",
                 (unsigned long)(mibps_x100 / 100U),
                 (unsigned long)(mibps_x100 % 100U));
}

#if defined(CONFIG_DFS) && defined(CONFIG_DFS_MSC_ADAPTER)

/**
 * @brief 卸载 DFS 在 MSC 分区上自动挂载的卷。
 *
 * 裸块访问要求文件系统先卸掉,否则会被守卫拦成 IM_ERR_BUSY。
 * 本测试不改任何数据,卸载后不挂回即可(复位后 SDK 会重挂)。
 */
static void bench_detach_fs(uint32_t ctrl_id)
{
    char mount_path[32];

    (void)snprintf(mount_path, sizeof(mount_path),
                   "/mscblk%lu", (unsigned long)ctrl_id);

    if (dfs_filesystem_lookup(mount_path) != NULL) {
        if (dfs_unmount(mount_path) == 0) {
            bench_printf("  ctrl=%lu: 已卸载 %s(裸块访问需要)\r\n",
                         (unsigned long)ctrl_id, mount_path);
        } else {
            bench_printf("  ctrl=%lu: 卸载 %s 失败,继续尝试\r\n",
                         (unsigned long)ctrl_id, mount_path);
        }
    }
}

#else

static void bench_detach_fs(uint32_t ctrl_id)
{
    (void)ctrl_id;
}

#endif /* CONFIG_DFS && CONFIG_DFS_MSC_ADAPTER */

/**
 * @brief 打印一个介质的卡信息。
 *
 * @return true 表示介质可用,可以继续测。
 */
static bool bench_print_card(uint32_t ctrl_id)
{
    im_msc_device_t *device;
    im_msc_card_info_t info;
    im_msc_io_state_t state;
    im_msc_blk_t *blk;
    im_msc_blk_info_t blk_info;

    device = im_msc_device_get(ctrl_id);
    if (device == NULL) {
        bench_printf("ctrl=%lu: 未注册\r\n", (unsigned long)ctrl_id);
        return false;
    }

    if (im_msc_card_info_get(device, &info) != IM_OK) {
        bench_printf("ctrl=%lu: 无可用介质(没插卡或未识别)\r\n",
                     (unsigned long)ctrl_id);
        return false;
    }

    bench_printf("ctrl=%lu: ", (unsigned long)ctrl_id);
    switch (info.type) {
    case MSC_CARD_SD:
        bench_printf("SD 卡");
        break;
    case MSC_CARD_EMMC:
        bench_printf("eMMC");
        break;
    case MSC_CARD_SDIO:
        bench_printf("SDIO");
        break;
    default:
        bench_printf("未知介质");
        break;
    }

    bench_printf(" 容量=%luMiB 块大小=%luB 块数=%llu\r\n",
                 (unsigned long)((info.block_count * info.block_size) >> 20),
                 (unsigned long)info.block_size,
                 (unsigned long long)info.block_count);

    if (im_msc_device_io_state_get(ctrl_id, &state) == IM_OK) {
        bench_printf("        模式=%d 位宽=%u 目标频率=%luHz 实际频率=%luHz\r\n",
                     (int)state.speed_mode,
                     (unsigned)state.bus_width,
                     (unsigned long)state.target_frequency_hz,
                     (unsigned long)state.actual_frequency_hz);
    }

    if (im_msc_blk_get(device, &blk) != IM_OK) {
        bench_printf("        取块设备失败\r\n");
        return false;
    }

    if (im_msc_blk_info_get(blk, &blk_info) == IM_OK && !blk_info.available) {
        bench_printf("        块设备当前不可用\r\n");
        return false;
    }

    return true;
}

/**
 * @brief 在一个介质上跑某一档块大小的顺序读。
 *
 * 从介质 1/8 处开始读 BENCH_SCAN_BYTES 字节(循环读同一窗口),
 * 重复 BENCH_ITERATIONS 轮取最快一轮。
 *
 * @return 带宽(单位 0.01 MiB/s),失败返回 0。
 */
static uint32_t bench_run_chunk(uint32_t ctrl_id, uint32_t chunk_bytes,
                                uint64_t start_lba, uint64_t usable_lba,
                                uint32_t block_size)
{
    im_msc_device_t *device;
    im_msc_blk_t *blk;
    const uint32_t blocks_per_chunk = chunk_bytes / block_size;
    const uint32_t total_chunks =
        (BENCH_SCAN_BYTES + chunk_bytes - 1U) / chunk_bytes;
    uint32_t iterations;
    uint32_t best_x100 = 0U;

    device = im_msc_device_get(ctrl_id);
    if (device == NULL) {
        return 0U;
    }
    if (im_msc_blk_get(device, &blk) != IM_OK) {
        return 0U;
    }

    for (iterations = 0U; iterations < BENCH_ITERATIONS; ++iterations) {
        uint64_t lba = start_lba;
        uint64_t bytes = 0U;
        uint32_t chunk;
        uint64_t t0;
        uint64_t t1;
        uint32_t used_us;
        uint64_t bytes_per_sec;
        uint32_t mibps_x100;

        t0 = sys_time_get_us();

        for (chunk = 0U; chunk < total_chunks; ++chunk) {
            error_code_t status;
            uint32_t completed = 0U;

            /* 读到窗口末尾就回卷到起点,窗口因此是循环使用的。 */
            if (lba + blocks_per_chunk > start_lba + usable_lba) {
                lba = start_lba;
            }

            status = im_msc_blk_read(blk, lba, blocks_per_chunk,
                                     s_buf, &completed);
            if (status != IM_OK || completed != blocks_per_chunk) {
                bench_printf("  读失败 lba=%llu blocks=%lu status=%d completed=%lu\r\n",
                             (unsigned long long)lba,
                             (unsigned long)blocks_per_chunk,
                             (int)status,
                             (unsigned long)completed);
                return 0U;
            }

            lba += blocks_per_chunk;
            bytes += chunk_bytes;
        }

        t1 = sys_time_get_us();

        used_us = (uint32_t)(t1 - t0);
        if (used_us == 0U) {
            used_us = 1U;
        }

        /* bytes/us 换算成 MiB/s:乘 1e6 得 B/s,再除 1MiB 并按 0.01 放大。 */
        bytes_per_sec = (bytes * 1000000ULL) / (uint64_t)used_us;
        mibps_x100 = (uint32_t)((bytes_per_sec * 100ULL) / BENCH_MIB);

        if (mibps_x100 > best_x100) {
            best_x100 = mibps_x100;
        }
    }

    return best_x100;
}

/**
 * @brief 读一致性检查:同一 LBA 连续读两次比对。
 *
 * 只读,不改介质,用来确认读通路没有静默错。
 *
 * @return true 表示两次读完全一致。
 */
static bool bench_verify(uint32_t ctrl_id, uint64_t lba, uint32_t blocks,
                         uint32_t block_size)
{
    im_msc_device_t *device;
    im_msc_blk_t *blk;
    uint32_t completed = 0U;

    device = im_msc_device_get(ctrl_id);
    if (device == NULL) {
        return false;
    }
    if (im_msc_blk_get(device, &blk) != IM_OK) {
        return false;
    }

    if (im_msc_blk_read(blk, lba, blocks, s_buf, &completed) != IM_OK ||
        completed != blocks) {
        return false;
    }

    if (im_msc_blk_read(blk, lba, blocks, s_buf2, &completed) != IM_OK ||
        completed != blocks) {
        return false;
    }

    if (memcmp(s_buf, s_buf2, (size_t)blocks * block_size) != 0) {
        return false;
    }

    return true;
}

/**
 * @brief 对一个介质跑完整套档位,并打印每 token 时间下界。
 */
static void bench_run_controller(uint32_t ctrl_id)
{
    im_msc_device_t *device;
    im_msc_card_info_t info;
    im_msc_blk_t *blk;
    im_msc_blk_info_t blk_info;
    uint32_t block_size;
    uint64_t total_lba;
    uint64_t start_lba;
    uint64_t usable_lba;
    uint32_t best_x100 = 0U;
    uint32_t i;

    device = im_msc_device_get(ctrl_id);
    if (device == NULL) {
        return;
    }
    if (im_msc_card_info_get(device, &info) != IM_OK) {
        return;
    }
    if (im_msc_blk_get(device, &blk) != IM_OK ||
        im_msc_blk_info_get(blk, &blk_info) != IM_OK) {
        return;
    }

    block_size = (uint32_t)blk_info.geometry.logical_block_size;
    total_lba = blk_info.geometry.block_count;
    if (block_size == 0U || total_lba == 0U) {
        bench_printf("ctrl=%lu: 块设备几何信息无效\r\n",
                     (unsigned long)ctrl_id);
        return;
    }

    bench_detach_fs(ctrl_id);

    /* 窗口 [total/8, 7*total/8),两头都避开。 */
    start_lba = total_lba / 8U;
    usable_lba = (total_lba * 3U) / 4U;
    if (usable_lba < (BENCH_BUF_BYTES / block_size)) {
        bench_printf("ctrl=%lu: 介质太小,跳过\r\n", (unsigned long)ctrl_id);
        return;
    }

    bench_printf("ctrl=%lu: 扫描窗口 LBA %llu 起 %llu 块,单档 %luMiB\r\n",
                 (unsigned long)ctrl_id,
                 (unsigned long long)start_lba,
                 (unsigned long long)usable_lba,
                 (unsigned long)(BENCH_SCAN_BYTES >> 20));

    if (!bench_verify(ctrl_id, start_lba, 8U, block_size)) {
        bench_printf("ctrl=%lu: 读一致性检查失败(同一 LBA 两次读不一致),"
                     "带宽数据不可信\r\n", (unsigned long)ctrl_id);
        return;
    }
    bench_printf("ctrl=%lu: 读一致性检查通过\r\n", (unsigned long)ctrl_id);

    bench_printf("\r\n  块大小      实测带宽         每 90MiB 全量读\r\n");
    bench_printf("  ----------  ---------------  -----------------\r\n");

    for (i = 0U; i < BENCH_CHUNK_COUNT; ++i) {
        uint32_t chunk = s_chunk_bytes[i];
        uint32_t x100;

        if (chunk > BENCH_BUF_BYTES || (BENCH_BUF_BYTES % chunk) != 0U) {
            continue;
        }

        x100 = bench_run_chunk(ctrl_id, chunk, start_lba, usable_lba,
                               block_size);
        if (x100 == 0U) {
            bench_printf("  %6luKiB  读失败\r\n", (unsigned long)(chunk >> 10));
            continue;
        }

        if (x100 > best_x100) {
            best_x100 = x100;
        }

        bench_printf("  %6luKiB  ", (unsigned long)(chunk >> 10));
        bench_print_rate(x100);
        bench_printf("      ");
        bench_print_sec_x100(bench_sec_x100(90U, x100));
        bench_printf(" s\r\n");
    }

    if (best_x100 == 0U) {
        bench_printf("ctrl=%lu: 没有测到有效带宽\r\n", (unsigned long)ctrl_id);
        return;
    }

    /* 把带宽换算成每个模型"每 token 一次全量顺序读"的时间下界。 */
    bench_printf("\r\n  按最好带宽换算(只含读盘,不含计算):\r\n");
    for (i = 0U; i < BENCH_MODEL_COUNT; ++i) {
        bench_printf("    %-18s %4luMiB  ->  ",
                     s_models[i].name,
                     (unsigned long)s_models[i].mib);
        bench_print_sec_x100(bench_sec_x100(s_models[i].mib, best_x100));
        bench_printf(" s/token\r\n");
    }

    bench_printf("  结论: 最好带宽 ");
    bench_print_rate(best_x100);
    if (best_x100 >= 1000U) {
        bench_printf(",每 token 读盘可控,A 阶段值得做\r\n");
    } else {
        bench_printf(",每 token 读盘偏慢,建议先换介质或缩小模型\r\n");
    }
}

error_code_t g32s10_storage_read_bench(void)
{
    error_code_t status;
    uint32_t ctrl_id;
    uint32_t available = 0U;

    bench_printf("\r\n===== 存储顺序读带宽摸底(只读,不改卡) =====\r\n");
    bench_printf("缓冲 %luKiB x2,单档扫描 %luMiB,每档 %lu 轮取最快\r\n",
                 (unsigned long)(BENCH_BUF_BYTES >> 10),
                 (unsigned long)(BENCH_SCAN_BYTES >> 20),
                 (unsigned long)BENCH_ITERATIONS);
    bench_printf("说明: 走 MSC 裸块接口,不挂文件系统、不写介质,"
                 "卡不需要格式化\r\n\r\n");

    status = board_msc_register_devices();
    if (status != IM_OK) {
        bench_printf("板级 MSC 设备注册失败 status=%d\r\n", (int)status);
        return status;
    }

    status = im_msc_device_start_all();
    if (status != IM_OK && status != IM_ERR_BUSY) {
        bench_printf("设备启动返回 status=%d,继续检查各控制器\r\n",
                     (int)status);
    }

    bench_printf("---------- 介质信息 ----------\r\n");
    for (ctrl_id = 0U; ctrl_id < BENCH_CONTROLLERS; ++ctrl_id) {
        if (bench_print_card(ctrl_id)) {
            available++;
        }
    }

    if (available == 0U) {
        bench_printf("\r\n没有可用介质。插入卡后重新上电再测。\r\n");
        return IM_ERR_NO_DEVICE;
    }

    for (ctrl_id = 0U; ctrl_id < BENCH_CONTROLLERS; ++ctrl_id) {
        bench_printf("\r\n========== ctrl=%lu 顺序读测速 ==========\r\n",
                     (unsigned long)ctrl_id);
        bench_run_controller(ctrl_id);
    }

    bench_printf("\r\n测试结束。介质全程只读,没有写入任何数据。\r\n");
    return IM_OK;
}
