@echo off
setlocal
if not "%VSCMD_ARG_TGT_ARCH%"=="x64" exit /b 2
if "%~1"=="" exit /b 2
if exist "%~f1" exit /b 2
set "SRC=%~dp0"
set "OUT=%~f1"
call "%SRC%basic.cmd" "%OUT%\basic" || exit /b 1
pushd "%OUT%\basic\obj" || exit /b 1
rc /nologo /d MUSIC /fo music.res "%SRC%component.rc" || goto fail
cl /nologo /std:c++20 /MT /O2 /EHsc /utf-8 /DUNICODE /D_UNICODE /DNDEBUG /W4 "%SRC%..\mini\main.cpp" music.res windowsapp.lib ole32.lib user32.lib shell32.lib /link /Brepro /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT /SUBSYSTEM:WINDOWS /OUT:HubMusic.exe || goto fail
popd
python -B -X utf8 "%SRC%package.py" "%OUT%"
exit /b %errorlevel%
:fail
popd
exit /b 1
