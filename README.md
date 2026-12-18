<h1 align="center">G32S10X Lab</h1>

<p align="center"><strong>G32S107 开发板上的实时图形、触屏应用与端侧计算</strong></p>

<p align="center">
  <a href="#快速开始">快速开始</a> ·
  <a href="apps/usb_display/README.md">THE HUB</a> ·
  <a href="#项目导航">项目导航</a> ·
  <a href="#space-sandbox">Space Sandbox</a> ·
  <a href="#代码架构">代码架构</a> ·
  <a href="#板端构建">板端构建</a> ·
  <a href="#实板数据">实板数据</a> ·
  <a href="#常见问题">常见问题</a>
</p>

<p align="center">
  <img src="docs/media/handheld-rt-showcase.png" width="932" alt="掌上光追的双球与八球场景，展示镜面倒影、棋盘地面和软阴影">
</p>

<p align="center"><sub>掌上光追 1.20.71 的主机参考画面 · 左为双球场景，中、右为八球屏保的不同视角</sub></p>

---

这里收录了同一块开发板上的 **10 个应用与固件入口、3 个共用组件、4 组专项测量**，以及图像计算、启动和缓存实验。可以从独立主机测试入手，也可以选一个板端项目，沿着应用、图形库和 SDK 接口读完整的实现。

