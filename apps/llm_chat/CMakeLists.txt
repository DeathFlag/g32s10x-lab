# 板载 LLM 对话界面。
#
# 这个应用同时编进两套引擎：MiniMind 常驻和 SmolLM2 层调页。旧的 LLM_ROUTE
# 机制是互斥选择，只能链一个 main()，所以这里不再用它，改为列全部源文件。
#
# 用法：
#   imde use-defconfig app/llm_chat/g32s107_evb_llm_chat_defconfig
#   imde -D SDK_APP_DIR=app/llm_chat configure
#   imde build

if(NOT CONFIG_MIDDLEWARE_LVGL)
    message(FATAL_ERROR "app/llm_chat 需要 CONFIG_MIDDLEWARE_LVGL=y")
endif()

if(NOT CONFIG_MIDDLEWARE_LVGL_V9)
    message(FATAL_ERROR "app/llm_chat 需要 CONFIG_MIDDLEWARE_LVGL_V9=y")
endif()

if(NOT CONFIG_DEVICE_LCD_TFT050_V30A05T)
    message(FATAL_ERROR "app/llm_chat 需要 CONFIG_DEVICE_LCD_TFT050_V30A05T=y")
endif()

if(NOT CONFIG_DEVICE_TOUCH_GT9XX)
    message(FATAL_ERROR "app/llm_chat 需要 CONFIG_DEVICE_TOUCH_GT9XX=y")
endif()

if(NOT CONFIG_ENABLE_FPU OR NOT CONFIG_SAVE_FPU_CONTEXT)
    # 两个都要。只开 ENABLE_FPU 会让浮点寄存器不跨任务保存，两个线程跑起来
    # 后表现为间歇性乱码，只在界面线程活跃时出现，极难归因。
    message(FATAL_ERROR
        "app/llm_chat 需要 CONFIG_ENABLE_FPU=y 且 CONFIG_SAVE_FPU_CONTEXT=y")
endif()

target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/main.c"
    "${CMAKE_CURRENT_LIST_DIR}/chat_ui.c"
    "${CMAKE_CURRENT_LIST_DIR}/chat_task.c"
    "${CMAKE_CURRENT_LIST_DIR}/chat_bpe.c"
    "${CMAKE_CURRENT_LIST_DIR}/chat_bpe_tables.c"
    "${CMAKE_CURRENT_LIST_DIR}/chat_context.c"
    "${CMAKE_CURRENT_LIST_DIR}/chat_detok.c"
    "${CMAKE_CURRENT_LIST_DIR}/chat_nand.c"
    "${CMAKE_CURRENT_LIST_DIR}/chat_storage.c"
    "${CMAKE_CURRENT_LIST_DIR}/engine_mm.c"
    "${CMAKE_CURRENT_LIST_DIR}/engine_spill.c"
    "${CMAKE_CURRENT_LIST_DIR}/chat_tables.c"
    "${CMAKE_CURRENT_LIST_DIR}/chat_kb.c"
    "${CMAKE_CURRENT_LIST_DIR}/chat_py.c"
    "${CMAKE_CURRENT_LIST_DIR}/lv_font_chat_sc_16.c"
    # 引擎本体复用 llm_bench 里的实现，避免两份会漂移的拷贝。
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/mm.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/spill.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/mm.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/spill.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/llm_alloc.c")

target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_MODEL_ARENA)

target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench")

option(LLM_KV_FP16 "Store paged-engine KV in FP16; attention remains FP32" OFF)
if(LLM_KV_FP16)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_KV_FP16)
endif()
option(LLM_WEIGHT_CACHE "Pin up to 5 MiB of paged model layers" OFF)
if(LLM_WEIGHT_CACHE)
    if(NOT LLM_KV_FP16)
        message(FATAL_ERROR "Weight cache requires FP16 KV for the 20 MiB arena")
    endif()
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_WEIGHT_CACHE)
endif()
option(LLM_PREFETCH "Overlap next-layer storage reads with current-layer compute" OFF)
if(LLM_PREFETCH)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_PREFETCH)
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/chat_prefetch.c")
endif()
set(LLM_PAGED_BATCH "64" CACHE STRING "Paged prompt batch: 64 stable, 128 experimental")
if(NOT LLM_PAGED_BATCH MATCHES "^(64|128)$")
    message(FATAL_ERROR "LLM_PAGED_BATCH must be 64 or 128")
