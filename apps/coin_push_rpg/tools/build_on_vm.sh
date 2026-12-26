#!/usr/bin/env bash
set -euo pipefail
export CPR_PROJ=/home/deathflag/g32s10x/im_sdk_playground/graphics-792/proj
export CPR_BUILD=/home/deathflag/g32s10x/im_sdk_playground/cpr-build
app="$(cd "$(dirname "$0")/.." && pwd -P)"
[[ "$app" == "$CPR_BUILD/src_app" ]] || { echo "Wrong staging path: $app" >&2; exit 1; }
for file in src/cpr_scene.c src/cpr_scene.h CMakeLists.txt g32s107_evb_cpr_defconfig; do
    [[ -s "$app/$file" ]] || { echo "Incomplete CPR archive: $file" >&2; exit 1; }
done
[[ -s "$CPR_PROJ/code/middleware/graphics3d/graphics3d.c" ]] ||
    { echo "Missing graphics3d in $CPR_PROJ" >&2; exit 1; }
bash "$app/tools/build.sh"
size=$(stat -c%s "$CPR_BUILD/build/artifacts/spl_with_zero.bin")
(( size > 0 && size <= 4194304 )) || { echo "Image outside 4 MiB uboot slot" >&2; exit 1; }
