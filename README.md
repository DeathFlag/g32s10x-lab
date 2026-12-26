<h1 align="center">G32S10X Lab</h1>

<p align="center"><strong>把一块 792 MHz RISC-V 开发板（G32S107 + 32 MiB PSRAM + 480×854 触摸屏）压榨到极限的图形、游戏与端侧实验室</strong></p>

<p align="center">
  <a href="#零门槛直接试玩">零门槛试玩</a> ·
  <a href="#四大主打作品">主打作品</a> ·
  <a href="#全部项目清单">全部项目</a> ·
  <a href="#实板成绩单">实板数据</a> ·
  <a href="#主机测试与板端构建">编译与测试</a>
</p>

---

这个仓库记录了我在 **君正 G32S107 EVB**（单核 792 MHz RV32IMAC + FPU + 128-bit AIE 向量指令 + V0 协核 + 32 MiB PSRAM + 480×854 电容触控竖屏）上折腾出来的一整套软硬件作品：从 **60 FPS 暗黑街机像素弹球肉鸽**、**60 Hz USB 2.0 桌面副屏**、**纯软件实时光线追踪**、**实时天体物理沙盒**，到 **端侧大模型对话**、**端侧图像生成** 和自研的 **2D/3D/AIE 图形中间件**。

所有核心图形和物理代码都不依赖黑盒闭源引擎——你既可以直接在 PC 上体验和跑测试，也可以按目录映射到官方 SDK 编进真机里跑。

---

## 零门槛直接试玩

手头没有开发板也没关系，下面三件事在普通电脑上就能直接上手：

