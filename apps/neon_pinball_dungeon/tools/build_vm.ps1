# Sync Neon Pinball Dungeon sources to Linux VM and cross-compile isolated G32S107 firmware.
$ErrorActionPreference = "Stop"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$BoardDir = $PSScriptRoot
$OutDir = Join-Path $RepoRoot "out\board"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$VmHost = "deathflag@127.0.0.1"
$VmPort = "2222"
$VmRoot = "/home/deathflag/g32s10x/im_sdk_playground/npd-build"

Write-Host "[1/4] Preparing isolated VM workspace ($VmRoot)..."
ssh -p $VmPort -o BatchMode=yes $VmHost "mkdir -p $VmRoot/src_app/engine"
if ($LASTEXITCODE -ne 0) { throw "VM mkdir failed" }

Write-Host "[2/4] Syncing pure C11 engine + board port files..."
$TarTmp = Join-Path $OutDir "_sync_stage.tar"
if (Test-Path $TarTmp) { Remove-Item $TarTmp -Force }

# Package src/*.c, src/*.h -> engine/ and board/g32s107/*.{c,h,txt,sh,*defconfig} -> ./
python -c @"
import tarfile, pathlib
repo = pathlib.Path(r'$RepoRoot')
out = pathlib.Path(r'$TarTmp')
with tarfile.open(out, 'w') as tf:
    for p in sorted((repo / 'src').glob('*.[ch]')):
        tf.add(p, arcname='engine/' + p.name)
    board = repo / 'board' / 'g32s107'
    for name in ['CMakeLists.txt', 'g32s107_evb_npd_defconfig', 'npd_display.h', 'npd_display.c', 'npd_nand_store.h', 'npd_nand_store.c', 'main.c', 'build_on_vm.sh']:
        p = board / name
        data = p.read_bytes().replace(b'\r\n', b'\n')
        ti = tarfile.TarInfo(name=name)
        ti.size = len(data)
        ti.mode = 0o755 if name.endswith('.sh') else 0o644
        import io
        tf.addfile(ti, io.BytesIO(data))
"@
if ($LASTEXITCODE -ne 0) { throw "Tar stage failed" }

scp -P $VmPort -o BatchMode=yes $TarTmp "${VmHost}:${VmRoot}/_sync_stage.tar"
if ($LASTEXITCODE -ne 0) { throw "SCP stage tar failed" }
Remove-Item $TarTmp -Force

ssh -p $VmPort -o BatchMode=yes $VmHost "rm -rf $VmRoot/src_app && mkdir -p $VmRoot/src_app && tar -xf $VmRoot/_sync_stage.tar -C $VmRoot/src_app && rm -f $VmRoot/_sync_stage.tar && chmod +x $VmRoot/src_app/build_on_vm.sh"
if ($LASTEXITCODE -ne 0) { throw "VM unpack failed" }

Write-Host "[3/4] Running isolated RV32 Release build on VM..."
ssh -p $VmPort -o BatchMode=yes $VmHost "bash $VmRoot/src_app/build_on_vm.sh"
if ($LASTEXITCODE -ne 0) { throw "VM RV32 build failed" }

Write-Host "[4/4] Downloading spl_with_zero.bin..."
$LocalBin = Join-Path $OutDir "spl_with_zero.bin"
scp -P $VmPort -o BatchMode=yes "${VmHost}:${VmRoot}/build/artifacts/spl_with_zero.bin" $LocalBin
if ($LASTEXITCODE -ne 0) { throw "SCP artifact download failed" }

$Size = (Get-Item $LocalBin).Length
$Hash = (Get-FileHash $LocalBin -Algorithm SHA256).Hash.ToLowerInvariant()
Write-Host ("SUCCESS: {0} ({1:N0} bytes / {2:N2} MiB, sha256={3})" -f $LocalBin, $Size, ($Size / 1MB), $Hash.Substring(0, 16))