> [!IMPORTANT]
> 主机回归只需要常规 C 工具链。板端构建需要配套的 G32S107 SDK、目标板配置和该应用所需的资源，具体见[板端构建](#板端构建)。

## 快速开始

> **我只想用 THE HUB 投屏**　[下载 Windows 单文件控制台 V3（免安装）](https://github.com/DeathFlag/g32s10x-lab/releases/download/the-hub-v2.26.0/THE_HUB_Console_V3.exe) · [Release 发行页与校验值](https://github.com/DeathFlag/g32s10x-lab/releases/tag/the-hub-v2.26.0) · [控制台源码](apps/usb_display/host/console/README.md) · [认识 THE HUB](apps/usb_display/README.md)。已有配套固件的用户下载单个 `.exe` 双击即用。

### 下载源码与运行主机回归

在 Linux 或 WSL 中准备 **CMake 3.16 或更新版本**与支持 C11 的编译器。

```sh
git clone https://github.com/DeathFlag/g32s10x-lab.git
cd g32s10x-lab
sh tools/run-host-tests.sh
```

脚本在临时目录完成编译并运行六组测试。要保留构建目录用于反复运行，可以执行以下命令。

```sh
cmake -S . -B build
cmake --build build
cmake -E chdir build ctest --output-on-failure
```

| CTest 项目 | 验证范围 | 源文件 |
| --- | --- | --- |
| `handheld_rt` | 光线求交、反射、软阴影、缩放、拖动及球体碰撞 | [光追回归](tests/test_handheld_rt.c) |
| `graphics565` | 精灵变换、裁剪、颜色键、遮罩和透明度 | [二维绘制用例](libs/graphics/tests/host.c) |
| `graphics565_damage` | 区域裁剪、合并、背景复制和行填充 | [更新区域用例](libs/graphics/tests/damage_host.c) |
| `graphics3d` | 三角形覆盖、深度、采样和参考路径对照 | [三维用例](libs/graphics3d/tests/host.c) |
| `graphics3d_indexed` | 索引网格及绘制结果 | [索引用例](libs/graphics3d/tests/indexed.c) |
| `mountain_rays` | 山景的射线计算与数据接口 | [射线内核用例](apps/mountain/tests/ray_kernel_test.c) |

植物生命箱和 Space Sandbox 各有独立的 GNU Make 主机回归。从仓库根目录运行对应命令。

```sh
make -C apps/plant_life/host
make -C apps/space_sandbox/host CC=cc LIBS=-lm
```

植物生命箱覆盖生长、经营、存档和输入回放。[Space Sandbox 的 21 项主机测试](apps/space_sandbox/host/)覆盖轨道积分、质量和动量守恒、撞击与潮汐剥离、渲染、触控及屏保切换。

## 项目导航

### 显示、交互与模拟

| 项目 | 从哪里读起 |
| --- | --- |
| [THE HUB](apps/usb_display/) | USB 2.0 高速副屏、触控、音频与音乐空间。[双主题固件 2.26.0-hslo](apps/usb_display/README.md#主题) 默认进入 **ANCHOR 1.3.0**，可切换实拍压缩版 **AETHER 4.2.0**。[Windows 舰桥控制台 V3](apps/usb_display/host/console/README.md) 提供单文件免安装 `.exe` 与完整 Python 源码，支持扩展副屏、桌面镜像、90°/270° 旋转、60 FPS 精确定时、远程切换板端主题与首次安装向导。 |
| [掌上光追](apps/usb_display/ui/themes/handheld_rt/) | 镜面、软阴影、交互视角与双球到八球的屏保，作为 THE HUB 的主题构建。 |
| [植物生命箱](apps/plant_life/) | 触屏种植与经营，包含植物生命周期、土壤、水分、环境模拟和存档。 |
| [山景](apps/mountain/) | 地形渲染、场景模拟与音频，V0 射线任务放在同项目的 [rays_v0](apps/mountain/rays_v0/)。 |
| [Space Sandbox](apps/space_sandbox/README.md) | 实时天体模拟、巨行星潮汐剥离、地表撞击与岩石裂解，可持续演化的三体屏保。 |

**掌上光追**可以转动视角、移动光源、拖动球体。静止后默认细化到 16 采样，屏保通过缓坡滚动、贴地碰撞和错峰回送保持场景运动。要理解实现，可以从 [场景及物理](apps/usb_display/ui/themes/handheld_rt/rt_scene.c)、[渲染核心](apps/usb_display/ui/themes/handheld_rt/rt_core.c) 和 [板端任务](apps/usb_display/ui/themes/handheld_rt/rt_worker.c) 依次读起。

**植物生命箱**把植物生长和经营状态分开。种植逻辑在 [plant_sim.c](apps/plant_life/plant_sim.c)，土壤空间状态在 [soil_field.c](apps/plant_life/soil_field.c)，世界和经营状态在 [world.c](apps/plant_life/world.c)。场景还包含 Gray–Scott 与 Lenia 连续模拟，以及可重复的[主机回放](apps/plant_life/host/test_replay.c)。

### Space Sandbox

在 480×854 竖屏上转动视角、跟随天体、发射小行星或调整天体的质量和速度。六个预设包括太阳系、行星撞击、土星、黑洞、双星和空白星空。发射前可以查看预测轨迹，撞击后可以继续观察喷流、熔融地表和冷却留下的焦痕。

<p align="center">
  <img src="docs/media/space-sandbox-tidal-stripping.png" width="224" alt="靠近恒星的木星被拉长，逸出的气流沿轨道弯曲">
  <img src="docs/media/space-sandbox-impact-scar.png" width="224" alt="地球海盆冷却后留下暗红色撞击焦疤">
  <img src="docs/media/space-sandbox-three-body.png" width="224" alt="蓝白、金黄和橙红恒星沿各自轨道运行，恒星周围有渐隐日冕">
</p>

<p align="center"><sub>Space Sandbox 实机画面 · 左起为木星潮汐剥离（0.7.1）、冷却后的海盆撞击痕迹（0.7.1）、分层三体屏保（0.7.2）</sub></p>

屏保提供 **CHAOS** 和 **3BODY** 两种模式。CHAOS 会轮换天体系统并补投天体。3BODY 包含可长期运行的八字形和分层轨道，以及会随近掠产生合并或逃逸的构型。发生终止事件后，画面淡回星空并重开。

实现从[天体模拟](apps/space_sandbox/sandbox_sim.c)和[地表网格](apps/space_sandbox/sandbox_surface.c)入手。渲染按天体屏幕覆盖范围切换[远景球面绘制](apps/space_sandbox/sandbox_render.c)与[近景解析求交](apps/space_sandbox/sandbox_ray.c)。[项目文档](apps/space_sandbox/README.md)包含完整操控表、屏保规则和分场景性能数据。

### 实时图形

| 项目 | 关注点 | 入口 |
| --- | --- | --- |
| Rift Circuit | 轨道与飞行器场景、RGB565 光栅化、显示缓冲交换 | [应用代码](apps/graphics_lab/) |
| 图形演示集 | 同一画面中的二维绘制、三维场景和图像效果 | [应用代码](apps/graphics_showcase/) |
| Graphics Squad | 三维场景、模型与角色接口、粒子效果和独立 V0 任务 | [应用代码](apps/graphics_squad/) · [粒子任务](apps/graphics_squad/particles_v0/) |

这三个项目和山景共享二维图形、三维光栅化和图像加速接口。它们各自有场景代码、板级配置和构建入口，可以分别构建和发布。

### 模型运行与计算任务

| 项目 | 关注点 | 入口 |
| --- | --- | --- |
| 本地聊天 | 模型读取、分词、上下文、存储流水线及触屏输入 | [应用代码](apps/llm_chat/) |
| 图像推理 | 模型加载、算子执行、输入处理、存储与面板显示 | [应用代码](apps/anime_gen/) · [算子模块](apps/anime_gen/anima/) |
| V0 图像加速固件 | 在 V0 核上运行图像任务，与主应用交换任务和结果 | [固件代码](apps/image_accel_v0/) · [共用协议及接口](libs/image_accel/include/) |

这几个入口分别使用各自的板端配置。运行模型相关的应用时，按项目所用接口准备版本匹配的模型、输入资源和存储布局。

## 代码架构

```mermaid
flowchart LR
    APP["应用与主题"] --> CORE["便携 C 核心"]
    APP --> BOARD["SDK 板端接口"]
    TEST["主机回归（CMake 或 Make）"] --> CORE
    CORE --> RGB["RGB565 画面或运算结果"]
    RGB --> BOARD
    BOARD --> PANEL["G32S107 面板与触摸"]
    BOARD -. "按项目配置" .-> WORKER["V0 工作核或 TNPU"]
```

| 共用组件 | 职责 | 主要接口 |
| --- | --- | --- |
| [graphics](libs/graphics/) | 二维绘制、区域更新、显示帧交换 | [RGB565 接口](libs/graphics/include/graphics565.h) · [帧交换链](libs/graphics/include/graphics565_swapchain.h) |
| [graphics3d](libs/graphics3d/) | 定点三维光栅化、纹理、深度缓冲与索引网格 | [光栅化接口](libs/graphics3d/include/graphics3d.h) |
| [image_accel](libs/image_accel/) | 图像算子的 CPU 参考实现、V0 消息和 TNPU 接入 | [图像加速接口](libs/image_accel/include/image_accel.h) · [V0 接口](libs/image_accel/include/image_accel_v0.h) |

图形帧一般在 V1 侧准备，再经帧缓冲接口送显。支持其他计算路径的项目可按其配置使用 AIE 指令、V0 工作核或 TNPU。单个项目实际启用的后端由它的构建参数、算子实现与硬件能力共同决定。

### 仓库结构

```text
g32s10x-lab/
├── apps/                     # 应用、主题和独立工作核固件
├── libs/                     # 二维、三维和图像加速共用组件
├── benchmarks/               # 算子、网络、存储与显示时序
├── experiments/              # 算子变体、缓存与启动相关源码
├── sdk/                      # SDK 目录映射、板型与项目配置
├── tools/                    # 共用主机回归入口
├── tests/                    # 掌上光追的独立回归
└── docs/                     # 优化记录与参考画面
```

应用自己的测试与构建文件随应用目录保存。跨项目复用的三组图形组件集中在 `libs/` 中，集成时映射到 SDK 的中间件目录。

## 板端构建

### 需要准备的环境

| 项目 | 建议从哪里确认 |
| --- | --- |
| 芯片及板型 | 从应用自己的 `defconfig` 开始核对。多个应用以 G32S107 EVB 为目标。 |
| PSRAM 和启动配置 | 核对板上料号、容量、启动文件和存储介质。仓库中的多个 EVB 配置使用 32 MiB。 |
| 屏幕和触摸 | 掌上光追的实测面板为 480×854。其他板型按实际屏幕时序、接口和触摸方向配置。 |
| 官方 SDK 和工具链 | 通过官方渠道准备与项目兼容的 SDK、IMDE、RISC-V 工具链及其板级组件。 |
| 应用资源 | 部分主题和模型应用需要额外的字模、图像、模型数据或输入数据。 |

### 目录映射与入口选择

为目标板准备单独的 SDK 工作副本。按项目所需的范围放置应用、共用库和测量工具。

| 本仓路径 | SDK 中的目标路径 |
| --- | --- |
| `apps/<项目>/` | `app/<项目>/` |
| `libs/<组件>/` | `code/middleware/<组件>/` |
| `benchmarks/<项目>/` | `test/g32s10/module/<项目>/` |
| `benchmarks/mipi_dsi_clock/` | `test/g32s10/module/mipi_dsi/clock/` |

应用的 IMDE 入口使用 `SDK_APP_DIR` 指向上表的 SDK 路径。若有独立工作核入口，例如 `app/mountain/rays_v0`，它使用自己的构建脚本。分别准备应用固件、板级配置和所需工作核镜像后，再通过适配板卡的流程烧录。

下面是在 **SDK 根目录**选择项目的命令示例。执行前按项目的 `defconfig` 选好配置，并补齐该应用的板级适配与资源。

```sh
# 掌上光追
tools/imde/bin/imde -D SDK_APP_DIR=app/usb_display -D HUB_THEME=handheld_rt configure
cmake --build build

# Space Sandbox
tools/imde/bin/imde -D SDK_APP_DIR=app/space_sandbox use-defconfig \
    app/space_sandbox/g32s107_evb_space_sandbox_defconfig --reconfigure
tools/imde/bin/imde build

# Rift Circuit，使用此项目的构建脚本
bash app/graphics_lab/tools/build.sh
```

### 各项目的构建入口

| 项目 | 配置或脚本 |
| --- | --- |
| THE HUB | [板级配置](apps/usb_display/g32s107_evb_usb_display_defconfig) · [掌上光追主题配置](apps/usb_display/ui/themes/handheld_rt/theme.json) |
| 植物生命箱 | [板级配置](apps/plant_life/g32s107_evb_plant_life_defconfig) · [构建脚本](apps/plant_life/tools/build.sh) |
| Space Sandbox | [板级配置](apps/space_sandbox/g32s107_evb_space_sandbox_defconfig) · [构建说明](apps/space_sandbox/README.md#板端构建) |
| 山景 | [应用构建](apps/mountain/tools/build.sh) · [V0 射线任务](apps/mountain/rays_v0/build.sh) |
| Rift Circuit | [板级配置](apps/graphics_lab/g32s107_evb_graphics_lab_defconfig) · [构建脚本](apps/graphics_lab/tools/build.sh) |
| 图形演示集 | [板级配置](apps/graphics_showcase/g32s107_evb_graphics_showcase_defconfig) · [构建脚本](apps/graphics_showcase/tools/build.sh) |
| Graphics Squad | [应用构建](apps/graphics_squad/tools/build.sh) · [V0 粒子任务](apps/graphics_squad/particles_v0/build.sh) |
| 本地聊天 | [标准配置](apps/llm_chat/g32s107_evb_llm_chat_defconfig) · [优化配置](apps/llm_chat/g32s107_evb_llm_chat_optimized_defconfig) |
| 图像推理 | [板级配置](apps/anime_gen/g32s107_evb_anime_defconfig) · [构建入口](apps/anime_gen/CMakeLists.txt) |
| V0 图像加速 | [V0 配置](apps/image_accel_v0/image_accel_v0_defconfig) · [构建脚本](apps/image_accel_v0/build.sh) |

### 资源与接口前提

| 项目 | 集成时按项目提供 |
| --- | --- |
| THE HUB / 掌上光追 | 匹配的 SDK 显示和 USB 适配、启动文件及各主题要求的字模。掌上光追的中文界面使用 `rt_font_cn.h`。 |
| 植物生命箱 | 匹配的 LVGL、板级文件系统和中文字库。启用额外加速时还需要对应的公共组件。 |
| Space Sandbox | TFT050 面板、帧缓冲及 DPU/DSI 驱动。将 [graphics](libs/graphics/) 放到 SDK 的 `code/middleware/graphics/`。行星贴图随仓库提供。 |
| 图形演示集 | `orbit-matte.rgb565` 场景底图。 |
| Graphics Squad | 与 `assets/` 接口匹配的角色、场景和字标资源，以及所选工作核配置。 |
| 本地聊天 | 模型、分词数据和字体，按所选后端配齐参考数据与存储布局。 |
| 图像推理 | 模型、输入数据和匹配的存储布局。 |

更多入口说明见 [SDK 集成](sdk/README.md) 与[掌上光追板端配置](sdk/versions/handheld-rt-1.20.71.md)。

## 实板数据

### 掌上光追 1.20.71

实测板为 **G32S107 EVB + APS256XXN 32 MiB PSRAM**，面板输出为 **480×854**。下表的分辨率是光追内部渲染分辨率，帧率按实际提交显示的帧数计算。

| 场景 | 内部渲染 | 实际输出 | 观测时间 | 平均送显帧率 |
| --- | ---: | ---: | ---: | ---: |
| 双球默认屏保 | 160×284 | 480×854 | 约 30 秒 | **36.57 FPS** |
| 八球最高画质屏保 | 192×342 | 480×854 | 完整绕场约 71 秒 | **23.38 FPS** |

全屏还有 120×214 档可选。拖动视角时沿用所选源分辨率。八球长测记录了 253 次碰撞，其中 135 次为贴地碰撞。测量口径和各阶段的变化见[优化工作报告](docs/handheld-rt-optimization-2026-12-04.md)。主机图像用于展示渲染内容，性能数据来自物理板卡。

### Space Sandbox 0.7.2

G32S107 EVB 使用 50 Hz TFT050 面板，启用 FPU 和 AIE。默认启动的 SOLAR 场景采用 480×854 全分辨率。

| 场景 | 内部渲染及面板输出 | 采样窗口 | FPS 中位数（范围） | 光栅化耗时中位数 |
| --- | ---: | ---: | ---: | ---: |
| SOLAR | 480×854 | 11 | **47（47–48）** | **11.830 ms** |
| 分层三体屏保 | 240×427 → 480×854 | 12 | **48（48–49）** | **3.900 ms** |

撞击、近景与两种屏保的分场景数据见 [Space Sandbox 板端性能](apps/space_sandbox/README.md#板端性能)。

## 测量与实验

| 入口 | 内容 |
| --- | --- |
| [大模型算子测量](benchmarks/llm_bench/) | 矩阵运算、预填充和存储数据路径 |
| [网络吞吐](benchmarks/net_bench/) | 连接和收发吞吐 |
| [存储吞吐](benchmarks/storage_bench/) | 板载存储读写 |
| [MIPI DSI 时序](benchmarks/mipi_dsi_clock/) | 显示时序计算的主机用例，使用配套 SDK 驱动 |
| [图像算子实验](experiments/anime/) | 驻留、预取、缓存和不同的输入处理路径 |
| [启动与缓存](experiments/boot-cache/) | 启动交接、指令缓存、末级缓存及异常输出的独立用例 |

实验的 `firmware/` 目录保存可替换的应用文件。阅读某个变体时，可以先打开[主应用](apps/anime_gen/)中的对应路径，再看该实验的实现。共用测试与运行入口留在各项目目录。

## 常见问题

<details>
<summary>我手边没有开发板，可以先体验什么？</summary>

运行[主机回归](#快速开始)，可以查看光追、二维与三维绘制、山景射线、植物生命箱和 Space Sandbox 的模拟结果。掌上光追的主机代码使用可移植 C 参考路径，适合查看场景和数学算法。

</details>

<details>
<summary>为什么掌上光追在 usb_display 目录里？</summary>

它是 THE HUB 的主题，沿用公共触摸、画布和显示接口。板端构建选用 `HUB_THEME=handheld_rt`，独立算法和物理实现则可通过根目录的 CMake 回归运行。

</details>

<details>
<summary>板端配置里显示 32 MiB，我能在其他 PSRAM 板型上直接使用吗？</summary>

32 MiB 是多组配置采用的内存布局。更换板卡时需要重新核对实际 PSRAM、启动配置、存储介质和面板接口，随后以所选项目重新构建。

</details>

<details>
<summary>怎样看懂帧率和分辨率？</summary>

内部渲染分辨率决定每帧求交和着色规模，面板分辨率决定最终送显的像素大小。比较帧率时，应同时记录场景内容、内部渲染分辨率、面板输出、板型和观测时长。

</details>
