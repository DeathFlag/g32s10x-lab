# 二维图形

RGB565 绘制、区域裁剪、帧缓冲交换和主机测试。SDK 组件目录为 `code/middleware/graphics/`。

## 在现有绘制循环中使用公共库

已经自己管理帧缓冲的应用，可以只引入 `include/` 下的头文件。在 CMake 中引入本目录的 `CMakeLists.txt` 后调用 `graphics565_pixels_link(目标名)`，也可以直接添加头文件搜索目录。此用法不需要链接显示交换链、V0、TNPU 或 THE HUB。

| 需要处理的内容 | 函数及参数 |
| --- | --- |
| 带 8 位透明通道的图标 | [graphics565_mask_blend_a8](include/graphics565_mask.h) 接收 0～255 的字节遮罩，整体不透明度取 0～32 |
| 缓存字形和渐变动画 | [graphics565_mask_blend_q8](include/graphics565_mask.h) 接收 0～256 的 16 位遮罩，整体不透明度也取 0～256。先将覆盖率和不透明度相乘再除以 256，最后舍入到 32 级权重 |
| 整行贴图或半透明纯色 | [graphics565_blend_span_q8](include/graphics565_pixels.h) 的不透明度取 0～256。源指针为 `NULL` 时使用传入的 RGB565 颜色 |
| 拷贝和精确调光 | `graphics565_copy_pixels` 直接拷贝，`graphics565_copy_brightness` 按目标亮度与缓存亮度的百分比之比逐通道向下取整，超出范围时饱和。缓存亮度为 0 时只拷贝 |
| 抗锯齿边缘 | `graphics565_coverage_q8` 将以 1/256 像素计的左闭右开区间分成左右边缘及中间实心段，支持负坐标。两端在同一像素时只画一次左端 |
| 模糊、混色与抖动 | [graphics565_blur_axis_rgb888](include/graphics565_blur.h) 处理连续的 `0x00RRGGBB` 数组，半径可选 4 或 5。水平和垂直各执行一次，交换两块独立缓冲。最后用 `graphics565_dither_rgb888` 在固定屏幕坐标量化到 RGB565 |

例如，将静态背景调至 80% 亮度，再使用图标自己的 8 位透明通道叠加一行。反复调节时始终从原图取色，避免多次量化。

```c
#include "graphics565_pixels.h"

void draw_icon_row(uint16_t *out, const uint16_t *background,
                   const uint16_t *icon, const uint8_t *alpha, unsigned width)
{
    graphics565_copy_brightness(out, background, width, 80, 100);
    graphics565_mask_blend_a8(out, icon, alpha, width, 32);
}
```

按行传入已经裁剪的有效内存和像素数。颜色源和目标可以完全相同或互不重叠，遮罩应独立存放。调用方负责行距、缓冲生命周期和显示同步。支持 128 位 AIE 时自动使用向量代码，短段或对齐不满足时有标量处理。两种遮罩的舍入规则不同，保留原始素材的取值范围。

在本目录用 GCC 或 Clang 运行[独立像素测试](tests/pixels.c)，第二次编译在主机模拟向量运算。

```sh
cc -std=c11 -O2 -Iinclude tests/pixels.c -o /tmp/graphics-pixels && /tmp/graphics-pixels
cc -std=c11 -O2 -DGRAPHICS565_MASK_VECTOR_TEST -Iinclude tests/pixels.c -o /tmp/graphics-vector && /tmp/graphics-vector
```

## 选择显示方式

G32S107 的 480×854、50 Hz 连续扫描屏优先使用双页同步。渲染线程独占一个写页，绘制前调用 `graphics565_swapchain_acquire`，完成后调用 `graphics565_swapchain_present` 或 `graphics565_swapchain_present_damage`。放弃绘制时调用 `graphics565_swapchain_discard`。应用切换或暂停前等待 `graphics565_swapchain_wait_idle` 成功。提交失败后不要复用已交给显示控制器的页。

- 每个紧凑 RGB565 页占 819,840 B。双页合计 1,639,680 B。调用 `graphics565_swapchain_init(fb, false)` 可选双页。
- 绘制接近一帧时间且有足够内存时，可在 SDK 实际提供三个独立页的条件下调用 `graphics565_swapchain_init(fb, true)`。第三页增加 819,840 B，另需呈现线程和栈。通过 `graphics565_swapchain_measure` 返回的 buffers、asynchronous 检查实际模式。页数不足或创建线程失败时回到双页。已分配三页时，用 `graphics565_swapchain_set_async(false)` 排空并切回同步，第三页仍占内存。
- 图形演示集与弹球等实时图形应用的显示适配在额定 792 MHz 配置下默认申请两页。显式编译定义 `GRAPHICS565_ALLOW_TRIPLE=1` 可允许三页请求，SDK 需要提供 `fb_dpu_register_buffers` 和足够的帧存。普通双页 SDK 可直接使用默认设置。
- 同一固定场景的实板短测中，三页异步将独立呈现率从约 26 提高到 49 次/s，系统忙时约从 50% 提高到 96%。图形演示集用双页已经接近 50 次/s，固定输入至目标页扫描结束的 P95 为 19.7 ms，三页异步为 46.2 ms。扫描计时未包含面板发光和触摸传感器延时。

`graphics565_swapchain_observe` 可以按需读取排队、等待、提交与退役计数。取两次快照做无符号差分，定位等待或错误。SITE 只有在各页物理区间连续、互不重叠且目标页内地址前进时用于确认。其他情况等待帧结束计数推进。区域恢复只减少 CPU 重绘，显示提交沿用 SDK 的整层同步。

## 遮罩混合

支持 128 位 AIE 的工具链默认加速满足长度和对齐条件的 RGB565 遮罩混合。密集遮罩基准的中位数约从 21.57 ms 降到 6.36 ms。短段和无法对齐的区间用标量路径，沿用原有精度与舍入，无需额外帧存。编译定义 `GRAPHICS565_AIE_MASK=0` 可关闭。可运行[主机基准](../../benchmarks/graphics_ops/)和[交换链回归](tests/swap/)检查集成。
