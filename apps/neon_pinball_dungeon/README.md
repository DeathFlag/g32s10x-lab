# 霓虹弹球地牢 · Neon Pinball Dungeon

运行在 **G32S107 EVB（792 MHz RISC-V + AIE 128-bit SIMD + 32 MiB PSRAM）** 上的 60 FPS 暗黑街机像素风弹球肉鸽动作游戏。核心引擎为 **纯 freestanding C11**（零 `malloc`、零 `stdio`、零 `math.h` / `libm`），支持 **PC 浏览器离线 WASM 直接试玩** 与 **开发板原生双拇指触控 60 Hz 满帧运行**。

<p align="center">
  <img src="../../docs/media/neon-pinball-dungeon-showcase.png" width="932" alt="霓虹弹球地牢：标题界面、炽铁熔炉多球狂潮、极寒晶渊深渊巨眼 Boss、血月王座电磁炮齐射">
</p>

## 核心亮点

- **3 座独立像素地牢 + 3 位多阶段守关 Boss**：
  1. **炽铁熔炉（Stage 1）** · 熔铁巨像（Forge Golem）
  2. **极寒晶渊（Stage 2）** · 深渊巨眼（Abyssal Eye，带中央重力漩涡）
  3. **血月王座（Stage 3）** · 黑铁主宰（Iron Overlord，通完可进无限循环周目）
- **硬核 480 Hz 刚体弹球手感**：8 倍子步进物理积分，支持按住挡板**停球蓄力（Flipper Cradle）**、时机击球触发 **1.6× 破甲暴击（PERFECT!）**、短回弹防乱按限制与真实漏球风险。
- **4 套经典街机桌面机关**：顶部 `I / II / III` 通道换灯（本关永久倍率加成）、左侧高速转盘（连跳充能）、右侧 3 枚符文靶（激活左外道防漏弹射器 Kickback）、中央锁球磁碟（三连锁触发多球狂潮 Multiball）。
- **8 种肉鸽遗物模块**：烈焰爆裂、链式雷电、棱镜分裂、重装泰坦、激光护盾、超频暴击、磁力核心、双板电磁炮（每关战后铁牌三选一）。
- **G32S107 真机硬件特性**：
  - **128-bit AIE SIMD 渲染加速**：`480×854 RGB565` 实战单帧渲染中位数 **`4.40 ms`**，硬件 60 Hz 面板零掉帧锁定 **`59.50 FPS`**；
  - **GT911 原生 5 点多点触控**：左右半屏独立双拇指控板 + 右侧弹簧槽下拉发球 + 遗物铁牌点击抬手确认；
  - **SFC NAND 掉电持久化最高分**：安全使用 `data` 分区尾部经坏块检测的 A/B 双块（`blk=1016/1017`）+ CRC32 校验 + 后台非阻塞写入，不触碰 `uboot` 与 SLT 区域。

## 怎么玩

### 1. 没开发板：PC 浏览器直接开玩（免安装）

直接双击打开 [`host/play.html`](host/play.html)（单文件内嵌编译好的 WebAssembly，无需联网或本地服务器）：

- **`A` / `←`** 与 **`D` / `→`**：左右挡板（按住可接住钢球停球瞄准；充能满后双按齐射电磁炮）
- **`Space`**：长按蓄力松开发球；球在场中时轻按微震桌面（Nudge）
- **`1` / `2` / `3`** 或鼠标点击：战后三选一遗物
- **`P`** / **`R`** / **`M`**：暂停 / 重开 / AI 自动演示

### 2. 开发板实机（G32S107 EVB）

- **触控**：左/右下半屏双拇指独立控板；右下弹簧槽按住下拉松开发球；顶部右上角暂停。
- **串口 Shell 诊断**：
  ```text
  npd identity          # 版本、屏幕刷新率、触控与最高分状态
  npd fps 3000          # 实测送显帧率、draw_p50/p95 与错误计数
  npd bench 60          # 纯 RV32 渲染耗时基准（微秒）
  npd demo 1            # 切换 AI 自动演示模式
  npd shot              # 抓取当前真机 RGB565 画面
  npd highscore [reset] # 查看或清零 SFC NAND 持久化最高分
  ```

## 主机测试与板端构建

- **主机回归（327 项用例）**：已接入仓库根目录 `CTest`（`npd_physics` 92 项 + `npd_game` 235 项，含 61,169 球帧防穿透浸泡测试与盲按 A/D 必败验证）：
  ```sh
  # 仓库根目录运行
  sh tools/run-host-tests.sh
  ```
- **G32S107 板端构建**：将本目录映射至 SDK `app/neon_pinball_dungeon/`，并将 `libs/graphics`、`libs/image_accel` 映射至 `code/middleware/`，然后执行：
  ```sh
  bash app/neon_pinball_dungeon/tools/build.sh
  ```
  产出的 `spl_with_zero.bin` 仅约 **0.84 MiB**（远低于 4 MiB 分区上限）。

## 实板性能数据（G32S107 EVB · 792 MHz · 32 MiB APS256 · 480×854 @ 60 Hz）

| 测试场景 | 实测送显帧率 | 渲染耗时 P50 | 渲染耗时 P95 | 丢帧 / 错误 | 剩余可用堆 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 实战主流程（Stage 1 战斗） | **59.50 FPS** | **4.40 ms** | **6.40 ms** | **0 / 0** | 27.9 MiB |
| Boss 战（Stage 2 极寒晶渊） | **59.34 FPS** | **5.02 ms** | **6.31 ms** | **0 / 0** | 27.9 MiB |
| 标题叠加界面（全屏暗角 + 演示） | **59.00 FPS** | **14.03 ms** | **14.63 ms** | **0 / 0** | 27.9 MiB |
