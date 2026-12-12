@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem Let Windows PowerShell initialize its own module path.
set "PSModulePath="
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\run-wallpaper-hud.ps1"
set "hud_exit=%ERRORLEVEL%"
if not "%hud_exit%"=="0" (
    echo.
    echo Wallpaper HUD could not start. See the message above.
    pause
)
exit /b %hud_exit%
