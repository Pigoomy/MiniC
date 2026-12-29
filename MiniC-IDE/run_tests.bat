@echo off
setlocal
cd /d "%~dp0"
python -X utf8 -m unittest discover -s tests -p "test_*.py" -v
exit /b %ERRORLEVEL%
