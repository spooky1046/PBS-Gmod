@echo off
rem Physically Based Sound installer: runs install.ps1 next to this file.
if not exist "%~dp0install.ps1" (
  echo.
  echo  The installer's other files aren't here.
  echo  Extract the whole zip first ^(right-click it, Extract All^), then run Install.bat
  echo  from the extracted folder.
  echo.
  pause
  exit /b 1
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" %*
