# THE HUB / USB Display

THE HUB 是 G32S107 上的 USB 显示、触摸和音频应用，也提供可独立构建的板载主题。SDK 应用目录为 `app/usb_display/`。公共绘制需要 `usb_display_font.h` 和 `ui/core/fonts/hub_font_cn.h`，各主题的其他外部资源按 `theme.json` 准备。目录映射见 [SDK 集成](../../sdk/README.md)。

## AETHER 3.0.1

AETHER 的构建标识为 `steampunk`。钢色表盘、雕刻标题、齿轮、摆轮和遥测仪表由程序绘制。两套逻辑布局通过公共坐标变换支持四个旋转方向。收到时钟同步后显示同步时间，离线时显示自开机起的计时（`UPTIME`）。

首页缓存 480×854 的 RGB565 底图。三个显示缓冲区分别跟踪需要恢复的矩形，表针和仪表更新时只重绘变化区域。旋转、亮度改变或切页时重新铺底。设置页也缓存底图，控件静止时沿用已提交的画面。

公共填充、合成、缩放和玻璃材质支持 128 位 AIE 向量路径。无 AIE 的构建使用标量实现。

## 板端构建

在配套 SDK 根目录选择适合目标板的 PSRAM、面板和启动配置。以下命令选择 AETHER。其他主题可用 `endfield`、`handheld_rt` 或 `template`，名称与 [主题目录](ui/themes/) 一致。

~~~sh
tools/imde/bin/imde -D SDK_APP_DIR=app/usb_display -D HUB_THEME=steampunk configure
tools/imde/bin/imde build
~~~

## 主机回归

将应用放入 SDK 的 `app/usb_display/` 后，在 SDK 根目录用 Linux、GCC 和 Python 3 运行以下命令。测试覆盖主题绘制、帧提交、帧队列、主题选择和音频。性能回归覆盖 USB 帧处理、计数和内存统计。

~~~sh
python3 app/usb_display/hub_tests/run_firmware_tests.py --theme steampunk
python3 app/usb_display/perf_tests/run_tests.py --sdk-root .
~~~

[掌上光追](ui/themes/handheld_rt/)的算法测试也可以从本仓的[主机回归入口](../../README.md#快速开始)独立运行。
