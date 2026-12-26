# Neon Pinball Dungeon — freestanding wasm32 build + single-file play.html packer.
# Usage: powershell -ExecutionPolicy Bypass -File out\host\build.ps1
# All compiler intermediates stay in memory or $env:TEMP (none written to repo).
param(
    [switch]$CheckOnly,
    [switch]$SkipPack
)
$ErrorActionPreference = "Stop"
$root = Resolve-Path (Join-Path $PSScriptRoot "..\..")
$hostDir = Join-Path $root "out\host"
$srcDir = Join-Path $root "src"
$outWasm = Join-Path $hostDir "npd.wasm"

$sources = @(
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
    "src\npd_table_art.c",
    "out\host\wasm_shim.c"
) | ForEach-Object { Join-Path $root $_ }

foreach ($s in $sources) {
    if (-not (Test-Path -LiteralPath $s)) { throw "missing source: $s" }
}

$clangArgs = @(
    "--target=wasm32",
    "-std=c11",
    "-O2",
    "-nostdlib",
    "-ffreestanding",
    "-fno-builtin-memset",
    "-fno-builtin-memcpy",
    "-fno-builtin-memmove",
    "-fno-builtin-memcmp",
    "-fno-builtin-memchr",
    "-fno-builtin-strlen",
    "-fno-builtin-strcmp",
    "-fno-builtin-strncmp",
    "-fno-builtin-strcpy",
    "-fno-builtin-strncpy",
    "-Wall",
    "-Wextra",
    "-Wno-unused-function",
    "-I$(Join-Path $hostDir 'wasm_include')",
    "-I$srcDir",
    "-Wl,--no-entry",
    "-Wl,--export-memory",
    "-Wl,--initial-memory=12582912",
    "-Wl,--max-memory=16777216",
    "-Wl,-z,stack-size=262144",
    "-Wl,--strip-debug",
    "-Wl,--gc-sections",
    "-Wl,--export=npd_wasm_init",
    "-Wl,--export=npd_wasm_tick",
    "-Wl,--export=npd_wasm_advance",
    "-Wl,--export=npd_wasm_touch",
    "-Wl,--export=npd_wasm_key",
    "-Wl,--export=npd_wasm_hover",
    "-Wl,--export=npd_wasm_set_demo",
    "-Wl,--export=npd_wasm_start",
    "-Wl,--export=npd_wasm_restart",
    "-Wl,--export=npd_wasm_to_title",
    "-Wl,--export=npd_wasm_pause",
    "-Wl,--export=npd_wasm_select_card",
    "-Wl,--export=npd_wasm_continue_loop",
    "-Wl,--export=npd_wasm_render",
    "-Wl,--export=npd_wasm_fb_ptr",
    "-Wl,--export=npd_wasm_width",
    "-Wl,--export=npd_wasm_height",
    "-Wl,--export=npd_wasm_status",
    "-Wl,--export=npd_wasm_status_field",
    "-Wl,--export=npd_wasm_fb_hash",
    "-Wl,--export=npd_wasm_nonzero_pixels",
    "-Wl,--export=npd_wasm_alloc"
)
$clangArgs += $sources
$clangArgs += @("-o", $outWasm)

Write-Host "[build] clang --target=wasm32 ... ($($sources.Count) sources)"
& clang @clangArgs
if ($LASTEXITCODE -ne 0) { throw "wasm clang failed with exit code $LASTEXITCODE" }
if (-not (Test-Path -LiteralPath $outWasm)) { throw "npd.wasm was not produced" }
$size = (Get-Item -LiteralPath $outWasm).Length
Write-Host "[build] wrote out\host\npd.wasm ($size bytes)"

$nodeArgs = @((Join-Path $hostDir "make_play.mjs"))
if ($CheckOnly) { $nodeArgs += "--check" }
& node @nodeArgs
if ($LASTEXITCODE -ne 0) { throw "make_play.mjs failed with exit code $LASTEXITCODE" }
if (-not $CheckOnly -and -not $SkipPack) {
    $play = Join-Path $hostDir "play.html"
    if (-not (Test-Path -LiteralPath $play)) { throw "play.html was not produced" }
    Write-Host "[build] play.html ($((Get-Item -LiteralPath $play).Length) bytes) ready — double-click to play offline"
}
Write-Host "[build] OK"
