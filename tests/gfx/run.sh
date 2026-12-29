#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../.."
d=$(mktemp -d)
trap 'rm -rf -- "$d"' EXIT
ulimit -c 0
cc=${CC:-gcc}
opts=(-std=c11 -g -O2 -Wall -Wextra -Werror -Ilibs/graphics/include -Ilibs/image_accel/include -Ilibs/image_accel
      -Ilibs/image_accel/tests/host/stub -Ilibs/image_accel/tests/host -Itests/gfx)
san_flags=()
if [[ ${SAN:-0} == 1 ]]; then
    san_flags=(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
    opts+=("${san_flags[@]}" -no-pie)
fi
sources=(libs/graphics/gfx_device.c libs/image_accel/{image_accel,image_accel_reference,tests/host/mock_backends}.c tests/gfx/route.c)
for mode in BASE NEW_V1 EXTRA_2D FULL NO_V0 NO_TNPU REMOVED; do
    flags=()
    case $mode in
      NEW_V1) flags+=('-DGFX_VECTOR_HEADER="new_v1.h"');;
      EXTRA_2D) flags+=(-DEXTRA_2D);;
      FULL) flags+=(-DIMAGE_ACCEL_ENABLE_V0 -DIMAGE_ACCEL_ENABLE_TNPU);;
      NO_V0) flags+=(-DIMAGE_ACCEL_ENABLE_TNPU);;
      NO_TNPU) flags+=(-DIMAGE_ACCEL_ENABLE_V0);;
    esac
    echo "$mode"
    sha256sum "${sources[@]}" libs/graphics/include/*.h | sha256sum
    "$cc" "${opts[@]}" "${flags[@]}" "${sources[@]}" -o "$d/router"
    "$d/router"
    sha256sum "$d/router"
    if [[ $mode == BASE ]]; then cp "$d/router" "$d/base"; fi
    if [[ $mode == REMOVED ]]; then cmp "$d/router" "$d/base"; fi
done

run() {
    "$cc" "${opts[@]}" "$@" -lm -o "$d/test"
    "$d/test"
}
run libs/graphics/tests/pixels.c
run libs/graphics3d/tests/differential/differential.c libs/graphics3d/graphics3d.c -Ilibs/graphics3d/include
# No SDK, board flags or board port. Exercise the public CMake entry point.
CC="$cc" cmake -S tests/gfx -B "$d/portable" -DCMAKE_C_FLAGS="-O2 -g ${san_flags[*]}" \
    -DCMAKE_EXE_LINKER_FLAGS="-no-pie" >/dev/null
cmake --build "$d/portable" >/dev/null
"$d/portable/PORTABLE_DISPLAY"
run -DCP_HOST -Ilibs/coproc -Itests/gfx/stub ports/soc/coproc/coproc.c tests/gfx/coproc.c
