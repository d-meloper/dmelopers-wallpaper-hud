@echo off
setlocal
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\refresh-asset-resources.ps1" %*
set "resource_exit=%ERRORLEVEL%"
if not "%resource_exit%"=="0" (
    echo.
    echo Asset resource refresh failed with exit code %resource_exit%. See the message above.
    pause
)
exit /b %resource_exit%
