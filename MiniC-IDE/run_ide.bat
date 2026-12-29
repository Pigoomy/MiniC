@echo off
setlocal
cd /d "%~dp0"
rem Use pythonw.exe so the desktop IDE does not leave a console window behind.
start "" pythonw.exe "%~dp0run_ide.py" %*
