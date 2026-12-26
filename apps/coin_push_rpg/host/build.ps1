$ErrorActionPreference = "Stop"
$src = Join-Path $PSScriptRoot "..\src"
$wasm = Join-Path $env:TEMP ("cpr_" + [guid]::NewGuid() + ".wasm")
try {
    $core = (Get-ChildItem -LiteralPath $src -Filter "cpr_*.c").FullName
    $exports = @("cpr_game_init","cpr_game_tick","cpr_game_touch","cpr_game_key",
                 "state","paint","data_ptr","encode","decode","sounds") |
        ForEach-Object { "-Wl,--export=$_" }
    $flags = @("--target=wasm32","-std=c11","-O3","-ffreestanding","-nostdlib","-fno-builtin",
               "-Wall","-Wextra","-Werror","-I$src","-I$PSScriptRoot\wasm_include",
               "-Wl,--no-entry","-Wl,--export-memory","-Wl,--strip-all",
               "-Wl,--initial-memory=2097152","-Wl,--max-memory=2097152")
    & clang @flags @exports @core "$PSScriptRoot\wasm_shim.c" -o $wasm
    if ($LASTEXITCODE) { throw "wasm32 compilation failed" }
    & node "$PSScriptRoot\make_play.mjs" $wasm
    if ($LASTEXITCODE) { throw "pack/smoke failed" }
}
finally {
    if (Test-Path -LiteralPath $wasm) { Remove-Item -LiteralPath $wasm }
}
