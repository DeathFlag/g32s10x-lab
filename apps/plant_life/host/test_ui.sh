#!/usr/bin/env bash
set -euo pipefail
host="$(cd "$(dirname "$0")" && pwd)"
app="$(cd "$host/.." && pwd)"
sdk="${IM_SDK_ROOT:?IM_SDK_ROOT is required}"
lvgl="$sdk/code/third_party/lvgl9"
build="${GARDEN_HOST_BUILD:-$TMPDIR/garden-host}"
export PATH="$sdk/tools/cmake/linux/cmake-3.28.6-linux-x86_64/bin:$PATH"
mkdir -p "$build"
config="$build/lv_conf.h"
if [ ! -f "$config" ]; then
    sed -e 's/^#if 0 .*Set this to/#if 1 \/\* Set this to/' \
        -e 's/^    #define LV_MEM_SIZE.*/    #define LV_MEM_SIZE (2 * 1024 * 1024U)/' \
        "$lvgl/lv_conf_template.h" > "$config"
fi
cmake -S "$lvgl" -B "$build" -DCMAKE_BUILD_TYPE=Release \
    -DCONFIG_LV_BUILD_DEMOS=OFF -DCONFIG_LV_BUILD_EXAMPLES=OFF \
    -DCONFIG_LV_USE_THORVG_INTERNAL=OFF -DLV_BUILD_CONF_PATH="$config" >/dev/null
cmake --build "$build" --parallel "${GARDEN_HOST_JOBS:-6}" >/dev/null
"${CC:-cc}" -std=c99 -D_DEFAULT_SOURCE -O2 -Wall -Wextra -Werror -DLV_CONF_INCLUDE_SIMPLE=1 \
    -I"$app" -I"$lvgl" -I"$build" "$host/test_ui.c" \
    "$app/garden_ui.c" "$app/habitat.c" "$app/soil_field.c" "$app/plant_sim.c" "$app/world.c" \
    "$app/life_sim.c" "$app/life_lenia.c" "$app/life_aie.c" "$LAB_PRIVATE_ASSETS_ROOT/llm_chat/lv_font_chat_sc_16.c" \
    "$build/lib/liblvgl.a" -lm -o "$build/test_ui"
(cd "$build" && ./test_ui)
