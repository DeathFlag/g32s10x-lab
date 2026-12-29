lab_display_link(${SDK_FIRMWARE_TARGET} DIRECT)
# G32S107 触屏植物生命箱应用
#
# 用法：
#   tools/imde/bin/imde -D SDK_APP_DIR=app/plant_life configure
#   tools/imde/bin/imde build
#
# 与 app/usb_display、app/anime_gen 并列，互不干扰：编译哪一个由
# SDK_APP_DIR 决定，.config 里只保留通用的显示/触摸/文件系统中间件开关。

if(NOT CONFIG_MIDDLEWARE_LVGL)
    message(FATAL_ERROR "app/plant_life 需要 CONFIG_MIDDLEWARE_LVGL=y")
endif()

if(NOT CONFIG_MIDDLEWARE_FB OR NOT CONFIG_DRIVER_DPU OR NOT CONFIG_DRIVER_DSI)
    message(FATAL_ERROR "app/plant_life 需要 framebuffer middleware 以及 DPU/DSI 驱动")
endif()

if(NOT CONFIG_DEVICE_LCD_TFT050_V30A05T)
    message(FATAL_ERROR "app/plant_life 需要 CONFIG_DEVICE_LCD_TFT050_V30A05T")
endif()

if(NOT CONFIG_DEVICE_TOUCH_GT9XX)
    message(FATAL_ERROR "app/plant_life 需要 CONFIG_DEVICE_TOUCH_GT9XX")
endif()

if(NOT CONFIG_MIDDLEWARE_SHELL)
    message(FATAL_ERROR "app/plant_life 需要 shell middleware")
endif()

if(NOT CONFIG_DFS)
    message(FATAL_ERROR "app/plant_life 需要 DFS 以读写 SD 卡存档")
endif()

