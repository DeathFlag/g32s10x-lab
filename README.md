# G32S10X Lab

G32S10X 开发板上的图形、交互和嵌入式项目。

## 应用

| 项目 | 内容 |
| --- | --- |
| [THE HUB](apps/usb_display/) | 公共显示、触摸与音频接口，以及掌上光追、主题模板和桌面主题。 |
| [植物生命箱](apps/plant_life/) | 植物生长、水分、土壤、环境状态和触屏经营。 |
| [山景](apps/mountain/) | 地形绘制、场景模拟、声音和 V0 射线任务。 |
| [Rift Circuit](apps/graphics_lab/) | 实时三维触屏演示，使用 RGB565 表面、深度测试和显示交换链。 |
| [图形演示集](apps/graphics_showcase/) | 二维绘制、三维场景、动态效果和图像加速。 |
| [Graphics Squad](apps/graphics_squad/) | 三维场景、角色模型接口、粒子和 V0 工作任务。 |
| [本地聊天](apps/llm_chat/) | 端侧模型加载、分词、存储、键盘和显示接口。 |
| [图像推理](apps/anime_gen/) | 端侧模型加载、计算内核、输入、存储和显示适配。 |
| [V0 图像加速固件](apps/image_accel_v0/) | V0 任务入口和处理器间通信。 |

## 共用代码与实验

- [二维图形](libs/graphics/) · [三维光栅化](libs/graphics3d/) · [图像加速](libs/image_accel/)
- [大模型算子](benchmarks/llm_bench/) · [网络吞吐](benchmarks/net_bench/) · [存储吞吐](benchmarks/storage_bench/) · [MIPI DSI 时序](benchmarks/mipi_dsi_clock/)
- [实验源码](experiments/) · [SDK 集成](sdk/README.md) · [掌上光追优化报告](docs/handheld-rt-optimization-2026-12-04.md)

## 在电脑上运行回归

Linux 或 WSL 需要 CMake 和支持 C11 的编译器。可运行 `sh tools/run-host-tests.sh`，或执行下列命令。

```sh
cmake -S . -B build
cmake --build build
cmake -E chdir build ctest --output-on-failure
```

掌上光追 1.20.71 的 APS256XXN 实测平均帧率为 36.57 FPS（双球，160×284）和 23.38 FPS（八球，192×342）。物理屏幕为 480×854。