endif()
target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE CHAT_PAGED_BATCH=${LLM_PAGED_BATCH})
option(LLM_FILE_STORAGE "Enable read-only mounted-file model backend" OFF)
set(LLM_MM_FILE "" CACHE STRING "Mounted MiniMind flat file; empty uses NAND")
set(LLM_SP_FILE "" CACHE STRING "Mounted SmolLM2 flat file; empty uses NAND")
if(LLM_FILE_STORAGE)
    if(NOT CONFIG_DFS OR NOT CONFIG_DFS_ELMFAT OR NOT CONFIG_MIDDLEWARE_MSC)
        message(FATAL_ERROR "LLM_FILE_STORAGE requires DFS, ELMFAT and MSC")
    endif()
    if(NOT CONFIG_DFS_ROOT_DEVICE_RAMDISK OR CONFIG_DFS_MOUNT_AUTO_FORMAT OR CONFIG_SDK_LOG_OUTPUT_STORAGE)
        message(FATAL_ERROR "LLM file builds require a RAM root, auto-format OFF and storage logging OFF")
    endif()
    if(CONFIG_DFS_ELM_MAX_SECTOR_SIZE LESS 4096 OR CONFIG_RAMDISK_DEVICE_SIZE LESS 524288)
        message(FATAL_ERROR "SDK RAM disk uses 4096-byte sectors; FatFs needs >=128 sectors")
    endif()
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/llm_file.c"
        "${CMAKE_CURRENT_LIST_DIR}/chat_tf.c"
        "${CMAKE_CURRENT_LIST_DIR}/chat_dual.c")
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_FILE_STORAGE)
endif()
foreach(path_var LLM_MM_FILE LLM_SP_FILE)
    string(FIND "${${path_var}}" "\"" path_quote)
    string(FIND "${${path_var}}" "\\" path_backslash)
    string(FIND "${${path_var}}" ";" path_semicolon)
    if(path_quote GREATER_EQUAL 0 OR path_backslash GREATER_EQUAL 0 OR path_semicolon GREATER_EQUAL 0)
        message(FATAL_ERROR "Model paths must not contain quotes, backslashes or semicolons")
    endif()
endforeach()
if((LLM_MM_FILE OR LLM_SP_FILE) AND NOT LLM_FILE_STORAGE)
    message(FATAL_ERROR "Nonempty model file paths require LLM_FILE_STORAGE")
endif()
target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE CHAT_MM_FILE="${LLM_MM_FILE}" CHAT_SP_FILE="${LLM_SP_FILE}")

option(LLM_CHAT_DIAGNOSTICS "Enable expensive boot and framebuffer diagnostics" OFF)
option(LLM_CHAT_REVIEW_SELFTEST "Run deterministic on-board regression at boot" OFF)
option(LLM_HARDWARE_ONLY "Run hardware probes and kernel checks without the model regression" OFF)
if(LLM_HARDWARE_ONLY)
    if(NOT LLM_CHAT_REVIEW_SELFTEST)
        message(FATAL_ERROR "Hardware-only checks require review selftest")
    endif()
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_HARDWARE_ONLY)
endif()
option(LLM_PROFILE "Measure inference compute and storage separately" OFF)
set(LLM_NAND_DEVICE_HZ "200000000" CACHE STRING "G32S10 SFC device clock, twice the external NAND SCLK")
set(LLM_NAND_SAMPLE_DELAY "9" CACHE STRING "Board-validated sampling delay at the selected NAND device clock")
if(LLM_NAND_DEVICE_HZ GREATER 208000000 OR LLM_NAND_DEVICE_HZ LESS 1 OR
   LLM_NAND_SAMPLE_DELAY GREATER 31 OR LLM_NAND_SAMPLE_DELAY LESS 0)
    message(FATAL_ERROR "NAND clock or sampling delay outside supported range")
endif()
target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE
    LLM_NAND_DEVICE_HZ=${LLM_NAND_DEVICE_HZ} LLM_NAND_SAMPLE_DELAY=${LLM_NAND_SAMPLE_DELAY})
