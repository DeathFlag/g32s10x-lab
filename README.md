<h1 align="center">G32S10X Lab</h1>

<p align="center"><strong>面向君正 G32S107 平台的实时图形、触控交互与端侧计算开源合集</strong></p>

<p align="center">
  <a href="#快速体验">快速体验</a> ·
  <a href="#核心项目">核心项目</a> ·
  <a href="#完整目录">完整目录</a> ·
  <a href="#实板性能数据">实板性能</a> ·
  <a href="#构建与测试">构建与测试</a> ·
  <a href="#常见问题">常见问题</a>
</p>

---

**G32S10X Lab** 是一套围绕 **G32S107 EVB**（792 MHz RV32IMAC + FPU + 128-bit AIE 向量指令 + V0 协核 + 32 MiB PSRAM + 480×854 电容触控竖屏）构建的嵌入式软件合集，涵盖全屏 3D 推币机 RPG、60 FPS 街机动作游戏、USB 2.0 桌面副屏、实时光线追踪、天体物理模拟、端侧 AI 推理以及底层 2D/3D 图形中间件。

项目核心逻辑均采用标准 C11 实现，兼顾**主机端直接体验与自动化回归**以及**板端零依赖高效运行**。

---

## 快速体验

无需开发板即可在 PC 上体验代表项目或运行主机回归测试：

