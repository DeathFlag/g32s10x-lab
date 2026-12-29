lab_display_link(${SDK_FIRMWARE_TARGET} LVGL)
set(anime_src "${CMAKE_CURRENT_LIST_DIR}")
set(fat_source "${SDK_ROOT}/code/third_party/fatfs/ff.c")
set(fat_private "${CMAKE_CURRENT_BINARY_DIR}/anime-fatfs/ff.c")
set(fat_generator "${anime_src}/anime_fatfs_source.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${fat_source}" "${fat_generator}")
if(NOT Python3_EXECUTABLE)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
endif()
# Keep the SDK source and the other SDK applications' FatFs targets intact.
execute_process(COMMAND "${Python3_EXECUTABLE}" "${fat_generator}" "${fat_source}" "${fat_private}"
    COMMAND_ERROR_IS_FATAL ANY)
get_target_property(fat_sources imde_tp_fatfs_v1 SOURCES)
list(FIND fat_sources "${fat_source}" fat_index)
if(fat_index LESS 0)
    message(FATAL_ERROR "Installed FatFs component did not register ${fat_source}")
endif()
list(REMOVE_AT fat_sources ${fat_index})
list(INSERT fat_sources ${fat_index} "${fat_private}")
set_property(TARGET imde_tp_fatfs_v1 PROPERTY SOURCES "${fat_sources}")
target_include_directories(imde_tp_fatfs_v1 PRIVATE "${anime_src}")
get_source_file_property(fat_options "${fat_source}" TARGET_DIRECTORY imde_tp_fatfs_v1 COMPILE_OPTIONS)
if(fat_options)
    set_source_files_properties("${fat_private}" TARGET_DIRECTORY imde_tp_fatfs_v1 PROPERTIES COMPILE_OPTIONS "${fat_options}")
endif()
set(chat_src "${LAB_APPS}/llm_chat")
set(anime_tinycrypt "${SDK_ROOT}/code/devices/wireless/atbm6162/ble_host/nimble_v42/ext/tinycrypt")
set_source_files_properties("${anime_tinycrypt}/src/sha256.c" "${anime_tinycrypt}/src/utils.c"
    PROPERTIES COMPILE_OPTIONS "-includestdint.h;-includestring.h")
set(tnpu_data "${LAB_ASSETS}/llm_chat/tnpu_reference")
set(batch_dir "${CMAKE_BINARY_DIR}/anime-tnpu")
set(batch_linker "${LAB_TNPU}/tnpu_device/tnpu_test_ops.ld")
file(GLOB tnpu_tool_paths "/opt/riscv32-ingenic-linux-tools-*/bin" "${SDK_ROOT}/tools/toolchains/*linux*/bin")
find_program(ANIME_TNPU_LINKER NAMES riscv32-unknown-linux-gnu-ld riscv32-linux-gnu-ld
    HINTS ${tnpu_tool_paths} NO_CMAKE_FIND_ROOT_PATH)
if(ANIME_TNPU_LINKER AND EXISTS "${batch_linker}")
    if(NOT TARGET anime_tnpu_dispatcher)
        add_custom_command(OUTPUT "${batch_dir}/batch.so"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${batch_dir}"
            COMMAND ${CMAKE_C_COMPILER} -march=rv32imc -mabi=ilp32 -O2 -ffreestanding -fno-builtin
                -fPIC -msmall-data-limit=0 -mno-relax -c "${anime_src}/anime_batch_device.c" -o "${batch_dir}/batch.o"
            COMMAND ${ANIME_TNPU_LINKER} -shared --hash-style=sysv --no-relax -Bsymbolic -s -e anime_batch_job
                -T "${batch_linker}" "${batch_dir}/batch.o" -o "${batch_dir}/batch.so"
            DEPENDS "${anime_src}/anime_batch_device.c" "${anime_src}/anime_batch.h" "${batch_linker}"
            VERBATIM)
        add_custom_command(OUTPUT "${batch_dir}/resident.so"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${batch_dir}"
            COMMAND ${CMAKE_C_COMPILER} -march=rv32imc -mabi=ilp32 -O2 -ffreestanding -fno-builtin
                -fPIC -msmall-data-limit=0 -mno-relax "-I${tnpu_data}"
                -c "${anime_src}/anime_resident_device.c" -o "${batch_dir}/resident.o"
            COMMAND ${ANIME_TNPU_LINKER} -shared --hash-style=sysv --no-relax -Bsymbolic -s -e resident_tile_job
                -T "${batch_linker}" "${batch_dir}/resident.o" -o "${batch_dir}/resident.so"
            DEPENDS "${anime_src}/anime_resident_device.c" "${tnpu_data}/licn_ifull_abi.h" "${batch_linker}"
            VERBATIM)
        add_custom_target(anime_tnpu_dispatcher DEPENDS "${batch_dir}/batch.so" "${batch_dir}/resident.so")
    endif()
    add_dependencies(${SDK_FIRMWARE_TARGET} anime_tnpu_dispatcher)
    set_property(SOURCE "${anime_src}/tnpu_backend.c" APPEND PROPERTY OBJECT_DEPENDS "${batch_dir}/batch.so" "${batch_dir}/resident.so")
    set_property(SOURCE "${anime_src}/tnpu_backend.c" APPEND PROPERTY COMPILE_DEFINITIONS ANIME_BATCH_DIR="${batch_dir}")
