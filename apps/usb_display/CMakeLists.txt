# G32S107 EVB USB 副屏应用
#
# 用法：
#   imde -D SDK_APP_DIR=app/usb_display configure
#   imde build

if(NOT CONFIG_USB_GADGET_DISPLAY_AUDIO_HID)
    message(FATAL_ERROR
        "app/usb_display 需要 CONFIG_USB_GADGET_DISPLAY_AUDIO_HID=y")
endif()

if(NOT CONFIG_MIDDLEWARE_FB OR NOT CONFIG_DRIVER_DPU OR NOT CONFIG_DRIVER_DSI)
    message(FATAL_ERROR
        "app/usb_display 需要 framebuffer middleware 以及 DPU/DSI 驱动")
endif()

if(NOT CONFIG_DEVICE_LCD_TFT050_V30A05T)
    message(FATAL_ERROR
        "app/usb_display 需要 CONFIG_DEVICE_LCD_TFT050_V30A05T")
endif()

if(NOT CONFIG_MIDDLEWARE_SHELL)
    message(FATAL_ERROR "app/usb_display 需要 shell middleware")
endif()

if(NOT CONFIG_MIDDLEWARE_AUDIO_CORE OR NOT CONFIG_MIDDLEWARE_AUDIO_BOARD OR
   NOT CONFIG_MIDDLEWARE_AUDIO_ADAPTER_PWMA OR NOT CONFIG_MIDDLEWARE_AUDIO_TRANSPORT_DMA)
    message(FATAL_ERROR "USB speaker requires Audio Core, BSP PWMA and DMA transport")
endif()

if(NOT CONFIG_MIDDLEWARE_AUDIO_BOARD_APP OR NOT CONFIG_BOARD_G32S107_EVB)
    message(FATAL_ERROR "USB speaker pop guard requires G32S107 EVB application-owned playback-only assembly")
endif()

target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/main.c"
    "${CMAKE_CURRENT_LIST_DIR}/usb_display.c"
    "${CMAKE_CURRENT_LIST_DIR}/usb_display_blobs.c"
    "${CMAKE_CURRENT_LIST_DIR}/usb_display_touch.c"
    "${CMAKE_CURRENT_LIST_DIR}/usb_display_input.c"
    "${CMAKE_CURRENT_LIST_DIR}/usb_display_osd.c"
    "${CMAKE_CURRENT_LIST_DIR}/usb_display_perf.c"
    "${CMAKE_CURRENT_LIST_DIR}/usb_display_audio.c"
    "${CMAKE_CURRENT_LIST_DIR}/usb_display_audio_board.c"
    "${CMAKE_CURRENT_LIST_DIR}/usb_display_audio_pcm.c"
    "${CMAKE_CURRENT_LIST_DIR}/usb_display_spectrum.c"
    "${CMAKE_CURRENT_LIST_DIR}/usb_display_library.c"
    "${CMAKE_CURRENT_LIST_DIR}/hub_ui.c"
    "${CMAKE_CURRENT_LIST_DIR}/usb_display_hub.c")

if(CONFIG_THIRD_PARTY_MBEDTLS AND CONFIG_MIDDLEWARE_NET_ADAPTER_WIFI AND CONFIG_THIRD_PARTY_JPEG_TURBO)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE HUB_LOCAL_MUSIC=1)
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/usb_display_catalog.c")
    if(NOT CONFIG_THIRD_PARTY_CJSON)
        target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${SDK_ROOT}/code/third_party/cjson/cJSON.c")
        target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE "${SDK_ROOT}/code/third_party/cjson")
    endif()
    if(EXISTS "${LAB_ASSETS}/usb_display/ui/core/fonts/music_cn.h")
        target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE HUB_MUSIC_EXTENDED_FONT=1)
    endif()
endif()

if(CONFIG_MIDDLEWARE_JPEGD)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE HUB_MUSIC_JPEGD=1)
endif()

option(HUB_BENCH "Build local serial framebuffer capture and draw diagnostics" OFF)
# Link the requested theme(s) and only their declared widgets.
include("${CMAKE_CURRENT_LIST_DIR}/ui/theme_build.cmake")

if(HUB_BENCH)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE HUB_BENCH=1)
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/usb_display_bench.c")
endif()

include("${LAB_LIBS}/graphics/CMakeLists.txt")
graphics565_pixels_link(${SDK_FIRMWARE_TARGET})
target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE
    "${LAB_ASSETS}/usb_display" "${LAB_ASSETS}/usb_display/ui/core")
target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE "${LAB_PANEL_DIR}")