- **离线试玩「推币测试项目」**：下载并双击打开 [`apps/coin_push_rpg/host/play.html`](apps/coin_push_rpg/host/play.html)，单文件内嵌 WebAssembly，浏览器直接体验全屏横屏 3D 双机台推币机（`Space` / 点击连发投币，按住拖动控制摆臂倾角，`1–5` 打开养成抽屉，`M` 切换纯推币机模式）。
- **离线试玩《霓虹弹球地牢》**：下载并双击打开 [`apps/neon_pinball_dungeon/host/play.html`](apps/neon_pinball_dungeon/host/play.html)，单文件内嵌 WebAssembly，浏览器直接运行（`A/D` 控制挡板，`Space` 蓄力发球，`1/2/3` 选择遗物）。
- **使用 THE HUB 副屏控制台**：已有配套板端固件的用户可直接下载 [Windows 免安装控制台 V3（`THE_HUB_Console_V3.exe`）](https://github.com/DeathFlag/g32s10x-lab/releases/download/the-hub-v2.26.0/THE_HUB_Console_V3.exe)（[Release 发行页与校验值](https://github.com/DeathFlag/g32s10x-lab/releases/tag/the-hub-v2.26.0)）。
- **运行全部主机回归测试**（Linux / WSL，需 CMake ≥ 3.16 与 C11 编译器）：
  ```sh
  git clone https://github.com/DeathFlag/g32s10x-lab.git
  cd g32s10x-lab
  sh tools/run-host-tests.sh
  ```

---

## 核心项目

### 1. 推币测试项目

> 854×480 全屏横屏真 3D 推币机 RPG · 冒险 / 纯推币双机台 · 128-bit AIE 硬币加速 · SFC NAND 完整存档

<p align="center">
  <img src="docs/media/coin-push-rpg-showcase.png" width="932" alt="推币测试项目：雪原峡谷冒险、贪婪金龙首领挑战、纯推币机九宫格与 ALL 3000 两侧拱门喷币瀑布">
</p>
<p align="center"><sub>左上：雪原峡谷 3D 冒险与 4 层钉板机台 · 右上：首领挑战（贪婪金龙） · 左下：纯推币机九宫格与八道集章 · 右下：ALL 3000 两侧拱门喷币瀑布与 16 层币塔</sub></p>

一款面向横屏触控打造的全屏低多边形 3D 推币机 RPG 游戏。核心引擎为纯 freestanding C11 实现，链接共享 3D 光栅化管线 `libs/graphics3d`，完整板端固件仅 **0.53 MiB（`558,856 B`）**：

- **独立双机台玩法**：**冒险 / 首领挑战 / 无尽星塔**包含 5 大章节地貌、12 种 3D 勇者职业、9 位 3D 首领、4 层 14 枚错落钉板、实时发薪充能、四槽五品质装备工坊与天赋城镇系统；**1:1 纯推币机（ARCADE）** 拥有独立百万金币目标、九宫格 / 转转乐 / 倍率滑道轮转大屏、八道独立升级槽、四档递增奖池与全景 / 特写双机位。
- **真实推币物理与概率校准**：顶部固定铰点平行摆动挡板实现刚体偏转与切向扫击，下层采用库仑静摩擦零自走漂移与前沿悬空翻落（`STATE_DROPPING`）；奖励金币从机台左右内壁 3D 拱门交替抛射至上推板、16 层币塔由后方舱口推出，并经 50,000 次蒙特卡洛校准杜绝 `ALL` 异常叠加。
- **G32S107 硬件级优化**：采用 512 槽 Gouraud 硬币模具缓存、128-bit AIE 8 像素 SIMD 深度测试与 `16×16` 图块级独立色/深增量恢复，配合异步三缓冲 AIE 90°/270° 旋转送显、GT911 多点触控逆映射与 SFC NAND 双槽 `4,064 B` CRC32 持久化；实板纯推币机锁定 **59.56 FPS（60 Hz 满帧）**，ALL 爆发 **58.07 FPS**，全屏 3D 冒险 **45.90 FPS**。

详细文档、实板测试数据与操作说明见 [apps/coin_push_rpg/README.md](apps/coin_push_rpg/README.md)，PC 浏览器可直接打开 [host/play.html](apps/coin_push_rpg/host/play.html) 试玩。

---

### 2. 霓虹弹球地牢（Neon Pinball Dungeon）

> 60 FPS 暗黑街机像素风弹球肉鸽 · 纯 C11 引擎 · 原生双指触控 · SFC NAND 存档

<p align="center">
  <img src="docs/media/neon-pinball-dungeon-showcase.png" width="932" alt="霓虹弹球地牢：标题界面、炽铁熔炉多球狂潮、极寒晶渊深渊巨眼 Boss、血月王座电磁炮齐射">
</p>
<p align="center"><sub>从左到右：标题界面 · Stage 1 炽铁熔炉（多球狂潮） · Stage 2 极寒晶渊（深渊巨眼 Boss 与重力漩涡） · Stage 3 血月王座（黑铁主宰与电磁炮）</sub></p>

一款面向 480×854 竖屏触控设计的街机弹球动作游戏。引擎为纯 freestanding C11 实现（零 `malloc`、零 `stdio`、零 `libm`），完整板端固件仅 **0.84 MiB**：

- **三座独立地牢与多阶段 Boss**：炽铁熔炉（熔铁巨像）、极寒晶渊（深渊巨眼）、血月王座（黑铁主宰），通关后支持无尽循环周目。
- **480 Hz 子步进物理与经典街机机关**：支持按住挡板停球蓄力（Flipper Cradle）与时机击球破甲暴击（`PERFECT!`），内置顶部 `I/II/III` 通道换灯、左侧高速转盘、右侧三符文靶（激活左外道防漏弹射器）以及中央三锁多球磁碟（Multiball）。
- **8 种肉鸽遗物模块**：烈焰爆裂、链式雷电、棱镜分裂、重装泰坦、激光护盾、超频暴击、磁力核心、双板电磁炮，每关战后三选一构筑。
- **板端深度优化**：启用 128-bit AIE SIMD 向量拷贝与 Alpha 混合后，480×854 实战单帧渲染中位数为 **4.40 ms**，60 Hz 面板零掉帧锁定 **59.50 FPS**；接入 GT911 原生 5 点触控与 SFC NAND A/B 双块 CRC32 最高分持久化。

详细文档与操作说明见 [apps/neon_pinball_dungeon/README.md](apps/neon_pinball_dungeon/README.md)，PC 浏览器可直接打开 [host/play.html](apps/neon_pinball_dungeon/host/play.html) 试玩。

---

### 3. THE HUB（USB 2.0 桌面副屏与控制台）

> 60 Hz USB 2.0 高速副屏 · 触控回传 · 音频扩展 · 双主题桌面状态仪

将 G32S107 开发板作为 PC 的 USB 2.0 副屏与交互终端使用：

- **双主题板端固件**：默认进入 **ANCHOR 1.3.0** 界面，支持实时切换为黑金机械计时仪主题 **AETHER 5.1.1**；传输链路支持 4:2:2 YUYV、Full-Range 色彩转换与 60 Hz 低延迟送显。
- **Windows 控制台 V3**：提供免安装单文件 `.exe` 与完整 Python 源码，支持扩展副屏、桌面镜像、90°/270° 旋转、60 FPS 精确定时、远程切换板端主题与初始化向导。

固件说明见 [apps/usb_display/README.md](apps/usb_display/README.md)，上位机文档见 [apps/usb_display/host/console/README.md](apps/usb_display/host/console/README.md)。

---

### 4. 掌上光追（Handheld Ray Tracing）

> 实时软件光线追踪 · 镜面反射与软阴影 · 触屏交互 · 16 采样静帧细化

<p align="center">
  <img src="docs/media/handheld-rt-showcase.png" width="932" alt="掌上光追的双球与八球场景，展示镜面倒影、棋盘地面和软阴影">
</p>
<p align="center"><sub>掌上光追 1.20.71 主机参考画面 · 左为双球场景，中、右为八球屏保的不同视角</sub></p>

作为 THE HUB 的独立主题构建，在单片机 CPU 上完成实时光线求交、镜面反射、棋盘格软阴影与球体碰撞演算。支持触摸旋转视角、移动光源和拖拽球体，画面静止后自动累积细化至 16 采样。480×854 实板输出下，双球屏保可达 **36.57 FPS**，八球高画质屏保可达 **23.38 FPS**。

源码位于 [apps/usb_display/ui/themes/handheld_rt/](apps/usb_display/ui/themes/handheld_rt/)，完整性能优化记录见 [docs/handheld-rt-optimization-2026-12-04.md](docs/handheld-rt-optimization-2026-12-04.md)。

---

### 5. Space Sandbox（天体物理沙盒）

> 实时 3D N-body 引力模拟 · 潮汐撕裂 · 地表撞击焦疤 · 三体屏保

<p align="center">
  <img src="docs/media/space-sandbox-tidal-stripping.png" width="224" alt="靠近恒星的木星被拉长，逸出的气流沿轨道弯曲">
  <img src="docs/media/space-sandbox-impact-scar.png" width="224" alt="地球海盆冷却后留下暗红色撞击焦疤">
  <img src="docs/media/space-sandbox-three-body.png" width="224" alt="蓝白、金黄和橙红恒星沿各自轨道运行，恒星周围有渐隐日冕">
</p>
<p align="center"><sub>Space Sandbox 真机实拍画面 · 左起：木星潮汐剥离（0.7.1）、海盆撞击冷却焦疤（0.7.1）、分层三体屏保（0.7.2）</sub></p>

支持自由旋转视角、跟踪天体、拖拽预览弹道并发射小行星，内置太阳系、行星撞击、土星、黑洞、双星与空白星空 6 组预设。可实时演化巨行星潮汐剥离、撞击喷流与冷却后的熔融疤痕，并提供 **CHAOS** 与 **3BODY** 两种自动屏保模式，在 50 Hz 面板上稳定运行于 **47–48 FPS**。

完整操控表、屏保规则与分场景性能数据见 [apps/space_sandbox/README.md](apps/space_sandbox/README.md)。

---

## 完整目录

### 应用与固件入口

| 项目 | 功能概述 | 目录与文档 |
| --- | --- | --- |
| **推币测试项目** | 854×480 全屏横屏真 3D 推币机 RPG，冒险/纯推币双机台、真实挡板与拱门抛币物理、AIE 硬币缓存与 NAND 存档 | [`apps/coin_push_rpg/`](apps/coin_push_rpg/README.md) |
| **霓虹弹球地牢** | 60 FPS 像素风弹球肉鸽，3 大 Boss、8 种遗物、AIE 向量渲染、双指触控与 NAND 存档 | [`apps/neon_pinball_dungeon/`](apps/neon_pinball_dungeon/README.md) |
| **THE HUB** | USB 2.0 60 Hz 副屏 / 触控 / 音频套件（ANCHOR 1.3.0 + AETHER 5.1.1）与 Windows 控制台 | [`apps/usb_display/`](apps/usb_display/README.md) |
| **掌上光追** | 实时软件光追（镜面反射、软阴影、球体碰撞、16 采样静帧细化），作为 THE HUB 主题构建 | [`apps/usb_display/ui/themes/handheld_rt/`](apps/usb_display/ui/themes/handheld_rt/) |
| **Space Sandbox** | 3D 实时天体模拟：潮汐剥离、地表撞击焦疤、CHAOS / 3BODY 屏保 | [`apps/space_sandbox/`](apps/space_sandbox/README.md) |
| **植物生命箱** | 触屏种植与经营模拟，包含土壤水分场、Gray–Scott / Lenia 连续模拟与存档回放 | [`apps/plant_life/`](apps/plant_life/) |
| **山景（Mountain）** | 3D 地形渲染、昼夜四季模拟与音频，V0 协核射线任务位于同目录 [`rays_v0/`](apps/mountain/rays_v0/) | [`apps/mountain/`](apps/mountain/) |
| **图形演示集** | 同屏 2D/3D 混合光栅化与图像特效演示，同时提供公共板级显示与时钟封装 | [`apps/graphics_showcase/`](apps/graphics_showcase/) |
| **Graphics Squad** | 3D 角色场景演示与独立 V0 协核粒子任务（[`particles_v0/`](apps/graphics_squad/particles_v0/)） | [`apps/graphics_squad/`](apps/graphics_squad/) |
| **本地聊天** | G32S107 端侧大模型推理、NAND 权重流式加载与本地对话 | [`apps/llm_chat/`](apps/llm_chat/) |
| **端侧图像生成** | 端侧扩散模型推理、中文触屏输入法与图库预览 | [`apps/anime_gen/`](apps/anime_gen/) |
| **V0 图像加速固件** | 运行于 V0 协核的独立图像加速工作核镜像 | [`apps/image_accel_v0/`](apps/image_accel_v0/) |

### 共用图形库与专项实验

| 目录 | 说明 |
| --- | --- |
| [`libs/graphics/`](libs/graphics/) | RGB565 2D 渲染、128-bit AIE 遮罩混合、脏矩形更新与双/三缓冲 `swapchain` |
| [`libs/graphics3d/`](libs/graphics3d/) | 定点 3D 软光栅化（深度缓冲、纹理采样、索引网格） |
| [`libs/image_accel/`](libs/image_accel/) | 图像算子抽象层，统一对接 CPU 参考实现、V0 协核消息与 TNPU |
| [`benchmarks/`](benchmarks/) | 大模型算子（`llm_bench`）、网络（`net_bench`）、存储（`storage_bench`）、MIPI DSI 时序（`mipi_dsi_clock`） |
| [`experiments/`](experiments/) | 图像算子驻留与预取实验（`anime`）、启动交接与缓存实验（`boot-cache`） |

---

## 实板性能数据

以下数据均实测于 **G32S107 EVB（792 MHz + 32 MiB APS256XXN PSRAM + 480×854 RGB565 面板）**：

| 项目 | 测试场景 | 内部渲染 → 面板输出 | 实测送显帧率 | 关键耗时 / 备注 |
| --- | --- | --- | ---: | --- |
| **推币测试项目** | 1:1 纯推币机（青蓝山崖） | 854×480 → 480×854 (90°/270°) | **59.56 FPS** | 绘制 P50 **6.98 ms**，60 Hz 满帧 + AIE 硬币缓存 |
| **推币测试项目** | 峰值 JP 爆发（288 币瀑布） | 854×480 → 480×854 (90°/270°) | **58.07 FPS** | 绘制 P50 **9.26 ms**，两侧 3D 拱门抛币 |
| **推币测试项目** | 常规冒险（全屏 3D 峡谷） | 854×480 → 480×854 (90°/270°) | **45.90 FPS** | 绘制 P50 **16.84 ms**，含 AIE 脏块旋转 |
| **霓虹弹球地牢** | Stage 1 实战流程 | 480×854 → 480×854 | **59.50 FPS** | 渲染 P50 **4.40 ms**，60 Hz 面板零掉帧 |
| **霓虹弹球地牢** | Stage 2 极寒晶渊 Boss | 480×854 → 480×854 | **59.34 FPS** | 渲染 P50 **5.02 ms**，128-bit AIE 加速 |
| **Space Sandbox 0.7.2** | SOLAR 默认场景 | 480×854 → 480×854 | **47 FPS** | 光栅化中位数 **11.83 ms**（50 Hz 面板） |
| **Space Sandbox 0.7.2** | 分层三体屏保 | 240×427 → 480×854 | **48 FPS** | 光栅化中位数 **3.90 ms**（50 Hz 面板） |
| **掌上光追 1.20.71** | 双球默认屏保 | 160×284 → 480×854 | **36.57 FPS** | 连续观测约 30 s 均值 |
| **掌上光追 1.20.71** | 八球高画质屏保 | 192×342 → 480×854 | **23.38 FPS** | 完整绕场约 71 s（253 次碰撞） |

---

## 构建与测试

### 1. 主机回归测试

根目录的 `CTest` 覆盖 **10 组核心测试**（包括「推币测试项目」物理与双机台游戏测试、《霓虹弹球地牢》327 项物理与整机测试、掌上光追、2D/3D 光栅化与山景射线）：

```sh
# 在临时目录编译并运行全部 CTest
sh tools/run-host-tests.sh

# 植物生命箱与 Space Sandbox 的独立主机回归
make -C apps/plant_life/host
make -C apps/space_sandbox/host CC=cc LIBS=-lm
```

### 2. 板端固件构建

板端编译需要配套的官方 G32S107 SDK 与 RISC-V 工具链。建议在独立的 SDK 工作副本中按以下路径映射源码（详见 [`sdk/README.md`](sdk/README.md)）：

| 本仓库路径 | SDK 目标路径 |
| --- | --- |
| `apps/<项目>/` | `app/<项目>/` |
| `libs/<组件>/` | `code/middleware/<组件>/` |
| `benchmarks/<项目>/` | `test/g32s10/module/<项目>/` |

映射完成后，在 **SDK 根目录**运行对应项目的构建命令：

```sh
# 推币测试项目（自动隔离构建，不修改 SDK .config）
bash app/coin_push_rpg/tools/build.sh

# 霓虹弹球地牢（自动隔离构建，不修改 SDK .config）
bash app/neon_pinball_dungeon/tools/build.sh

# 掌上光追（作为 THE HUB 主题构建）
tools/imde/bin/imde -D SDK_APP_DIR=app/usb_display -D HUB_THEME=handheld_rt configure
cmake --build build

# Space Sandbox
tools/imde/bin/imde -D SDK_APP_DIR=app/space_sandbox use-defconfig \
    app/space_sandbox/g32s107_evb_space_sandbox_defconfig --reconfigure
tools/imde/bin/imde build
```

<details>
<summary>查看仓库目录结构</summary>

```text
g32s10x-lab/
├── apps/          # 板端应用、游戏、主题与独立 V0 工作核
├── libs/          # 共用 2D (AIE / swapchain)、3D 光栅化与图像加速组件
├── benchmarks/    # 算子、网络、存储与 MIPI DSI 显示时序基准
├── experiments/   # 算子优化变体、启动与缓存底层实验
├── sdk/           # SDK 集成说明与版本配置记录
├── tests/         # 掌上光追独立主机回归
├── tools/         # 主机回归脚本入口
└── docs/          # 展示图片与性能优化报告
```

</details>

---

## 常见问题

<details>
<summary>没有开发板可以体验或验证哪些内容？</summary>

可以直接在浏览器打开 [`apps/coin_push_rpg/host/play.html`](apps/coin_push_rpg/host/play.html) 体验完整版 3D「推币测试项目」，或打开 [`apps/neon_pinball_dungeon/host/play.html`](apps/neon_pinball_dungeon/host/play.html) 体验《霓虹弹球地牢》；也可以运行 `sh tools/run-host-tests.sh` 在主机上编译并验证推币/弹球物理、软件光追及 2D/3D 光栅化代码。

</details>

<details>
<summary>默认配置为 32 MiB PSRAM，能否直接用于其他容量板型？</summary>

不可直接混用。仓库中的 EVB 配置默认对应 32 MiB APS256 PSRAM 与 480×854 TFT050 竖屏；更换 PSRAM 型号、Flash 介质或屏幕接口时，需要先核对对应应用目录中的 `*_defconfig` 后重新构建。

</details>

<details>
<summary>部分应用为何需要额外准备资源文件？</summary>

本地聊天（`llm_chat`）、端侧图像生成（`anime_gen`）和图形演示集（`orbit-matte.rgb565`）依赖体积较大的模型权重或外部素材，未随源码仓库一并提交，集成时按各自目录的 README 补齐即可。「推币测试项目」、《霓虹弹球地牢》与 Space Sandbox 所需的全部模型、贴图和字库均已内嵌于源码，可直接编译。

</details>
