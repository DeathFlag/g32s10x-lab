# THE HUB · 把一个窗口放到手边的小屏上

用 USB 连接电脑和 G32S107 开发板，在电脑上选一个窗口，小屏就能跟着显示。回到小屏主页，可以看时钟、调亮度、切歌，或打开音乐空间看歌词和频谱。

**[下载 Windows x64 连接中心 1.0.16.0 公测版](https://github.com/DeathFlag/g32s10x-lab/releases/download/hubdisplay-v1.0.16.0-beta.1/THE-HUB-Windows-x64-1.0.16.0.zip)** · [SHA-256 校验值](https://github.com/DeathFlag/g32s10x-lab/releases/download/hubdisplay-v1.0.16.0-beta.1/SHA256SUMS.txt) · [发行说明](https://github.com/DeathFlag/g32s10x-lab/releases/tag/hubdisplay-v1.0.16.0-beta.1)

**已预装 THE HUB**　完整解压后双击 `HubDisplay.exe`。[第一次投屏图解](docs/first-share.md) · [故障排查](docs/help.md)

**空白板或版本不明**　[固件烧录与恢复](docs/board.md)

**我要改源码**　[板端与主题](docs/firmware.md)　·　[Windows 程序](host/display/DEVELOPMENT.md)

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
| 电脑 | Windows 11 x64，连接中心 HubDisplay 1.0.16.0。可选音乐助手 HubMusic 2.26.0 |
| 板和屏 | 一块配套 G32S107。公开配置面向 G32S107 EVB、480 × 854 的 TFT050_V30A05T 和 GT9XX 触摸。其他板型或屏幕需另行核对 |
| 板内程序 | THE HUB `2.25.2-hslo` 高速版，视频支持 AUTO。主题操作以双主题版为例 |
| 连接 | 按板卡说明供电，使用 USB 数据线。电脑要能打开视频接口。[首次连接或安装帮助](docs/help.md#视频接口没有就绪) |

## 主题

双主题版每次开机先显示 **Endfield 1.2.0**，点「切换主题」可换成 **AETHER 4.1.0**。还没收到电脑时间时，`UPTIME` 表示本次开机经过的时间。

- [Endfield](ui/themes/endfield/) 用带余辉的数字管显示时间，分区显示读数。
- [AETHER](ui/themes/steampunk/) 使用象牙色表盘、烤蓝钢指针和开放式摆轮。悬浮球和音乐空间随主题换色。
- [掌上光追](ui/themes/handheld_rt/)和[基础模板](ui/themes/template/)各自独立构建，不在双主题切换列表里。

AETHER 的衬线数字源自 Baskervville。字体与衍生字形适用 [SIL Open Font License 1.1 和随附版权声明](ui/themes/steampunk/Baskervville-OFL.txt)。

## 接下来可以做什么

[学会触摸和手势](docs/daily.md#投屏时的手势) · [播放声音和显示歌词](docs/daily.md#听声音和看频谱) · [设置自启或升级](docs/daily.md#换目录升级或移除) · [配置独立桌面](docs/extend.md) · [Windows 连接中心与离线指南](host/display/README.md)

[返回仓库首页](../../README.md)
