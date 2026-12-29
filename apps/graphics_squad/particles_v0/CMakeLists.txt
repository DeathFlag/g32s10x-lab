if(NOT CONFIG_BUILD_CORE_V0 OR CONFIG_BUILD_CORE_V1 OR
   NOT CONFIG_G32S10_V0_RUN_IN_SRAM_ONLY OR NOT CONFIG_G32S10_V0_IPC)
    message(FATAL_ERROR "Squad particle worker requires a V0-only SRAM image with IPC")
endif()

set(SDK_V0_APP_SOURCE "${CMAKE_CURRENT_LIST_DIR}/worker.c")
set(image_worker "${LAB_APPS}/image_accel_v0/main.c")
set_source_files_properties("${image_worker}" PROPERTIES COMPILE_DEFINITIONS main=squad_v0_image_main)
target_sources(${SDK_V0_IMAGE_TARGET} PRIVATE
    "${image_worker}"
    "${CMAKE_CURRENT_LIST_DIR}/../squad_particles.c")
target_compile_definitions(${SDK_V0_IMAGE_TARGET} PRIVATE SQUAD_PARTICLES_V0_WORKER=1)
target_include_directories(${SDK_V0_IMAGE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/.."
    "${LAB_LIBS}/image_accel/include")
target_include_directories(${SDK_V0_IMAGE_TARGET} PRIVATE "${LAB_COPROC_DIR}")
