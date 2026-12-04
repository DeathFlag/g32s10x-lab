if(NOT DEFINED SDK_APP_DIR OR "${SDK_APP_DIR}" STREQUAL "")
    message(FATAL_ERROR "net bench must be selected with SDK_APP_DIR")
endif()
if(NOT CONFIG_MIDDLEWARE_NET_LWIP)
    message(FATAL_ERROR "net bench requires CONFIG_MIDDLEWARE_NET_LWIP=y")
endif()
if(NOT CONFIG_MIDDLEWARE_NET_ADAPTER_ETH)
    message(FATAL_ERROR "net bench requires CONFIG_MIDDLEWARE_NET_ADAPTER_ETH=y")
endif()
if(NOT CONFIG_BSP_BOARD)
    message(FATAL_ERROR "net bench requires a board (CONFIG_BSP_BOARD=y)")
endif()

target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/main.c"
    "${CMAKE_CURRENT_LIST_DIR}/netbench.c")

target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}")

# lwiperf 默认随 lwIP 一起编译进 tp_lwip,这里只确认头文件路径可达。
if(NOT TARGET tp_lwip)
    message(WARNING "tp_lwip not found, lwiperf may be unavailable")
endif()
