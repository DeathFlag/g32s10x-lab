set(accel "${LAB_LIBS}/image_accel")
set(graphics "${LAB_LIBS}/graphics")
set(graphics3d "${LAB_LIBS}/graphics3d")
set(lab "${LAB_APPS}/graphics_showcase")
set(showcase "${LAB_APPS}/graphics_showcase")
include("${accel}/CMakeLists.txt")
include("${graphics}/CMakeLists.txt")
include("${graphics3d}/CMakeLists.txt")
image_accel_link(${SDK_FIRMWARE_TARGET})
graphics565_link(${SDK_FIRMWARE_TARGET})
graphics565_swapchain_link(${SDK_FIRMWARE_TARGET})
graphics3d_link(${SDK_FIRMWARE_TARGET})
if(CONFIG_G32S10_V1_BOOT_V0 AND CONFIG_G32S10_V0_IPC)
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${LAB_COPROC_DIR}/coproc.c")
    target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE "${LAB_LIBS}/coproc")
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LAB_COPROC=1)
endif()
target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LAB_GFX_DEVICE=1)
set_source_files_properties("${graphics3d}/graphics3d.c"
    PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Release>:-O3>")

if(CONFIG_SPL_BIN_G32S10_SPL_SFCNAND_EFUSE_792_UART0)
    set(SQUAD_CLOCK_PROFILE 0 CACHE STRING "Glassline clock profile" FORCE)
else()
    set(SQUAD_CLOCK_PROFILE 0 CACHE STRING "Glassline clock profile")
endif()
if(NOT SQUAD_CLOCK_PROFILE MATCHES "^[0-4]$")
    message(FATAL_ERROR "SQUAD_CLOCK_PROFILE must be between 0 and 4")
endif()
file(GLOB identity_files CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_LIST_DIR}/*.c" "${CMAKE_CURRENT_LIST_DIR}/*.h"
    "${CMAKE_CURRENT_LIST_DIR}/*defconfig" "${graphics3d}/*.c"
    "${accel}/*.c" "${graphics}/*.c" "${graphics}/include/*.h")
list(APPEND identity_files "${CMAKE_CURRENT_LIST_FILE}" "${lab}/display.c"
    "${lab}/display.h" "${showcase}/effects.c" "${showcase}/effects.h"
    "${SDK_ROOT}/code/middleware/fb/src/fb_dpu_g32s10.c"
    "${SDK_ROOT}/code/drivers/g32s10/cpm/hal_cpm_core.c"
    "${SDK_ROOT}/code/drivers/g32s10/dsi/hal_dsi.c"
    "${SDK_ROOT}/code/drivers/g32s10/dpu/hal_dpu_clock.c")
if(CONFIG_G32S10_V1_BOOT_V0)
    list(APPEND identity_files "${CONFIG_G32S10_V1_BOOT_V0_BIN_FILE}")
endif()
list(APPEND identity_files "${LAB_ASSETS}/graphics_squad/assets/students.inc"
    "${LAB_ASSETS}/graphics_squad/assets/opponents.inc"
    "${LAB_ASSETS}/graphics_squad/assets/sd_size.h" "${LAB_ASSETS}/graphics_squad/assets/sd-actors.lz4"
    "${LAB_ASSETS}/graphics_squad/assets/labels.inc"
    "${LAB_ASSETS}/graphics_squad/assets/faces.rgb565" "${LAB_ASSETS}/graphics_squad/assets/sky.rgb565"
    "${CMAKE_CURRENT_LIST_DIR}/student_art.S")
list(APPEND identity_files "${LAB_COPROC_DIR}/coproc.c" "${LAB_LIBS}/coproc/coproc.h")
target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${LAB_PANEL_DIR}/panel.c")
target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LAB_PANEL_HZ=${CONFIG_LCD_TFT050_V30A05T_REFRESH_HZ})
file(GLOB gfx_contract CONFIGURE_DEPENDS "${graphics}/include/gfx*.h" "${LAB_PANEL_DIR}/*.c")
list(APPEND identity_files ${gfx_contract})
lab_sort_inputs(identity_files)
set(identity "panel=${CONFIG_LCD_TFT050_V30A05T_REFRESH_HZ} profile=${SQUAD_CLOCK_PROFILE}")
foreach(file IN LISTS identity_files)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${file}")
    file(SHA256 "${file}" digest)
    string(APPEND identity "\n${digest}")
endforeach()
string(SHA256 identity_digest "${identity}")
string(SUBSTRING "${identity_digest}" 0 12 SQUAD_IDENTITY)
message(STATUS "graphics_squad identity: 1.0.0 hash=${SQUAD_IDENTITY} profile=${SQUAD_CLOCK_PROFILE}")
target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/student_art.S"
    "${CMAKE_CURRENT_LIST_DIR}/main.c"
    "${CMAKE_CURRENT_LIST_DIR}/squad_students.c"
    "${CMAKE_CURRENT_LIST_DIR}/squad_arena.c"
    "${CMAKE_CURRENT_LIST_DIR}/squad_hud.c"
    "${CMAKE_CURRENT_LIST_DIR}/squad_models.c"
    "${CMAKE_CURRENT_LIST_DIR}/squad_particles.c"
    "${CMAKE_CURRENT_LIST_DIR}/squad_render.c"
    "${CMAKE_CURRENT_LIST_DIR}/squad_sim.c"
    "${lab}/display.c"
    "${lab}/graphics_lab_clocks.c"
    "${showcase}/effects.c")
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/squad_clocks.c")
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/squad_clocks.c")
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE SQUAD_EXPERIMENTAL_CLOCKS=1)
endif()
target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE "${lab}" "${showcase}")
set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/squad_render.c"
    PROPERTIES COMPILE_OPTIONS "-O3")
target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE
    SQUAD_IDENTITY="${SQUAD_IDENTITY}" SQUAD_CLOCK_PROFILE=${SQUAD_CLOCK_PROFILE})
if(CONFIG_SPL_BIN_G32S10_SPL_SFCNAND_EFUSE_792_UART0)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE RATED_SPL_792_SELECTED=1)
endif()

set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/student_art.S" PROPERTIES
    OBJECT_DEPENDS "${LAB_ASSETS}/graphics_squad/assets/sd-actors.lz4;${LAB_ASSETS}/graphics_squad/assets/faces.rgb565;${LAB_ASSETS}/graphics_squad/assets/sky.rgb565"
    COMPILE_DEFINITIONS "STUDENT_ART=\"${LAB_ASSETS}/graphics_squad/assets/sd-actors.lz4\";FACE_ART=\"${LAB_ASSETS}/graphics_squad/assets/faces.rgb565\";SKY_ART=\"${LAB_ASSETS}/graphics_squad/assets/sky.rgb565\"")

set(squad_lz4 "${SDK_ROOT}/code/third_party/lvgl9/src/libs/lz4/lz4.c")
target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${squad_lz4}")
set_source_files_properties("${squad_lz4}" PROPERTIES COMPILE_DEFINITIONS "LV_CONF_INTERNAL_H;LV_USE_LZ4_INTERNAL=1;LVGL_H;lv_memset=memset;lv_memcpy=memcpy;lv_memmove=memmove" COMPILE_OPTIONS "-include;string.h")
set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/squad_students.c" PROPERTIES COMPILE_OPTIONS "-O3")

target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE "${LAB_ASSETS}/graphics_squad")
