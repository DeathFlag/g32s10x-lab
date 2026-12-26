if(NOT CONFIG_MIDDLEWARE_FB OR NOT CONFIG_DRIVER_DPU OR NOT CONFIG_DRIVER_DSI
   OR NOT CONFIG_DEVICE_LCD_TFT050_V30A05T OR NOT CONFIG_DEVICE_TOUCH_GT9XX
   OR NOT CONFIG_MIDDLEWARE_SHELL OR NOT CONFIG_MIDDLEWARE_SFC_NAND)
    message(FATAL_ERROR "neon_pinball_dungeon requires DPU, DSI, TFT050, GT9xx, SFC NAND, and shell")
endif()

set(accel "${SDK_ROOT}/code/middleware/image_accel")
set(graphics "${SDK_ROOT}/code/middleware/graphics")
include("${accel}/CMakeLists.txt")
include("${graphics}/CMakeLists.txt")
image_accel_link(${SDK_FIRMWARE_TARGET})
graphics565_link(${SDK_FIRMWARE_TARGET})
graphics565_swapchain_link(${SDK_FIRMWARE_TARGET})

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

file(GLOB identity_files CONFIGURE_DEPENDS
     "${NPD_ENGINE_DIR}/*.c" "${NPD_ENGINE_DIR}/*.h"
     "${CMAKE_CURRENT_LIST_DIR}/*.c" "${CMAKE_CURRENT_LIST_DIR}/*.h"
     "${CMAKE_CURRENT_LIST_DIR}/*defconfig")
list(APPEND identity_files "${CMAKE_CURRENT_LIST_FILE}")
list(SORT identity_files)
set(identity_material "npd_board=g32s107_60hz")
foreach(src IN LISTS identity_files)
    file(SHA256 "${src}" digest)
    string(APPEND identity_material "\n${digest}")
endforeach()
string(SHA256 identity_digest "${identity_material}")
string(SUBSTRING "${identity_digest}" 0 12 NPD_IDENTITY)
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
