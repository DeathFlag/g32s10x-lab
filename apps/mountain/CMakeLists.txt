set(accel "${SDK_ROOT}/code/middleware/image_accel")
set(graphics "${SDK_ROOT}/code/middleware/graphics")
set(graphics3d "${SDK_ROOT}/code/middleware/graphics3d")
set(lab "${CMAKE_CURRENT_LIST_DIR}/../graphics_showcase")
set(squad "${CMAKE_CURRENT_LIST_DIR}/../graphics_squad")

include("${accel}/CMakeLists.txt")
include("${graphics}/CMakeLists.txt")
include("${graphics3d}/CMakeLists.txt")
image_accel_link(${SDK_FIRMWARE_TARGET})
graphics565_link(${SDK_FIRMWARE_TARGET})
graphics565_swapchain_link(${SDK_FIRMWARE_TARGET})
graphics3d_link(${SDK_FIRMWARE_TARGET})

set_source_files_properties("${graphics3d}/graphics3d.c"
    PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Release>:-O3>")

if(CONFIG_SPL_BIN_G32S10_SPL_SFCNAND_EFUSE_792_UART0)
    set(SQUAD_CLOCK_PROFILE 0 CACHE STRING "Clock profile" FORCE)
else()
    set(SQUAD_CLOCK_PROFILE 0 CACHE STRING "Clock profile")
endif()

file(GLOB identity_files CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_LIST_DIR}/*.c"
    "${CMAKE_CURRENT_LIST_DIR}/*.h"
    "${CMAKE_CURRENT_LIST_DIR}/*defconfig"
    "${graphics3d}/*.c"
    "${graphics}/*.c")
list(APPEND identity_files
    "${CMAKE_CURRENT_LIST_FILE}"
    "${CMAKE_CURRENT_LIST_DIR}/../usb_display/usb_display_audio_boot.h"
    "${CMAKE_CURRENT_LIST_DIR}/../usb_display/usb_display_audio_pcm.h"
    "${lab}/display.c"
    "${lab}/display.h"
    "${squad}/squad_clocks.c"
    "${squad}/squad_clocks.h")
list(APPEND identity_files "${CONFIG_G32S10_V1_BOOT_V0_BIN_FILE}"
    "${CMAKE_CURRENT_LIST_DIR}/rays_v0/worker.c" "${CMAKE_CURRENT_LIST_DIR}/rays_v0/CMakeLists.txt"
    "${accel}/image_accel.c" "${accel}/image_accel_tnpu.c")
list(SORT identity_files)

set(identity "mountain panel=${CONFIG_LCD_TFT050_V30A05T_REFRESH_HZ} profile=${SQUAD_CLOCK_PROFILE}")
foreach(file IN LISTS identity_files)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${file}")
    file(SHA256 "${file}" digest)
    string(APPEND identity "\n${digest}")
endforeach()
string(SHA256 identity_digest "${identity}")
string(SUBSTRING "${identity_digest}" 0 12 MOUNTAIN_IDENTITY)
message(STATUS "mountain identity: 1.0.0 hash=${MOUNTAIN_IDENTITY} profile=${SQUAD_CLOCK_PROFILE}")

target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/main.c"
    "${CMAKE_CURRENT_LIST_DIR}/mountain_audio.c"
    "${CMAKE_CURRENT_LIST_DIR}/mountain_rays.c"
    "${CMAKE_CURRENT_LIST_DIR}/mountain_store.c"
    "${CMAKE_CURRENT_LIST_DIR}/mountain_sim.c"
    "${CMAKE_CURRENT_LIST_DIR}/mountain_models.c"
    "${CMAKE_CURRENT_LIST_DIR}/mountain_render.c"
    "${lab}/display.c"
    "${lab}/graphics_lab_clocks.c"
    "${squad}/squad_clocks.c")

target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE "${lab}" "${squad}" "${CMAKE_CURRENT_LIST_DIR}/../usb_display")

set_source_files_properties(
    "${CMAKE_CURRENT_LIST_DIR}/mountain_render.c"
    "${CMAKE_CURRENT_LIST_DIR}/mountain_models.c"
    "${CMAKE_CURRENT_LIST_DIR}/mountain_sim.c"
    PROPERTIES COMPILE_OPTIONS "-O3")

# The rendering math uses finite, nonnegative square roots and never reads
# errno. Inline fixed-size copies and use the V1 floating-point instructions.
set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/mountain_render.c"
                    "${CMAKE_CURRENT_LIST_DIR}/mountain_models.c"
    APPEND PROPERTY COMPILE_OPTIONS -fbuiltin -fno-math-errno -fno-trapping-math -fno-signed-zeros -ffinite-math-only -flto)

target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE
    MOUNTAIN_IDENTITY="${MOUNTAIN_IDENTITY}"
    SQUAD_CLOCK_PROFILE=${SQUAD_CLOCK_PROFILE}
    SQUAD_EXPERIMENTAL_CLOCKS=1)
if(CONFIG_SPL_BIN_G32S10_SPL_SFCNAND_EFUSE_792_UART0)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE RATED_SPL_792_SELECTED=1)
endif()
