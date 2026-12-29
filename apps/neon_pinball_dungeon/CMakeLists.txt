if(NOT CONFIG_MIDDLEWARE_FB OR NOT CONFIG_DRIVER_DPU OR NOT CONFIG_DRIVER_DSI
   OR NOT CONFIG_DEVICE_LCD_TFT050_V30A05T OR NOT CONFIG_DEVICE_TOUCH_GT9XX
   OR NOT CONFIG_MIDDLEWARE_SHELL OR NOT CONFIG_MIDDLEWARE_SFC_NAND)
    message(FATAL_ERROR "neon_pinball_dungeon requires DPU, DSI, TFT050, GT9xx, SFC NAND, and shell")
endif()

set(accel "${LAB_LIBS}/image_accel")
set(graphics "${LAB_LIBS}/graphics")
include("${accel}/CMakeLists.txt")
include("${graphics}/CMakeLists.txt")
image_accel_link(${SDK_FIRMWARE_TARGET})
graphics565_link(${SDK_FIRMWARE_TARGET})
lab_display_link(${SDK_FIRMWARE_TARGET} CHAIN)

set(NPD_ENGINE_DIR "${CMAKE_CURRENT_LIST_DIR}/src")

set(NPD_ENGINE_SOURCES
    "${NPD_ENGINE_DIR}/npd_math.c"
    "${NPD_ENGINE_DIR}/npd_font.c"
    "${NPD_ENGINE_DIR}/npd_text.c"
    "${NPD_ENGINE_DIR}/npd_table_art.c"
    "${NPD_ENGINE_DIR}/npd_sim.c"
    "${NPD_ENGINE_DIR}/npd_scene_table.c"
    "${NPD_ENGINE_DIR}/npd_scene_actors.c"
    "${NPD_ENGINE_DIR}/npd_scene_fx.c"
    "${NPD_ENGINE_DIR}/npd_render.c"
    "${NPD_ENGINE_DIR}/npd_ui.c"
    "${NPD_ENGINE_DIR}/npd_ui_pages.c"
    "${NPD_ENGINE_DIR}/npd_game.c"
)

set(NPD_BOARD_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/npd_display.c"
    "${CMAKE_CURRENT_LIST_DIR}/npd_nand_store.c"
    "${CMAKE_CURRENT_LIST_DIR}/main.c"
)

# Lab computes this from the sources before configure, excluding build products.
string(LENGTH "${LAB_BUILD_IDENTITY}" identity_length)
if(NOT identity_length EQUAL 12 OR NOT LAB_BUILD_IDENTITY MATCHES "^[a-f0-9]+$")
    message(FATAL_ERROR "Missing Lab build identity. Configure through tools/lab.py")
endif()
set(NPD_IDENTITY "${LAB_BUILD_IDENTITY}")
message(STATUS "neon_pinball_dungeon: identity=${NPD_IDENTITY}")

target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
    ${NPD_ENGINE_SOURCES}
    ${NPD_BOARD_SOURCES}
)

target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}"
    "${NPD_ENGINE_DIR}"
)

target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE
    NPD_BOARD_IDENTITY=\"${NPD_IDENTITY}\"
    NPD_BOARD_VERSION=\"1.0.0\"
    NPD_TARGET_LCD_HZ=60U
)

target_compile_options(${SDK_FIRMWARE_TARGET} PRIVATE
    -fno-math-errno
    -fno-trapping-math
)
