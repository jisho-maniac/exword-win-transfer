@echo off
setlocal
cd /d "%~dp0"
set "EXWORD_DATA_DIR=%~dp0data"
if not exist "%EXWORD_DATA_DIR%\ja" mkdir "%EXWORD_DATA_DIR%\ja"

echo ============================================================
echo  EX-word first-time authentication setup
echo ============================================================
echo.
echo WARNING: This resets the authentication info on the EX-word.
echo ALL add-on dictionaries / apps installed on the EX-word
echo will be DELETED. Built-in dictionaries are not affected.
echo.
echo Only run this if one of these applies:
echo  - You have never installed add-on content, or
echo  - You are OK with deleting all installed add-on content.
echo.
echo Check the Library list on the EX-word before running this.
echo Official CD-ROM add-on content is for one device per disc;
echo reinstalling may require the original CD-ROM and the same
echo user name as before, so changing the user name here may make
echo it impossible to restore. Content installed by a previous
echo owner of a used device may also be unrestorable without the
echo original CD-ROM or data card. (Data-card content is used by
echo inserting the card.)
echo.
echo If you already use libexword on Linux, do NOT run this.
echo Instead copy your existing users.dat into the data folder.
echo.

set "EXW_USER=user"
set /p "EXW_USER=Choose an auth user name (letters/numbers) [%EXW_USER%]: "

echo.
set "CONFIRM="
set /p "CONFIRM=Type ERASE and press Enter to continue: "
if /i not "%CONFIRM%"=="ERASE" (
  echo Cancelled. Nothing was changed.
  pause
  exit /b 1
)

echo.
echo Put the EX-word into Library -^> Communication waiting mode,
echo connect the USB cable, then press any key.
pause >nul

> commands-setup.txt echo connect
>>commands-setup.txt echo dict reset %EXW_USER%
>>commands-setup.txt echo dict auth %EXW_USER%
>>commands-setup.txt echo dict list remote
>>commands-setup.txt echo exit

exword.exe < commands-setup.txt

> "%EXWORD_DATA_DIR%\username.txt" echo %EXW_USER%

echo.
echo Finished. If "Authentication sucessful" appeared above,
echo setup is complete. Your auth user name was saved to
echo data\username.txt and will be used by the other .bat files.
echo Keep the data folder safe: data\users.dat is your key.
pause
endlocal
