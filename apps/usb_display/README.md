# THE HUB / USB Display

G32S107 上的 USB 副屏、触控和音频应用。HUB 2.25.2 可以把 **AETHER 4.1.0** 和 **Endfield 1.2.0** 编入同一固件，在板上直接切换。双主题固件每次启动默认进入 Endfield。没有主机校时时，两个主题都以 `UPTIME` 显示开机后的计时。

## 主题

| 主题 | 构建标识 | 画面与交互 |
| --- | --- | --- |
| AETHER | `steampunk` | 象牙珐琅表盘、烤蓝钢指针和开放式摆轮。表针、齿轮与遥测分别更新。 |
| Endfield | `endfield` | 带余辉的数字管、分区遥测和青黄配色。时钟与读数使用局部重绘。 |
| 双主题 | `bundle` | AETHER 和 Endfield 共用显示及主题工作内存。两套主题提供主题切换键和配对选项。切换后悬浮球和音乐空间也会更新配色。 |
| 掌上光追 | `handheld_rt` | 独立的触屏光追场景与屏保。 |
| 基础主题 | `template` | 供新主题参考的独立入口。 |

AETHER 的衬线数字由 Baskervville 生成。字体及其衍生字形适用 SIL Open Font License 1.1，版权声明随代码提供。[Baskervville 许可证](ui/themes/steampunk/Baskervville-OFL.txt)

## 副屏与视频手势

主机选择 `AUTO` 时，大范围变化走 MJPEG，稳定画面可以切到 RGB565。小范围更新可以发送带序号的 RGB565 矩形。设备核对底图序号后才应用矩形，主机定期用完整画面同步。固件把 USB 接收和媒体处理分开，让新到的完整帧可以替代队列中尚未处理的旧帧。

| 投屏操作 | 手势 |
| --- | --- |
| 打开主页 | 从右边缘向左，或从底边缘向上 |
| 下一首 | 从上边缘向右 |
| 上一首 | 从上边缘向左 |

边缘以当前显示旋转为准。手势从距边缘 18 像素以内开始，在 300 ms 内移动至少 48 像素。普通触摸继续发给主机。固件也提供标准 HID 输入，处理触控及媒体控制。设置中的 `ORB ON / OFF` 控制悬浮球。音量、亮度和切歌提示在顶部短暂出现，叠加前后的 RGB565 或 NV12 底图按受影响区域保存和恢复。

## 音乐空间

固件从 USB 音频已提交的 PCM 取样，使用定点 FFT 绘制 32 段频谱。主机模块负责曲目信息、封面、歌词和可选频谱。支持 JPEG 解码时可以发送 JPEG 封面，兼容路径继续使用原格式。音乐库可从 SD 卡读取已保存的内容。连上配套主机后可同步曲目状态、封面和歌词，板载 PCM 频谱可独立显示。

连接已有 Windows 控制台时，把 [host/](host/) 中的 Python 模块放到控制台入口旁。已有的 `g32_console.py` 可以通过目录中的 [AUTO 适配补丁](host/g32_console-auto.patch) 接入新版流协议。应用前可用 `git apply --check` 核对控制台版本是否适配。

## Windows 连接中心公测

Windows 11 x64 用户可使用 HubDisplay 1.0.16.0，手动选择窗口或屏幕并再次确认。只在无敏感内容的测试环境使用。请先核实单板固件 2.25.2-hslo、AUTO 模式和已有的 MI_00 WinUSB 绑定及接口 GUID。新电脑自动绑定依赖 SDK 复合 USB 的 Microsoft OS 描述符，首次免安装尚未验证。镜像无需虚拟显示驱动。若需独立桌面，可按随包指南配置可选 VirtualDrivers 26.12.3，再选择虚拟整屏。停止传输后须手动断开虚拟屏。停止后检查板上画面，超时或断开后须重新选择。托盘不可用时从任务栏返回连接中心。

[用户指南](host/display/BASIC.md) · [从源码构建](host/display/DEVELOPMENT.md)

公测包不提供自动插拔扩屏、专用触摸映射或驱动安装。Windows 压缩包不含固件。板端源代码需要配套 SDK 和字模。实验性间接显示驱动的范围见[开发者说明](host/display/README.md)。

## 板端构建

按 [SDK 集成说明](../../sdk/README.md) 将本项目放到 `app/usb_display/`。公共绘制需要 `usb_display_font.h` 和 `ui/core/fonts/hub_font_cn.h`。掌上光追还需要 `ui/themes/handheld_rt/rt_font_cn.h`。使用与目标板的 PSRAM、面板和启动介质匹配的板级配置。

从 SDK 根目录选择双主题并构建。单主题固件可改用上表中的对应标识。

~~~sh
tools/imde/bin/imde -D SDK_APP_DIR=app/usb_display -D HUB_THEME=bundle configure
tools/imde/bin/imde build
~~~

## 主机回归

将应用和配套字模放入 SDK 后，可在 Linux、GCC 和 Python 3 环境运行固件主机回归。

~~~sh
python3 app/usb_display/hub_tests/run_firmware_tests.py --theme bundle
python3 app/usb_display/perf_tests/run_tests.py --sdk-root .
~~~

只验证主机 AUTO 帧协议时，在本仓安装 NumPy 后可运行以下命令。

~~~sh
python -m unittest discover -s apps/usb_display/hub_tests -p test_auto_host.py
~~~