option(LLM_STORAGE_PROBE "Read-only NAND policy benchmark at boot" OFF)
option(LLM_NAND_ECC_CHECK "Reject uncorrectable NAND page reads on the verified Foresee part" ON)
option(LLM_NAND_ECC_VERIFY "Compare hardware-latched ECC with explicit GET FEATURE on each page" OFF)
option(LLM_NAND_CHAIN "Continue NAND pages in IRQ with one thread wakeup per batch" OFF)
option(LLM_STORAGE_LIMIT "Dedicated storage limit diagnostic" OFF)
option(LLM_INSTALL_FACTORY_SHARD "One-time factory TF shard provisioning image" OFF)
if(LLM_INSTALL_FACTORY_SHARD)
    if(NOT LLM_FILE_STORAGE)
        message(FATAL_ERROR "Factory shard installer requires file storage")
    endif()
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/chat_dual_install.c")
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_INSTALL_FACTORY_SHARD)
endif()
option(LLM_FAT_COALESCE "Coalesce adjacent FAT clusters for direct reads" OFF)
option(LLM_TF_DMA "Use ADMA2 for mounted TF reads" OFF)
foreach(flag LLM_FAT_COALESCE LLM_TF_DMA)
    if(${flag})
        if(NOT LLM_FILE_STORAGE)
            message(FATAL_ERROR "${flag} requires file storage")
        endif()
        target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE ${flag})
    endif()
endforeach()
# FatFs is a component library, so application definitions alone do not reach it.
if(LLM_FAT_COALESCE OR LLM_STORAGE_LIMIT)
    if(NOT TARGET imde_tp_fatfs_v1)
        message(FATAL_ERROR "Storage coalescing requires the core-v1 FatFs target")
    endif()
    target_compile_definitions(imde_tp_fatfs_v1 PRIVATE
        $<$<BOOL:${LLM_FAT_COALESCE}>:LLM_FAT_COALESCE>
        $<$<BOOL:${LLM_STORAGE_LIMIT}>:LLM_STORAGE_LIMIT>)
endif()
if(LLM_NAND_CHAIN)
    if(NOT LLM_NAND_BATCH)
        message(FATAL_ERROR "NAND chain requires batch support")
    endif()
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_NAND_CHAIN)
endif()
if(LLM_STORAGE_LIMIT)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_STORAGE_LIMIT)
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/chat_storage_limit.c")
endif()
option(LLM_NAND_BATCH "Batch full-page NAND read preparation" OFF)
option(LLM_IO_BENCH "Read-only SFC and TF benchmarks at boot" OFF)
if(LLM_NAND_BATCH OR LLM_IO_BENCH)
    if(NOT LLM_NAND_ECC_CHECK)
        message(FATAL_ERROR "NAND batch requires ECC checking")
    endif()
endif()
if(LLM_NAND_BATCH)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_NAND_BATCH)
endif()
if(LLM_IO_BENCH)
    if(NOT LLM_FILE_STORAGE)
        message(FATAL_ERROR "IO benchmark requires MSC/file storage")
    endif()
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_IO_BENCH)
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/chat_io_bench.c")
endif()
if(LLM_NAND_ECC_CHECK)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_NAND_ECC_CHECK)
endif()
if(LLM_NAND_ECC_VERIFY)
    if(NOT LLM_NAND_ECC_CHECK OR NOT LLM_CHAT_REVIEW_SELFTEST)
        message(FATAL_ERROR "ECC latch verification requires ECC checks and review selftest")
    endif()
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_NAND_ECC_VERIFY)
endif()
if(LLM_STORAGE_PROBE)
    if(NOT LLM_CHAT_REVIEW_SELFTEST)
        message(FATAL_ERROR "Storage probe requires review selftest")
    endif()
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_STORAGE_PROBE)
endif()
option(LLM_KERNEL_O3 "Optimize the two inference translation units at O3" OFF)
if(LLM_KERNEL_O3)
    set_source_files_properties(
        "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/mm.c"
        "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/spill.c"
        PROPERTIES COMPILE_OPTIONS "-O3;-ffp-contract=off")
endif()
option(LLM_PAIR_KERNEL "Share activation loads across two weight rows" ON)
if(LLM_PAIR_KERNEL)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_PAIR_KERNEL)
endif()
option(LLM_TNPU_NNA_PROBE "Validate a real TNPU INT8 convolution against SDK golden data" OFF)
option(LLM_TNPU_BACKEND "Experimental high-precision integer TNPU prefill backend" OFF)
set(LLM_TNPU_CHUNK "512" CACHE STRING "TNPU input channel block (256 or 512)")
if(NOT LLM_TNPU_CHUNK STREQUAL "256" AND NOT LLM_TNPU_CHUNK STREQUAL "512")
    message(FATAL_ERROR "TNPU channel block must be 256 or 512")
