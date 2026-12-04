if(NOT DEFINED SDK_APP_DIR OR "${SDK_APP_DIR}" STREQUAL "")
    message(FATAL_ERROR "storage bench must be selected with SDK_APP_DIR")
endif()
if(NOT CONFIG_MIDDLEWARE_MSC)
    message(FATAL_ERROR "storage bench requires CONFIG_MIDDLEWARE_MSC=y")
endif()
if(NOT CONFIG_BSP_BOARD)
    message(FATAL_ERROR "storage bench requires a board (CONFIG_BSP_BOARD=y)")
endif()

target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/main.c"
    "${CMAKE_CURRENT_LIST_DIR}/bench.c")

target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}")
