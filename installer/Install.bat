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
set code=%errorlevel%
rem 0: done; 3: install.ps1 showed why it stopped. Anything else: PowerShell itself didn't run it.
if "%code%"=="0" exit /b 0
if "%code%"=="3" exit /b 3
echo.
echo  The installer couldn't run (error %code%). Windows or an antivirus may have blocked
echo  PowerShell. Take a screenshot of this window and send it to whoever gave you PBS.
echo.
pause
exit /b %code%
