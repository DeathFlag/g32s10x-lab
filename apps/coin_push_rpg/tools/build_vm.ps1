# Windows PowerShell 5.1+. All generated SDK state belongs to cpr-build.
$ErrorActionPreference = 'Stop'
$App = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$Out = Join-Path $App 'out\board'
$VmHost = 'deathflag@127.0.0.1'
$VmPort = '2222'
$VmRoot = '/home/deathflag/g32s10x/im_sdk_playground/cpr-build'
$RemoteRoot = $VmHost + ':' + $VmRoot
$Id = [guid]::NewGuid().ToString('N')
$Tar = Join-Path $Out "$Id.tar"
$Binary = Join-Path $Out "$Id.bin"
$Manifest = Join-Path $Out "$Id.txt"
New-Item -ItemType Directory -Force -Path $Out | Out-Null

try {
    Write-Host '[1/4] Packing board sources and LF-normalized C11 engine'
    $Pack = @'
from pathlib import Path
import io, sys, tarfile
root = Path(sys.argv[1])
sys.path.insert(0, str(root / 'tools'))
from flash_com18 import source_files
files = source_files(root) + [root / 'tools' / f for f in ('build.sh','build_on_vm.sh')]
for f in ('src/cpr_scene.c', 'src/cpr_scene.h', 'main.c', 'cpr_display.c', 'cpr_nand_store.c'):
    if root / f not in files:
        raise SystemExit('Missing board source: ' + f)
with tarfile.open(sys.argv[2], 'w') as tf:
    for p in files:
        data = p.read_bytes().replace(b'\r\n', b'\n')
        info = tarfile.TarInfo(p.relative_to(root).as_posix())
        info.size = len(data)
        info.mode = 0o755 if p.suffix == '.sh' else 0o644
        tf.addfile(info, io.BytesIO(data))
'@
    & python -B -c $Pack $App $Tar
    if ($LASTEXITCODE) { throw 'Source archive failed' }
    Write-Host "[2/4] Syncing to $VmRoot"
    & ssh -p $VmPort -o BatchMode=yes $VmHost "test ! -L '$VmRoot' && mkdir -p '$VmRoot' && cd '$VmRoot' && pwd -P | grep -Fx '$VmRoot'"
    if ($LASTEXITCODE) { throw 'Unexpected VM workspace' }
    & scp -P $VmPort -o BatchMode=yes $Tar "$RemoteRoot/$Id.tar"
    if ($LASTEXITCODE) { throw 'Source upload failed' }
    Write-Host '[3/4] Configuring and building isolated RV32 Release'
    # Only rotate the generated src_app directory. Never extract into a shared SDK.
    $Remote = @"
set -eu
cd '$VmRoot'
exec 9>.build.lock
flock -n 9
test ! -L src_app
mkdir '$Id'
tar -xf '$Id.tar' -C '$Id'
rm -f '$Id.tar'
if test -e src_app; then
    test -f src_app/g32s107_evb_cpr_defconfig
    mv -T src_app '$Id.old'
fi
mv -T '$Id' src_app
if test -d '$Id.old'; then rm -r -- '$Id.old'; fi
bash src_app/tools/build_on_vm.sh
"@
    & ssh -p $VmPort -o BatchMode=yes $VmHost ($Remote.Replace("`r`n", "`n"))
    if ($LASTEXITCODE) { throw 'VM firmware build failed' }
    Write-Host '[4/4] Checking firmware size and SHA-256 after transfer'
    & scp -P $VmPort -o BatchMode=yes "$RemoteRoot/build/artifacts/cpr_manifest.txt" $Manifest
    if ($LASTEXITCODE) { throw 'Manifest download failed' }
    & scp -P $VmPort -o BatchMode=yes "$RemoteRoot/build/artifacts/spl_with_zero.bin" $Binary
    if ($LASTEXITCODE) { throw 'Image download failed' }
    $Size = (Get-Item -LiteralPath $Binary).Length
    if ($Size -le 0 -or $Size -gt 4194304) { throw "Invalid image size $Size" }
    $SHA = (Get-FileHash -LiteralPath $Binary -Algorithm SHA256).Hash.ToLowerInvariant()
    $Line = (Get-Content -LiteralPath $Manifest -Raw).Trim()
    if ($Line -cnotmatch "^([0-9a-f]{12}) $SHA$") { throw 'Downloaded image does not match VM manifest' }
    $Hash = $Matches[1]
    $Expected = & python -B (Join-Path $PSScriptRoot 'flash_com18.py') --source-identity
    if ($LASTEXITCODE -or $Expected -cne $Hash) { throw "Stale build: VM=$Hash local=$Expected" }
    Move-Item -LiteralPath $Binary -Destination (Join-Path $Out 'spl_with_zero.bin') -Force
    Move-Item -LiteralPath $Manifest -Destination (Join-Path $Out 'cpr_manifest.txt') -Force
    Write-Host "SUCCESS $Out\spl_with_zero.bin bytes=$Size hash=$Hash sha256=$SHA"
} finally {
    foreach ($File in $Tar, $Binary, $Manifest) {
        if (Test-Path -LiteralPath $File) { Remove-Item -LiteralPath $File -Force }
    }
}
