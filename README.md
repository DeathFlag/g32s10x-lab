# G32S10X Lab

在 G32S10X 开发板上运行的图形、交互和嵌入式实验。

## 掌上光追 · 1.20.71

掌上光追是 THE HUB 的触屏光追主题，支持拖动视角、调灯和最多八颗球的屏保。屏保中，球沿缓坡滚动，贴地碰撞后改变方向，在坡底错峰回送。移动光源带动球体明暗和地面软阴影变化。

| 实板配置 | 送显帧率 |
| --- | ---: |
| APS256XXN，双球，160×284 源画面 | 36.57 FPS |
| APS256XXN，八球，192×342 源画面 | 23.38 FPS |

八球数据为约 71 秒的完整绕场平均值。屏幕为 480×854。更多实测数据见[优化工作报告](docs/handheld-rt-optimization-2026-12-04.md)。

## 在电脑上运行回归

Linux 或 WSL 需要 CMake 和支持 C11 的 C 编译器。主机回归涵盖渲染、缩放、拖动、倒影、软阴影和滚动碰撞。

```sh
cmake -S . -B build
cmake --build build
cmake -E chdir build ctest --output-on-failure
```

## 在 G32S107 上集成

[主题目录](apps/usb_display/ui/themes/handheld_rt/)包含渲染、物理、主题入口和板端任务。板端构建依赖配套的官方 SDK、THE HUB 公共应用、板级配置和主题所需字模。官方 SDK 通过有授权的渠道取得。集成文件、验收基线和构建参数见[SDK 基线](sdk/versions/handheld-rt-1.20.71.md)。
