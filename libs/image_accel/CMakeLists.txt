option(IMAGE_ACCEL_V0_SHARED_PSRAM "Build the experimental V0 direct-buffer transport" OFF)

function(image_accel_link target)
    target_sources(${target} PRIVATE
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/image_accel.c"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/image_accel_reference.c")
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include")
    if(IMAGE_ACCEL_V0_SHARED_PSRAM AND NOT (CONFIG_G32S10_V1_BOOT_V0 AND CONFIG_G32S10_V0_IPC))
        message(FATAL_ERROR "V0 direct buffers require a V0 worker and SDK IPC")
    endif()
    if(CONFIG_G32S10_V1_BOOT_V0 AND CONFIG_G32S10_V0_IPC)
        target_sources(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/image_accel_v0_host.c")
        target_compile_definitions(${target} PRIVATE IMAGE_ACCEL_ENABLE_V0=1)
        if(IMAGE_ACCEL_V0_SHARED_PSRAM)
            target_compile_definitions(${target} PRIVATE IMAGE_ACCEL_V0_SHARED_PSRAM=1)
        endif()
    endif()
    if(CONFIG_MIDDLEWARE_TNPU)
        target_sources(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/image_accel_tnpu.c")
        target_compile_definitions(${target} PRIVATE IMAGE_ACCEL_ENABLE_TNPU=1
            IMAGE_ACCEL_TNPU_FIXTURE_DIR="${SDK_ROOT}/test/g32s10/module/tnpu/eval_stress/host_nna/resources")
        target_include_directories(${target} PRIVATE "${SDK_ROOT}/test/g32s10/module/tnpu/eval_stress/host_nna")
    endif()
endfunction()
