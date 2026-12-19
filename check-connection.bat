@echo off
setlocal
cd /d "%~dp0"
set "EXWORD_DATA_DIR=%~dp0data"

echo EX-word Windows connection check (read-only)
echo This only connects, authenticates, and lists installed apps.
echo It does NOT install, remove, or reset anything.
echo.

set "EXW_USER=user"
if exist "%EXWORD_DATA_DIR%\username.txt" set /p EXW_USER=<"%EXWORD_DATA_DIR%\username.txt"
set /p "EXW_USER=Auth user name [%EXW_USER%]: "

echo.
echo Put the EX-word into Library -^> Communication waiting mode,
echo connect the USB cable, then press any key.
pause >nul

> commands-check.txt echo connect
>>commands-check.txt echo dict auth %EXW_USER%
>>commands-check.txt echo dict list remote
>>commands-check.txt echo exit

exword.exe < commands-check.txt
echo.
echo Finished. If the installed app list appeared above,
echo the driver and authentication are working.
echo Next, put the EX-word back into waiting mode and
echo drag the HELLO folder onto transfer-app.bat.
pause
endlocal
