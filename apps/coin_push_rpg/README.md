# 铸星远征 · Coin Push RPG

[离线试玩](host/play.html) · [30 张横屏实渲帧拼图](out/showcase/showcase_grid.png)

![雪原远征](out/showcase/01_adventure.png)

M5 采用 100% 全屏 `854×480` 3D 峡谷视口、真实库仑静摩擦双机台物理（冒险 4 层钉板机台 vs 1:1 纯推币九宫格/转转乐/倍率滑道八通道瀑布喷币机台）、双圈厚金属硬币 Gouraud 光照与悬浮立体挂件 UI。双击 `host/play.html` 即可离线运行。进度保存在浏览器的 `cpr.starfall.v3` 本地存储中。浏览器禁止本地存储时，页面会提示本轮进度仅存在内存中。首次点击或按键启用音效。

## 怎么玩

- 在钉板上点射，长按连发。硬币从顶部中央落入两片平行挡板之间。按住拖动可控制倾角，左右两侧分别向左、向右偏转。松手后自动摆臂恢复，关闭自动摆臂则保持选定角度。铜、银、金按弹匣顺序装填，弹匣容量 13。
- 硬币从玻璃槽竖直落下，过移动门立即计次，随后翻平到上推板，再滑落下层。前沿收币按铜、银、金、巨币分别结算基础币值 1、5、25、100。第 1、4 位领铜币，第 2、5 位领银币，第 3、6 位领金币。对应席位无人存活时全队分发。每收集 10 枚实币额外吐出一张扭蛋券。
- 冒险有 5 章、25 关，每关 3 波，另有四位挑战首领、无尽星塔和有独立币库的纯推币模式。六人队伍可从 12 个职业中组合。装备有四槽、五档品质，工坊支持强化、洗炼、三合一和按品质自动分解。打开养成页后，自动投币和战斗继续运行。
- 冒险穿门点亮下方的 BONUS 灯箱，轮转可触发雷击、震台、鼓舞、狂暴或币雨。自动投币与手动投币共用冷却和余额。钱包和弹匣都空时，等 4 秒会补给 3 金币，仍需主动投币或开启自动投币。
- 纯推币的目标是 100 万。初始币库 800，每投 1 币扣 1 币并累加四档奖池。穿门依次玩九宫格、九宫格、转转乐、九宫格、倍率滑道。九宫格横竖斜共八线，按图标奖励金币、16 层币塔或 JP1–3。双线合并派彩，若同时中两档 JP 则取较高奖池。三线及以上获得 ALL。四档基础奖池为 500、1,000、2,000 和 3,000，中奖后该档回到底值。
- 每过一道，对应图标升 1 级，最高 30 级。金币和 JP 每级加 1 币，币塔每 4 级加 1 币（向上取整）。八道全亮时熄灯并加一次 BONUS SPIN，已积累的等级保留。派彩与展示期间新获得的机会排队等待，最多 99 次。
- 大屏显示奖项、总数和待吐数。两侧拱门交替向上推板抛出奖励，币塔从后方舱口推出。满载时合并面值，余量保留在队列。普通金币前沿落下回收 1 币，合并币按面值回收，侧沟无收益。点击右上角摄像机切换全景与特写。
- 跨机台切换时会重新铺底、关闭连发并退回未转完的次数。两边的余额、待转次数与未吐完的奖励分别保留，已落到旧台面上的硬币不会带到另一台。
- 右上角「养成」或「模式」打开抽屉，可切换五个标签或调整声音。左侧勇者卡可定位队员。右下扭蛋消耗一张券随机获取装备，背包打开工坊。自动投币初始可用，首项机台天赋提升补弹速度。

| 按键 | 操作 |
| --- | --- |
| Space、滚轮 / X | 投币 / 切换 1、3、5、10 倍 |
| A / B / F | 自动投币 / 自动摆臂 / 2 倍速 |
| S / W | 震台 / 护栏 |
| 1–5 | 勇者、装备、天赋、城镇、模式 |
| V | 纯推币全景 / 推币台特写 |
| P / M | 暂停或继续 / 切换模式 |

## 横屏 3D 与板端架构

主机版与板端共用同一套 freestanding C11 引擎与 854×480 RGB565 横屏渲染管线，物理坐标 x 表示横向位置，y 指向收集口，z 为离台高度。每秒 60 个固定步长，2 倍速每次推进两步。开局 170 枚，容量 288 枚，空间网格按周围九格计算接触。投币高度 398，挡板铰点固定在 x=141、219 和 z=395，摆动周期 120 步，冒险最大倾角 54°，纯推币 46°。冒险有四层共 14 枚碰撞件，纯推币有九根银柱。下层低速锁止，供币受阻时推板在回程末端切换长行程。越沿时触发一次音效和收益，实体继续翻转，落至 z ≤ -110 才释放槽位。

