@echo off
cd /d "%~dp0"
set "EXWORD_DATA_DIR=%~dp0data"
echo Commands: connect / dict auth YOUR-USER-NAME / dict list remote / help / exit
exword.exe
pause
