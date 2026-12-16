@echo off
setlocal
if not "%VSCMD_ARG_TGT_ARCH%"=="x64" exit /b 2
if "%~1"=="" exit /b 2
if exist "%~f1" exit /b 2
set "TESTS=%~dp0"
set "HEADERS=%~dp0.."
if not "%~2"=="" set "HEADERS=%~f2"
mkdir "%~f1" || exit /b 1
pushd "%~f1" || exit /b 1
powershell.exe -NoProfile -NonInteractive -File "%TESTS%DeviceCases.ps1" -Source "%HEADERS%" || exit /b 1
powershell.exe -NoProfile -NonInteractive -File "%TESTS%Results.ps1" -Source "%HEADERS%" || exit /b 1
cl /nologo /std:c++20 /MT /O2 /EHsc /utf-8 /W4 /DUNICODE /D_UNICODE /I"%HEADERS%" "%TESTS%Connect.cpp" user32.lib /link /Brepro /out:Connect.exe && Connect.exe
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
