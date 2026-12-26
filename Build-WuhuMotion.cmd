@echo off
rem Drag your own disc image (SP2E01) onto this file. The games are built on this PC; nothing is uploaded.
setlocal
cd /d "%~dp0"
if "%~1"=="" (echo Drag your disc image onto this file, or run: Build-WuhuMotion.cmd ^<disc image^> & pause & exit /b 1)
where py >nul 2>nul && (set "PY=py -3") || (set "PY=python")
%PY% -c "import sys; sys.exit(sys.version_info < (3, 12))" || (echo Python 3.12 or newer is needed: https://www.python.org/downloads/ & pause & exit /b 1)
%PY% web\build_pc.py "%~1" "%~dp0sd-card"
if errorlevel 1 (echo. & echo The build stopped. The reason is above; starting again continues where it can. & pause & exit /b 1)
echo. & echo Done. Copy the "switch" folder from "%~dp0sd-card" to the root of your SD card.
pause