endif()
target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
    "${anime_src}/anime_model.c" "${anime_src}/anime_math.c" "${anime_src}/anime_half_tune.c" "${anime_src}/anime_clip.c"
    "${anime_src}/anime_store.c" "${anime_src}/anime_features.c" "${anime_src}/anime_conv.c"
    "${anime_src}/anime_attention.c" "${anime_src}/anime_graph.c" "${anime_src}/anime_generate.c" "${anime_src}/anime_upscale.c"
    "${anime_src}/tnpu_backend.c" "${anime_src}/fat_index.c" "${anime_src}/anime_fat_extent.c" "${anime_src}/usb_files.c" "${anime_src}/board.c"
    "${anime_src}/anime_speed.c" "${anime_src}/anime_speed_menu.c" "${anime_src}/anime_prompt_review.c"
    "${anime_src}/anime_gallery_hash.c" "${anime_tinycrypt}/src/sha256.c" "${anime_tinycrypt}/src/utils.c"
    "${anime_src}/prompt.c" "${anime_src}/anime_keyboard.c" "${anime_src}/anime_ime.c"
    "${anime_src}/anime_ime_asset.c" "${chat_src}/chat_tf.c"
    "${LAB_ASSETS}/llm_chat/lv_font_chat_sc_16.c"
    "${anime_src}/anima/text.c" "${anime_src}/anima/tokens.c" "${anime_src}/anima/dense.c"
    "${anime_src}/anima/panel_worker.c"
    "${anime_src}/anima/dit.c" "${anime_src}/anima/vae.c" "${anime_src}/anima/generate.c"
    "${anime_src}/anima/probe.c" "${anime_src}/anima/noise.c"
    "${anime_src}/anima/prompt_cache.c" "${anime_src}/anima/prompt_media.c" "${anime_src}/anima/prompt_identity.c" "${anime_src}/anima/prompt_disk.c"
    "${anime_src}/anima/mixed_cache.c" "${anime_src}/anima/spectral.c"
    "${anime_src}/sd_recovery.c" "${anime_src}/anime_sd_window.c" "${anime_src}/anime_text_storage.c" "${anime_src}/anime_checkpoint.c" "${anime_src}/anime_preview.c"
    "${anime_src}/anime_style.c" "${anime_src}/anime_panel.c" "${anime_src}/anime_input_tune.c" "${anime_src}/anime_attention_tune.c" "${anime_src}/anime_fastconv.c"
    "${anime_src}/anime_tiny.c" "${anime_src}/anime_decoder_rows.c" "${anime_src}/anime_benchmark.c" "${anime_src}/anime_pack.c"
    "${anime_src}/anime_text_prepared.c")
set(ime_asset "${LAB_ASSETS}/anime_gen/anime_ime.bin")
set_source_files_properties("${anime_src}/anime_ime_asset.c" PROPERTIES
    COMPILE_DEFINITIONS "ANIME_IME_ASSET=\"${ime_asset}\""
    OBJECT_DEPENDS "${ime_asset}")
# The exact continuation is only portable between executions of the same numeric build.
file(GLOB prefix_sources "${anime_src}/*.c" "${anime_src}/*.h" "${anime_src}/anima/*.c" "${anime_src}/anima/*.h")
list(SORT prefix_sources)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${prefix_sources})
set(prefix_code "${CMAKE_C_COMPILER_ID};${CMAKE_C_COMPILER_VERSION};${CMAKE_BUILD_TYPE};${CMAKE_C_FLAGS};${CMAKE_C_FLAGS_RELEASE};${CMAKE_C_FLAGS_DEBUG}")
foreach(source IN LISTS prefix_sources)
    file(SHA256 "${source}" digest)
    string(APPEND prefix_code "${digest}")
endforeach()
file(SHA256 "${CMAKE_CURRENT_LIST_FILE}" prefix_cmake)
string(SHA256 prefix_id "${prefix_code}${prefix_cmake}")
set_property(SOURCE "${anime_src}/anime_checkpoint.c" APPEND PROPERTY COMPILE_DEFINITIONS ANIMA_PREFIX_BUILD_ID="${prefix_id}")
target_link_options(${SDK_FIRMWARE_TARGET} PRIVATE "-Wl,--wrap=msc_send_cmd_data,--wrap=disk_write,--wrap=f_mount")
target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE "${anime_src}" "${anime_src}/anima" "${tnpu_data}" "${chat_src}" "${anime_tinycrypt}/include")
target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE "${SDK_ROOT}/code/third_party/fatfs" "${SDK_ROOT}/code/middleware/filesystem/include")
target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE ANIME_TNPU ANIME_PREPARED_TEXT ANIMA_PANEL_WORKER ANIMA_PROMPT_PERSIST ANIME_TNPU_DATA_DIR="${tnpu_data}")
set_source_files_properties("${anime_src}/anime_math.c" "${anime_src}/anime_half_tune.c" "${anime_src}/anime_conv.c"
    "${anime_src}/anime_attention.c" "${anime_src}/anime_upscale.c" "${anime_src}/tnpu_backend.c"
    "${anime_src}/anime_fastconv.c" "${anime_src}/anime_panel.c" "${anime_src}/anime_input_tune.c" "${anime_src}/anime_attention_tune.c" "${anime_src}/anime_tiny.c" "${anime_src}/anime_decoder_rows.c"
    "${anime_src}/anima/text.c" "${anime_src}/anime_text_prepared.c" "${anime_src}/anima/dense.c" "${anime_src}/anima/dit.c"
    "${anime_src}/anima/vae.c" "${anime_src}/anima/probe.c"
    PROPERTIES COMPILE_OPTIONS "-O3")
