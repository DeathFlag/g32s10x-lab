# Neon Pinball Dungeon — automated regression suite.
# Builds both test binaries into $env:TEMP, runs them, cleans up everything.
# Usage: powershell -ExecutionPolicy Bypass -File src\tests\run_tests.ps1
$ErrorActionPreference = "Stop"
$root = Resolve-Path (Join-Path $PSScriptRoot "..\..")
$src = Join-Path $root "src"
$tests = Join-Path $root "src\tests"
$tmp = Join-Path $env:TEMP ("npd_tests_" + [guid]::NewGuid().ToString("N").Substring(0, 10))

$coreSrc = @(
    "src\npd_math.c",
    "src\npd_sim.c",
    "src\npd_render.c",
    "src\npd_scene_table.c",
    "src\npd_scene_actors.c",
    "src\npd_scene_fx.c",
    "src\npd_text.c",
    "src\npd_ui.c",
    "src\npd_ui_pages.c",
    "src\npd_game.c",
    "src\npd_font.c",
    "src\npd_table_art.c"
) | ForEach-Object { Join-Path $root $_ }

$forbidden = @("npd_sim.c", "npd_game.c", "npd_render.c", "npd_ui.c", "npd_font.c", "npd_table_art.c", "npd_math.c", "npd_render.h", "npd_ui.h")
$forbidden = ($forbidden + (Get-ChildItem -LiteralPath $src -Filter 'npd_*.c').Name) | Sort-Object -Unique
$badIncludes = 0

function Fail([string]$msg) {
    Write-Host "[FAIL] $msg" -ForegroundColor Red
    exit 1
}

try {
    New-Item -ItemType Directory -Force -Path $tmp | Out-Null

    # ---- 1. static hygiene: embedded iron rules ----
    Write-Host "=== [static] embedded C11 hygiene ==="
    foreach ($f in $forbidden) {
        $p = Join-Path $src $f
        if (-not (Test-Path -LiteralPath $p)) { Fail "missing source $f" }
        $text = Get-Content -LiteralPath $p -Raw
        foreach ($pat in @('#\s*include\s*<\s*stdio\.h', '#\s*include\s*<\s*math\.h', '#\s*include\s*<\s*stdlib\.h', '\bmalloc\s*\(', '\bfree\s*\(', '\bcalloc\s*\(', '\brealloc\s*\(', '\bprintf\s*\(', '\bfopen\s*\(', '(?<!builtin_)sinf\s*\(', '(?<!builtin_)cosf\s*\(', '(?<!builtin_)sqrtf\s*\(')) {
            if ($text -match $pat) {
                Write-Host "  [FAIL] $f matches forbidden pattern: $pat" -ForegroundColor Red
                $badIncludes++
            }
        }
    }
    if ($badIncludes -gt 0) { Fail "embedded hygiene violations: $badIncludes" }
    Write-Host "  [PASS] src/npd_*.c: no malloc/free, no stdio.h, no math.h, no stdlib.h, no libm calls"

    # workspace must not contain build junk
    $junk = Get-ChildItem -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -notmatch '\\\.git\\' -and ($_.Name -match '\.(exe|obj|o|tmp|rgb|rgb565|log|bak|pyc)$' -or $_.Name -eq '.tmp_build') }
    if ($junk) { Fail ("repo contains temp artifacts: " + (($junk | ForEach-Object { $_.FullName }) -join ', ')) }
    Write-Host "  [PASS] workspace free of .exe/.obj/.o/.tmp/.rgb/.tmp_build artifacts"

    # ---- 2. build & run physics tests ----
    Write-Host "=== [build] test_npd_physics ==="
    $physExe = Join-Path $tmp "test_npd_physics.exe"
    $physArgs = @("-std=c11", "-O2", "-Wall", "-Wextra", "-Wno-unused-function", "-I$src",
                  (Join-Path $tests "test_npd_physics.c"), (Join-Path $src "npd_sim.c"), (Join-Path $src "npd_math.c"),
                  "-o", $physExe)
    & clang @physArgs
    if ($LASTEXITCODE -ne 0) { Fail "clang failed for test_npd_physics" }
    & $physExe
    $physExit = $LASTEXITCODE
    if ($physExit -ne 0) { Fail "test_npd_physics reported failures (exit $physExit)" }

    # ---- 3. build & run full game tests ----
    Write-Host "=== [build] test_npd_game ==="
    $gameExe = Join-Path $tmp "test_npd_game.exe"
    $gameArgs = @("-std=c11", "-O2", "-Wall", "-Wextra", "-Wno-unused-function", "-I$src",
                  (Join-Path $tests "test_npd_game.c")) + $coreSrc + @("-o", $gameExe)
    & clang @gameArgs
    if ($LASTEXITCODE -ne 0) { Fail "clang failed for test_npd_game" }
    & $gameExe
    $gameExit = $LASTEXITCODE
    if ($gameExit -ne 0) { Fail "test_npd_game reported failures (exit $gameExit)" }

    # ---- 4. font generator presence ----
    if (Test-Path -LiteralPath (Join-Path $root "tools\gen_font.py")) {
        Write-Host "=== [font] scan coverage verified at build time by tools/gen_font.py (re-run it after UI text edits) ==="
    }

    Write-Host "=== ALL TESTS PASSED ===" -ForegroundColor Green
    exit 0
}
finally {
    if (Test-Path -LiteralPath $tmp) {
        [System.IO.Directory]::Delete($tmp, $true)
    }
}
