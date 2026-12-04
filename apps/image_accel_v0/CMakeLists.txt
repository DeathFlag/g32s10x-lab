if(NOT CONFIG_BUILD_CORE_V0 OR CONFIG_BUILD_CORE_V1 OR
   NOT CONFIG_G32S10_V0_RUN_IN_SRAM_ONLY OR NOT CONFIG_G32S10_V0_IPC)
    message(FATAL_ERROR "image_accel_v0 requires a V0-only SRAM build with IPC")
endif()

set(SDK_V0_APP_SOURCE "${CMAKE_CURRENT_LIST_DIR}/main.c")
target_include_directories(${SDK_V0_IMAGE_TARGET} PRIVATE
    "${SDK_ROOT}/code/middleware/image_accel/include")

option(IMAGE_ACCEL_V0_SHARED_PSRAM "Enable the experimental V0 shared PSRAM worker" OFF)
if(IMAGE_ACCEL_V0_SHARED_PSRAM)
    target_compile_definitions(${SDK_V0_IMAGE_TARGET} PRIVATE IMAGE_ACCEL_V0_SHARED_PSRAM=1)
endif()
