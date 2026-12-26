#!/usr/bin/env bash
set -euo pipefail
export PYTHONDONTWRITEBYTECODE=1

APP_SRC="$(cd "$(dirname "$0")/.." && pwd -L)"
PROJ="$(cd "${CPR_PROJ:-$(dirname "$(dirname "$APP_SRC")")}" && pwd -P)"
OUT="${CPR_BUILD:-$PROJ/../cpr-build}"
[[ -f "$PROJ/Kconfig" && -x "$PROJ/tools/python/linux/bin/python3" ]] ||
    { echo "Missing SDK project: $PROJ" >&2; exit 1; }
[[ ! -L "$OUT" ]] || exit 1
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd -P)"
SDK="$OUT/sdk"
BUILD="$OUT/build"
[[ "$OUT" != "$PROJ" && "$SDK" != "$PROJ" ]] || exit 1
for dir in "$SDK" "$SDK/app" "$BUILD" "$BUILD/artifacts"; do
    [[ ! -L "$dir" ]] || { echo "Unsafe build directory: $dir" >&2; exit 1; }
    mkdir -p "$dir"
done
for item in CMakeLists.txt CMakePresets.json Kconfig imde.json .clang-format code cmake tools components config main test; do
    if [[ -e "$PROJ/$item" ]]; then
        ln -sfnT "$PROJ/$item" "$SDK/$item"
    fi
done
ln -sfnT "$APP_SRC" "$SDK/app/coin_push_rpg"

cd "$SDK"
python3 - "$SDK" "$PROJ" "$APP_SRC/g32s107_evb_cpr_defconfig" <<'PY'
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
    "DRIVER_DPU": "y",
    "DRIVER_DSI": "y",
    "DEVICE_LCD_TFT050_V30A05T": "y",
    "MIDDLEWARE_SHELL": "y",
    "ENABLE_AIE": "y",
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
# Do not follow a stale hardlink/symlink to a shared configuration.
tmp = sdk / ".config.cpr"
if tmp.is_symlink() or tmp.exists():
    raise SystemExit("Unexpected temporary config: " + str(tmp))
k.write_config(str(tmp))
os.replace(tmp, sdk / ".config")
PY

RUNNER="$PROJ/tools/python/linux/bin/python3"
IMDE="$PROJ/tools/imde/imde.py"

"$RUNNER" "$IMDE" -C "$SDK" -B "$BUILD" --no-preset \
    -D SDK_APP_DIR=app/coin_push_rpg \
    -D CMAKE_BUILD_TYPE=Release \
    -D IMAGE_ACCEL_V0_SHARED_PSRAM=OFF \
    configure

"$RUNNER" "$IMDE" -C "$SDK" -B "$BUILD" --no-preset build

BIN="$BUILD/artifacts/spl_with_zero.bin"
SIZE=$(stat -c%s "$BIN")
if (( SIZE <= 0 || SIZE > 4194304 )); then
    echo "Invalid uboot image size: $SIZE" >&2
    exit 1
fi
IDENTITY="$(cat "$BUILD/cpr_identity.txt")"
[[ "$IDENTITY" =~ ^[0-9a-f]{12}$ ]] || exit 1
SHA="$(sha256sum "$BIN" | cut -d' ' -f1)"
echo "$IDENTITY $SHA" > "$BUILD/artifacts/cpr_manifest.txt"
echo "CPR built $BIN ($SIZE bytes) hash=$IDENTITY sha256=$SHA"
