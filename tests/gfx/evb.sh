#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT
for header in board_pins board_lcd lcd_tft050_v30a05t fb_dpu im_config im_input im_log \
        im_touch driver_console board_touch hal_dpu_clock dsi_regs; do
    touch "$temp/$header.h"
done
flags=(-std=c11 -Wall -Wextra -Werror -Werror=incompatible-pointer-types -O2 -pthread
       -D_POSIX_C_SOURCE=200809L -ffunction-sections -fdata-sections -Wl,--gc-sections
       -I"$temp" -I"$IM_SDK_ROOT/code/middleware/fb/include" -I"$IM_SDK_ROOT/code/include/common"
       -Ilibs/graphics/tests/swap/include -Ilibs/graphics/include
       -Iports/soc/g32s10/evb -Iapps/space_sandbox)
cc "${flags[@]}" -DLAB_EVB_DIRECT tests/gfx/evb.c -o "$temp/direct"
"$temp/direct"
chain=(tests/gfx/evb.c ports/soc/g32s10/display.c libs/graphics/{graphics565_damage,graphics565_swapchain}.c)
cc "${flags[@]}" "${chain[@]}" -o "$temp/chain"
"$temp/chain"
cc "${flags[@]}" -DLAB_TEST_PANEL -Iports/soc/g32s10 -Iapps/graphics_showcase \
   -Ilibs/graphics3d/include "${chain[@]}" -o "$temp/panel"
"$temp/panel"
