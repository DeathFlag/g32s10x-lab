# 推币勇者 · Coin Push RPG

在下半屏推币，在上半屏带队打怪。让硬币从正面落下，给勇者发薪并触发攻击。对准移动的 **SPIN** 入口可以追加摇奖，叠满 JP 后会落下大奖币雨。

[离线试玩](host/play.html) · [全场景图集](out/showcase/showcase_grid.png)

<p align="center">
  <img src="out/showcase/01_adventure.png" width="220" alt="冒险推币">
  <img src="out/showcase/03_wheel_jp.png" width="220" alt="大奖与幸运转盘">
  <img src="out/showcase/04_drawer_heroes.png" width="220" alt="勇者编队">
</p>

## 怎么玩

- 冒险有 5 章、25 关，每关 3 波。另有首领挑战、无尽星塔和无限投币的纯推币模式。共 8 套背景、9 位首领。
- 台面最多容纳 220 枚硬币和道具。点台面瞄准投币，按住左右拖动可连续扫射。用震台松动币堆，用护栏阻止侧漏。
- 招募 12 位勇者，最多 6 人上阵。用掉落的装备和材料强化、合成，研究 24 项天赋，升级 6 座建筑。

### PC 浏览器

双击 [host/play.html](host/play.html) 即可离线运行。页面内嵌 WASM，浏览器将进度写入本地存储 `cpr.starfall.v1`。点击或按键后可播放音效。

| 按键 | 操作 |
| --- | --- |
| Space / X | 投币 / 切换 1、3、5、10 倍 |
| A / S / W | 自动巡航 / 震台 / 护栏 |
| 1–5 | 勇者、装备、天赋、城镇、模式抽屉 |
| P / M | 暂停或继续 / 切换模式 |

### G32S107 EVB

采用 792 MHz EFUSE SPL、32 MiB APS256、TFT050 480×854 RGB565、GT9xx、SFC NAND 和 FreeRTOS。目标刷新率 60 Hz，实际帧率请看本次固件的 `cpr fps 3000`。图集来自主机渲染。

- 底部第一排依次是投币、倍率、自动、震台、护栏。自动巡航需先研究天赋，纯推币模式可直接使用。
- 底部第二排打开对应抽屉，再点一次或点抽屉右上角关闭。按住台面时可用另一根手指触发震台或护栏。
- 交换链的 `stride` 以 16 位像素计。背景连续时整块复制，有行填充时逐行复制。板端缓存硬币不透明区段，支持 128 位 AIE 的工具链会启用对齐向量路径。游戏按 60 Hz 固定步长更新，单次最多补 3 帧。

## NAND 存档

板端使用与 PC 相同的 `cpr_game_save_encode` 版本 1 数据，共 **3,228 字节**，包含进度、货币、队伍、装备、战斗、机台、随机数、帧号和全部 220 个币槽。暂停、抽屉、手指与调试演示开关属于临时界面状态。

- 适用的 `data` 分区范围为 `[0x77E0000, 0x7F60000)`。只在块 **1009–1013** 中选两块，保留弹球的 1014–1018 块。板端存档代码不会访问 `uboot` 或 SLT。此范围须专供本应用，勿与文件系统混用。
- 每块 64 页，每页 2,048 字节。头部 24 字节含 `CPR1`、版本、序号、长度、负载 CRC32、头部 CRC32。按页顺序写入两页，余量填 `FF`。只擦写非活动槽，全部读回核对后切换。
- 启动跳过坏块和其他数据，按可回绕序号选最新有效记录。新槽损坏时尝试旧槽，均损坏时初始化新游戏。仅剩一个可读槽时仍可恢复，停用写入。运行中若目标块变坏，后台会尝试替换为空白好块。
- 游戏有变化时约每 15 秒存一次。通关、升级、合成及关闭抽屉会提前排队，连续操作合并，最短间隔 1 秒。低优先级线程负责擦写和回读。关机前可执行 `cpr save sync` 并确认 `rc=0 busy=0 err=0`。单独的 `flush` 只等待已排队的写入。

## COM18 Shell

