# 交换链主机回归

在本目录使用支持 C11 和 POSIX 线程的 Clang 或 GCC。测试使用内存帧缓冲和模拟的扫描地址。每个用例独立启动，避免重复初始化全局显示状态。

~~~sh
set -eu
tmp=$(mktemp -d)
trap 'rm -f "$tmp/swap" && rmdir "$tmp"' EXIT
cc -std=c11 -D_POSIX_C_SOURCE=200809L -pthread -Wall -Wextra -Werror -O2 \
  -Iinclude -I../../include ../../graphics565_damage.c \
  ../../graphics565_swapchain.c mock.c test.c -o "$tmp/swap"
for test in init_checks double_sync triple_fallback triple_async frozen_wait \
  site_modes frame_error phys_overlap full_failure damage_restore async_fifo async_submit_failure
do
  "$tmp/swap" "$test"
done
~~~

用例覆盖双页、三页、呈现线程创建失败、队列背压、暂停与恢复、显示错误、无效扫描地址、物理页重叠和背景恢复。实际屏幕刷新率及可见延迟需在目标板另测。
