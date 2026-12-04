#!/usr/bin/env bash
set -euo pipefail

app="$(cd "$(dirname "$0")" && pwd)"
proj="$(cd "$app/../.." && pwd)"
out="$(realpath -m "${1:-$proj/../image-accel-v0-build}")"
sdk="$out/sdk"
shared_psram="${IMAGE_ACCEL_V0_SHARED_PSRAM:-OFF}"
case "$shared_psram" in
    ON|OFF) ;;
    *) echo "IMAGE_ACCEL_V0_SHARED_PSRAM must be ON or OFF" >&2; exit 1 ;;
esac
mkdir -p "$sdk" "$out/build"
for item in CMakeLists.txt CMakePresets.json Kconfig imde.json .clang-format code cmake tools components config main test app; do
    if [[ ! -e "$sdk/$item" && -e "$proj/$item" ]]; then
        ln -s "$proj/$item" "$sdk/$item"
    fi
done

cd "$sdk"
python3 - "$proj" "$app/image_accel_v0_defconfig" "$shared_psram" <<'PY'
import os
import sys
from pathlib import Path

proj, config = map(Path, sys.argv[1:3])
os.environ["srctree"] = str(Path.cwd())
sys.path.insert(0, str(next((proj / "tools/imde/wheels").rglob("kconfiglib.py")).parent))
import kconfiglib

kconfig = kconfiglib.Kconfig("Kconfig", warn=False)
kconfig.load_config(str(config))
if sys.argv[3] == "ON":
    # The worker dispatches IPC on a separate IRQ stack.
    kconfig.syms["G32S10_V0_STACK_SIZE"].set_value("4096")
required = {
    "BUILD_CORE_V0": "y",
    "BUILD_CORE_V1": "n",
    "G32S10_V0_RUN_IN_SRAM_ONLY": "y",
    "G32S10_V0_IPC": "y",
    "OS_BACKEND_BAREMETAL": "y",
}
for name, expected in required.items():
    actual = kconfig.syms[name].str_value
    if actual != expected:
        raise SystemExit(f"{name} must be {expected}, got {actual}")
kconfig.write_config(".config")
PY
runner="$proj/tools/python/linux/bin/python3"
imde="$proj/tools/imde/imde.py"
"$runner" "$imde" -C "$sdk" -B "$out/build" --no-preset -D SDK_APP_DIR=app/image_accel_v0 -D CMAKE_BUILD_TYPE=Release \
    -D IMAGE_ACCEL_V0_SHARED_PSRAM="$shared_psram" configure
"$runner" "$imde" -C "$sdk" -B "$out/build" --no-preset build
sha256sum "$out/build/artifacts/g32s10_v0.bin"
