# Host-only test runner for libs/image_accel.
# Uses a unique temporary directory under libs/image_accel/tests/host, removes
# only the exact build artifacts created by this run (no recursive/force/wildcard
# deletion), and never touches hardware or WSL.
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$accel = (Resolve-Path -LiteralPath (Join-Path $here '..\..')).Path

$cc = $null
foreach ($candidate in @('clang', 'gcc')) {
    $command = Get-Command $candidate -ErrorAction SilentlyContinue
    if ($command) {
        $cc = $command.Source
        break
    }
}
if (-not $cc) {
    [Console]::Error.WriteLine("No host C compiler found (clang or gcc).")
    exit 2
}

$tmp = Join-Path $here ('_tmp_' + [guid]::NewGuid().ToString('N'))
$created = New-Object System.Collections.Generic.List[string]
$status = 0
try {
    New-Item -ItemType Directory -Path $tmp -ErrorAction Stop | Out-Null

    $common = @(
        '-std=c11', '-Wall', '-Wextra', '-Werror', '-pedantic',
        '-I', (Join-Path $here 'stub'),
        '-I', $here,
        '-I', (Join-Path $accel 'include'),
        '-I', $accel
    )
    $ref = Join-Path $accel 'image_accel_reference.c'
    $mock = Join-Path $here 'mock_backends.c'

    foreach ($case in @(
        @{ name = 'full_v0_tnpu_aie_default'; src = 'test_image_accel.c'; defs = @('-DIMAGE_ACCEL_ENABLE_V0=1', '-DIMAGE_ACCEL_ENABLE_TNPU=1') },
        @{ name = 'full_v0_tnpu_aie_off'; src = 'test_image_accel.c'; defs = @('-DIMAGE_ACCEL_ENABLE_V0=1', '-DIMAGE_ACCEL_ENABLE_TNPU=1', '-DIMAGE_ACCEL_AIE_BLEND=0') },
        @{ name = 'unavailable_v0_tnpu'; src = 'test_unavailable.c'; defs = @() }
    )) {
        $exe = Join-Path $tmp ($case.name + '.exe')
        $created.Add($exe)
        $ccArgs = $common + $case.defs + @(
            (Join-Path $here $case.src), $mock, $ref, '-o', $exe
        )
        & $cc @ccArgs
        if ($LASTEXITCODE -ne 0) {
            Write-Host "BUILD FAIL $($case.name)"
            $status = 1
            continue
        }
        & $exe
        $rc = $LASTEXITCODE
        Write-Host "CASE $($case.name) rc=$rc"
        if ($rc -ne 0) { $status = 1 }
    }

    # Host-only 128-bit vector simulation with a counted scalar fallback.
    # image_accel_reference.c is compiled separately so only the scalar blend
    # reference is renamed and counted; production files are unchanged.
    $simExe = Join-Path $tmp 'sim_aie_vector.exe'
    $created.Add($simExe)
    $simObj = Join-Path $tmp 'sim_aie_vector.o'
    $created.Add($simObj)
    $simRefObj = Join-Path $tmp 'sim_ref.o'
    $created.Add($simRefObj)
    $simMockObj = Join-Path $tmp 'sim_mock.o'
    $created.Add($simMockObj)
    $simArgs = $common + @(
        '-I', (Join-Path $here 'sim_include'),
        '-D__riscv_xingenicaie=1', '-D__RISCV_FEATURE_AIE_BITS=128',
        '-DIMAGE_ACCEL_ENABLE_V0=1', '-DIMAGE_ACCEL_ENABLE_TNPU=1',
        '-c', (Join-Path $here 'sim_aie.c'), '-o', $simObj
    )
    & $cc @simArgs
    $simBuild = $LASTEXITCODE
    if ($simBuild -eq 0) {
        & $cc @common '-Dimage_accel_blend_cpu=image_accel_blend_cpu_reference' '-c' $ref '-o' $simRefObj
        $simBuild = $LASTEXITCODE
    }
    if ($simBuild -eq 0) {
        & $cc @common '-c' $mock '-o' $simMockObj
        $simBuild = $LASTEXITCODE
    }
    if ($simBuild -eq 0) {
        & $cc $simObj $simRefObj $simMockObj '-o' $simExe
        $simBuild = $LASTEXITCODE
    }
    if ($simBuild -ne 0) {
        Write-Host 'BUILD FAIL sim_aie_vector'
        $status = 1
    } else {
        & $simExe
        $rc = $LASTEXITCODE
        Write-Host "CASE sim_aie_vector rc=$rc"
        if ($rc -ne 0) { $status = 1 }
    }

    foreach ($combo in @(
        @{ name = 'none'; defs = @() },
        @{ name = 'none_aie_off'; defs = @('-DIMAGE_ACCEL_AIE_BLEND=0') },
        @{ name = 'v0'; defs = @('-DIMAGE_ACCEL_ENABLE_V0=1') },
        @{ name = 'tnpu'; defs = @('-DIMAGE_ACCEL_ENABLE_TNPU=1') },
        @{ name = 'v0_tnpu'; defs = @('-DIMAGE_ACCEL_ENABLE_V0=1', '-DIMAGE_ACCEL_ENABLE_TNPU=1') },
        @{ name = 'v0_tnpu_aie_off'; defs = @('-DIMAGE_ACCEL_ENABLE_V0=1', '-DIMAGE_ACCEL_ENABLE_TNPU=1', '-DIMAGE_ACCEL_AIE_BLEND=0') }
    )) {
        $obj = Join-Path $tmp ('image_accel_' + $combo.name + '.o')
        $created.Add($obj)
        $ccArgs = @(
            '-std=c11', '-Wall', '-Wextra', '-Werror', '-pedantic',
            '-I', (Join-Path $here 'stub'),
            '-I', (Join-Path $accel 'include'),
            '-I', $accel
        ) + $combo.defs + @(
            '-c', (Join-Path $accel 'image_accel.c'), '-o', $obj
        )
        & $cc @ccArgs
        if ($LASTEXITCODE -ne 0) {
            Write-Host "COMPILE FAIL $($combo.name)"
            $status = 1
        }
    }
} catch {
    Write-Host "ERROR: $($_.Exception.Message)"
    $status = 1
} finally {
    foreach ($file in $created) {
        try {
            if (Test-Path -LiteralPath $file) {
                Remove-Item -LiteralPath $file -ErrorAction Stop
            }
        } catch {
            Write-Host "CLEANUP FAIL file $file : $($_.Exception.Message)"
            $status = 1
        }
    }
    try {
        if (Test-Path -LiteralPath $tmp) {
            $remaining = @(Get-ChildItem -LiteralPath $tmp -Force -ErrorAction Stop)
            if ($remaining.Count -eq 0) {
                Remove-Item -LiteralPath $tmp -ErrorAction Stop
            } else {
                Write-Host "CLEANUP FAIL directory not empty: $tmp"
                $status = 1
            }
        }
    } catch {
        Write-Host "CLEANUP FAIL directory $tmp : $($_.Exception.Message)"
        $status = 1
    }
}
exit $status
