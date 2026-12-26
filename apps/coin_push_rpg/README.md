# 铸星远征 · Coin Push RPG

[离线试玩](host/play.html) · [25 张横屏实渲帧拼图](out/showcase/showcase_grid.png)

![雪原远征](out/showcase/01_adventure.png)

M4-A 的主机版采用原创的浮岛和星盘机台。双击 `host/play.html` 即可离线运行。进度保存在浏览器的 `cpr.starfall.v2` 本地存储中。浏览器禁止本地存储时，页面会提示本轮进度仅存在内存中。首次点击或按键启用音效。

## 怎么玩

- 在钉板上点射，长按连发，按住拖动可调整落点。摆臂开启时，点击按当前出币口位置出币。关闭摆臂后可点选落点。铜、银、金按弹匣顺序装填，弹匣容量 13。
- 硬币从玻璃槽竖直落下，过移动门立即计次，随后翻平到上推板，再滑落下层。前沿收币按铜、银、金、巨币分别结算基础币值 1、5、25、100。每枚实币给存活队员累计一次薪资，每收集 10 枚额外吐出一张扭蛋券。
- 冒险有 5 章、25 关，每关 3 波，另有四位挑战首领、无尽星塔和免费投币的纯推币模式。六人队伍可从 12 个职业中组合。装备有四槽、五档品质，工坊支持强化、洗炼、三合一和按品质自动分解。打开养成页后，自动投币和战斗继续运行。
- 战斗中穿门触发五格奖励。纯推币模式下穿门滚动九宫格，横竖斜均可连线。八条分道各自计数，每五枚加奖。奖池蓄满或同时命中至少三条线可触发全盘大奖和连续三档彩金。
- 左侧勇者卡可定位队员。右下扭蛋消耗一张券随机获取装备，背包打开工坊。自动投币初始可用，首项机台天赋提升补弹速度。

| 按键 | 操作 |
| --- | --- |
| Space、滚轮 / X | 投币 / 切换 1、3、5、10 倍 |
| A / B / F | 自动投币 / 自动摆臂 / 2 倍速 |
| S / W | 震台 / 护栏 |
| 1–5 | 勇者、装备、天赋、城镇、模式 |
| P / M | 暂停或继续 / 切换模式 |

## 横屏 3D 与板端边界

主机版使用 854×480 的 RGB565 帧缓冲，物理坐标 x 表示横向位置，y 指向收集口，z 为离台高度。每秒 60 个固定步长，2 倍速每次推进两步。动态容量是 220 枚，空间网格按周围九格计算接触。

`src/cpr_scene.c` 将低多边形网格透视投影到 Q4 屏幕坐标，用共享的 `graphics3d_draw_indexed` 和 16 位深度测试绘制。每次切换模式或章主题重建静态颜色与深度缓存。每帧恢复这两块缓存，绘制推板、摆臂、硬币、双方角色和弹道，最后显示 HUD。连续表面整块复制，带行填充的表面逐行复制。板端模拟通过测试专用的 Clang 向量头文件执行 AIE 代码路径。

**M4-A 仅交付主机版。** TFT050 面板的 90 度送显、GT911 实机坐标映射和 COM18 烧录验收留给 M4-B。当前模拟器在测试夹具中转换两个坐标系。下方板端工具与 `out/board` 数据保留作旧竖屏版本的参考，不能用于判断横屏版性能或直接烧录本轮代码。

## NAND 存档

游戏使用 v2 小端二进制数据，共 **3,228 字节**，包含进度、装备、战斗、弹匣、分道、随机数和全部 220 个币槽。空中存档保留过门与入道状态。版本、长度或 CRC32 不符时拒绝加载，重新初始化。旧版浏览器存档保留在原键中。