endif()
if(LLM_TNPU_BACKEND)
    if(NOT CONFIG_MIDDLEWARE_TNPU)
        message(FATAL_ERROR "TNPU backend requires middleware TNPU")
    endif()
    if(NOT CONFIG_CPM_PSRAM_HREADY_WAIT)
        message(FATAL_ERROR "TNPU backend requires PSRAM HREADY write-completion ordering")
    endif()
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_TNPU_BACKEND LLM_TNPU_CHUNK=${LLM_TNPU_CHUNK}
        CHAT_TNPU_DATA_DIR="${CMAKE_CURRENT_LIST_DIR}/tnpu_reference")
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/chat_tnpu_matmul.c")
endif()
option(LLM_TNPU_LINEAR_PROBE "Run controlled TNPU weight and scale experiments" OFF)
option(LLM_TNPU_GENERIC_PROBE "Verify descriptor-driven TNPU operators from the latest SDK" OFF)
if(LLM_TNPU_GENERIC_PROBE)
    if(NOT LLM_TNPU_NNA_PROBE)
        message(FATAL_ERROR "Generic TNPU probe requires the NNA acceptance probe")
    endif()
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_TNPU_GENERIC_PROBE)
endif()
if(LLM_TNPU_LINEAR_PROBE)
    if(NOT LLM_TNPU_NNA_PROBE)
        message(FATAL_ERROR "TNPU linear experiments require the NNA acceptance probe")
    endif()
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_TNPU_LINEAR_PROBE)
endif()
if(LLM_TNPU_NNA_PROBE)
    if(NOT CONFIG_MIDDLEWARE_TNPU OR NOT LLM_CHAT_REVIEW_SELFTEST)
        message(FATAL_ERROR "TNPU NNA probe requires middleware TNPU and review selftest")
    endif()
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_TNPU_NNA_PROBE
        CHAT_TNPU_DATA_DIR="${CMAKE_CURRENT_LIST_DIR}/tnpu_reference")
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/tnpu_nna_probe.c")
endif()
option(LLM_TNPU_PROBE "Test TNPU job transport, not an LLM backend" OFF)
if(LLM_TNPU_PROBE)
    if(NOT CONFIG_MIDDLEWARE_TNPU)
        message(FATAL_ERROR "TNPU probe requires CONFIG_MIDDLEWARE_TNPU=y")
    endif()
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_TNPU_PROBE)
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/tnpu_probe.c")
    target_include_directories(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../code/middleware/tnpu/example/main")
endif()
if(LLM_PROFILE)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_PROFILE)
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/llm_profile.c")
endif()
option(LLM_DISABLE_AIE "Use portable matrix kernels for controlled A/B measurements" OFF)
if(CONFIG_ENABLE_AIE AND NOT CONFIG_SAVE_AIE_CONTEXT)
    message(FATAL_ERROR "AIE inference requires CONFIG_SAVE_AIE_CONTEXT=y")
