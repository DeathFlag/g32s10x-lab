# Windows host regression. Keep compiler intermediates outside the worktree.
$ErrorActionPreference = 'Stop'
$src = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$app = Split-Path $src -Parent
$temp = Join-Path $env:TEMP ('cpr_tests_' + [guid]::NewGuid())
$core = (Get-ChildItem -LiteralPath $src -Filter 'cpr_*.c').FullName
$g3 = (Resolve-Path "$app\..\..\libs\graphics3d").Path
$flags = @("-I$g3\include",'-std=c11','-Wall','-Wextra','-Werror','-O2','-DCPR_TIMED_HOST=1',"-I$src")
function Assert-CleanProject {
    $junk = Get-ChildItem -LiteralPath $app -Recurse -Force |
        Where-Object { $_.Name -match '\.(exe|obj|o|tmp|pyc|wasm|rgb565|rgb|log|bak|pdb|ilk)$|^(__pycache__|\.tmp_build)$' }
    if ($junk) { throw "Build artifacts: $($junk.FullName -join ', ')" }
}
function Invoke-CprTest([string]$Name,[string[]]$Sources) {
    $bin = Join-Path $temp ($Name + '.exe')
    & clang @flags "$PSScriptRoot\test_$Name.c" @Sources -o $bin
    if ($LASTEXITCODE) { throw "Compilation failed for $Name" }
    & $bin
    if ($LASTEXITCODE) { throw "Regression failed for $Name" }
}
function Get-CprGalleryHashes {
    & clang @flags "$app\tools\showcase_driver.c" @core -o "$temp\board_gallery.exe"
    if ($LASTEXITCODE) { throw 'Board gallery compilation failed' }
    & "$temp\board_gallery.exe" | Out-Null
    if ($LASTEXITCODE) { throw 'Board gallery render failed' }
    $frames = Get-ChildItem -File | Where-Object Name -Match '^\d\d_\w+$' | Sort-Object Name
    if ($frames.Count -ne 30) { throw 'Incomplete board gallery' }
    foreach ($frame in $frames) { (Get-FileHash -LiteralPath $frame.FullName).Hash }
}
Assert-CleanProject
$forbidden = @(
    '#\s*include\s*[<"]\s*(stdio|stdlib|math|complex)\.h',
    '\b(malloc|calloc|realloc|free|aligned_alloc|printf|sprintf|snprintf|fopen|puts|rand)\s*\(',
    '\b(a?(sin|cos|tan)h?|atan2|sqrt|cbrt|fabs|log(2|10|1p)?|ldexp|exp(2|m1)?|pow|fmod|hypot|ceil|floor|fmin|fmax|round|trunc|copysign|remainder|modf|frexp|fma|erf|erfc|tgamma|lgamma)[fl]?\s*\('
)
$files = Get-ChildItem -LiteralPath $src -File | Where-Object { $_.Name -match '^cpr_.*\.[ch]$' }
foreach ($file in $files) {
    $code = Get-Content -LiteralPath $file.FullName -Raw -Encoding UTF8
    foreach ($pattern in $forbidden) {
        if ($code -cmatch $pattern) { throw "Forbidden code in $($file.Name): $($Matches[0])" }
    }
}
Write-Host "[PASS] embedded hygiene: $($files.Count) core files"
& python "$app\tools\gen_font.py" --check
if ($LASTEXITCODE) { throw 'Regenerate the UI font' }
$cmake = Get-Content -LiteralPath (Join-Path $app '..\..\CMakeLists.txt') -Raw
$list = [regex]::Match($cmake, 'add_lab_test\(cpr_game\s+([^)]*)\)').Groups[1].Value
$cmakeSources = [regex]::Matches($list, '\$\{cpr\}/(cpr_\w+\.c)') | ForEach-Object { $_.Groups[1].Value }
if (Compare-Object ($core | ForEach-Object { Split-Path $_ -Leaf }) $cmakeSources) {
    throw 'cpr_game source list differs from src'
}
Write-Host "[PASS] CMake matches all $($core.Count) core sources"
if (!$list.Contains('libs/graphics3d/graphics3d.c') -or !$cmake.Contains('target_include_directories(cpr_game PRIVATE ${cpr} libs/graphics3d/include)')) { throw 'Missing shared 3D renderer' }
$core += "$g3\graphics3d.c"
try {
    New-Item -ItemType Directory -Path $temp | Out-Null
    Push-Location -LiteralPath $temp
    try {
        foreach ($target in 'x86_64-linux-gnu','riscv32-unknown-elf') {
            $arch = @("--target=$target")
            if ($target -like 'riscv*') { $arch += @('-march=rv32imafc','-mabi=ilp32f') }
            & clang @flags @arch -ffreestanding -fno-builtin -c @core
            if ($LASTEXITCODE) { throw "Freestanding compilation failed on $target" }
            Write-Host "[PASS] freestanding objects: $target"
            $objects = (Get-ChildItem -Filter '*.o').FullName
            $total = (& llvm-size --totals @objects | Select-Object -Last 1).Trim() -split '\s+'
            if ($LASTEXITCODE -or $total[-1] -ne '(TOTALS)') { throw 'Object size check failed' }
            $rom = [int]$total[0] + [int]$total[1]
            Write-Host "  $target object totals: text+data=$rom bytes, bss=$($total[2]) bytes (before linking)"
            $imports = & llvm-nm --undefined-only @objects
            if ($LASTEXITCODE -or ($imports -match '\bU (malloc|calloc|realloc|free|printf|sqrtf?|sinf?|cosf?|powf?)$')) {
                throw 'Forbidden runtime dependency'
            }
        }
        Invoke-CprTest 'cpr_physics' @("$src\cpr_math.c","$src\cpr_pusher.c")
        Invoke-CprTest 'cpr_game' $core
        # Full redraw, unpadded host stride, scalar depth and small die atlas.
        $fullGallery = Get-CprGalleryHashes
        # Supply only the missing SDK declarations in a disposable include tree.
        # Compile against the actual graphics565 headers and exercise the AIE path.
        New-Item -ItemType Directory -Path os | Out-Null
        foreach ($header in 'fb','board_sfc','im_error','im_log','im_sfc_device','im_sfc_nand',
                 'os/os','board_lcd','board_pins','board_touch','fb_dpu','im_input','im_time',
                 'im_touch','lcd_tft050_v30a05t','im_shell') {
            Set-Content -LiteralPath "$header.h" -Encoding Ascii -Value '#include "board_mock.h"'
        }
        $libs = (Resolve-Path "$app\..\..\libs").Path
        $flags += @("-I$temp","-I$PSScriptRoot","-I$libs\graphics\include","-I$libs\..\ports\soc\g32s10\evb",
                    "-I$libs\image_accel\tests\host","-I$libs\image_accel\tests\host\sim_include",
                    '-DCPR_TARGET_LCD_HZ=60U','-DCPR_BOARD_G32S107=1','-O3')
        Invoke-CprTest 'cpr_board' $core
        $scalar = (Get-FileHash -LiteralPath frames.txt -Algorithm SHA256).Hash
        $scalarGallery = Get-CprGalleryHashes
        if (($fullGallery -join ',') -cne ($scalarGallery -join ',')) {
            throw 'Cached board gallery differs from full host redraw'
        }
        $flags += @('-D__riscv_xingenicaie=1','-D__RISCV_FEATURE_AIE_BITS=128')
        Invoke-CprTest 'cpr_board' $core
        if ((Get-FileHash -LiteralPath frames.txt -Algorithm SHA256).Hash -ne $scalar) {
            throw 'AIE and scalar captures differ'
        }
        Write-Host '[PASS] scalar and simulated AIE captures match byte for byte'
        if (($scalarGallery -join ',') -cne ((Get-CprGalleryHashes) -join ',')) {
            throw 'Scalar and AIE gallery pixels differ'
        }
        & python -B "$PSScriptRoot\test_board_tools.py" frames.txt
        if ($LASTEXITCODE) { throw 'Board tooling regression failed' }
        Write-Host '[PASS] 30 board AIE frames match 854x480 RGB565 reference pixels'

        # Compile the board units separately for RV32. The SDK is simulated.
        @'
#include <stddef.h>
void *memset(void *, int, size_t);
void *memcpy(void *, const void *, size_t);
int memcmp(const void *, const void *, size_t);
int strcmp(const char *, const char *);
char *strchr(const char *, int);
'@ | Set-Content -LiteralPath string.h -Encoding Ascii
        @'
#include <stddef.h>
void qsort(void *, size_t, size_t, int (*)(const void *, const void *));
'@ | Set-Content -LiteralPath stdlib.h -Encoding Ascii
        & clang @flags @arch -ffreestanding -fno-builtin -c "$app\main.c" "$app\cpr_display.c" "$app\cpr_nand_store.c" @core
        if ($LASTEXITCODE) { throw 'RV32 board compilation with mock SDK failed' }
        Write-Host '[PASS] RV32 board objects with mock SDK and graphics565 headers'
        $objects = (Get-ChildItem -Filter '*.o').FullName
        $sizes = (& llvm-size --totals @objects | Select-Object -Last 1).Trim() -split '\s+'
        if ($LASTEXITCODE -or $sizes[-1] -ne '(TOTALS)') { throw 'RV32 board object size check failed' }
        # Static terrain and the die atlas are already in BSS. Also reserve
        # the configured heap and three physical RGB565 swapchain surfaces.
        $config = Get-Content -LiteralPath "$app/g32s107_evb_cpr_defconfig" -Raw
        if ($config -notmatch 'CONFIG_G32S10_V1_MEM_SIZE=0x2000000\b' -or
            $config -notmatch 'CONFIG_OS_FREERTOS_TOTAL_HEAP_SIZE=(\d+)') { throw 'APS256 config missing' }
        $heap = [long]$Matches[1]
        $used = [long]$sizes[0] + [long]$sizes[1] + [long]$sizes[2] + $heap + 3 * 480 * 854 * 2
        if ($used -ge 32MB) { throw "APS256 overflow ($used bytes)" }
        Write-Host "[PASS] RV32 text=$($sizes[0]) data=$($sizes[1]) bss=$($sizes[2]) with heap and display pages=$used/33554432 bytes (before SDK link)"
    } finally { Pop-Location }
} finally {
    if (Test-Path -LiteralPath $temp) {
        $resolved = (Resolve-Path -LiteralPath $temp).Path
        if ((Split-Path $resolved -Parent) -ne (Resolve-Path $env:TEMP).Path -or
            (Split-Path $resolved -Leaf) -notmatch '^cpr_tests_[0-9a-f-]{36}$') { throw 'Unexpected cleanup path' }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
Assert-CleanProject
Write-Host '[PASS] no temporary output in project'
Write-Host 'ALL TESTS PASSED'
