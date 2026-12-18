@echo off
set IDF_PATH=C:\Users\STG-DEV022\esp\esp-idf
call "%IDF_PATH%\export.bat"
set "PATH=C:\Users\STG-DEV022\.espressif\tools\xtensa-esp-elf\esp-14.2.0_20251107\xtensa-esp-elf\bin;%PATH%"
cd /d "%~dp0"
idf.py build
