@echo off
rem List slots.bat - shows the 27 song slots of your DDR S .ipa (which song each slot number replaces).
cd /d "%~dp0"
set PYTHONIOENCODING=utf-8
set PY=
where py >nul 2>nul && set PY=py -3
if not defined PY set PY=python
set IPA=%~1
if "%IPA%"=="" for %%f in (*.ipa) do if not defined IPA set IPA=%%f
if "%IPA%"=="" ( echo Put your DDR S .ipa in this folder. & pause & exit /b )
%PY% ddrs_patch.py list "%IPA%"
echo.
echo To choose slots, make slots.txt with lines like:   5 = My Song Folder
pause
