@echo off
setlocal
if not "%VSCMD_ARG_TGT_ARCH%"=="x64" exit /b 2
if "%~1"=="" exit /b 2
if exist "%~f1" exit /b 2
set "SRC=%~dp0"
powershell.exe -NoProfile -NonInteractive -File "%SRC%VerifyVersion.ps1" || exit /b 1
mkdir "%~f1\obj" || exit /b 1
pushd "%~f1\obj" || exit /b 1
set "FLAGS=/nologo /std:c++20 /O2 /EHsc /MT /W4 /utf-8 /DUNICODE /D_UNICODE /DNDEBUG"
set "L=/link /Brepro /DYNAMICBASE /NXCOMPAT /OPT:REF /OPT:ICF /SUBSYSTEM:WINDOWS /DEPENDENTLOADFLAG:0x800"
rc /nologo /d PORTABLE /fo display.res "%SRC%component.rc" || goto failed
cl %FLAGS% /DHUB_MIRROR_ONLY "%SRC%display.cpp" display.res ole32.lib user32.lib shell32.lib %L% /out:..\HubDisplay.exe || goto failed
copy /b "%SRC%BASIC.md" "..\README.md" >nul || goto failed
copy /b "%SRC%NOTICE" "..\NOTICE" >nul || goto failed
copy /b "%SRC%VDD-modes.xml" "..\VDD-modes.xml" >nul || goto failed
rem Keep this separate, unenrolled helper out of the user distribution.
cl %FLAGS% "%SRC%installer.cpp" display.res user32.lib %L% /out:HubInstall.exe || goto failed
popd
exit /b 0
:failed
popd
exit /b 1
