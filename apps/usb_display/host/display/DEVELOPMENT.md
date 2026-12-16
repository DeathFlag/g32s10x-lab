[THE HUB](../../README.md)　/　[Windows 连接中心](README.md)　/　开发者

# 构建和验证 HubDisplay 1.0.16.0

只要使用程序请看[第一次投屏](../../docs/first-share.md)。这里说明 Windows 11 x64 的编译和分发边界。[板端构建、USB 约定和旧控制台](../../docs/firmware.md)另有说明。

| 目标 | 使用哪个入口 |
| --- | --- |
| 带 HubMusic 2.26.0 的公测 ZIP | [bundle.cmd](bundle.cmd)，内部先调用 [basic.cmd](basic.cmd) |
| 只开发连接中心 | 单独运行 `basic.cmd`，使用 `HUB_MIRROR_ONLY`，关闭实验适配器发流和维护入口 |
| 自研 HubIdd 实验 | [隔离实验包说明](README.md#开发和实验)与 [build.cmd](build.cmd)，需 WDK。与用户手动安装的第三方 VDD 分开 |

## 构建公测包

准备 [Visual Studio Build Tools](https://visualstudio.microsoft.com/downloads/) 18.3.2、MSVC C++20、[Windows SDK](https://developer.microsoft.com/windows/downloads/windows-sdk/) 10.0.26100.0、C++/WinRT、Windows PowerShell 5.1 与 Python 3.12 标准库。无需板端 SDK 或驱动。使用 **x64 Native Tools 命令提示符**，从仓库根目录进入应用。每次使用不存在的新输出目录。

~~~bat
cd apps\usb_display\host\display
bundle.cmd ".\out-user"
~~~

成功后核对 `out-user\THE-HUB-Windows-x64-1.0.16.0.zip` 及终端打印的 SHA-256。只取这个 ZIP，不要分发整个输出目录。公测程序未签名，包内无固件、驱动、安装器或 SDK。

- [package.py](package.py)逐一比对 ZIP 和解压布局、成员字节、x64 程序版本及助手摘要。六项为 `HubDisplay.exe`、`README.md`、[NOTICE](NOTICE)、[VDD-modes.xml](VDD-modes.xml)、`Music/HubMusic.exe` 和 [Music/NOTICE](../mini/NOTICE)。
- [BASIC.md](BASIC.md)会成为包内 `README.md`。[本地指南读取器](connection_help.hpp)按 UTF-8 纯文本显示，大小须在 1 字节至 128 KiB 之间。基本操作需脱离图片和仓库相对链接。修改指南后重新构建并记录**新 ZIP** 的摘要，即使版本号没变。
- 驱动实验构建会将[本目录 README](README.md)复制到 `Display-Lab`。独立驱动实验所需的离线说明保留在该文件中。

## 离线验证

仍在上述目录运行。先检查版本，再用模拟状态和临时目录核对完整包、缺件、错放、替换与恢复。每步应返回 0。`Layout.py` 只启动测试目标，不启动 ZIP 中的用户程序。

~~~bat
powershell.exe -NoProfile -NonInteractive -File .\VerifyVersion.ps1
tests\Connect.cmd ".\out-tests"
python -B -X utf8 tests\Layout.py ".\out-user" ".\out-tests"
~~~

[连接用例](tests/Connect.cpp)使用合成时间、协议数据和模拟设备。输出目录的同名程序夹具只用于文件发现规则，请勿执行。旧 [Frames.cpp](tests/Frames.cpp) 依赖公开树未提供的 `Direct.inc`，本节的构建和检查不依赖该旧用例。

若要单独测试安装帮助的按钮和提示，先构建基础目录。此用例模拟设备状态并拦截官网按钮，不启动浏览器。基础目录顶层的程序、指南、NOTICE 和 XML 用于独立检查，`obj` 留作中间文件。

~~~bat
basic.cmd ".\out-basic"
rc /nologo /d PORTABLE /fo out-basic\obj\help.res component.rc
cl /nologo /std:c++20 /MT /O2 /EHsc /utf-8 /W4 /DUNICODE /D_UNICODE /I. tests\ConnectionHelp.cpp out-basic\obj\help.res user32.lib shell32.lib ole32.lib /Foout-basic\obj\ /Fe:out-basic\obj\ConnectionHelp.exe
out-basic\obj\ConnectionHelp.exe
~~~

## 选择来源与结束共享

从 [view.hpp](view.hpp) 的按钮状态、[connection_help.hpp](connection_help.hpp) 的连接检测进入 [share.hpp](share.hpp) 和 [capture.hpp](capture.hpp)。检测在用户请求时尝试独占打开空闲接口，正在选源或共享时跳过。VDD 不参与镜像授权。

公测版仅限无敏感画面。Windows 选择器绑定连接中心的 HWND，普通用户显式选择并再次确认后才允许采集。来源名称只在当前界面显示，不写入摘要或日志。手动扩展沿用选择器，用户选择已启用的虚拟整屏。镜像走 share.hpp 的 openSource 分支，仍核对身份、AUTO、独占、暂停、维护和代次。测试专用的 WindowCapture.cpp 仅将本进程创建的窗口交给 CreateForWindow，使用模拟 USB。禁止用个人桌面代替该窗口。

capture.hpp 在独立 MTA 上轮询两个 WGC 帧缓冲，D3D11 按实际行距读回 SDR BGRA8，丢弃过渡尺寸。高动态范围色调映射未实现。指针关闭，使用系统相对时间拒绝乱序。仅保留最新一帧，发送线程按板上方向等比双线性缩放、居中补黑，复用现有编码、静帧和音乐共享逻辑。切换来源、锁屏、断开或结束会话均取消旧许可，不重试旧来源。

视频逐包检查授权。主机按最近一次成功开启或 PAN 的提交前时刻计时，2 秒到期后结束旧授权，重新选择并确认才能继续。2.25.2 接收端的视频有效期为 2500 ms。仅在仍独占设备时尝试限时清理，不重新打开已交接的接口。清理写入成功不能证明面板已清屏。

## 版本与助手身份

四段版本在 [display_version.h](display_version.h) 的 `HUB_RELEASE` 维护。资源、正式 PE 比较、登录参数、原生维护和界面从这里派生。独立脚本、INF 和说明也需同步，`basic.cmd` 与 `build.cmd` 会运行 [VerifyVersion.ps1](VerifyVersion.ps1)。历史归档审计脚本保留原版目标。

构建助手使用同仓库的 [host/mini](../mini/)、[component.rc](component.rc) 的 `MUSIC` 资源及 `/Brepro`。固定 MSVC 工具链后应重现 2.26.0 的完整文件摘要。版本或字节不符时停止封包并复核来源，不要跳过比较。不要用无资源的单文件编译结果替代配套版本。运行时只信任原目录 Music 子目录的固定成员，部署副本根据已验证的 Origin.txt 返回原包。主窗口不接收播放内容。

### 登录、退出与迁移

- **连接中心**　登录时以 `--background-1.0.16.0` 常驻，旧 `--background` 启动参数仍可用。未标版的旧自启项保留并标为外部管理。
- **音乐助手**　使用原包入口的 `--music-login-1.0.16.0`，在单例及设备初始化前核对当前用户选择与助手身份，限时等待后退出，只留下独立助手。助手冲突、路径变化和策略阻止时保留原项。
- **停止助手**　核对同一登录用户、会话、文件、进程 ID、创建时间及窗口所属进程。停止须明确确认，等待约四秒，禁止按名称结束进程。
- **退出连接中心**　关闭窗口只会收起。明确退出时，音乐任务从确认入队到末次回读独占任务位，单一后台线程消费。窗口继续处理消息，操作失败或超过 6 秒仍未核实则取消本次退出并提示。超时只取消这次退出，保留助手自己的单例、托盘、直连与显示共享规则。

最终回读会清除等待提示，关闭警告框后界面立即刷新。未完成前不要重复提交。核对具体失败原因后再试，不自动退出或强杀。相同回读保留结果，新的任务、登录项变化或实例替换会使旧结果失效。

自启归属只认当前版本生成的完整命令。显示项还可匹配经核实文件和 Origin.txt 来源的部署副本，音乐项只从原包入口启动。对其他 Run 值和快捷方式只检查目标及参数，不执行命令或追踪失效链接。辅助入口必须是 HubDisplay.exe 的单独音乐登录参数。目录片段和显示名称不作为归属证据。未知配置保持原样。写入前重读，写完核实，不对外部更改做回滚。注册表检查与写操作并非跨进程的原子事务。

## 协议和许可

| 组件 | 边界 |
|---|---|
| 基础入口 | 一个登录会话一个发送端。重复打开唤回窗口，登录参数 --background 安静启动。--state PID 只读，状态码延续 100–119。--console、--resume、--exit 只操作现有会话。--log 接受计数文件路径。--check-usb 属于显式设备诊断，不在离线流程中使用 |
| 固件 | 单块 THE HUB 2.25.2-hslo，A108:AD13，2.25.2-fs 仅构建。MI_01 厂商 HID 协议 3，MI_04 标准触摸。控制台标识 0x83 时退让。非 AUTO 可独立校时，不启动视频 |
| 校时 | Windows 报告 ID 0 后为 A2、01、本地时分秒和从 5A 开始的异或值。只收本连接发送后 900 ms 内的 80 48 41 SS 47 32。单个未决请求，发送偏移约 0、2、7 秒，所有写尝试共用 1 秒单调时间间隔，包括失败与重连。排空本句柄旧消息，断开取消，最近用过的秒值隔离 65 秒。协议没有随机请求号，无法鉴别任意延迟后恰好重新落入同秒窗口的报文 |
| 恢复 | 设备通知及约 1.5 秒补查，协议沉默 3.5 秒后失效。恢复、改时、时区和本地 02:00 触发重校。状态行分别来自设备清单、HID、安装回执、活动显示路径、桌面帧和 USB 完成。面板可见性单独核实 |
| 显示 | 私有接口 0x06010002，保持已有方向和无帧让出策略。WinUSB 绑定不代表实开。HubMusic 2.26.0 保持直连和共享路径，视频与校时各用共享 HID 句柄，音乐确认走 0x53 |
| 实验构建 | 另需 [WDK x64 10.0.26100.6584](https://www.nuget.org/packages/Microsoft.Windows.WDK.x64/10.0.26100.6584)，使用包内 c 目录、UMDF 2.25、IddCx 1.2。build.cmd 接受 WDK 根目录及新输出目录。此构建使用独立实验提供商和回执，不提供正式安装动作。保留原实验隔离与签名要求 |
| 许可 | 主项目代码沿用仓库权利声明。公开可读不自动授予再分发许可。微软静态运行库依工具许可使用，系统字体、系统 COM 组件、GDI+、SDK、WDK 均不随包再分发。助手 NOTICE 中的 MIT 声明适用于注明的第三方材料。助手本体的分发范围另行核准，基础版未链接该组件。正式发放前须确认项目授权和运行库分发资格 |

## 维护结果与校时

立即校时在发送后一秒内禁用。接受后显示排队或等待回执。自动事件在未决期间合并为一次重校，原请求先确认或超时。重试沿用退避，发出时重新取本地时间。断开或交接后不沿用未决请求。测试通过内存中的 Store 模型、原生编排和合成时间验证各分支，Layout.py 只运行隔离测试入口，绝不启动解压包内的程序。真实 Windows 登录、USB 和签名包维护仍需独立系统验证。

<details>
<summary>维护构建专用 · 返回码、待办恢复与正式包接入</summary>

以下内容供维护组件的开发者参考。公测包不提供这些安装和卸载操作。

普通检查只读取节点和回执。正式原件可以主动“核查并卸载”，重新确认和授权。安装返回 26 表示发现无回执的同版仓库残留，禁止继续绑定。20 保留给旧回执或前置条件不符。任何移除都需设备侧重验，即使只看到用户文件。Store 中的 Invoke-HubNativeStep 将设备结果经 Apply 和安装组件原样传回。移除返回字使用高 8 位表示进度和来源，低 24 位承载结果。全部组件使用同版契约。

| 高字节（十六进制） | 解释 |
|---|---|
| 41 | 设备拆除前拒绝，25 表示等待安装后的重启 |
| 42、46 | 已开始拆除，分别为删包和移除节点的子进程错误 |
| 43、44、45 | 已核清且结果为 0、待重启 3010、中途异常待查 21 |
| 47、48 | 删包或节点结果超出 0 至 16777215，低位映射为 21。完整值在受保护待办 |

待办 `Step` 接受 `remove-node`、`remove-package`、`finish`，以及 `node-result-` 或 `package-result-` 后跟非零十进制数。Windows PowerShell 的 `LASTEXITCODE` 为有符号 Int32。保留其符号，也接受同一 DWORD 的无符号表达。范围为 −2147483648 至 4294967295，负数如 package-result--1 对应 0xFFFFFFFF。拒绝前导零、额外符号、尾随字符和越界输入。成功的 0 不产生失败步骤。

`LastResult` 记录最近的完整失败步骤，旧记录可以没有此字段。重试先核实版本、提供商、节点、原始及发布 INF、目录、成员与引用，按剩余对象继续。旧版待办需匹配旧版材料及修复后的同版本维护组件，不能交给新版接管。不要手工改写、删除待办或强删设备。

Invoke-HubDeviceStep 为每次调用初始化 Interrupted，只有已经开始拆除且抛异常时设置它。正常子进程返回 21 时，节点进度为 0x46000015，删包为 0x42000015，待办记录 node-result-21 或 package-result-21。调用中断时保留 remove-node 或 remove-package，传回 0x45000015，按异常待查提示同版原可信套件复查。不要根据最终返回数字推断步骤。Apply 和安装组件原样传回进度字，实验命令行仍用原约定。测试在独立目录写出每个输入的快照，模拟同次启动及重启后的重试。

只有外层授权取消返回 1223 且保留会话。拆除后的子进程 1223 返回 21，摘要保留设备原码。设备 22 与核清后用户清理 22 按进度和来源区分。拆除后独立尝试停止与注销，保留失败的文件和设置。详情列出两者的结果。

## 正式包接入契约（不适用于公测包）

公测版不启用下列维护流程。正式接入时需另行启用维护构建。本源码将发布身份留空。候选编译不签名，不包含可以确认安装的真实包。由发布负责人独立核准发布者、证书角色及每个最终文件。不得把实验签名转换为生产信任。普通用户无需开发工具、脚本命令或更改执行策略。

~~~text
HubDisplay.exe
Official/
  HubInstall.exe
  HubNode.exe
  Apply.ps1
  Store.ps1
  Driver/
    HubIdd.inf
    HubIdd.dll
    hubidd.cat
~~~

1. 生产发布另建固定目录。限定 Windows 11 AMD64、ROOT\THEHUBDISPLAY\0000、Display 类和 1.0.16.0。正式 INF 使用提供商 THE HUB，名称去掉 lab。正式 Store.ps1 仅将 driverProvider 常量固定为 THE HUB。使用本版本的 HubNode、Apply、Store 和驱动，保留原来的仓库全表、引用及文件归属核验。发布审核应核对 INF 的硬件目标、节和文件列表、版本、架构、来源以及最终文件，不能只信包内声明。
2. 用项目正式身份签署 HubNode、Apply、Store，使用受信任驱动文件和微软正式目录。对最终文件计算大写 SHA-256，在 release.hpp 登记 inf、dll、cat、node、apply、store。将真实发布者名称填入 publisher，分别登记项目、微软目录、驱动 DLL 签名叶证书 DER 的 SHA-256。独立审核签名角色与证书链，拒绝实验与自签身份。任何角色更新都重新构建和审核。
3. 先编译 installer.cpp（basic.cmd 中的 HubInstall 构建行），签署后登记完整文件摘要 installer，再构建并签署 HubDisplay.exe。使用第一步签出的安装组件，丢弃随后重新构建的临时文件。两端通过 Windows 信任验证及独立证书固定，目录成员按 SHA-256 计算并以目录策略核验。无法查验时停止。普通进程还固定已签安装组件的完整摘要，授权进程核实自身项目签名并复验同套发布内容。只允许本地固定卷，拒绝目录重定向、替换、链接和混包。路径受传统 MAX_PATH 限制。
4. 用户确认后才核实设备实开并发起一次 Windows 授权。受限组件只接收 install 或 remove，使用系统 PowerShell 和上列经验证的脚本。锁住路径及文件直到设备操作完成。受系统脚本或信任策略阻止时保留原策略和基础功能。禁止在普通用户包中放入实验脚本或未签名驱动。
5. 系统侧串行完成仓库、ROOT、Installed 和 Pending 核对。原用户检查版本、提供商、发布 INF 和节点状态后，部署到本用户 LocalAppData 下的 THE HUB/Display，Origin.txt 保存便携来源。只迁移已核实的登录选择。交接进程先等待前一进程退出，再竞争原有单例。维护时返回相同签名原件。原件缺失时还原原路径及副本，退出托盘后从原包重新打开。
6. 旧发布名或归属不一致先拒绝新绑定，核清后再装。1223 保留会话，3010 等待用户重启。设备拆除中的待办保留到回执删除及回读成功。遇到 21 请按详情辨别工具失败、映射值或中断。最终结果 22 应同时核对进度与设备原码。停止超时仍独立处理已验证 Run，保留文件，不强删。取消、外部修改、用户切换、同名进程、第三方屏或未知归属均不可视作成功。

离线测试不会证明真实发布资格、Windows 授权、驱动加载、登录、实际拔插和可见画面。

</details>