串口 115200 8N1，打开前先置 `DTR=False`、`RTS=False`。不要与 Workbench 同时占用串口。

| 命令 | 用途 |
| --- | --- |
| `cpr identity` | 版本、源码 hash、显示、触控、NAND、模式、关卡、金币、宝石、币数和启动快照。关卡编号从 0 开始 |
| `cpr fps [ms]` | 默认 3000，范围 250–30000。按实测时间和送显数计算 FPS，输出 draw、pan 分位数、绘制最大值、错误数与剩余堆字节 |
| `cpr bench [frames]` | 默认 60，范围 1–240。分别计时普通冒险和满币 JP 加转盘的逻辑与绘制，丢弃测试帧并恢复玩家状态 |
| `cpr mode 0` … `cpr mode 3` | 依次切换冒险、挑战、无尽、纯推币 |
| `cpr demo 1` / `cpr demo 0` | 开启 / 关闭调试巡航。操作会推进当前进度，不会永久解锁天赋 |
| `cpr jp` | 立即触发 JP FEVER 与幸运转盘 |
| `cpr touch down 80 400`、`cpr touch move 400 410`、`cpr touch up 400 410` | 模拟按下、拖动、抬手。坐标范围 0–479、0–853 |
| `cpr key space` | 注入按键，也支持 `1`–`5`、`p m a s w x` 中的单个字符 |
| `cpr save` / `cpr save info` | 块号、活动槽、序号、写入次数、长度、CRC、忙闲及错误码 |
| `cpr save sync` / `cpr save flush` | 同步保存当前状态 / 等待后台完成 |
| `cpr save reset` | **清除进度**。依次提交两个空记录并重新开局。另有 `cpr info`、`cpr flush`、`cpr reset` 简写 |
| `cpr shot` / `cpr shot full` | 抓取已送显前台帧，默认 240×427，完整 480×854 |

耗时单位为微秒。直方图 `draw_bins` 和 `pan_bins` 的五档上限依次为 4000、8000、12000、16667 和更长。FPS 统计覆盖整个窗口，分位数和直方图最多取最近 240 帧。

截图兼容 `npd shot`。以 `FRAME begin width=... height=... rgb=565` 开始，每条 `FRAME row=... start=... data=...` 最多覆盖 64 个像素。每组 6 位十六进制表示 2 位重复次数和 4 位颜色。`FRAME end checksum=...` 对每个解压出的 RGB565 值执行一次 32 位 FNV-1a。

## 主机回归和重建试玩版

从仓库根目录运行。需要 PowerShell、Clang/LLVM（含 WASM 和 RV32 后端）、Node.js、Python 与 Pillow，以及 Windows 字体 `consolab.ttf` 和 `simhei.ttf`。

```powershell
powershell -ExecutionPolicy Bypass -File apps\coin_push_rpg\src\tests\run_tests.ps1
powershell -ExecutionPolicy Bypass -File apps\coin_push_rpg\host\build.ps1
```

回归涵盖物理、游戏、存档逐字节损坏、模拟 NAND 断写、双槽回退、触控、奇数行距、抓屏解码与模拟串口验机。核心单独进行 freestanding 编译。板端单元的 RV32 编译使用模拟 SDK 声明与仓库 graphics565 头文件，真实 SDK 链接需执行下一节。

## 构建、烧录与实板验收

VM 入口使用 `deathflag@127.0.0.1:2222`，依赖免交互 SSH/SCP。共享 SDK 位于 `/home/deathflag/g32s10x/im_sdk_playground/graphics-792/proj`，应已有配套 graphics 和 image_accel。源码、独立 `.config` 与构建目录位于同级工作区 `/home/deathflag/g32s10x/im_sdk_playground/cpr-build`。

Windows 侧需要 pyserial、Pillow、Workbench 1.0.3 便携版及 `firmware_hub_v2/tools/workbench_mcp.py`。连接唯一一块目标板，释放 COM18。**烧录会重写 uboot 分区，验机会推进并保存当前游戏进度。** 在仓库根目录依次执行，前一步失败即停止。

