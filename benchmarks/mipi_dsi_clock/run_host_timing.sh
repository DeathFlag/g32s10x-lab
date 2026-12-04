#!/bin/sh
# Run the production DSI HAL against anonymous register pages on Linux.
set -eu

test_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
sdk=$(CDPATH= cd -- "$test_dir/../../../../.." && pwd)
out=$(mktemp -d)
cleanup()
{
    rm -f -- "$out/sdk_config.h" "$out/host_timing"
    rmdir -- "$out"
}
trap cleanup EXIT

cat > "$out/sdk_config.h" <<'CONFIG'
#define CONFIG_SDK_HAL_PARAM_CHECK 1
#define CONFIG_SDK_STATE_CHECK 1
#define CONFIG_SDK_LOG_COMPILETIME_LEVEL 0
CONFIG

cd "$sdk"
"${CC:-cc}" -std=c11 -pedantic -O2 -Wall -Wextra -Werror \
    -fsanitize=undefined -fno-sanitize-recover=undefined \
    -I"$out" -Icode/include/common \
    -Icode/include/drivers/g32s10/dsi -Icode/include/drivers/g32s10/dpu \
    -Icode/include/drivers/g32s10/cpm -Icode/soc/g32s10/include \
    -Icode/middleware/fb/include \
    code/drivers/g32s10/dsi/hal_dsi.c "$test_dir/host_timing.c" \
    -o "$out/host_timing"
"$out/host_timing"
