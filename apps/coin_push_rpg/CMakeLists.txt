if(NOT CONFIG_MIDDLEWARE_FB OR NOT CONFIG_DRIVER_DPU OR NOT CONFIG_DRIVER_DSI
   OR NOT CONFIG_DEVICE_LCD_TFT050_V30A05T OR NOT CONFIG_DEVICE_TOUCH_GT9XX
   OR NOT CONFIG_MIDDLEWARE_SHELL OR NOT CONFIG_MIDDLEWARE_SFC_NAND OR NOT CONFIG_ENABLE_AIE)
    message(FATAL_ERROR "coin_push_rpg requires DPU, DSI, TFT050, GT9xx, SFC NAND, AIE and shell")
endif()

set(accel "${SDK_ROOT}/code/middleware/image_accel")
set(graphics "${SDK_ROOT}/code/middleware/graphics")
include("${accel}/CMakeLists.txt")
include("${graphics}/CMakeLists.txt")
image_accel_link(${SDK_FIRMWARE_TARGET})
graphics565_link(${SDK_FIRMWARE_TARGET})
graphics565_swapchain_link(${SDK_FIRMWARE_TARGET})

set(CPR_ENGINE_DIR "${CMAKE_CURRENT_LIST_DIR}/src")

set(cpr3d "${SDK_ROOT}/code/middleware/graphics3d")
include("${cpr3d}/CMakeLists.txt")
graphics3d_link(${SDK_FIRMWARE_TARGET})
set(CPR_ENGINE_SOURCES
    "${CPR_ENGINE_DIR}/cpr_scene.c"
    "${CPR_ENGINE_DIR}/cpr_draw.c"
    "${CPR_ENGINE_DIR}/cpr_font.c"
    "${CPR_ENGINE_DIR}/cpr_game.c"
    "${CPR_ENGINE_DIR}/cpr_machine.c"
    "${CPR_ENGINE_DIR}/cpr_math.c"
    "${CPR_ENGINE_DIR}/cpr_pusher.c"
    "${CPR_ENGINE_DIR}/cpr_rpg.c"
    "${CPR_ENGINE_DIR}/cpr_save.c"
    "${CPR_ENGINE_DIR}/cpr_stage.c"
    "${CPR_ENGINE_DIR}/cpr_ui.c"
)

set(CPR_BOARD_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/cpr_display.c"
    "${CMAKE_CURRENT_LIST_DIR}/cpr_nand_store.c"
    "${CMAKE_CURRENT_LIST_DIR}/main.c"
)

# Same LF-normalized app inputs as flash_com18.source_files and the VM tar.
# SDK middleware is external to the app. Its compiled code is covered by the image SHA.
file(GLOB identity_files CONFIGURE_DEPENDS LIST_DIRECTORIES false
     "${CPR_ENGINE_DIR}/*.c" "${CPR_ENGINE_DIR}/*.h"
     "${CMAKE_CURRENT_LIST_DIR}/*.c" "${CMAKE_CURRENT_LIST_DIR}/*.h")
list(APPEND identity_files "${CMAKE_CURRENT_LIST_FILE}"
     "${CMAKE_CURRENT_LIST_DIR}/g32s107_evb_cpr_defconfig")
list(SORT identity_files)
set(identity_material "cpr_board=g32s107_60hz")
foreach(src IN LISTS identity_files)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")
    file(READ "${src}" contents)
    string(REPLACE "\r\n" "\n" contents "${contents}")
    string(SHA256 digest "${contents}")
    string(APPEND identity_material "\n${digest}")
endforeach()
string(SHA256 identity_digest "${identity_material}")
string(SUBSTRING "${identity_digest}" 0 12 CPR_IDENTITY)
file(WRITE "${CMAKE_BINARY_DIR}/cpr_identity.txt" "${CPR_IDENTITY}\n")
message(STATUS "coin_push_rpg: identity=${CPR_IDENTITY}")

target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
    ${CPR_ENGINE_SOURCES}
    ${CPR_BOARD_SOURCES}
)

target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}"
    "${CPR_ENGINE_DIR}"
)

set_property(SOURCE
    "${cpr3d}/graphics3d.c"
    "${CPR_ENGINE_DIR}/cpr_scene.c"
    "${CPR_ENGINE_DIR}/cpr_draw.c"
    "${CPR_ENGINE_DIR}/cpr_pusher.c"
    "${CMAKE_CURRENT_LIST_DIR}/cpr_display.c"
    TARGET_DIRECTORY ${SDK_FIRMWARE_TARGET}
    APPEND PROPERTY COMPILE_OPTIONS "-O3")

target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE
    CPR_BOARD_IDENTITY=\"${CPR_IDENTITY}\"
    CPR_BOARD_VERSION=\"1.0.0\"
    CPR_TARGET_LCD_HZ=60U
    CPR_BOARD_G32S107=1
)

target_compile_options(${SDK_FIRMWARE_TARGET} PRIVATE
    -fno-math-errno
    -fno-trapping-math
)
