@echo off
setlocal
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\Import-WhiteSur-Icons.ps1"
if errorlevel 1 (
  echo.
  echo WhiteSur icon import failed. Read the error above and try again.
) else (
  echo.
  echo WhiteSur icons imported. Restart Graphite Dock to apply them.
)
pause
endlocal
