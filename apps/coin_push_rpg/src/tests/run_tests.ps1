# Windows host regression. Keep compiler intermediates outside the worktree.
$ErrorActionPreference = 'Stop'
$src = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$app = Split-Path $src -Parent
$temp = Join-Path $env:TEMP ('cpr_tests_' + [guid]::NewGuid())
$core = (Get-ChildItem -LiteralPath $src -Filter 'cpr_*.c').FullName
$flags = @('-std=c11','-Wall','-Wextra','-Werror','-O2',"-I$src")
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
        }
        Invoke-CprTest 'cpr_physics' @("$src\cpr_math.c","$src\cpr_pusher.c")
        Invoke-CprTest 'cpr_game' $core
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
