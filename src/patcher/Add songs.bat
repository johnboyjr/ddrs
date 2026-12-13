@echo off
rem Add songs.bat - DDR S song patcher (our code). Makes a NEW .ipa with your songs; your .ipa is only read.
rem   1. Put your DDR S .ipa in this folder.
rem   2. Put song folders (each with a .sm or .ssc file and its music) in "Custom Songs".
rem   3. Optional: slots.txt to choose which song each one replaces (see "List slots.bat").
cd /d "%~dp0"
set PYTHONIOENCODING=utf-8
set PY=
where py >nul 2>nul && set PY=py -3
if not defined PY where python >nul 2>nul && set PY=python
if not defined PY ( echo Python was not found. Install it from python.org ^(tick "Add python.exe to PATH"^). & pause & exit /b )
%PY% -c "import PIL" 2>nul || ( echo Installing Pillow ^(for the title images^)... & %PY% -m pip install --user pillow )
if not exist "Custom Songs" ( mkdir "Custom Songs" & echo Made the "Custom Songs" folder: put your song folders in it, then run this again. & pause & exit /b )
set "IPA=%~1"
if not defined IPA for %%f in (*.ipa) do call :pick "%%f"
if not defined IPA ( echo Put your DDR S .ipa in this folder ^(or drag it onto this file^). & pause & exit /b )
set SLOTS=
if exist slots.txt set SLOTS=--slots slots.txt
echo Using %IPA%
%PY% ddrs_patch.py patch "%IPA%" "Custom Songs" %SLOTS%
echo.
pause
goto :eof

rem the first .ipa here that is not one this tool made
:pick
if defined IPA goto :eof
echo %~1| findstr /i /c:"custom songs" >nul && goto :eof
set "IPA=%~1"
goto :eof