# 身份信息：写进固件，供串口身份行与烧录验证脚本比对。
# 用源码内容哈希而不是 git 哈希：这份应用源码不在 SDK 的 git 里，
# git 短哈希不会随我们的改动变化，那样就无法证明烧的是哪一版。
file(GLOB _plant_sources CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_LIST_DIR}/*.c" "${CMAKE_CURRENT_LIST_DIR}/*.h")
list(APPEND _plant_sources "${CMAKE_CURRENT_LIST_DIR}/g32s107_evb_plant_life_defconfig"
     "${CMAKE_CURRENT_LIST_FILE}")
option(GARDEN_IMAGE_ACCEL "Build the experimental image acceleration diagnostic" OFF)
if(GARDEN_IMAGE_ACCEL)
    set(garden_accel "${LAB_LIBS}/image_accel")
    include("${garden_accel}/CMakeLists.txt")
    image_accel_link(${SDK_FIRMWARE_TARGET})
    set(garden_graphics "${LAB_LIBS}/graphics")
    include("${garden_graphics}/CMakeLists.txt")
    graphics565_link(${SDK_FIRMWARE_TARGET})
    target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE "${garden_accel}")
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/garden_image_accel.c"
        "${CMAKE_CURRENT_LIST_DIR}/garden_image_clocks.c"
        "${CMAKE_CURRENT_LIST_DIR}/garden_graphics_bench.c")
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE GARDEN_IMAGE_ACCEL=1)
    file(GLOB accel_sources CONFIGURE_DEPENDS "${garden_accel}/*.c" "${garden_accel}/*.h"
        "${garden_accel}/include/*.h" "${garden_accel}/CMakeLists.txt")
    list(APPEND _plant_sources ${accel_sources})
    file(GLOB graphics_sources CONFIGURE_DEPENDS "${garden_graphics}/*.c"
        "${garden_graphics}/include/*.h" "${garden_graphics}/CMakeLists.txt")
    list(APPEND _plant_sources ${graphics_sources})
    if(CONFIG_MIDDLEWARE_TNPU)
        set(accel_fixture "${LAB_TNPU}/host_nna/resources")
        foreach(asset libtnpu_ops.so uranus_kernel_final.dat if0.dat of0.dat pack_res0.dat pack_res1.dat)
            list(APPEND _plant_sources "${accel_fixture}/${asset}")
        endforeach()
    endif()
    if(CONFIG_G32S10_V1_BOOT_V0 AND EXISTS "${CONFIG_G32S10_V1_BOOT_V0_BIN_FILE}")
        list(APPEND _plant_sources "${CONFIG_G32S10_V1_BOOT_V0_BIN_FILE}")
    endif()
endif()
list(APPEND _plant_sources ${LAB_DISPLAY_INPUTS})
lab_sort_inputs(_plant_sources)
set(_plant_hasher "")
foreach(_plant_file IN LISTS _plant_sources)
    get_filename_component(_plant_name "${_plant_file}" NAME)
    file(SHA256 "${_plant_file}" _plant_part)
    string(APPEND _plant_hasher "${_plant_name}:${_plant_part}\n")
endforeach()
string(APPEND _plant_hasher "panel_hz:${CONFIG_LCD_TFT050_V30A05T_REFRESH_HZ}\n")
if(GARDEN_IMAGE_ACCEL)
    string(APPEND _plant_hasher "image_accel:v0=${CONFIG_G32S10_V1_BOOT_V0},tnpu=${CONFIG_MIDDLEWARE_TNPU},direct=${IMAGE_ACCEL_V0_SHARED_PSRAM}\n")
endif()
string(SHA256 _plant_digest "${_plant_hasher}")
string(SUBSTRING "${_plant_digest}" 0 12 _plant_short)
set(PLANT_LIFE_VERSION "2.0.0")
set(PLANT_LIFE_HASH "${_plant_short}")
message(STATUS "plant_life identity: ${PLANT_LIFE_VERSION} hash=${PLANT_LIFE_HASH}")

target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/main.c"
    "${CMAKE_CURRENT_LIST_DIR}/garden_board.c"
    "${CMAKE_CURRENT_LIST_DIR}/garden_store.c"
    "${CMAKE_CURRENT_LIST_DIR}/garden_io.c"
    "${CMAKE_CURRENT_LIST_DIR}/garden_ui.c"
    "${CMAKE_CURRENT_LIST_DIR}/garden_showcase.c"
    "${CMAKE_CURRENT_LIST_DIR}/habitat.c"
    "${CMAKE_CURRENT_LIST_DIR}/garden_render.c"
    "${CMAKE_CURRENT_LIST_DIR}/plant_sim.c"
    "${CMAKE_CURRENT_LIST_DIR}/soil_field.c"
    "${CMAKE_CURRENT_LIST_DIR}/world.c"
    "${CMAKE_CURRENT_LIST_DIR}/life_sim.c"
    "${CMAKE_CURRENT_LIST_DIR}/life_lenia.c"
    "${CMAKE_CURRENT_LIST_DIR}/life_aie.c"
    "${CMAKE_CURRENT_LIST_DIR}/garden_bench.c")

if(CONFIG_MIDDLEWARE_TNPU)
    set(garden_tnpu_ref "${LAB_ASSETS}/llm_chat/tnpu_reference")
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/garden_tnpu.c")
    target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE "${garden_tnpu_ref}")
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE GARDEN_TNPU_REFERENCE="${garden_tnpu_ref}")
endif()

target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}")

target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE
    PLANT_LIFE_VERSION="${PLANT_LIFE_VERSION}"
    PLANT_LIFE_HASH="${PLANT_LIFE_HASH}")

# 中文字体：直接复用 SDK 里已生成的点阵字库，避免重复生成 1.3 MB 数据。
target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
    "${LAB_ASSETS}/llm_chat/lv_font_chat_sc_16.c")
target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE
    "${LAB_ASSETS}/llm_chat")

# 主机测试：不在固件构建里跑，但保留目标便于在编译机上一条命令复现。
add_custom_target(plant_life_host_test
    COMMAND make -C "${CMAKE_CURRENT_LIST_DIR}/host" clean
    COMMAND make -C "${CMAKE_CURRENT_LIST_DIR}/host"
    COMMENT "Run plant_life host regression tests"
    VERBATIM)

target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LAB_PANEL_HZ=${CONFIG_LCD_TFT050_V30A05T_REFRESH_HZ})
