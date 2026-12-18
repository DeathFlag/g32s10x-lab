[THE HUB](../README.md)　/　开发者　·　[Windows 构建](../host/display/DEVELOPMENT.md)　·　[烧录与恢复](board.md)

# 构建板端固件与核对 USB 接口

只想投屏请从[第一次投屏](first-share.md)开始。本文面向集成 G32S107 SDK 的开发者，说明 **THE HUB 2.25.2** 的源码边界。Windows 连接中心和板端应用可分别开发。

## 先检查依赖

公开仓库提供应用源码与配置，未包含配套 SDK、完整字模和可烧录镜像。先按[君正获取说明](https://forum.ingenic.com/official-docs/id-67.html)查看[官方 IMDE SDK](https://github.com/ingenic-official/MCU-IMDE-SDK)，再向板卡或固件提供方核对适配版本、合法资源及接口补充文件。

**公开 SDK 需要核对适配差异。** 2026-12-16 查阅的[官方复合设备头文件](https://github.com/ingenic-official/MCU-IMDE-SDK/blob/main/code/include/usb/gadget_display_uac_hid.h)名为 `gadget_display_uac_hid.h`。本应用引用 `usb/gadget_display_uac1_hid.h`，还调用前者未声明的 `gadget_std_hid_status`、`gadget_std_hid_write` 和 `gadget_std_hid_idle`。仅重命名头文件无法补齐实现和描述符。未确认这些依赖时，不能假定公开 SDK 可直接构建公测固件。

在单独的 SDK 工作副本中，按[仓库集成说明](../../../sdk/README.md)把整个 `apps/usb_display/` 映射为 `app/usb_display/`。同时把 [公共图形库](../../../libs/graphics/) 映射为 `code/middleware/graphics/`，保留 `include/` 目录结构。THE HUB 只用其中的像素处理头文件，原有视频帧缓冲管理和 JPEGD 解码流程保持不变。下面的资源路径相对于应用目录。

- **板级和启动**　以 [EVB 配置](../g32s107_evb_usb_display_defconfig)为起点，核对 32 MiB 内存布局、APS256XXN 对应 SPL、实际存储与启动介质。保留配套 SDK 的启动文件校验。
- **显示与音频**　对照 [CMake 检查](../CMakeLists.txt)核对 TFT050_V30A05T、DPU、DSI、帧缓冲、Shell、Audio Core、应用接管的 EVB 音频板级实现、PWMA 和 DMA。另查板级配置中的 GT9XX 触摸。
- **复合 USB**　启用 `CONFIG_USB_GADGET_DISPLAY_AUDIO_HID`，核对下节的显示、音频、控制与标准输入。高速目标不强制全速，实际协商速率另验。
- **公共字模**　[绘图入口](../ui/core/hub_draw.c)需要 `usb_display_font.h` 和 `ui/core/fonts/hub_font_cn.h`。这两个文件未随应用提供。
- **其他资源**　[掌上光追](../../../sdk/versions/handheld-rt-1.20.71.md)另需 `ui/themes/handheld_rt/rt_font_cn.h`。可选扩展歌词字模为 `ui/core/fonts/music_cn.h`。按功能核对 JPEG、网络、存储和音乐库依赖。

## Windows 如何识别这块板

[设备枚举](../host/display/inventory.hpp)和[实际打开接口](../host/display/wire.hpp)分开检查。目标为单板 `VID_A108&PID_AD13`，设备序列字符串 `ad100`。各功能应属于同一复合设备。

- **MI_00 视频**　WinUSB，接口号 0，Bulk OUT 端点 `0x01`。发送器接受 64 或 512 字节最大包，公测按高速版准备。接口 GUID 为 `{8237B03F-1FDB-44BD-8222-D1DB087A2428}`，要求能唯一枚举并独占打开。
- **MI_01 控制**　厂商 HID，协议 3。能校时与能上报视频 AUTO 是不同条件。
- **MI_02 / MI_03 音频**　UAC1。**MI_04 输入**使用标准 HID，保留触摸与媒体控制。[输入实现](../usb_display_input.c)
- **首次绑定**　检查配套 SDK 复合设备的 Microsoft OS 描述符。MI_00 要有 `WINUSB` 兼容 ID 和注册上述 GUID 的扩展属性，或由配套签名 INF 提供相应支持。已有绑定的电脑能用，不能证明新系统首次绑定成功。[用户侧排查](help.md#视频接口没有就绪)

## 选择主题并构建

[主题构建逻辑](../ui/theme_build.cmake)优先使用 `HUB_THEME`。缓存为空时读取 [theme_config.json](../theme_config.json)，当前默认是单主题 `endfield`。想在板上切换，需显式选 `bundle`。

| HUB_THEME | 入口和用途 |
| --- | --- |
| `bundle` | [双主题选择](../ui/hub_theme.h)，共享工作内存，启动默认 Endfield |
| `endfield` | [Endfield 1.2.0](../ui/themes/endfield/theme.json)，数字管和局部刷新 |
| `steampunk` | [AETHER 4.1.0](../ui/themes/steampunk/theme.json)，机械表盘与摆轮。保留 [Baskervville OFL 1.1](../ui/themes/steampunk/Baskervville-OFL.txt) |
| `handheld_rt` | [独立光追主题](../ui/themes/handheld_rt/theme.json) |
| `template` | [新主题模板](../ui/themes/template/theme.json)，清单声明版本、API、源文件和控件 |

先按[官方 IMDE 环境说明](https://forum.ingenic.com/official-docs/id-66.html)准备工具链。在配套 **SDK 根目录**的 Linux 或 WSL 终端运行。`use-defconfig` 会写入当前副本的配置，先保存原配置。任一命令失败就先排除该项问题。

~~~sh
source tools/imde/env.sh
imde doctor
tools/imde/bin/imde use-defconfig app/usb_display/g32s107_evb_usb_display_defconfig
tools/imde/bin/imde -D SDK_APP_DIR=app/usb_display -D HUB_THEME=bundle configure
tools/imde/bin/imde build
cat build/artifacts/hub-theme.json
~~~

### 区分常规构建和公测高速固件

两者的[核心版本](../ui/core/hub_version.h)都是 `2.25.2`，双主题清单中的 `theme` 都是 `bundle`，`api` 都是 `1`。请按手中镜像核对 `hub-theme.json` 的 `theme_version` 字段。

| 构建来源 | 预期的 theme_version |
| --- | --- |
| 按上面的命令构建公开源码，使用默认双主题版本规则 | `2.25.2` |
| 本版配套的公测高速镜像 | `2.25.2-hslo` |

只选 `bundle` 不会自动得到公测高速镜像。清单在配置时就已生成，仍须确认编译成功、待写入文件与本次产物一致。USB 实际协商速率要另行核实。

## 分层验证

**只看 AUTO 协议**　安装 Python 3 与 NumPy，在本仓库根目录运行，无需板卡。

~~~sh
python -m unittest discover -s apps/usb_display/hub_tests -p test_auto_host.py
~~~

**检查模拟板端逻辑**　在已集成应用和字模的 SDK 根目录，使用 Linux、GCC（含 ASan、UBSan）、CMake 和 Python 3。脚本会取用 SDK 的帧缓冲头文件等依赖。

~~~sh
python3 app/usb_display/hub_tests/run_firmware_tests.py --theme bundle
python3 app/usb_display/perf_tests/run_tests.py --sdk-root .
~~~

### 验证启动和身份

拿到本板写入及恢复方案后，再按[烧录说明](board.md)操作。确认写入成功，复位后观察**本次**启动。支持调试串口的原厂 EVB 可参照[官方入门说明](https://forum.ingenic.com/official-docs/id-834.html)查看 UART0，115200、8N1。

1. **启动**　查[应用入口](../main.c)的 `usb_display: autostart done, waiting for host frames` 与预期主页。仅有启动输出还不能确认具体构建。
2. **身份**　在已配置好的板端 Shell 执行 `usb_display status`。对照本次写入镜像的清单，核实[状态字段](../usb_display_hub.c)中的 `HUB v2.25.2`、`theme=bundle` 和完整的 `theme_version`。公测高速版应读到 `theme_version=2.25.2-hslo`。刚复位且未切换主题时应为 `active_theme=endfield`。若同一版本有多个构建，还须比对独立构建标识或校验镜像回读结果。只看到时钟或核心版本时，镜像身份仍待确认。
3. **实际功能**　按[首次投屏](first-share.md)核对选源、变化、停止和旧图。主机写入完成、板端 `video_valid`、显示提交与人眼看到的画面分别记录。断线后要重新授权。

## 阅读视频和音乐代码

- [帧协议](../usb_display.h)与[板端收包](../usb_display.c)支持 AUTO。大范围变化可用 MJPEG，板端解码为 NV12。稳定画面可用 RGB565，局部更新校验底图序号，定期用完整帧同步。接收与媒体处理分开，新完整帧可替换排队的旧帧。具体编码由发送端选择。
- [手势识别](../ui/core/hub_state.c)按显示方向处理，边缘带 18 像素，在 300 ms 内沿主方向移动至少 48 像素。[普通触摸](../usb_display_touch.c)保留给主机。音量、亮度和切歌提示会保存并恢复受影响的 RGB565 或 NV12 区域。
- [频谱](../usb_display_spectrum.c)从 USB 音频提交的 PCM 取样，定点 FFT 生成 32 段读数。主机可同步曲目信息、封面、歌词和频谱。JPEG 封面取决于解码能力。[板端音乐库](../usb_display_library.c)可读配套 SD 卡中的资料。

## 接入旧控制台

这个入口只给已有 `g32_console.py` 的开发者。将 [host 中的 Python 模块](../host/)放在原控制台入口旁。在备份副本中用 `git apply --check` 检查 [AUTO 适配补丁](../host/g32_console-auto.patch)能否匹配，再决定是否应用。原控制台不在公测 ZIP 中。

调试前先停止共享，退出独立音乐助手，在连接中心点「暂停并交接」。关掉旧控制台后再点「恢复连接」。使用原生 [Windows 连接中心](../host/display/README.md)无需应用补丁。

[Windows 的构建和兼容性](../host/display/DEVELOPMENT.md)　·　[返回 THE HUB](../README.md)
