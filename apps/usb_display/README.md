# THE HUB · 把一个窗口放到手边的小屏上

用 USB 连接电脑和 G32S107 开发板，在电脑上选一个窗口，小屏就能跟着显示。回到小屏主页，可以看时钟、调亮度、切歌，或打开音乐空间看歌词和频谱。

**[下载 Windows 单文件副屏控制台 V3 (`THE_HUB_Console_V3.exe`)](https://github.com/DeathFlag/g32s10x-lab/releases/download/the-hub-v2.26.4/THE_HUB_Console_V3.exe)** · [板端固件 `2.26.4-hslo` (60 Hz)](https://github.com/DeathFlag/g32s10x-lab/releases/download/the-hub-v2.26.4/THE-HUB-v2.26.4-hslo-spl_with_zero.bin) · [SHA-256 校验值](https://github.com/DeathFlag/g32s10x-lab/releases/download/the-hub-v2.26.4/SHA256SUMS.txt) · [发行说明](https://github.com/DeathFlag/g32s10x-lab/releases/tag/the-hub-v2.26.4)

**已预装 THE HUB**　下载单个 `THE_HUB_Console_V3.exe` 双击即用（免装 Python、内置 MS OS 1.0 免 Zadig、主界面支持一键切换 `2× 超采样 / CAS 锐化 / 4:2:2 色彩`）。[单文件与源码说明](host/console/README.md) · [故障排查](docs/help.md)

**空白板或版本不明**　[固件烧录与恢复](docs/board.md)

**我要改源码**　[板端与主题](docs/firmware.md)　·　[Windows 舰桥控制台源码 (`host/console`)](host/console/README.md)　·　[C++ 极简连接中心 (`host/display`)](host/display/DEVELOPMENT.md)

<p align="center">
  <a href="docs/images/ready.png"><img src="docs/images/ready.png" width="42%" alt="连接就绪。视频接口已绑定，可以选择窗口或屏幕"></a>
  <a href="docs/images/sharing.png"><img src="docs/images/sharing.png" width="42%" alt="正在分享记事本。底部可以核对来源和停止共享"></a>
</p>

<p align="center"><sub>连接中心 1.0.16.0 界面示意图 · 左为就绪，右为共享中 · 点图放大</sub></p>

## 先选一种用法

- **镜像**　电脑和小屏看同一个窗口或同一块屏幕，桌面大小不变。首次只试记事本，看到 `123` 变为 `1234` 后，点「停止共享」并检查小屏。无需虚拟显示驱动。
- **扩展（实验性）**　想把窗口拖出主屏时，先给 Windows 增加一块虚拟屏，再把那一整屏分享给小屏。需要第三方驱动，结束后要[手动断开虚拟屏](docs/extend.md#恢复原来的桌面)。

**收起连接中心后仍可能在共享。** 只用无敏感内容测试。电脑显示已发送后，仍要亲眼看小屏是否更新、停止后旧图是否消失。

## 这份指南适合哪些设备

| 项目 | 本版使用范围 |
| --- | --- |
| 电脑 | Windows 10/11 x64，单文件副屏控制台 `THE_HUB_Console_V3.exe`（曜石香槟金 2× 超采样界面，支持 60 Hz 虚拟屏、2× 超采样 `1708×960`、无振铃 CAS 锐化与 `4:2:2 Q95` 实时开关，源码见 [`host/console/`](host/console/)）。也保留实验性 C++ 连接中心 [`host/display/`](host/display/) |
| 板和屏 | 一块配套 G32S107。公开配置面向 G32S107 EVB、480 × 854 的 TFT050_V30A05T（已激活 60 Hz 物理刷新）和 GT9XX 触摸。其他板型或屏幕需另行核对 |
| 板内程序 | THE HUB `2.26.4-hslo` 60 Hz 高速版，支持 DPU 硬件全量程 BT.601 CSC、硬件 `JPEG 4:2:2` → `YUYV` 直出（向下兼容 4:2:0 `NV12`）、横竖屏自动旋转 FPS OSD、0 ms 触摸直通与 HID 远程主题/浮球控制 |
| 连接 | 按板卡说明供电，使用 USB 数据线。Win10/11 自动免驱绑定。[首次连接或安装帮助](docs/help.md#视频接口没有就绪) |

## 主题

当前源码的双主题高速版候选为 THE HUB 2.26.6-hslo。开机默认进入 **ANCHOR 1.3.0**，可从板端或 PC 控制台切换到 **AETHER 5.1.1 黑金机械计时仪**。顶部下载链接仍对应已发布的 2.26.4-hslo。

- [ANCHOR 1.3.0](ui/themes/endfield/) 舰桥战术风格，带余辉的数字管显示时间，分区显示读数。
- [AETHER 5.1.1](ui/themes/steampunk/) 用金色时针和银色分针读时，未校时时显示开机时长。十点位双齿轮和六点位摆轮随时间连续运动。音量和亮度可在副屏设置中拖动调节。电脑音量以百分比显示，本地增益用 dB 表示。
- [基础模板](ui/themes/template/)供独立主题二次开发参考。

构建时选择双主题 `HUB_THEME=bundle` 或独立主题 `HUB_THEME=steampunk`（别名 `aether`）。`usb_display status` 分开显示构建版本和活动主题。独立版隐藏主题切换入口。

静态图、布局和读数蒙版已随源码提供。在主题目录用 Python 3.10+、Pillow、NumPy 运行 `python generate_photo_assets.py --fonts <字体目录>` 可重新生成。字体目录包含 `NotoSansSC-VF.ttf`、`NotoSerifSC-VF.ttf`。字形许可见 [Noto](ui/themes/steampunk/Noto-OFL.txt) 和 [Baskervville](ui/themes/steampunk/Baskervville-OFL.txt)。

## 接下来可以做什么

[学会触摸和手势](docs/daily.md#投屏时的手势) · [播放声音和显示歌词](docs/daily.md#听声音和看频谱) · [设置自启或升级](docs/daily.md#换目录升级或移除) · [配置独立桌面](docs/extend.md) · [Windows 连接中心与离线指南](host/display/README.md)

[返回仓库首页](../../README.md)
