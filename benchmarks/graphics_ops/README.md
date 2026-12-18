# graphics_ops — G32S107 公共 RGB565 图形操作主机基准

范围：仅本目录。只读引用 `libs/graphics`、`libs/graphics3d`、`libs/image_accel/include` 的
公开头/实现；不依赖 `.git`、SDK、网络、串口、Workbench 或硬件，不修改上层库。

## 文件

- `graphics_ops_bench.h` — 可移植接口（外部 `uint32_t` us 时钟、结果回调、文本回调）。
- `graphics_ops_bench.c` — 单一便携基准核心。静态 BSS 约 3.5 MiB（编译期断言 < 6 MiB），
  无堆、无浮点、无 OS/SDK 调用、无硬件操作。包含填充、复制、混合、
  局部恢复、深度清除、3D 实心参考/优化、3D 场景参考/优化、RGB565 旋转与
  RGB565→RGB888 标量基线。栈用量随工具链、优化级别与调用路径变化，需自行核实；
  板端集成建议提供充足栈（覆盖基准调用链、库调用与输出回调，并留足余量）。
- `host_main.c` — 独立主机入口，CSV 输出（stdout）。
- `board_entry.c` — 可移植板端入口：`graphics_ops_board_run(samples, clock_us, text, user)`，
  纯 C 文本输出，无 stdio/堆/SDK 头文件；集成方提供时钟与行输出回调。
- `run_host.py` — 构建、运行并校验逐样本 CSV 的独立脚本；在 `benchmarks/graphics_ops/`
  下创建唯一临时子目录编译运行，退出时只清理该目录，不改动目录中已有的其他文件；
  `--out` 指定的文件会被保留。
- `tests/board_smoke.c` — 板端入口主机冒烟测试（假时钟验证计时边界与 CSV 结构）。
- `host_main.c` 内含 6 个仅供主机链接的 `image_accel_*` 最小桩（CPU 基准不触碰 V0）。

## 计时与校验边界

- 每个用例先执行一次 `verify` 行（不计时，`elapsed_us=0`）：对真实库输出逐像素比对
  独立标量黄金，并检查尾部哨兵（`0xA55A` 像素 / `0x5A` 字节）、padding 与全部像素
  或输出缓冲哈希（FNV-1a）；3D 另比对 `graphics3d_stats_t`。
- 随后每次 `timed` 样本只在 `clock_us()` 两次调用之间执行被测公开库/标量函数；
  `prepare` 重置输入与哨兵在计时外，`verify` 在计时外。计时回调与校验回调分离。
- `checksum` 为全部输出像素（含哨兵）或 RGB 字节的 FNV-1a 哈希；`effective_bytes`
  为逻辑目标区域字节上界（用例矩形 `rect_w * rect_h * 元素大小`，即基准工作量口径），
  并非实际内存写入流量：例如深度清除只写深度平面、opacity=0 的 blend 不写像素。
- `phase` 区分 `verify` 与 `timed`；`backend` 区分
  `library_cpu` / `library_reference` / `library_incremental`（真实公开库路径）
  与 `scalar_baseline_no_hw`（旋转、颜色转换，明确无硬件）。
- 32 位 `uint32_t` 微秒时钟取差，单样本回绕可接受（< 71 分钟）。

## 覆盖

- 填充（CLEAR）、连续 BLIT、不同 pitch 的 BLIT、BLEND（纯 opacity 与 8 位 mask）、
  局部恢复（`graphics565_damage_copy`：两块合并、空区域、长条、全帧）、
  3D `graphics3d_clear_depth`（剪裁/无剪裁/全帧）、
  3D 实心与场景（REFERENCE 与 INCREMENTAL 成对、含纹理/透视/裁剪/深度），
  RGB565 旋转 0/90/180/270（带源/目标偏移与 pitch）、RGB565→RGB888。
- 尺寸：16x16/17x5/13x7 小块，256x4/480x6/256x8 长条，480x854 全帧；
  pitch 480/488/496/512；偏移 1–8 像素；每用例尾部 64 元素哨兵。

## 自测（主机）

```sh
python3 benchmarks/graphics_ops/run_host.py --samples 3
```

或保存原始 CSV：

```sh
python3 benchmarks/graphics_ops/run_host.py --samples 3 --out benchmarks/graphics_ops/sample_3.csv
```

脚本用 `-std=c11 -O2 -Wall -Wextra -Werror -pedantic` 编译 `host_main.c`、
`graphics_ops_bench.c`、上层公开 `graphics565.c`、`graphics565_damage.c`、
`graphics3d.c`、`image_accel_reference.c`，运行后校验表头、全部 `check_ok=1`、
`verify`/`timed` 配对、`verify` 行不计时、用例/操作覆盖、backend 合法性、
用例数量与有效字节汇总，并删除本次运行创建的临时子目录（不改动目录中预存文件）。

板端入口冒烟（主机假时钟，非实板；构建产物放入临时目录）：

```sh
d=$(mktemp -d) && \
cc -std=c11 -O2 -Wall -Wextra -Werror -pedantic \
  -Ibenchmarks/graphics_ops -Ilibs/graphics/include -Ilibs/graphics3d/include \
  -Ilibs/image_accel/include \
  benchmarks/graphics_ops/tests/board_smoke.c benchmarks/graphics_ops/board_entry.c \
  benchmarks/graphics_ops/graphics_ops_bench.c libs/graphics/graphics565.c \
  libs/graphics/graphics565_damage.c libs/graphics3d/graphics3d.c \
  libs/image_accel/image_accel_reference.c -o "$d/board_smoke" && \
"$d/board_smoke"; rc=$?; rm -rf "$d"; exit "$rc"
```

## 主机模拟、推测与实板界限

- 当前结果均为主机模拟测量：库中的
  `__riscv_xingenicaie` AIE 路径与 `image_accel` V0 设备路径在主机编译时未启用，
  因此**不能**据此推断实板 V0/AIE 收益或耗时。
- 旋转与颜色转换仅为标量可复用基线，**无硬件实现**、不声称板端加速。
- 实板数据须在 G32S107 上交叉编译 `board_entry.c` + 公开库源码，接入真实
  `sys_time_get_us()` 与串口/shell 文本回调后独立采集；该步骤不在本目录自测内。

## 已知限制

- 固定静态内存上限 < 6 MiB，因此不支持大于 480x854 / pitch 512 的额外量级。
- 仅测单缓冲同步 CPU 路径；未覆盖 `graphics565_swapchain`/DPU/V0 异步栅栏。
- 3D 实心黄金为逐像素独立边函数+z 缓冲参考；3D 场景纹理/透视黄金使用公开库
  `GRAPHICS3D_REFERENCE` 与 `GRAPHICS3D_INCREMENTAL` 互校验（仅覆盖像素/深度与统计）。
- 本目录只读现有公开源码，不依赖特定编译器；主机入口在 POSIX/Windows 下均可用
  `cc`/`clang` 复验，实际计时数值随主机、编译器与优化级别变化，不代表板端性能。
