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
spl_option="SPL_BIN_G32S10_SPL_SFCNAND_EFUSE_792_UART0"
spl_symbol=k.syms.get(spl_option)
if spl_symbol is None or spl_symbol.str_value!="y":
    raise SystemExit("SPL selection rejected: %s must be y" % spl_option)
for key,value in {
    "SPL_BIN_FILE":"code/soc/g32s10/spl/g32s10-spl-sfcnand-efuse-792-uart0.bin",
    "FIRMWARE_PREPEND_SPL":"y",
}.items():
    symbol=k.syms.get(key)
    if symbol is None or symbol.str_value!=value:
        raise SystemExit("SPL configuration mismatch: %s is %r, expected %r" % (
            key, None if symbol is None else symbol.str_value, value))
spl_source=sdk/"code/soc/g32s10/spl/g32s10-spl-sfcnand-efuse-792-uart0.bin"
if not spl_source.is_file():
    raise SystemExit("Selected SPL file not found: %s" % spl_source)
spl_bytes=spl_source.read_bytes()
if len(spl_bytes)!=32768:
    raise SystemExit("Selected SPL file size mismatch: %s has %d bytes, expected 32768" % (spl_source, len(spl_bytes)))
k.write_config(str(sdk / ".config"))
PY
runner="$proj/tools/python/linux/bin/python3"
imde="$proj/tools/imde/imde.py"
"$runner" "$imde" -C "$sdk" -B "$out/build" --no-preset -D SDK_APP_DIR=app/mountain -D SQUAD_CLOCK_PROFILE="${SQUAD_CLOCK_PROFILE:-0}" -D CMAKE_BUILD_TYPE=Release configure
"$runner" "$imde" -C "$sdk" -B "$out/build" --no-preset build
python3 - "$sdk" "$out/build/artifacts/spl_with_zero.bin" <<'PY'
import sys
from pathlib import Path
sdk=Path(sys.argv[1])
artifact=Path(sys.argv[2])
spl_source=sdk/"code/soc/g32s10/spl/g32s10-spl-sfcnand-efuse-792-uart0.bin"
if not spl_source.is_file():
    raise SystemExit("Selected SPL file not found after build: %s" % spl_source)
spl_bytes=spl_source.read_bytes()
if len(spl_bytes)!=32768:
    raise SystemExit("Selected SPL file size mismatch: %s has %d bytes, expected 32768" % (spl_source, len(spl_bytes)))
if not artifact.is_file():
    raise SystemExit("SPL artifact not found: %s" % artifact)
with artifact.open("rb") as handle:
    data=handle.read()
if len(data)<len(spl_bytes) or data[:len(spl_bytes)]!=spl_bytes:
    raise SystemExit("SPL artifact prefix mismatch: %s does not begin with the selected SPL %s" % (artifact, spl_source))
if len(data)<=len(spl_bytes):
    raise SystemExit("SPL artifact has no payload after the selected SPL: %s" % artifact)
PY
sha256sum "$out/build/artifacts/spl_with_zero.bin"