`src/cpr_scene.c` 将低多边形网格透视投影到 Q4 屏幕坐标，链接仓库与 SDK 共享的 `graphics3d`（`graphics3d_draw_indexed_lod` + 16 位深度测试 + 128-bit Ingenic AIE 向量光栅化）。主机与板端均只缓存当前场景的一套 RGB565 颜色和深度平面。板端每行按 864 像素对齐，两平面共 1,658,880 字节，显示仍为 854×480。切换章节或停稳机位时按需重烘焙，过渡镜头直接绘入活动缓冲。板端在两种机台上都按 16×16 图块追踪投影范围。上一帧的三维物体需要恢复颜色和深度，二维动效和变化的挂件只恢复颜色。三张物理页分别累积待旋转的图块。

硬币采用十二边形齿边、凸环、凹盘、浮雕与接触暗影。板端按镜头、材质、距离、倾角和高光复用最多 512 个 Gouraud 光栅化结果，支持台面 0° 至 45° 的每个整数角及立币。AIE 一次处理 8 个像素，以掩码排除透明孔隙并严格比较深度。越沿翻落的硬币仍使用实时旋转网格。勇者与敌方的攻击光效分别留在两岸，同一目标的普通伤害和暴击各自合并上浮，发薪反馈集中在领薪角色的薪资球。

在 G32S107 物理 480×854 竖屏 TFT050 面板上，`cpr_display.c` 采用三缓冲异步交换链（`buffers=3, async=1`）与 128-bit AIE 向量 16×16 分块转置（外层 X / 内层 Y 保持 15 KiB L1 D-cache 局部性），支持 `90° / 270°` 实时横屏旋转送显，并通过数学精确逆映射对接 GT911 多点触控。

## NAND 存档

游戏使用 v3 小端二进制数据，共 **4,064 字节**，包含进度、装备、战斗、弹匣、分道、随机数和全部 288 个币槽。存档保留机位、奖池、小游戏、吐币队列、过门与入道状态、翻落方向和角度。v1/v2 档会被拒绝并重新开局。版本、长度或 CRC32 不符时拒绝加载，重新初始化。旧版浏览器存档保留在原键中。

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
| `cpr bench [frames]` | 默认 60，范围 1–240。分别计时 3D 冒险、1:1 纯推币和峰值 JP 喷币的绘制、逻辑与旋转耗时，丢弃测试帧并恢复玩家状态 |
| `cpr rotate [90\|270]` | 查询或实时切换 TFT050 横屏 90° / 270° 旋转方向与 GT911 触控逆映射 |
| `cpr mode 0` … `cpr mode 3` | 依次切换冒险、挑战、无尽、纯推币 |
| `cpr demo 1` / `cpr demo 0` | 开启 / 关闭调试巡航。操作会推进当前进度，不会永久解锁天赋 |
| `cpr jp` | 纯推币空闲时触发 ALL 并返回待吐数，冒险触发大奖与转盘 |
| `cpr touch down 80 400`、`cpr touch move 400 410`、`cpr touch up 400 410` | 模拟按下、拖动、抬手。当前逻辑坐标范围 0–853、0–479 |
| `cpr key space` | 注入按键，也支持 `1`–`5`、`p m a b f s w x v` 中的单个字符 |
| `cpr save` / `cpr save info` | 块号、活动槽、序号、写入次数、长度、CRC、忙闲及错误码 |
| `cpr save sync` / `cpr save flush` | 同步保存当前状态 / 等待后台完成 |
| `cpr save reset` | **清除进度**。依次提交两个空记录并重新开局。另有 `cpr info`、`cpr flush`、`cpr reset` 简写 |
| `cpr shot` / `cpr shot full` | 抓取已送显正放横屏前台帧，默认 427×240，完整 854×480 |

耗时单位为微秒。直方图 `draw_bins` 和 `pan_bins` 的五档上限依次为 4000、8000、12000、16667 和更长。FPS 统计覆盖整个窗口，分位数和直方图最多取最近 240 帧。

截图兼容 `npd shot`。以 `FRAME begin width=... height=... rgb=565` 开始，每条 `FRAME row=... start=... data=...` 最多覆盖 64 个像素。每组 6 位十六进制表示 2 位重复次数和 4 位颜色。`FRAME end checksum=...` 对每个解压出的 RGB565 值执行一次 32 位 FNV-1a。

## 主机回归和重建试玩版

从仓库根目录运行。需要 PowerShell、Clang/LLVM（含 WASM 和 RV32 后端）、Node.js、Python、NumPy 与 Pillow，以及 Windows 字体 `consolab.ttf` 和 `simhei.ttf`。

```powershell
python -B apps/coin_push_rpg/tools/gen_font.py
python -B apps/coin_push_rpg/tools/render_showcase.py
powershell -ExecutionPolicy Bypass -File apps\coin_push_rpg\src\tests\run_tests.ps1
powershell -ExecutionPolicy Bypass -File apps\coin_push_rpg\host\build.ps1
```

回归涵盖物理、游戏、存档逐字节损坏、模拟 NAND 断写、双槽回退、触控、奇数行距、抓屏解码与模拟串口验机。核心单独进行 freestanding 编译。板端单元的 RV32 编译使用模拟 SDK 声明与仓库 graphics565 头文件，五组主机基准回放双步逻辑与三缓冲轮换，报告耗时、实例比例、实时和烘焙三角形数及脏图块占比。实板帧率以同一源码身份的四个 3 秒窗口为准。

