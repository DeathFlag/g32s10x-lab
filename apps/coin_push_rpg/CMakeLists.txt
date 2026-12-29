if(NOT CONFIG_MIDDLEWARE_FB OR NOT CONFIG_DRIVER_DPU OR NOT CONFIG_DRIVER_DSI
   OR NOT CONFIG_DEVICE_LCD_TFT050_V30A05T OR NOT CONFIG_DEVICE_TOUCH_GT9XX
   OR NOT CONFIG_MIDDLEWARE_SHELL OR NOT CONFIG_MIDDLEWARE_SFC_NAND OR NOT CONFIG_ENABLE_AIE)
    message(FATAL_ERROR "coin_push_rpg requires DPU, DSI, TFT050, GT9xx, SFC NAND, AIE and shell")
endif()

set(accel "${LAB_LIBS}/image_accel")
set(graphics "${LAB_LIBS}/graphics")
include("${accel}/CMakeLists.txt")
include("${graphics}/CMakeLists.txt")
image_accel_link(${SDK_FIRMWARE_TARGET})
graphics565_link(${SDK_FIRMWARE_TARGET})
lab_display_link(${SDK_FIRMWARE_TARGET} CHAIN)

set(CPR_ENGINE_DIR "${CMAKE_CURRENT_LIST_DIR}/src")

set(cpr3d "${LAB_LIBS}/graphics3d")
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

# Lab computes this from the sources before configure, excluding build products.
string(LENGTH "${LAB_BUILD_IDENTITY}" identity_length)
if(NOT identity_length EQUAL 12 OR NOT LAB_BUILD_IDENTITY MATCHES "^[a-f0-9]+$")
    message(FATAL_ERROR "Missing Lab build identity. Configure through tools/lab.py")
endif()
set(CPR_IDENTITY "${LAB_BUILD_IDENTITY}")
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
