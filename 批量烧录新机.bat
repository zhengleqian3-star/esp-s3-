@echo off
chcp 65001 >nul
set PYTHONUTF8=1
cd /d "%~dp0"

set "PY="
for /d %%D in ("%USERPROFILE%\.espressif\python_env\idf*_env") do (
    if exist "%%D\Scripts\python.exe" set "PY=%%D\Scripts\python.exe"
)
if not defined PY (
    where python >nul 2>nul && set "PY=python"
)
if not defined PY (
    where py >nul 2>nul && set "PY=py"
)
if not defined PY (
    echo [ERROR] Python 3 not found. Please install Python 3.11+ first.
    pause
    exit /b 1
)

"%PY%" -c "import esptool, serial" >nul 2>nul
if errorlevel 1 (
    echo Installing esptool and pyserial...
    "%PY%" -m pip install esptool pyserial
    if errorlevel 1 (
        echo [ERROR] Failed to install esptool/pyserial.
        pause
        exit /b 1
    )
)

"%PY%" batch_flash.py --interactive
pause
