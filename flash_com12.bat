@echo off
set PY=C:\Users\STG-DEV022\.espressif\python_env\idf5.5_py3.12_env\Scripts\python.exe
cd /d "%~dp0"
"%PY%" install_multiboot.py install --port COM12 %*
pause
