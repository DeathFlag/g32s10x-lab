if(NOT CONFIG_MIDDLEWARE_FB OR NOT CONFIG_DRIVER_DPU OR NOT CONFIG_DRIVER_DSI
   OR NOT CONFIG_DEVICE_LCD_TFT050_V30A05T OR NOT CONFIG_DEVICE_TOUCH_GT9XX
   OR NOT CONFIG_MIDDLEWARE_SHELL)
    message(FATAL_ERROR "graphics_lab requires the G32S107 DPU, DSI, TFT050, GT9xx and shell")
endif()
set(accel "${SDK_ROOT}/code/middleware/image_accel")
set(graphics "${SDK_ROOT}/code/middleware/graphics")
set(graphics3d "${SDK_ROOT}/code/middleware/graphics3d")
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
     "${graphics}/*.c" "${graphics}/include/*.h"
     "${graphics3d}/*.c" "${graphics3d}/include/*.h")
list(APPEND identity_files "${CMAKE_CURRENT_LIST_FILE}"
     "${SDK_ROOT}/code/middleware/fb/src/fb_dpu_g32s10.c")
if(CONFIG_G32S10_V1_BOOT_V0)
    list(APPEND identity_files "${CONFIG_G32S10_V1_BOOT_V0_BIN_FILE}")
endif()
list(SORT identity_files)
set(identity_material "panel_hz=${CONFIG_LCD_TFT050_V30A05T_REFRESH_HZ}")
foreach(source IN LISTS identity_files)
    file(SHA256 "${source}" digest)
    string(APPEND identity_material "\n${digest}")
endforeach()
string(SHA256 identity_digest "${identity_material}")
string(SUBSTRING "${identity_digest}" 0 12 LAB_IDENTITY)
message(STATUS "graphics_lab identity: 1.0.0 hash=${LAB_IDENTITY}")
target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/main.c"
    "${CMAKE_CURRENT_LIST_DIR}/scene.c"
    "${CMAKE_CURRENT_LIST_DIR}/display.c"
    "${CMAKE_CURRENT_LIST_DIR}/graphics_lab_clocks.c"
    "${CMAKE_CURRENT_LIST_DIR}/graphics_lab_2d.c")
target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LAB_IDENTITY="${LAB_IDENTITY}")
