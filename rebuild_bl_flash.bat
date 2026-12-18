@echo off
set IDF_PATH=C:\Users\STG-DEV022\esp\esp-idf
call "%IDF_PATH%\export.bat"
set "PATH=C:\Users\STG-DEV022\.espressif\tools\xtensa-esp-elf\esp-14.2.0_20251107\xtensa-esp-elf\bin;%PATH%"
cd /d "%~dp0"
idf.py bootloader
if errorlevel 1 exit /b 1
python -m esptool --chip esp32s3 --port COM12 --baud 460800 write_flash --flash_mode dio --flash_freq 40m --flash_size 16MB 0x0 build\bootloader\bootloader.bin
