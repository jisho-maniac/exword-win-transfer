@echo off
setlocal
cd /d "%~dp0"
set "EXWORD_DATA_DIR=%~dp0data"

if "%~1"=="" (
  echo Drag and drop an app folder ^(for example EXMEM^) onto this file.
  echo The folder name must be the 5-letter app ID.
  pause
  exit /b 1
)

set "APPID=%~nx1"
echo App ID: %APPID%
if not exist "%~1\diction.htm" (
  echo diction.htm not found in that folder. Is it an EX-word app folder?
  pause
  exit /b 1
)

if not exist "data\ja" mkdir "data\ja"
if exist "data\ja\%APPID%" rmdir /s /q "data\ja\%APPID%"
xcopy /e /i /y "%~1" "data\ja\%APPID%" >nul
if errorlevel 1 (
  echo Copy failed.
  pause
  exit /b 1
)

set "EXW_USER=user"
if exist "%EXWORD_DATA_DIR%\username.txt" set /p EXW_USER=<"%EXWORD_DATA_DIR%\username.txt"
set /p "EXW_USER=Auth user name [%EXW_USER%]: "

echo.
echo Put the EX-word into Library -^> Communication waiting mode,
echo connect the USB cable, then press any key.
pause >nul

> commands.txt echo connect
>>commands.txt echo dict auth %EXW_USER%
>>commands.txt echo dict remove %APPID%
>>commands.txt echo dict install %APPID%
>>commands.txt echo dict list remote
>>commands.txt echo exit

exword.exe < commands.txt
echo.
echo Finished. Check the messages above.
pause
endlocal
