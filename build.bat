@echo off
set IDF_PATH=C:\Users\STG-DEV022\esp\esp-idf
call "%IDF_PATH%\export.bat"
set "PATH=C:\Users\STG-DEV022\.espressif\tools\xtensa-esp-elf\esp-14.2.0_20251107\xtensa-esp-elf\bin;%PATH%"
cd /d "%~dp0"
if exist build rmdir /s /q build
idf.py set-target esp32s3
if errorlevel 1 exit /b 1
idf.py build