- 适用的 `data` 分区范围为 `[0x77E0000, 0x7F60000)`。只在块 **1009–1013** 中选两块，保留弹球的 1014–1018 块。板端存档代码不会访问 `uboot` 或 SLT。此范围须专供本应用，勿与文件系统混用。
- 每块 64 页，每页 2,048 字节。头部 24 字节含 `CPR1`、版本、序号、长度、负载 CRC32、头部 CRC32。按页顺序写入两页，余量填 `FF`。只擦写非活动槽，全部读回核对后切换。
- 启动跳过坏块和其他数据，按可回绕序号选最新有效记录。新槽损坏时尝试旧槽，均损坏时初始化新游戏。仅剩一个可读槽时仍可恢复，停用写入。运行中若目标块变坏，后台会尝试替换为空白好块。
- 游戏有变化时约每 15 秒存一次。通关、升级、合成及关闭面板会提前排队，连续操作合并，最短间隔 1 秒。低优先级线程负责擦写和回读。关机前可执行 `cpr save sync` 并确认 `rc=0 busy=0 err=0`。单独的 `flush` 只等待已排队的写入。

## COM18 Shell 参考

串口 115200 8N1，打开前先置 `DTR=False`、`RTS=False`。不要与 Workbench 同时占用串口。

| 命令 | 用途 |
| --- | --- |
| `cpr identity` | 版本、源码 hash、显示、触控、NAND、模式、关卡、金币、宝石、币数和启动快照。关卡编号从 0 开始 |
| `cpr fps [ms]` | 默认 3000，范围 250–30000。按实测时间和送显数计算 FPS，输出 draw、pan 分位数、绘制最大值、错误数与剩余堆字节 |
| `cpr bench [frames]` | 默认 60，范围 1–240。分别计时普通冒险和满币 JP 加转盘的逻辑与绘制，丢弃测试帧并恢复玩家状态 |
| `cpr mode 0` … `cpr mode 3` | 依次切换冒险、挑战、无尽、纯推币 |
| `cpr demo 1` / `cpr demo 0` | 开启 / 关闭调试巡航。操作会推进当前进度，不会永久解锁天赋 |
| `cpr jp` | 立即触发 JP FEVER 与幸运转盘 |
| `cpr touch down 80 400`、`cpr touch move 400 410`、`cpr touch up 400 410` | 模拟按下、拖动、抬手。当前逻辑坐标范围 0–853、0–479 |
| `cpr key space` | 注入按键，也支持 `1`–`5`、`p m a b f s w x` 中的单个字符 |
| `cpr save` / `cpr save info` | 块号、活动槽、序号、写入次数、长度、CRC、忙闲及错误码 |
| `cpr save sync` / `cpr save flush` | 同步保存当前状态 / 等待后台完成 |
| `cpr save reset` | **清除进度**。依次提交两个空记录并重新开局。另有 `cpr info`、`cpr flush`、`cpr reset` 简写 |
| `cpr shot` / `cpr shot full` | 抓取已送显前台帧，默认 240×427，完整 480×854 |

耗时单位为微秒。直方图 `draw_bins` 和 `pan_bins` 的五档上限依次为 4000、8000、12000、16667 和更长。FPS 统计覆盖整个窗口，分位数和直方图最多取最近 240 帧。

截图兼容 `npd shot`。以 `FRAME begin width=... height=... rgb=565` 开始，每条 `FRAME row=... start=... data=...` 最多覆盖 64 个像素。每组 6 位十六进制表示 2 位重复次数和 4 位颜色。`FRAME end checksum=...` 对每个解压出的 RGB565 值执行一次 32 位 FNV-1a。

## 主机回归和重建试玩版

从仓库根目录运行。需要 PowerShell、Clang/LLVM（含 WASM 和 RV32 后端）、Node.js、Python、NumPy 与 Pillow，以及 Windows 字体 `consolab.ttf` 和 `simhei.ttf`。

```powershell
python apps/coin_push_rpg/tools/gen_font.py
powershell -ExecutionPolicy Bypass -File apps\coin_push_rpg\src\tests\run_tests.ps1
powershell -ExecutionPolicy Bypass -File apps\coin_push_rpg\host\build.ps1
python apps/coin_push_rpg/tools/render_showcase.py
```

