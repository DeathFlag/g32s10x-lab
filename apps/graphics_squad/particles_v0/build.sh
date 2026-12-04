#!/usr/bin/env bash
set -euo pipefail

app="$(cd "$(dirname "$0")" && pwd)"
proj="$(cd "$app/../../.." && pwd)"
out="$(realpath -m "${1:-/tmp/g32-squad-particles-v0}")"
sdk="$out/sdk"
mkdir -p "$sdk" "$out/build"
for item in CMakeLists.txt CMakePresets.json Kconfig imde.json .clang-format code cmake tools components config main test app; do
    if [[ ! -e "$sdk/$item" && -e "$proj/$item" ]]; then
        ln -s "$proj/$item" "$sdk/$item"
    fi
done

cd "$sdk"
python3 - "$proj" <<'PY'
import os
import sys
from pathlib import Path

proj = Path(sys.argv[1])
os.environ["srctree"] = str(Path.cwd())
sys.path.insert(0, str(next((proj / "tools/imde/wheels").rglob("kconfiglib.py")).parent))
import kconfiglib

config = kconfiglib.Kconfig("Kconfig", warn=False)
config.load_config(str(proj / "app/image_accel_v0/image_accel_v0_defconfig"))
for name, expected in {
    "BUILD_CORE_V0": "y", "BUILD_CORE_V1": "n",
    "G32S10_V0_RUN_IN_SRAM_ONLY": "y", "G32S10_V0_IPC": "y",
}.items():
    if config.syms[name].str_value != expected:
        raise SystemExit(f"Unexpected V0 configuration: {name}")
config.write_config(".config")
PY
runner="$proj/tools/python/linux/bin/python3"
imde="$proj/tools/imde/imde.py"
"$runner" "$imde" -C "$sdk" -B "$out/build" --no-preset \
    -D SDK_APP_DIR=app/graphics_squad/particles_v0 -D CMAKE_BUILD_TYPE=Release configure
"$runner" "$imde" -C "$sdk" -B "$out/build" --no-preset build
sha256sum "$out/build/artifacts/g32s10_v0.bin"
