# 掌上光追 1.20.71 的板端配置

实板验收使用 G32S107 EVB、APS256XXN 32 MiB PSRAM 和 480×854 屏幕。

在包含 THE HUB 公共应用和板级适配的 SDK 中，使用 `SDK_APP_DIR=app/usb_display` 和 `HUB_THEME=handheld_rt`。主题位于 `app/usb_display/ui/themes/handheld_rt/`。中文字模使用集成方提供的 `rt_font_cn.h`。

[SDK 集成](../README.md) · [优化工作报告](../../docs/handheld-rt-optimization-2026-12-04.md)