```powershell
powershell -ExecutionPolicy Bypass -File apps\coin_push_rpg\tools\build_vm.ps1
if ($LASTEXITCODE) { throw 'build failed' }
python apps\coin_push_rpg\tools\flash_com18.py
if ($LASTEXITCODE) { throw 'flash failed' }
python apps\coin_push_rpg\tools\verify_com18.py
if ($LASTEXITCODE) { throw 'verification failed' }
```

1. VM 与本机均检查镜像非空且不超过 4 MiB。下载到 `out/board/spl_with_zero.bin`，旁边的 `cpr_manifest.txt` 保存 12 位源码身份与镜像 SHA-256。离线查看源码身份可执行 `python apps\coin_push_rpg\tools\flash_com18.py --source-identity`。
2. 烧录限定 `C:\tools\Workbench-1.0.3-windows-x64-portable-new\workbench.exe`，按 PID 和完整路径管理，检查 8765 的监听进程。RTS 置位时给 DTR 86 ms 脉冲进入 A108:C309 烧录模式。通过 MCP 只写 `test / G32S10 / nand / uboot`。释放 RTS 后复位，要求退出码 0、`判定A 启动: PASS`、`判定B 身份: MATCH`，保存 `out/board/boot.txt`。
3. 验机检查身份、两种基准、常规 / 巡航 / JP 突发三个 3 秒窗口、抽屉点击与巡航实际投币。60 Hz 目标的验收范围设为 59–61 FPS，绘制与交换链错误均须为零。输出 `board_shot_play.png`、`board_shot_jp.png` 与 `verification.json`。加 `--full` 抓原始分辨率，加 `--reset` 在通过后清档并复位复查。
4. 验机会暂停并连续同步存盘两次，检查进度一致、槽位切换与序号递增，正常 DTR 复位后核对启动行和 `identity` 中的 `boot_*`。其中 `boot_crc` 来自第一帧前重新编码的完整进度，可避开运行中金币和币数变化。DTR 验证硬件复位。若要验证断电保持，另在 `save sync` 成功后断电重上电，核对相同的启动快照字段。

已有完整 Linux SDK 时，也可将本目录映射到 `app/coin_push_rpg`，将 `libs/graphics`、`libs/image_accel` 映射到 `code/middleware/`，在 SDK 项目根目录运行 `bash app/coin_push_rpg/tools/build.sh`。默认输出位于 `../cpr-build/build/artifacts/`。

## 实板性能与验证数据（G32S107 EVB · 792 MHz · 32 MiB APS256 · 480×854 @ 60 Hz）

固件版本 `1.0.0`（源码身份 `0129165c8eab`），`spl_with_zero.bin` 体积 **`820,268 B`（约 `0.78 MiB`）**，通过 `COM18` 实板烧录与全自动验机（[verification.json](out/board/verification.json)）：

| 测试场景 | 实测送显帧率 | 渲染耗时 P50 | 渲染耗时 P95 | 绘制 / 交换错误 | 剩余可用堆 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 常规冒险主流程 | **59.34 FPS** | **6.54 ms** | **6.82 ms** | **0 / 0** | 28.96 MiB |
| 自动投币巡航演示 | **59.67 FPS** | **8.05 ms** | **8.83 ms** | **0 / 0** | 28.96 MiB |
| 峰值 JP FEVER + 转盘 + 220 币 | **59.34 FPS** | **9.04 ms** | **9.69 ms** | **0 / 0** | 28.96 MiB |

- **GT911 多点触控**：`I2C0 0x5d` 正常初始化，抽屉切换与台面点投实测正常。
- **SFC NAND 掉电/复位存档**：使用 `data` 分区安全双槽 `slots=[1013, 1012]`，实测 3,228 B 完整进度双槽乒乓切换（`seq 89 → 90 → 91`）后经 86 ms DTR 硬件复位重启，启动自动读回与 `boot_crc=ca920c0b`、`stage=24`、`gold=222060` 逐字节一致。
- **实板抓屏**：[常规战斗实拍](out/board/board_shot_play.png) · [JP + 幸运转盘实拍](out/board/board_shot_jp.png)。
