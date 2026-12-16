param([Parameter(Mandatory)][string]$Source,[Parameter(Mandatory)][string]$Tools,
 [Parameter(Mandatory)][string]$Target,[Parameter(Mandatory)][string]$Work)
$ErrorActionPreference='Stop'
if(Test-Path -LiteralPath $Target){throw 'Use a fresh target'}
$env:INCLUDE6=$Source
$env:OUT6=$Work
$env:DEST61=$Target
$env:VFY="$Target\Verify"
$env:TEMP=$env:TMP=$Work
$env:PSModulePath="$env:SystemRoot\System32\WindowsPowerShell\v1.0\Modules"
if(!$env:VCT6 -and $env:VSINSTALLDIR){$env:VCT6=Join-Path $env:VSINSTALLDIR 'VC\Auxiliary\Build\vcvars64.bat'}
if(!$env:VCT6){throw 'Use the x64 developer prompt or set VCT6 to vcvars64.bat'}
$env:WDK7=$Tools
Push-Location $Work
try{
    cmd.exe /d /c 'call "%VCT6%" && call "%INCLUDE6%\build.cmd" "%WDK7%" "%DEST61%"'
    if($LASTEXITCODE){throw 'Display build'}
    New-Item -Type Directory $env:VFY |Out-Null
    Copy-Item "$Source\tests\*" -Destination $env:VFY
    cmd.exe /d /c 'call "%VCT6%" && rc /nologo /fo "%DEST61%\obj\probe.res" "%INCLUDE6%\component.rc" && cl /nologo /std:c++20 /O2 /EHsc /W4 /utf-8 /MT /DUNICODE /D_UNICODE /I"%INCLUDE6%" "%VFY%\Probe.cpp" "%DEST61%\obj\probe.res" ole32.lib user32.lib /link /Brepro /out:"%VFY%\Probe.exe"'
    if($LASTEXITCODE){throw 'Probe compile'}
    foreach($file in "$Target\HubMusic.exe","$Target\Display-Lab\HubDisplay.exe","$Target\Display-Lab\HubNode.exe","$Target\Display-Lab\Driver\HubIdd.dll","$env:VFY\Probe.exe"){
        $expected=if($file -eq "$Target\HubMusic.exe"){'2.26.0.0'}else{'1.0.16.0'}
        if((Get-Item $file).VersionInfo.FileVersion -ne $expected){throw "Version mismatch $file"}
        "$file $((Get-Item $file).VersionInfo.FileVersion) $((Get-FileHash $file).Hash)"
    }
}finally{Pop-Location}