回归涵盖物理、游戏、存档逐字节损坏、模拟 NAND 断写、双槽回退、触控、奇数行距、抓屏解码与模拟串口验机。核心单独进行 freestanding 编译。板端单元的 RV32 编译使用模拟 SDK 声明与仓库 graphics565 头文件，真实 SDK 链接与实机验证留到 M4-B。

## 旧竖屏版本的构建、烧录与实板验收记录

VM 入口使用 `deathflag@127.0.0.1:2222`，依赖免交互 SSH/SCP。共享 SDK 位于 `/home/deathflag/g32s10x/im_sdk_playground/graphics-792/proj`，应已有配套 graphics3d、graphics 和 image_accel。源码、独立 `.config` 与构建目录位于同级工作区 `/home/deathflag/g32s10x/im_sdk_playground/cpr-build`。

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
3. 验机检查身份、两种基准、常规 / 巡航 / JP 突发三个 3 秒窗口、面板点击与巡航实际投币。60 Hz 目标的验收范围设为 59–61 FPS，绘制与交换链错误均须为零。输出 `board_shot_play.png`、`board_shot_jp.png` 与 `verification.json`。加 `--full` 抓原始分辨率，加 `--reset` 在通过后清档并复位复查。
4. 验机会暂停并连续同步存盘两次，检查进度一致、槽位切换与序号递增，正常 DTR 复位后核对启动行和 `identity` 中的 `boot_*`。其中 `boot_crc` 来自第一帧前重新编码的完整进度，可避开运行中金币和币数变化。DTR 验证硬件复位。若要验证断电保持，另在 `save sync` 成功后断电重上电，核对相同的启动快照字段。

已有完整 Linux SDK 时，也可将本目录映射到 `app/coin_push_rpg`，将 `libs/graphics3d`、`libs/graphics`、`libs/image_accel` 映射到 `code/middleware/`，在 SDK 项目根目录运行 `bash app/coin_push_rpg/tools/build.sh`。默认输出位于 `../cpr-build/build/artifacts/`。

## 旧竖屏版本实板性能与验证数据（G32S107 EVB · 792 MHz · 32 MiB APS256 · 480×854 @ 60 Hz）

固件版本 `1.0.0`（源码身份 `0129165c8eab`），`spl_with_zero.bin` 体积 **`820,268 B`（约 `0.78 MiB`）**，通过 `COM18` 实板烧录与全自动验机（[verification.json](out/board/verification.json)）：

| 测试场景 | 实测送显帧率 | 渲染耗时 P50 | 渲染耗时 P95 | 绘制 / 交换错误 | 剩余可用堆 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 常规冒险主流程 | **59.34 FPS** | **6.54 ms** | **6.82 ms** | **0 / 0** | 28.96 MiB |
| 自动投币巡航演示 | **59.67 FPS** | **8.05 ms** | **8.83 ms** | **0 / 0** | 28.96 MiB |
| 峰值 JP FEVER + 转盘 + 220 币 | **59.34 FPS** | **9.04 ms** | **9.69 ms** | **0 / 0** | 28.96 MiB |

- **GT911 多点触控**：`I2C0 0x5d` 正常初始化，面板切换与台面点投实测正常。
- **SFC NAND 掉电/复位存档**：使用 `data` 分区安全双槽 `slots=[1013, 1012]`，实测 3,228 B 完整进度双槽乒乓切换（`seq 89 → 90 → 91`）后经 86 ms DTR 硬件复位重启，启动自动读回与 `boot_crc=ca920c0b`、`stage=24`、`gold=222060` 逐字节一致。
- **实板抓屏**：[常规战斗实拍](out/board/board_shot_play.png) · [JP + 幸运转盘实拍](out/board/board_shot_jp.png)。
