if(NOT DEFINED SDK_APP_DIR OR "${SDK_APP_DIR}" STREQUAL "")
    message(FATAL_ERROR "llm_bench must be selected with SDK_APP_DIR")
endif()
if(NOT CONFIG_MIDDLEWARE_SFC_NAND)
    message(FATAL_ERROR "llm_bench requires CONFIG_MIDDLEWARE_SFC_NAND=y")
endif()
if(NOT CONFIG_BSP_BOARD)
    message(FATAL_ERROR "llm_bench requires a board (CONFIG_BSP_BOARD=y)")
endif()

# Two mutually exclusive routes, selected with -DLLM_ROUTE=resident|spill.
#
#   resident : MiniMind2-Small (13.89 MiB) fits in PSRAM, loaded once from NAND.
#              The whole model sits in the heap, so per-token cost is pure compute.
#   spill    : SmolLM2-135M (72.57 MiB) does not fit, so layers are paged in
#              from NAND on demand. Per-token cost is io + compute.
#
# Only one main() may be linked, hence the explicit selection.
set(LLM_ROUTE "resident" CACHE STRING "resident or spill")

if(LLM_ROUTE STREQUAL "resident")
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/main.c"
        "${CMAKE_CURRENT_LIST_DIR}/mm.c")
elseif(LLM_ROUTE STREQUAL "spill")
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/main_spill.c"
        "${CMAKE_CURRENT_LIST_DIR}/spill.c")
elseif(LLM_ROUTE STREQUAL "pipe")
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/main_pipe.c"
        "${CMAKE_CURRENT_LIST_DIR}/pipebench.c")
elseif(LLM_ROUTE STREQUAL "hal")
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/main_hal.c"
        "${CMAKE_CURRENT_LIST_DIR}/halpipe.c")
else()
    message(FATAL_ERROR
        "LLM_ROUTE must be resident, spill, pipe or hal, got '${LLM_ROUTE}'")
endif()

message(STATUS "llm_bench route: ${LLM_ROUTE}")

target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}")
