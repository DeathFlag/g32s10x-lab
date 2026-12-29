#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
build=$(mktemp -d)
trap 'rm -rf -- "$build"' EXIT
cmake -S . -B "$build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS="-Wall -Wextra -Werror"
cmake --build "$build" --parallel 3
(cd "$build" && ctest -V)
nm "$build/pixels_only/pixels_only" > "$build/symbols"
if grep -E 'graphics3d_|gfx_swapchain_|graphics565_swapchain_|cp_|image_accel_|gfx_(open|submit)' "$build/symbols"; then
    exit 1
fi
echo "pixels_only linkage PASS"
