# G32S107 太空沙盒应用
#
# 用法：
#   tools/imde/bin/imde -D SDK_APP_DIR=app/space_sandbox use-defconfig \
#       app/space_sandbox/g32s107_evb_space_sandbox_defconfig --reconfigure
#   tools/imde/bin/imde build
#
# 与 app/plant_life、app/graphics_lab 并列，互不干扰：编译哪一个由
# SDK_APP_DIR 决定。

if(NOT CONFIG_MIDDLEWARE_FB OR NOT CONFIG_DRIVER_DPU OR NOT CONFIG_DRIVER_DSI)
    message(FATAL_ERROR "app/space_sandbox 需要 framebuffer middleware 以及 DPU/DSI 驱动")
endif()

if(NOT CONFIG_DEVICE_LCD_TFT050_V30A05T)
    message(FATAL_ERROR "app/space_sandbox 需要 CONFIG_DEVICE_LCD_TFT050_V30A05T")
endif()

# 显示走仓库自己的 libs/graphics swapchain（带脏区追踪），不引入 LVGL。
# 这是与 app/graphics_lab 相同的链路，已验证。
set(space_graphics "${LAB_LIBS}/graphics")
if(NOT EXISTS "${space_graphics}/CMakeLists.txt")
    message(FATAL_ERROR "app/space_sandbox 需要 libs/graphics（用 tools/lab.py 构建）")
endif()
include("${space_graphics}/CMakeLists.txt")
lab_display_link(${SDK_FIRMWARE_TARGET} CHAIN)

# 身份信息：写进固件，供串口身份行与烧录验证脚本比对。
# 用源码内容哈希而不是 git 哈希：这份应用源码不在 SDK 的 git 里，
# git 短哈希不会随我们的改动变化，那样就无法证明烧的是哪一版。
file(GLOB _sandbox_sources CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_LIST_DIR}/*.c" "${CMAKE_CURRENT_LIST_DIR}/*.h"
    "${CMAKE_CURRENT_LIST_DIR}/assets/*.h")
# Track the actual shared swapchain dependencies in this build identity.
list(APPEND _sandbox_sources
    "${space_graphics}/graphics565_damage.c"
    "${space_graphics}/graphics565_swapchain.c"
    "${space_graphics}/include/graphics565_damage.h"
    "${space_graphics}/include/graphics565_swapchain.h"
    "${CMAKE_CURRENT_LIST_DIR}/g32s107_evb_space_sandbox_defconfig"
    "${CMAKE_CURRENT_LIST_FILE}")
list(APPEND _sandbox_sources ${LAB_DISPLAY_INPUTS})
lab_sort_inputs(_sandbox_sources)
set(_sandbox_hasher "")
foreach(_sandbox_file IN LISTS _sandbox_sources)
    file(RELATIVE_PATH _sandbox_name "${CMAKE_CURRENT_LIST_DIR}" "${_sandbox_file}")
    file(SHA256 "${_sandbox_file}" _sandbox_part)
    string(APPEND _sandbox_hasher "${_sandbox_name}:${_sandbox_part}\n")
endforeach()
string(SHA256 _sandbox_digest "${_sandbox_hasher}")
string(SUBSTRING "${_sandbox_digest}" 0 12 _sandbox_short)
set(SPACE_SANDBOX_VERSION "0.7.2")
set(SPACE_SANDBOX_HASH "${_sandbox_short}")
message(STATUS "space_sandbox identity: ${SPACE_SANDBOX_VERSION} hash=${SPACE_SANDBOX_HASH}")

target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/main.c"
    "${CMAKE_CURRENT_LIST_DIR}/sandbox_orbit.c"
    "${CMAKE_CURRENT_LIST_DIR}/sandbox_board.c"
    "${CMAKE_CURRENT_LIST_DIR}/sandbox_draw.c"
    "${CMAKE_CURRENT_LIST_DIR}/sandbox_effects.c"
    "${CMAKE_CURRENT_LIST_DIR}/sandbox_ray.c"
    "${CMAKE_CURRENT_LIST_DIR}/sandbox_render.c"
    "${CMAKE_CURRENT_LIST_DIR}/sandbox_saver.c"
    "${CMAKE_CURRENT_LIST_DIR}/sandbox_sparks.c"
    "${CMAKE_CURRENT_LIST_DIR}/sandbox_surface.c"
    "${CMAKE_CURRENT_LIST_DIR}/sandbox_texture.c"
    "${CMAKE_CURRENT_LIST_DIR}/sandbox_sim.c"
    "${CMAKE_CURRENT_LIST_DIR}/sandbox_ui.c"
    "${CMAKE_CURRENT_LIST_DIR}/sandbox_view.c")

target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}")

# Build-time diagnostics, off unless a developer passes one in.
# SANDBOX_DIAG_FEW_BODIES=1 swaps the impact scene for a three-body system and
# pulls the camera in, which is how the near tracer's frame rate gets measured
# without waiting for the impact debris to collapse.
if(DEFINED SANDBOX_DIAG_FEW_BODIES)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE
        SANDBOX_DIAG_FEW_BODIES=${SANDBOX_DIAG_FEW_BODIES})
endif()

# Frame dump for visual inspection: seconds at which to dump, and the pixel
# decimation. tools/grab_frame.py turns the console output into a PNG.
if(DEFINED SANDBOX_FRAME_DUMP_AT_S)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE
        SANDBOX_FRAME_DUMP_AT_S=${SANDBOX_FRAME_DUMP_AT_S})
endif()
if(DEFINED SANDBOX_FRAME_DUMP_STEP)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE
        SANDBOX_FRAME_DUMP_STEP=${SANDBOX_FRAME_DUMP_STEP})
endif()
# Camera pose for the dumped frame: zoom in to show the near tracer, or collapse
# the drawer to show the full-screen viewport and the SHOW capsule.
#
# These have to be forwarded explicitly. Passing -DSANDBOX_DUMP_ZOOM_100 to CMake
# does nothing unless a line here turns it into a compile definition, and the
# symptom is a silent one: the build succeeds, the identity hash changes because
# the source moved, and the captured frame just shows the default view.
if(DEFINED SANDBOX_DUMP_ZOOM_100)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE
        SANDBOX_DUMP_ZOOM_100=${SANDBOX_DUMP_ZOOM_100})
endif()
if(DEFINED SANDBOX_DUMP_COLLAPSED)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE
        SANDBOX_DUMP_COLLAPSED=${SANDBOX_DUMP_COLLAPSED})
endif()

if(DEFINED SANDBOX_DUMP_SUITE)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE SANDBOX_DUMP_SUITE=${SANDBOX_DUMP_SUITE})
endif()

target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE
    SPACE_SANDBOX_VERSION="${SPACE_SANDBOX_VERSION}"
    SPACE_SANDBOX_HASH="${SPACE_SANDBOX_HASH}")

# 主机测试：不在固件构建里跑，但保留目标便于在编译机上一条命令复现。
add_custom_target(space_sandbox_host_test
    COMMAND make -C "${CMAKE_CURRENT_LIST_DIR}/host" clean
    COMMAND make -C "${CMAKE_CURRENT_LIST_DIR}/host"
    COMMENT "Run space_sandbox host regression tests"
    VERBATIM)
