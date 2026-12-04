#!/usr/bin/env bash
set -euo pipefail
app="$(cd "$(dirname "$0")/.." && pwd)"
proj="$(cd "$app/../.." && pwd)"
out="$(realpath -m "${MTN_BUILD:-$proj/../mountain-build}")"
bash "$app/rays_v0/build.sh" "$out/v0"
sdk="$out/sdk"
mkdir -p "$sdk" "$out/build"
for item in CMakeLists.txt CMakePresets.json Kconfig imde.json .clang-format code cmake tools components config main test app; do
    if [[ ! -e "$sdk/$item" && -e "$proj/$item" ]]; then
        ln -s "$proj/$item" "$sdk/$item"
    fi
done
cd "$sdk"
python3 - "$sdk" "$proj" "$app/g32s107_evb_mountain_defconfig" "$out/v0/build/artifacts/g32s10_v0.bin" <<'PY'
import os, sys
from pathlib import Path
sdk, proj, config = map(Path, sys.argv[1:4])
os.environ["srctree"] = str(sdk)
sys.path.insert(0, str(next((proj / "tools/imde/wheels").rglob("kconfiglib.py")).parent))
import kconfiglib
k = kconfiglib.Kconfig("Kconfig", warn=False)
k.load_config(str(config))
worker = Path(sys.argv[4]).resolve(strict=True)
k.syms["G32S10_V1_BOOT_V0"].set_value(2)
k.syms["G32S10_V1_BOOT_V0_BIN_FILE"].set_value(str(worker))
k.syms["G32S10_V0_IPC"].set_value(2)
for name in ("G32S10_V1_BOOT_V0", "G32S10_V0_IPC", "MIDDLEWARE_TNPU"):
    if k.syms[name].str_value != "y":
        raise SystemExit(f"Mountain ray backend unavailable: {name}")
k.write_config(str(sdk / ".config"))
PY
runner="$proj/tools/python/linux/bin/python3"
imde="$proj/tools/imde/imde.py"
"$runner" "$imde" -C "$sdk" -B "$out/build" --no-preset -D SDK_APP_DIR=app/mountain -D SQUAD_CLOCK_PROFILE="${SQUAD_CLOCK_PROFILE:-2}" -D CMAKE_BUILD_TYPE=Release configure
"$runner" "$imde" -C "$sdk" -B "$out/build" --no-preset build
sha256sum "$out/build/artifacts/spl_with_zero.bin"
