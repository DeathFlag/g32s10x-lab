@echo off
setlocal
rem Prefer Windows PowerShell modules even when invoked from pwsh via cmd.exe.
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules;%PSModulePath%"
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -File "%~dp0Wizard.ps1"
if errorlevel 1 (
  echo Check package integrity and PowerShell policy. Do not bypass security settings.
  pause
  exit /b 1
)
