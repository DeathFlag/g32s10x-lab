# 图像加速

参考实现、TNPU 接口和 V0 工作队列。

SDK 组件目录为 `code/middleware/image_accel/`。

## RGB565 混合

在 128 位 AIE 工具链上，CPU 后端的 `IMAGE_ACCEL_BLEND565` 任务可使用向量混合。沿用已有输入输出缓冲，无需额外帧存。受支持的混合样本在 G32S107 上约从 282 µs 降至 185 µs。整帧收益随覆盖面积、对齐和其他引擎的工作量变化。保留原有队列和后端选择，短段、不可用的向量路径及冲突条件走原有回退。编译定义 `IMAGE_ACCEL_AIE_BLEND=0` 可关闭。详见[主机测试](tests/host/)。
