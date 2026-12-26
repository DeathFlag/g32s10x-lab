if(NOT CONFIG_MIDDLEWARE_FB OR NOT CONFIG_DRIVER_DPU OR NOT CONFIG_DRIVER_DSI
   OR NOT CONFIG_DEVICE_LCD_TFT050_V30A05T OR NOT CONFIG_DEVICE_TOUCH_GT9XX
   OR NOT CONFIG_MIDDLEWARE_SHELL OR NOT CONFIG_MIDDLEWARE_SFC_NAND)
    message(FATAL_ERROR "coin_push_rpg requires DPU, DSI, TFT050, GT9xx, SFC NAND, and shell")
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
set(CPR_ENGINE_SOURCES
    "${cpr3d}/graphics3d.c"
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

file(GLOB identity_files CONFIGURE_DEPENDS
     "${CPR_ENGINE_DIR}/*.c" "${CPR_ENGINE_DIR}/*.h"
     "${CMAKE_CURRENT_LIST_DIR}/*.c" "${CMAKE_CURRENT_LIST_DIR}/*.h"
     "${CMAKE_CURRENT_LIST_DIR}/*defconfig")
list(APPEND identity_files "${CMAKE_CURRENT_LIST_FILE}")
list(SORT identity_files)
set(identity_material "cpr_board=g32s107_60hz")
foreach(src IN LISTS identity_files)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")
    file(SHA256 "${src}" digest)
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
    "${cpr3d}/include"
)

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
