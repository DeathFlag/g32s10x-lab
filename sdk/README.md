# SDK 集成

从官方渠道获取配套 G32S107 SDK。使用一套单独的 SDK 工作目录保存项目文件和板端构建结果。

| 本仓目录 | SDK 对应目录 |
| --- | --- |
| `apps/<项目>` | `app/<项目>` |
| `libs/<组件>` | `code/middleware/<组件>` |
| `benchmarks/<项目>` | `test/g32s10/module/<项目>` |
| `benchmarks/mipi_dsi_clock` | `test/g32s10/module/mipi_dsi/clock` |

应用的 `CMakeLists.txt` 由 SDK 的 IMDE 构建流程读取。把应用及其共用组件放到对应目录，选用项目的板级配置，再按 SDK 的步骤选择 `SDK_APP_DIR`。THE HUB 需要同步映射 `libs/graphics/include/` 到 `code/middleware/graphics/include/`。主题另用 `HUB_THEME` 选择。部分应用需要匹配的板级适配、字模、模型数据或图像资源，见各项目的 README。

掌上光追的主机回归、二维图形和三维光栅化不依赖板端运行环境。
