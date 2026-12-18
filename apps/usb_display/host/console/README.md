# THE HUB V3 PC 控制台（Anchorage Bridge）源码与单文件打包说明

本目录包含 **THE HUB V3** PC 端副屏控制台的完整源代码、网易云进程音频采集组件源码以及单文件 `.exe` 构建脚本。

## 1. 普通用户直接使用（单文件免安装）

- 直接下载运行发布包里的单个 **`THE_HUB_Console_V3.exe`** 即可，**不需要任何附带文件夹、不需要安装 Python、不需要 Zadig**。
- Windows 10/11 插上刷入 V3（`2.26.0-hslo`）固件的副屏后，系统会通过内置 **MS OS 1.0 描述符**自动绑定 WinUSB、标准 HID 触摸与 UAC1 音频。
- 全新电脑首次打开会自动弹出「首次接入与安装向导」：
  - 想零驱动立刻用 → 选 **「免驱桌面镜像开始」**；
  - 想用独立扩展副屏 + 副屏精准触摸 → 按向导提示安装开源 Virtual Display Driver (VDD) 并点击「修复 / 启用虚拟屏」。

## 2. 源码目录结构

| 文件 | 作用 |
| --- | --- |
| `g32_console.py` | 控制台主程序（USB 2.0 高速投屏、1ms 高精度 60 FPS 定时、DXGI/GDI 采集、自动光标合成、VDD 分辨率管理、90°/270° 旋转、首次安装向导） |
| `anchorage_scene.py` | 原创舰桥 × 母港罗盘矢量/光栅主界面（1280×720 响应式设计空间） |
| `hub_bridge.py` | 板端 HID 双向控制通道（时间同步、音量同步、远程切主题 `ANCHOR ⇄ AETHER`、远程悬浮球开关） |
| `hub_music.py` / `hub_music_assets.py` / `hub_music_source.py` | 网易云音乐实时识别、8192 点 32 段频谱、歌词与 Q95 JPEG / 无损 RGB565 封面推送 |
| `hub_volume.py` | 纯 ctypes Windows Core Audio 主音量读写（无额外依赖） |
| `usb_display_stream.py` | AF 混合帧协议（MJPEG + AUTO 智能局部无损锐化 + 全速保护） |
| `G32MusicCapture.cs` / `G32MusicCapture.exe` | 网易云单进程 WASAPI 环回音频采集器（打包时已封入单文件 `.exe` 内部） |
| `build_onefile.py` | 一键打包单文件 `.exe` 的 PyInstaller 构建脚本 |

## 3. 从源码运行或二次开发打包

```powershell
# 1) 安装依赖（Windows Python 3.10+）
pip install -r requirements.txt

# 2) 直接从源码启动
python g32_console.py

# 3) 修改代码后重新打包为独立单文件 .exe
python build_onefile.py --clean
```

单文件构建产物默认输出在 `artifacts/THE_HUB_Console_V3.exe`。用户配置（歌词偏移、封面画质、首次引导状态）会自动保存在 `%LOCALAPPDATA%\G32_Console\`，升级单文件 `.exe` 不会丢失配置。
