@echo off
setlocal
rem Prefer Windows PowerShell modules even when invoked from pwsh via cmd.exe.
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules;%PSModulePath%"
rem Run in a VS x64 Native Tools command prompt. No installation or signing.
if "%~1"=="" goto usage
if "%~2"=="" goto usage
set "D=%~f1"
set "OUT=%~f2"
set "V=10.0.26100.0"
set "SRC=%~dp0"
powershell.exe -NoProfile -NonInteractive -File "%SRC%VerifyVersion.ps1" || exit /b 1
if exist "%OUT%" (echo Choose an unused output directory. & exit /b 2)
if not exist "%D%\Include\%V%\um\iddcx\1.2\IddCx.h" goto usage
if not "%VSCMD_ARG_TGT_ARCH%"=="x64" goto usage
set "BIN=%OUT%\Display-Lab"
set "DRV=%BIN%\Driver"
mkdir "%DRV%" || exit /b 1
mkdir "%OUT%\obj" || exit /b 1
pushd "%OUT%\obj" || exit /b 1
set "FLAGS=/nologo /std:c++20 /MT /O2 /EHsc /utf-8 /DUNICODE /D_UNICODE /DNDEBUG /W4"
set "LINKFLAGS=/Brepro /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT"
rc /nologo /d MUSIC /fo music.res "%SRC%component.rc" || goto failed
rc /nologo /fo display.res "%SRC%component.rc" || goto failed
rc /nologo /d IDD /fo driver.res "%SRC%component.rc" || goto failed
cl %FLAGS% "%SRC%..\mini\main.cpp" music.res windowsapp.lib ole32.lib user32.lib shell32.lib /link %LINKFLAGS% /SUBSYSTEM:WINDOWS /OUT:"%OUT%\HubMusic.exe" || goto failed
cl %FLAGS% /DHUB_LAB_PACKAGE "%SRC%display.cpp" display.res ole32.lib user32.lib shell32.lib /link %LINKFLAGS% /SUBSYSTEM:WINDOWS /DEPENDENTLOADFLAG:0x800 /OUT:"%BIN%\HubDisplay.exe" || goto failed
cl %FLAGS% "%SRC%node.cpp" display.res /link %LINKFLAGS% /DEPENDENTLOADFLAG:0x800 /OUT:"%BIN%\HubNode.exe" || goto failed
set "C=/D_AMD64_ /DAMD64 /DUMDF_DRIVER /DUMDF_VERSION_MAJOR=2 /DUMDF_VERSION_MINOR=25 /DIDDCX_VERSION_MAJOR=1 /DIDDCX_VERSION_MINOR=2"
cl %FLAGS% /LD %C% /external:W0 /external:I"%D%\Include\wdf\umdf\2.25" /external:I"%D%\Include\%V%\um\iddcx\1.2" /external:I"%D%\Include\%V%\shared" /external:I"%D%\Include\%V%\um" "%SRC%driver.cpp" driver.res "%D%\Lib\wdf\umdf\x64\2.25\WdfDriverStubUm.lib" "%D%\Lib\%V%\um\x64\iddcx\1.2\iddcxstub.lib" ntdll.lib onecoreuap.lib d3d11.lib dxgi.lib /link %LINKFLAGS% /OUT:"%DRV%\HubIdd.dll" || goto failed
copy /b "%SRC%HubIdd.inf" "%DRV%\" >nul || goto failed
for %%f in (Setup.ps1 Device.ps1 Store.ps1 Kit.ps1 Plan.ps1 Wizard.ps1 Demo.ps1 First-Run.cmd Sign-Lab.ps1 README.md) do copy /b "%SRC%%%f" "%BIN%\" >nul || goto failed
rem Export the unmodified UTF-8 license text with LF on either checkout.
powershell.exe -NoProfile -NonInteractive -Command "$ErrorActionPreference='Stop'; $n=[IO.File]::ReadAllText((Join-Path $env:SRC '..\mini\NOTICE')); [IO.File]::WriteAllText((Join-Path $env:OUT 'NOTICE'),$n.Replace(([char]13).ToString()+[char]10,([char]10).ToString()))" || goto failed
set "API=%D%\build\%V%\universalDDIs\x64"
"%D%\bin\%V%\x64\ApiValidator.exe" "-BinaryPath:%DRV%\HubIdd.dll" "-SupportedApiXmlFiles:%API%\UniversalDDIs.xml" "-ModuleWhiteListXmlFiles:%API%\ModuleWhiteList.xml" || goto failed
echo Checking INF with InfVerif /w
"%D%\tools\%V%\x64\InfVerif.exe" /w "%DRV%\HubIdd.inf" || goto failed
echo Creating unsigned catalog with Inf2Cat
"%D%\bin\%V%\x86\Inf2Cat.exe" "/driver:%DRV%" /os:10_CO_X64,10_NI_X64,10_GE_X64 || goto failed
powershell.exe -NoProfile -NonInteractive -Command "$ErrorActionPreference='Stop'; . (Join-Path $env:BIN 'Kit.ps1'); $h=[ordered]@{}; foreach($item in $kitFiles){$h[$item]=(Get-FileHash -LiteralPath (Join-Path $env:BIN $item)).Hash}; $h|ConvertTo-Json|Set-Content -LiteralPath (Join-Path $env:BIN 'Build.json') -Encoding UTF8" || goto failed
echo Built unsigned lab package. Intermediate files are confined to obj.
popd
exit /b 0
:failed
popd
exit /b 1
:usage
echo Use an x64 developer prompt: build.cmd WDK-root new-output-directory
exit /b 2