## 构建、烧录与实板验收（G32S107 横屏真 3D）

VM 入口使用 `deathflag@127.0.0.1:2222`，依赖免交互 SSH/SCP。共享 SDK 位于 `/home/deathflag/g32s10x/im_sdk_playground/graphics-792/proj`，已配套 `graphics3d`、`graphics` 和 `image_accel`。源码、独立 `.config` 与构建目录位于同级工作区 `/home/deathflag/g32s10x/im_sdk_playground/cpr-build`。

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
2. 烧录限定 `C:\tools\Workbench-1.0.3-windows-x64-portable-new\workbench.exe`，按 PID 和完整路径管理，检查 8765 的监听进程（绝不误杀其他 Workbench 实例）。RTS 置位时给 DTR 86 ms 脉冲进入 A108:C309 烧录模式。通过 MCP 只写 `test / G32S10 / nand / uboot`（兼容 `0x77E0000` 真实分区布局）。释放 RTS 后复位，要求退出码 0、`判定A 启动: PASS`、`判定B 身份: MATCH`，保存 `out/board/boot.txt`。
3. 验机检查身份、90°/270° 旋转、三场景 `bench`、常规冒险 / 自动巡航 / 1:1 模拟器 / 峰值 JP 四个 3 秒窗口（全部要求 `>= 30 FPS`、绘制与交换链错误为零）、触控面板切换与巡航实际投币。输出 `board_shot_play.png`、`board_shot_sim.png`、`board_shot_jp.png` 与 `verification.json`。加 `--full` 抓 854×480 原始分辨率，加 `--reset` 在通过后清档并复位复查。
4. 验机会暂停并连续同步存盘两次，检查进度一致、槽位切换与序号递增，正常 DTR 复位后核对启动行和 `identity` 中的 `boot_*`。其中 `boot_crc` 来自第一帧前重新编码的完整进度，可避开运行中金币和币数变化。DTR 验证硬件复位。若要验证断电保持，另在 `save sync` 成功后断电重上电，核对相同的启动快照字段。

已有完整 Linux SDK 时，也可将本目录映射到 `app/coin_push_rpg`，将 `libs/graphics3d`、`libs/graphics`、`libs/image_accel` 映射到 `code/middleware/`，在 SDK 项目根目录运行 `bash app/coin_push_rpg/tools/build.sh`。默认输出位于 `../cpr-build/build/artifacts/`。

## 历史实板性能与验证数据（G32S107 EVB · 792 MHz · 32 MiB APS256 · 854×480 全屏横屏真 3D）

固件版本 `1.0.0`（源码身份 `c4c4eee60fba`），`spl_with_zero.bin` 体积 **`550,696 B`（约 `0.53 MiB`）**，已通过 `COM18` 实板烧录与全自动验机（[verification.json](out/board/verification.json)）：

| 测试场景 | 实测送显帧率 | 3D 绘制 P50 | AIE 旋转 P50 | 物理逻辑 P50 | 总耗时 P50 | 错误数 | 剩余堆 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 常规冒险（全屏 3D 峡谷 + 170 币战斗） | **40.00 FPS** | 19.25 ms | 3.24 ms | 2.45 ms | 24.91 ms | **0 / 0** | 16.40 MiB |
| 自动巡航（自动连投 + 3D 激战 + 199 币） | **32.22 FPS** | 22.03 ms | 4.31 ms | 4.34 ms | 30.82 ms | **0 / 0** | 16.40 MiB |
| 1:1 纯推币机（青蓝山崖 + 3×3 槽 + 悬空翻落） | **59.55 FPS (60Hz)** | 8.50 ms | 2.89 ms | 1.67 ms | 13.14 ms | **0 / 0** | 16.40 MiB |
| 峰值 JP 爆发（ALL 瀑布喷币 + 满载 288 币） | **53.66 FPS** | 10.39 ms | 2.94 ms | 3.87 ms | 17.20 ms | **0 / 0** | 16.40 MiB |

- **显示与触控**：三缓冲异步送显（`buffers=3, async=1`）+ 128-bit AIE 16×16 分块按脏图块 90°/270° 旋转（`cpr rotate` 实测切换正常）；GT911 多点触控（`I2C0 0x5d`）数学逆映射实测抽屉开关与台面点投正常。
- **SFC NAND v3 双槽掉电/复位存档**：使用 `data` 分区安全双槽 `slots=[1013, 1012]`（与弹球 `1014–1018` 完全隔离，自动拒绝 v1/v2 旧档），实测 **4,064 B** 完整进度（含 288 枚硬币与双机台队列）乒乓写盘（`seq 13 → 14 → 15`）经 86 ms DTR 硬件复位重启后，`boot_seq=15`、`boot_crc=7a5385c3`、`mode=3`、`stage=3`、`gold=4537`、`coins=273` 逐位一致恢复。
- **实板全屏横屏真 3D 抓屏**：[冒险战斗实拍](out/board/board_shot_play.png) · [1:1 纯推币机实拍](out/board/board_shot_sim.png) · [ALL 瀑布爆发实拍](out/board/board_shot_jp.png)。
