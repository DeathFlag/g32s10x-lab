#!/usr/bin/env bash
# Keep host binaries, sanitizer output, generated images and mutable fixtures isolated.
set -euo pipefail
cd "$(dirname "$0")/.."
export PYTHONDONTWRITEBYTECODE=1
export TMPDIR="$(mktemp -d -p "${TMPDIR:-/dev/shm}" lab-host.XXXXXXXX)"
trap 'rm -rf -- "$TMPDIR"' EXIT
out=$TMPDIR
failures=0
suite() {
    echo "=== $1 ==="
    local group=$1
    shift
    set +e
    ( set -e; "$@" )
    local status=$?
    set -e
    echo "RESULT $group $status"
    if (( status )); then failures=$((failures + 1)); fi
}
pixels() {
    for mode in 0 1; do
        opts=()
        if (( mode )); then opts+=(-DGRAPHICS565_MASK_VECTOR_TEST=1); fi
        cc -std=c11 -O2 "${opts[@]}" -Ilibs/graphics/include libs/graphics/tests/pixels.c -o "$out/pixels"
        "$out/pixels"
    done
}
swap() {
    cd libs/graphics/tests/swap
    cc -std=c11 -D_POSIX_C_SOURCE=200809L -pthread -Wall -Wextra -Werror -O2 \
      -Iinclude -I../../include ../../graphics565_damage.c ../../graphics565_swapchain.c ../../../../ports/soc/g32s10/display.c mock.c test.c -o "$out/swap"
    for test in init_checks double_sync triple_fallback triple_async frozen_wait site_modes \
            frame_error phys_overlap full_failure damage_restore async_fifo async_submit_failure; do
        "$out/swap" "$test"
    done
}
differential() {
    cd libs/graphics3d
    cc -std=c11 -O2 -Wall -Wextra -Werror -Iinclude tests/differential/differential.c graphics3d.c -lm -o "$out/diff"
    "$out/diff"
}
accel() {
    cd libs/image_accel/tests/host
    common=(-std=c11 -Wall -Wextra -Werror -pedantic -Istub -I. -I../../include -I../..)
    both=(-DIMAGE_ACCEL_ENABLE_V0=1 -DIMAGE_ACCEL_ENABLE_TNPU=1)
    for opts in '' '-DIMAGE_ACCEL_AIE_BLEND=0' '-DIMAGE_ACCEL_ENABLE_V0=1' '-DIMAGE_ACCEL_ENABLE_TNPU=1' \
            "${both[*]}" "${both[*]} -DIMAGE_ACCEL_AIE_BLEND=0"; do
        cc "${common[@]}" $opts -c ../../image_accel.c -o "$out/check.o"
    done
    for opts in '' '-DIMAGE_ACCEL_AIE_BLEND=0'; do
        cc "${common[@]}" "${both[@]}" $opts test_image_accel.c mock_backends.c ../../image_accel_reference.c -o "$out/test"
        "$out/test"
    done
    cc "${common[@]}" test_unavailable.c mock_backends.c ../../image_accel_reference.c -o "$out/none"
    "$out/none"
    cc "${common[@]}" -Isim_include -D__riscv_xingenicaie=1 -D__RISCV_FEATURE_AIE_BITS=128 \
        "${both[@]}" -c sim_aie.c -o "$out/aie.o"
    cc "${common[@]}" -Dimage_accel_blend_cpu=image_accel_blend_cpu_reference \
        -c ../../image_accel_reference.c -o "$out/ref.o"
    cc "${common[@]}" mock_backends.c "$out/ref.o" "$out/aie.o" -o "$out/sim"
    "$out/sim"
}
sim() {
    cp -R "apps/$1" "$out/$1"
    make -j3 LIBS=-lm -C "$out/$1/host" run
}
bench() {
    mkdir -p "$out/benchmarks"
    cp -R benchmarks/graphics_ops "$out/benchmarks/"
    ln -s "$PWD/libs" "$out/libs"
    python3 "$out/benchmarks/graphics_ops/run_host.py" --samples 5
}
detok() {
    cc -Wall -Wextra -I apps/llm_chat benchmarks/llm_bench/tests/test_detok.c apps/llm_chat/chat_detok.c \
        "$LAB_PRIVATE_ASSETS_ROOT/llm_chat/chat_tables.c" -o "$out/td"
    "$out/td"
}
hub() {
    python3 apps/usb_display/hub_tests/run_firmware_tests.py "$@"
}
suite gfx_evb bash tests/gfx/evb.sh
suite gfx_board python3 -B tests/gfx/board.py
suite gfx_dependencies python3 tools/check_gfx.py
suite gfx_examples bash examples/test.sh
suite gfx_workers python3 -B tests/gfx/workers.py
suite gfx_identity python3 -B tests/gfx/identity.py
suite gfx_mutants python3 tests/gfx/mutate.py
suite gfx_profiles bash tests/gfx/run.sh
suite gfx_mountain bash tests/gfx/mountain.sh
suite ctest bash tools/run-host-tests.sh
suite pixels pixels
suite swap swap
suite differential differential
suite image_accel accel
suite graphics_ops bench
suite plant_life sim plant_life
suite space_sandbox sim space_sandbox
suite detok detok
suite dsi bash benchmarks/mipi_dsi_clock/run_host_timing.sh
suite usb_perf python3 apps/usb_display/perf_tests/run_tests.py --sdk-root "$IM_SDK_ROOT"
suite hub hub
suite bundle hub --theme bundle --ui-only
suite steampunk hub --theme steampunk --ui-only
suite handheld_rt hub --theme handheld_rt --ui-only
suite plant_ui bash apps/plant_life/host/test_ui.sh
exit "$failures"