- **立刻玩游戏（免安装）**：下载打开 [`apps/neon_pinball_dungeon/host/play.html`](apps/neon_pinball_dungeon/host/play.html)，单文件内嵌 WebAssembly，浏览器离线直玩 **《霓虹弹球地牢》**（`A/D` 控板、`Space` 发球、`1/2/3` 选遗物）。
- **直接用 THE HUB 桌面副屏**：已有配套固件的用户直接下载 [Windows 免安装单文件控制台 V3（`THE_HUB_Console_V3.exe`）](https://github.com/DeathFlag/g32s10x-lab/releases/download/the-hub-v2.26.0/THE_HUB_Console_V3.exe) 双击即用（[Release 发行页与校验值](https://github.com/DeathFlag/g32s10x-lab/releases/tag/the-hub-v2.26.0)）。
- **一键跑完全部主机回归测试**（Linux / WSL，需 CMake ≥ 3.16 与 C11 编译器）：
  ```sh
  git clone https://github.com/DeathFlag/g32s10x-lab.git
  cd g32s10x-lab
  sh tools/run-host-tests.sh
  ```

---

## 四大主打作品

### 1. 霓虹弹球地牢（Neon Pinball Dungeon）

> **纯 C11 暗黑街机像素风弹球肉鸽 · 真机 60 Hz 满帧锁刷 · 原生双拇指多点触控**

<p align="center">
  <img src="docs/media/neon-pinball-dungeon-showcase.png" width="932" alt="霓虹弹球地牢：标题界面、炽铁熔炉多球狂潮、极寒晶渊深渊巨眼 Boss、血月王座电磁炮齐射">
</p>
<p align="center"><sub>从左到右：标题界面 · Stage 1 炽铁熔炉（三球狂潮） · Stage 2 极寒晶渊（深渊巨眼 Boss + 重力漩涡） · Stage 3 血月王座（黑铁主宰 + 电磁炮齐射）</sub></p>

取代早期飞行演示的全新动作街机主打作品。整个游戏引擎由 **纯 freestanding C11** 写成（零 `malloc`、零 `stdio`、零 `libm`），编译后完整固件仅 **0.84 MiB**：

- **3 座独立像素地牢 + 3 位多阶段守关 Boss**：炽铁熔炉（熔铁巨像）、极寒晶渊（深渊巨眼）、血月王座（黑铁主宰），通关后进入无尽高周目。
- **硬核 480 Hz 物理与经典桌面机关**：重钢球重力、按住挡板停球蓄力（Flipper Cradle）、时机击球 `1.6×` 破甲暴击（`PERFECT!`），并内置顶部 `I/II/III` 换灯倍率、左道高速转盘、右道三符文靶（激活左外道防漏弹射器）和中央三锁多球磁碟（Multiball）。
- **8 种肉鸽遗物构筑**：烈焰爆裂、链式雷电、棱镜分裂、重装泰坦、激光护盾、超频暴击、磁力核心、双板电磁炮，每关战后铁牌三选一。
- **真机硬核打磨**：启用 G32S107 **128-bit AIE SIMD** 向量拷贝与混合后，480×854 全屏实战渲染中位数压到 **`4.40 ms`**，硬件 60 Hz 面板零掉帧锁定 **`59.50 FPS`**；支持 GT911 原生 5 点双拇指控板，并把最高分通过 A/B 双块 CRC32 持久化存进板载 SFC NAND。

👉 [查看完整介绍与操作说明](apps/neon_pinball_dungeon/README.md) · [PC 离线试玩 `play.html`](apps/neon_pinball_dungeon/host/play.html)

---

### 2. THE HUB（USB 2.0 60 Hz 桌面副屏 & 舰桥控制台）

> **一根 USB 线把开发板变成 60 FPS 副屏、触摸屏、桌面状态仪与音频扩展坞**

- **双主题板端固件**：默认进入极简工业风 **ANCHOR 1.3.0**，可随时一键切换为黑金机械计时仪 **AETHER 5.1.1**；支持 USB 2.0 高速 4:2:2 YUYV 传输、全范围色彩转换与 60 Hz 低延迟送显。
- **Windows 舰桥控制台 V3**：提供单文件免安装 `.exe` 与完整 Python 源码，支持扩展副屏、桌面镜像、90°/270° 旋转、60 FPS 精确定时、远程切换板端主题与新手引导。

👉 [THE HUB 固件与使用文档](apps/usb_display/README.md) · [Windows 控制台源码](apps/usb_display/host/console/README.md)

---

### 3. 掌上光追（Handheld Ray Tracing）

> **在单片机上跑出来的实时光线追踪：镜面反射、软阴影、触屏拖拽与 16 采样静帧精修**

<p align="center">
  <img src="docs/media/handheld-rt-showcase.png" width="932" alt="掌上光追的双球与八球场景，展示镜面倒影、棋盘地面和软阴影">
</p>
<p align="center"><sub>掌上光追 1.20.71 主机参考画面 · 左为双球场景，中、右为八球屏保的不同视角</sub></p>

作为 THE HUB 的独立主题构建，支持在触摸屏上直接转动视角、拖拽光源和拨动镜面球体；静止后自动累计细化至 16 采样。实板 480×854 输出下，双球屏保可达 **36.57 FPS**，八球高画质屏保可达 **23.38 FPS**。

👉 [源码入口](apps/usb_display/ui/themes/handheld_rt/) · [优化实测报告](docs/handheld-rt-optimization-2026-12-04.md)

---

### 4. Space Sandbox（掌上宇宙沙盒）

> **指尖发射小行星：潮汐撕裂、行星撞击熔融焦疤与可长期演化的三体屏保**

<p align="center">
  <img src="docs/media/space-sandbox-tidal-stripping.png" width="224" alt="靠近恒星的木星被拉长，逸出的气流沿轨道弯曲">
  <img src="docs/media/space-sandbox-impact-scar.png" width="224" alt="地球海盆冷却后留下暗红色撞击焦疤">
  <img src="docs/media/space-sandbox-three-body.png" width="224" alt="蓝白、金黄和橙红恒星沿各自轨道运行，恒星周围有渐隐日冕">
</p>
<p align="center"><sub>Space Sandbox 真机实拍画面 · 左起：木星潮汐剥离（0.7.1）、海盆撞击冷却焦疤（0.7.1）、分层三体屏保（0.7.2）</sub></p>

内置太阳系、行星撞击、土星、黑洞、双星与空白星空 6 个预设。拖拽即可预览抛射轨道，撞击后实时演算岩石喷流、熔融地表和冷却疤痕；屏保提供 **CHAOS** 与 **3BODY**（含稳定 8 字形与分层轨道）两种模式，在 50 Hz 面板上稳跑 **47–48 FPS**。

👉 [完整玩法、操控表与板端数据](apps/space_sandbox/README.md)

---

## 全部项目清单

### 应用与游戏

| 项目 | 一句话说明 | 入口与文档 |
| --- | --- | --- |
| **霓虹弹球地牢** | 60 FPS 16-bit 暗黑像素弹球肉鸽，3 大 Boss、8 种遗物、AIE 加速、双指触控 + NAND 存档 | [`apps/neon_pinball_dungeon/`](apps/neon_pinball_dungeon/README.md) |
| **THE HUB** | USB 2.0 60 Hz 副屏 / 触控 / 音频套件（ANCHOR 1.3.0 + AETHER 5.1.1 双主题）与 Windows 控制台 | [`apps/usb_display/`](apps/usb_display/README.md) |
| **掌上光追** | 实时软件光追（反射、软阴影、球体碰撞、16 采样静帧细化），作为 THE HUB 主题构建 | [`apps/usb_display/ui/themes/handheld_rt/`](apps/usb_display/ui/themes/handheld_rt/) |
| **Space Sandbox** | 3D 实时天体力学沙盒：潮汐剥离、撞击焦疤、CHAOS / 3BODY 屏保 | [`apps/space_sandbox/`](apps/space_sandbox/README.md) |
| **植物生命箱** | 触屏种植模拟与经营，含土壤水分场、Gray–Scott / Lenia 连续模拟与存档回放 | [`apps/plant_life/`](apps/plant_life/) |
| **山景（Mountain）** | 3D 地形渲染、昼夜四季模拟与音频，V0 协核射线加速位于同目录 [`rays_v0/`](apps/mountain/rays_v0/) | [`apps/mountain/`](apps/mountain/) |
| **图形演示集** | 同屏 2D/3D 混合光栅化与特效演示，兼提供公共板级显示与时钟封装 | [`apps/graphics_showcase/`](apps/graphics_showcase/) |
| **Graphics Squad** | 3D 角色场景演示 + 独立 V0 协核粒子任务（[`particles_v0/`](apps/graphics_squad/particles_v0/)） | [`apps/graphics_squad/`](apps/graphics_squad/) |
| **端侧大模型聊天** | G32S107 本地 LLM 推理、NAND 权重流式加载与串口/触屏对话 | [`apps/llm_chat/`](apps/llm_chat/) |
| **端侧图像生成** | 端侧小模型扩散推理、自研中文触屏输入法与预览画廊 | [`apps/anime_gen/`](apps/anime_gen/) |
| **V0 图像加速固件** | 运行在 V0 协核上的独立图像加速工作核镜像 | [`apps/image_accel_v0/`](apps/image_accel_v0/) |

### 共用图形库与底层实验

| 目录 | 职责说明 |
| --- | --- |
| [`libs/graphics/`](libs/graphics/) | 自研 RGB565 2D 绘制、128-bit AIE 遮罩混合、脏矩形与双/三缓冲 `swapchain` |
| [`libs/graphics3d/`](libs/graphics3d/) | 轻量级定点 3D 软光栅化（深度缓冲、纹理采样、索引网格） |
| [`libs/image_accel/`](libs/image_accel/) | 图像算子抽象层（CPU 参考路径 / V0 协核消息 / TNPU 接入） |
| [`benchmarks/`](benchmarks/) | 大模型算子（`llm_bench`）、网络（`net_bench`）、存储（`storage_bench`）、MIPI DSI 时序（`mipi_dsi_clock`） |
| [`experiments/`](experiments/) | 图像算子优化变体（`anime`）、启动与缓存实验（`boot-cache`） |

---

## 实板成绩单

全部数据实测于 **G32S107 EVB（792 MHz + 32 MiB APS256XXN PSRAM + 480×854 RGB565 面板）**：

| 作品 | 测试场景 | 内部渲染 → 面板输出 | 实测送显帧率 | 关键耗时 / 备注 |
| --- | --- | --- | ---: | --- |
| **霓虹弹球地牢** | Stage 1 常规战斗 | 480×854 → 480×854 | **59.50 FPS** | 渲染 P50 **4.40 ms**，60 Hz 面板零掉帧 |
| **霓虹弹球地牢** | Stage 2 极寒晶渊 Boss | 480×854 → 480×854 | **59.34 FPS** | 渲染 P50 **5.02 ms**，AIE 128-bit 加速 |
| **Space Sandbox 0.7.2** | SOLAR 默认场景 | 480×854 → 480×854 | **47 FPS** | 光栅化中位数 **11.83 ms**（50 Hz 面板） |
| **Space Sandbox 0.7.2** | 分层三体屏保 | 240×427 → 480×854 | **48 FPS** | 光栅化中位数 **3.90 ms**（50 Hz 面板） |
| **掌上光追 1.20.71** | 双球默认屏保 | 160×284 → 480×854 | **36.57 FPS** | 实测约 30 s 均值 |
| **掌上光追 1.20.71** | 八球高画质屏保 | 192×342 → 480×854 | **23.38 FPS** | 实测完整绕场约 71 s（253 次碰撞） |

---

## 主机测试与板端构建

### 1. 主机自动化测试（无需开发板）

仓库根目录的 `CTest` 覆盖了 **8 组核心测试**（包含《霓虹弹球地牢》327 项物理与整机回归、掌上光追、2D/3D 光栅化与山景射线）：

```sh
# 一键临时目录编译并运行全部 CTest
sh tools/run-host-tests.sh

# 植物生命箱 & Space Sandbox 的独立主机回归
make -C apps/plant_life/host
make -C apps/space_sandbox/host CC=cc LIBS=-lm
```

### 2. 板端固件编译（需要官方 G32S107 SDK）

把本仓库按如下映射放入一份独立的官方 G32S107 SDK 工作目录（详细说明见 [`sdk/README.md`](sdk/README.md)）：

| 本仓库路径 | SDK 目标路径 |
| --- | --- |
| `apps/<项目>/` | `app/<项目>/` |
| `libs/<组件>/` | `code/middleware/<组件>/` |
| `benchmarks/<项目>/` | `test/g32s10/module/<项目>/` |

映射完成后，在 **SDK 根目录**直接构建对应项目即可：

```sh
# 霓虹弹球地牢（自动隔离构建，不污染 SDK .config）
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
<summary>查看仓库目录树</summary>

```text
g32s10x-lab/
├── apps/          # 10+ 个板端应用、游戏、主题与独立 V0 工作核
├── libs/          # 共用 2D (AIE/swapchain)、3D 软光栅化与图像加速中间件
├── benchmarks/    # 算子、网络、存储与 MIPI DSI 显示时序基准
├── experiments/   # 算子变体、启动与缓存底层实验
├── sdk/           # SDK 映射说明与版本配置记录
├── tests/         # 掌上光追独立主机回归
├── tools/         # 主机回归一键入口
└── docs/          # 实机展示图与专项优化报告
```

</details>

---

## 常见疑问

<details>
<summary>手头没有开发板，这个仓库对我有什么用？</summary>

你可以直接双击 [`apps/neon_pinball_dungeon/host/play.html`](apps/neon_pinball_dungeon/host/play.html) 在浏览器离线玩《霓虹弹球地牢》，也可以运行 `sh tools/run-host-tests.sh` 跑通全部纯 C11 弹球物理、软光追和 2D/3D 软光栅化引擎，或者直接阅读 `libs/` 和 `apps/` 里的零依赖嵌入式图形代码。

</details>

<details>
<summary>板端配置默认写的是 32 MiB PSRAM，别的容量板子能直接烧吗？</summary>

不能直接硬烧。这里的 EVB 默认配的是 32 MiB APS256 PSRAM 和 480×854 TFT050 竖屏；如果你换了其他 PSRAM 容量、Flash 介质或屏幕型号，请先核对对应应用里的 `*_defconfig` 再重新编译。

</details>

<details>
<summary>部分 AI / 图形演示应用为什么需要额外资源文件？</summary>

像本地聊天（`llm_chat`）、图像生成（`anime_gen`）、图形演示集（`orbit-matte.rgb565`）等项目依赖体积较大的模型权重或外部素材，没有直接塞进 Git 历史里，集成时按对应应用目录内的 README 准备即可；而《霓虹弹球地牢》和 Space Sandbox 的全部贴图与字库均已随源码自包含，开箱即编。

</details>
