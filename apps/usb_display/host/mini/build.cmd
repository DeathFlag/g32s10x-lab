@echo off
setlocal
if "%~1"=="" exit /b 2
if not exist "%~1" mkdir "%~1"
pushd "%~1" || exit /b 1
cl /nologo /std:c++20 /utf-8 /O2 /EHsc /W4 /MT /DUNICODE /D_UNICODE /DNDEBUG "%~dp0main.cpp" windowsapp.lib ole32.lib user32.lib shell32.lib /link /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF /OUT:HubMusic.exe
set result=%errorlevel%
popd
exit /b %result%
