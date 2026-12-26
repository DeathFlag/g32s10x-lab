#!/usr/bin/env bash
set -euo pipefail

PROJ="/home/deathflag/g32s10x/im_sdk_playground/graphics-792/proj"
OUT="/home/deathflag/g32s10x/im_sdk_playground/npd-build"
APP_SRC="$OUT/src_app"
SDK="$OUT/sdk"
BUILD="$OUT/build"

mkdir -p "$SDK" "$SDK/app" "$BUILD"

for item in CMakeLists.txt CMakePresets.json Kconfig imde.json .clang-format code cmake tools components config main test; do
    if [[ ! -e "$SDK/$item" && -e "$PROJ/$item" ]]; then
        ln -s "$PROJ/$item" "$SDK/$item"
    fi
done

ln -sfn "$APP_SRC" "$SDK/app/neon_pinball_dungeon"

cd "$SDK"
python3 - "$SDK" "$PROJ" "$APP_SRC/g32s107_evb_npd_defconfig" <<'PY'
import os, sys
from pathlib import Path
sdk, proj, config = map(Path, sys.argv[1:4])
os.environ["srctree"] = str(sdk)
sys.path.insert(0, str(next((proj / "tools/imde/wheels").rglob("kconfiglib.py")).parent))
import kconfiglib
k = kconfiglib.Kconfig("Kconfig", warn=False)
k.load_config(str(config))
checks = {
    "BOARD_G32S107_EVB": "y",
    "MIDDLEWARE_FB": "y",
    "MIDDLEWARE_SFC_NAND": "y",
    "DEVICE_TOUCH_GT9XX": "y",
    "G32S10_V1_MEM_SIZE": "0x2000000",
    "SPL_BIN_G32S10_SPL_SFCNAND_EFUSE_792_UART0": "y",
    "FIRMWARE_PREPEND_SPL": "y",
}
for key, expected in checks.items():
    sym = k.syms.get(key)
    got = None if sym is None else sym.str_value
    if got != expected:
        raise SystemExit(f"Kconfig mismatch {key}: got {got!r}, expected {expected!r}")
k.write_config(str(sdk / ".config"))
PY

RUNNER="$PROJ/tools/python/linux/bin/python3"
IMDE="$PROJ/tools/imde/imde.py"

"$RUNNER" "$IMDE" -C "$SDK" -B "$BUILD" --no-preset \
    -D SDK_APP_DIR=app/neon_pinball_dungeon \
    -D CMAKE_BUILD_TYPE=Release \
    -D IMAGE_ACCEL_V0_SHARED_PSRAM=OFF \
    configure

"$RUNNER" "$IMDE" -C "$SDK" -B "$BUILD" --no-preset build

BIN="$BUILD/artifacts/spl_with_zero.bin"
SIZE=$(stat -c%s "$BIN")
echo "BUILT: $BIN ($SIZE bytes)"
sha256sum "$BIN"
if (( SIZE > 4194304 )); then
    echo "ERROR: image exceeds 4 MiB uboot slot ceiling ($SIZE bytes)" >&2
    exit 1
fi
