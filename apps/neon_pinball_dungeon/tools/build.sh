#!/usr/bin/env bash
set -euo pipefail
app="$(cd "$(dirname "$0")/.." && pwd)"
proj="$(cd "$app/../.." && pwd)"
out="${NPD_BUILD:-$proj/../npd-build}"
sdk="$out/sdk"
mkdir -p "$sdk" "$out/build"
for item in CMakeLists.txt CMakePresets.json Kconfig imde.json .clang-format code cmake tools components config main test app; do
    if [[ ! -e "$sdk/$item" && -e "$proj/$item" ]]; then
        ln -s "$proj/$item" "$sdk/$item"
    fi
done
cd "$sdk"
python3 - "$sdk" "$proj" "$app/g32s107_evb_npd_defconfig" <<'PY'
import os, sys
from pathlib import Path
sdk, proj, config = map(Path, sys.argv[1:4])
os.environ["srctree"] = str(sdk)
sys.path.insert(0, str(next((proj / "tools/imde/wheels").rglob("kconfiglib.py")).parent))
import kconfiglib
k = kconfiglib.Kconfig("Kconfig", warn=False)
k.load_config(str(config))
for key, expected in {
    "BOARD_G32S107_EVB": "y",
    "MIDDLEWARE_FB": "y",
    "MIDDLEWARE_SFC_NAND": "y",
    "DEVICE_TOUCH_GT9XX": "y",
    "G32S10_V1_MEM_SIZE": "0x2000000",
    "SPL_BIN_G32S10_SPL_SFCNAND_EFUSE_792_UART0": "y",
}.items():
    got = None if key not in k.syms else k.syms[key].str_value
    if got != expected:
        raise SystemExit(f"Kconfig mismatch {key}: got {got!r}, expected {expected!r}")
k.write_config(str(sdk / ".config"))
PY
runner="$proj/tools/python/linux/bin/python3"
imde="$proj/tools/imde/imde.py"
"$runner" "$imde" -C "$sdk" -B "$out/build" --no-preset \
    -D SDK_APP_DIR=app/neon_pinball_dungeon \
    -D CMAKE_BUILD_TYPE=Release \
    -D IMAGE_ACCEL_V0_SHARED_PSRAM=OFF configure
"$runner" "$imde" -C "$sdk" -B "$out/build" --no-preset build
sha256sum "$out/build/artifacts/spl_with_zero.bin"
