if(NOT CONFIG_MIDDLEWARE_FB OR NOT CONFIG_DRIVER_DPU OR NOT CONFIG_DRIVER_DSI
   OR NOT CONFIG_DEVICE_LCD_TFT050_V30A05T OR NOT CONFIG_DEVICE_TOUCH_GT9XX
   OR NOT CONFIG_MIDDLEWARE_SHELL)
    message(FATAL_ERROR "graphics_showcase requires the G32S107 DPU, DSI, TFT050, GT9xx and shell")
endif()
set(accel "${LAB_LIBS}/image_accel")
set(graphics "${LAB_LIBS}/graphics")
set(graphics3d "${LAB_LIBS}/graphics3d")
include("${accel}/CMakeLists.txt")
include("${graphics}/CMakeLists.txt")
include("${graphics3d}/CMakeLists.txt")
image_accel_link(${SDK_FIRMWARE_TARGET})
graphics565_link(${SDK_FIRMWARE_TARGET})
graphics565_swapchain_link(${SDK_FIRMWARE_TARGET})
graphics3d_link(${SDK_FIRMWARE_TARGET})
file(GLOB identity_files CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_LIST_DIR}/*.c" "${CMAKE_CURRENT_LIST_DIR}/*.h"
     "${CMAKE_CURRENT_LIST_DIR}/*defconfig"
     "${accel}/*.c" "${accel}/include/*.h"
     "${graphics}/*.c" "${graphics}/*.h" "${graphics}/include/*.h"
     "${graphics3d}/*.c" "${graphics3d}/include/*.h")
list(APPEND identity_files "${CMAKE_CURRENT_LIST_FILE}"
     "${SDK_ROOT}/code/middleware/fb/src/fb_dpu_g32s10.c"
     "${SDK_ROOT}/code/drivers/g32s10/dsi/hal_dsi.c"
     "${SDK_ROOT}/code/include/drivers/g32s10/dsi/hal_dsi.h")
if(CONFIG_G32S10_V1_BOOT_V0)
    list(APPEND identity_files "${CONFIG_G32S10_V1_BOOT_V0_BIN_FILE}")
endif()
list(APPEND identity_files
     "${CMAKE_CURRENT_LIST_DIR}/matte.S"
     "${LAB_ASSETS}/graphics_showcase/orbit-matte.rgb565"
     "${graphics}/graphics565_swapchain.c")
target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${LAB_PANEL_DIR}/panel.c")
target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LAB_PANEL_HZ=${CONFIG_LCD_TFT050_V30A05T_REFRESH_HZ})
file(GLOB gfx_contract CONFIGURE_DEPENDS "${graphics}/include/gfx*.h" "${LAB_PANEL_DIR}/*.c")
list(APPEND identity_files ${gfx_contract})
lab_sort_inputs(identity_files)
set(identity_material "panel_hz=${CONFIG_LCD_TFT050_V30A05T_REFRESH_HZ}")
string(APPEND identity_material " aie=${CONFIG_ENABLE_AIE} tnpu=${CONFIG_MIDDLEWARE_TNPU}")
foreach(source IN LISTS identity_files)
    file(SHA256 "${source}" digest)
    string(APPEND identity_material "\n${digest}")
endforeach()
string(SHA256 identity_digest "${identity_material}")
string(SUBSTRING "${identity_digest}" 0 12 LAB_IDENTITY)
message(STATUS "graphics_showcase identity: 1.0.0 hash=${LAB_IDENTITY}")
target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/main.c"
    "${CMAKE_CURRENT_LIST_DIR}/scene3d.c"
    "${CMAKE_CURRENT_LIST_DIR}/showcase.c"
    "${CMAKE_CURRENT_LIST_DIR}/effects.c"
    "${CMAKE_CURRENT_LIST_DIR}/matte.S"
    "${CMAKE_CURRENT_LIST_DIR}/display.c"
    "${CMAKE_CURRENT_LIST_DIR}/graphics_lab_clocks.c"
    "${CMAKE_CURRENT_LIST_DIR}/graphics_lab_2d.c")
target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/matte.S" PROPERTIES
    OBJECT_DEPENDS "${LAB_ASSETS}/graphics_showcase/orbit-matte.rgb565")
target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE
    SHOWCASE_MATTE_PATH="${LAB_ASSETS}/graphics_showcase/orbit-matte.rgb565")
target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LAB_IDENTITY="${LAB_IDENTITY}")
