# 掌上光追 1.20.71 的 SDK 基线

实板验收使用 G32S107 EVB、APS256XXN 32 MiB PSRAM 和 480×854 屏幕。SDK 组件的基线提交见下表，另配合本地适配与构建配置。

| SDK 仓库 | Git 提交 |
| --- | --- |
| proj | `eda9f7a63947cd0d3c09c1bfe8185b89afa5a866` |
| app | `79660dc44c4db656bb2900d6f82122ef89e92c7f` |
| components | `bb9a8ac423cf33ec01628496895159a60f63ce6f` |
| test | `610db78006da9426cba58fd07a7b7a56fbd03383` |

将本仓的主题文件集成到 SDK 里受支持的 THE HUB 工程的 `app/usb_display/ui/themes/handheld_rt/`。该工程还需提供其公共 UI、输入和前台显示接口，以及与板卡匹配的 DPU、USB 适配和启动文件。主题文字绘制包含一个 `rt_font_cn.h` 输入，可由集成方用获准使用的字体生成或提供相同接口的字模。

SDK 构建入口使用 `SDK_APP_DIR=app/usb_display` 和 `HUB_THEME=handheld_rt`。用于实板跑分的固件还包含上述工程的其他构建输入。主机回归可直接从根目录运行。