endif()
if(LLM_DISABLE_AIE)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE LLM_DISABLE_AIE)
endif()
if(LLM_CHAT_REVIEW_SELFTEST)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE CHAT_REVIEW_SELFTEST)
endif()
# A boot marker binds serial evidence to this source/configuration, not an old image.
file(GLOB chat_identity_sources CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_LIST_DIR}/*.c" "${CMAKE_CURRENT_LIST_DIR}/*.h"
    "${CMAKE_CURRENT_LIST_DIR}/tnpu_reference/*")
list(APPEND chat_identity_sources "${CMAKE_CURRENT_LIST_FILE}"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/mm.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/spill.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/flat_model.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/mm.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/spill.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/flat_quant.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/flat_quant_aie.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/flat_matmul.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/flat_matmul_pair.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/llm_prefill.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/llm_kv.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/llm_alloc.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/llm_alloc.h")
list(APPEND chat_identity_sources "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/llm_profile.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/llm_storage.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/llm_file.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/llm_file.c")
list(APPEND chat_identity_sources
    "${CMAKE_CURRENT_LIST_DIR}/../../code/drivers/g32s10/tnpu/hal_tnpu_ctl.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../code/middleware/filesystem/dfs/core/filesystem_init.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../main/core_v1/init.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/flat_tnpu_pack.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/flat_tnpu_aie.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/g32s10/module/llm_bench/llm_tnpu.h")
list(APPEND chat_identity_sources
    "${CMAKE_CURRENT_LIST_DIR}/../../code/third_party/fatfs/ff.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../code/third_party/fatfs/ff.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../code/middleware/msc/device/im_msc_device.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../code/middleware/msc/include/im_msc_device.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../code/middleware/msc/core/msc_ctrl.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../code/middleware/sfc/src/im_sfc.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../code/middleware/sfc/src/im_sfc_nand.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../code/middleware/sfc/include/im_sfc.h"
    "${CMAKE_CURRENT_LIST_DIR}/../../code/middleware/sfc/include/im_sfc_nand.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${chat_identity_sources})
set(chat_identity "${LLM_PROFILE};${LLM_TNPU_PROBE};${LLM_TNPU_NNA_PROBE};${LLM_CHAT_DIAGNOSTICS};${LLM_CHAT_REVIEW_SELFTEST};${LLM_DISABLE_AIE};${CMAKE_C_FLAGS};${CONFIG_ENABLE_AIE};${CONFIG_SAVE_AIE_CONTEXT};${CONFIG_AIE_VECTOR_BITS};${CONFIG_MIDDLEWARE_TNPU}")
foreach(src IN LISTS chat_identity_sources)
    file(SHA256 "${src}" source_sha)
    string(APPEND chat_identity "${source_sha}")
endforeach()
string(APPEND chat_identity ";${LLM_PAIR_KERNEL};${LLM_KERNEL_O3};${LLM_STORAGE_PROBE};${LLM_NAND_DEVICE_HZ};${LLM_NAND_SAMPLE_DELAY};")
string(APPEND chat_identity ";${LLM_TNPU_LINEAR_PROBE};")
string(APPEND chat_identity ";${LLM_TNPU_GENERIC_PROBE};")
string(APPEND chat_identity ";${LLM_HARDWARE_ONLY};")
string(APPEND chat_identity ";${LLM_NAND_ECC_CHECK};${LLM_NAND_ECC_VERIFY};")
string(APPEND chat_identity ";${LLM_TNPU_BACKEND};${LLM_TNPU_CHUNK};")
string(APPEND chat_identity ";${CONFIG_CPM_PSRAM_HREADY_WAIT};")
if(CONFIG_SPL_BIN_FILE)
    get_filename_component(chat_spl "${CONFIG_SPL_BIN_FILE}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_LIST_DIR}/../..")
    file(SHA256 "${chat_spl}" chat_spl_sha)
    string(APPEND chat_identity "${chat_spl_sha}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${chat_spl}")
endif()
string(APPEND chat_identity ";${LLM_PREFETCH};${LLM_PAGED_BATCH};${LLM_FILE_STORAGE};${LLM_MM_FILE};${LLM_SP_FILE};")
string(APPEND chat_identity ";${CONFIG_DFS};${CONFIG_DFS_ELMFAT};${CONFIG_MIDDLEWARE_MSC};${CONFIG_RAMDISK_DEVICE_SIZE};${CONFIG_DFS_ELM_MAX_SECTOR_SIZE};")
string(APPEND chat_identity ";${LLM_KV_FP16};${LLM_WEIGHT_CACHE};")
string(APPEND chat_identity ";${LLM_NAND_BATCH};${LLM_IO_BENCH};")
string(APPEND chat_identity ";${LLM_NAND_CHAIN};${LLM_STORAGE_LIMIT};${LLM_FAT_COALESCE};${LLM_TF_DMA};")
string(APPEND chat_identity ";${LLM_INSTALL_FACTORY_SHARD};")
string(SHA256 chat_identity "${chat_identity}")
string(SUBSTRING "${chat_identity}" 0 16 chat_identity)
target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE CHAT_BUILD_ID="${chat_identity}")
file(WRITE "${CMAKE_BINARY_DIR}/chat-build-id.txt" "${chat_identity}\n")
if(LLM_CHAT_DIAGNOSTICS)
    target_compile_definitions(${SDK_FIRMWARE_TARGET} PRIVATE CHAT_DIAGNOSTICS LLM_DIAGNOSTICS)
    target_sources(${SDK_FIRMWARE_TARGET} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/bench.c")
endif()
