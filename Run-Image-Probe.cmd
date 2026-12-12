@echo off
setlocal
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\run-image-probe.ps1" %*
set "probe_exit=%ERRORLEVEL%"
if not "%probe_exit%"=="0" (
    echo.
    echo Image probe failed with exit code %probe_exit%. See the message above.
    pause
)
exit /b %probe_exit%
