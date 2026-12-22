@echo off
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Double-click to install Othervisor on the PS5 and on the Quest.
setlocal
cd /d "%~dp0"
if not exist installer\ui.py (
  echo Unzip the whole file to a folder first, then double-click Install-Windows.bat in that folder.
  goto :end
)
call :paths
where uv >nul 2>nul || call :need astral-sh.uv "uv, which runs the installer" || goto :end
where adb >nul 2>nul || call :need Google.PlatformTools "adb, which puts the app on the Quest"
uv run --no-project python installer\ui.py
if not errorlevel 1 exit /b 0
:end
echo.
pause
exit /b 1

:paths
rem Where winget leaves what it has just installed, before a new window knows about it.
set "PATH=%PATH%;%LOCALAPPDATA%\Microsoft\WinGet\Links"
for /d %%D in ("%LOCALAPPDATA%\Microsoft\WinGet\Packages\Google.PlatformTools_*") do set "PATH=%PATH%;%%D\platform-tools"
for /d %%D in ("%LOCALAPPDATA%\Microsoft\WinGet\Packages\astral-sh.uv_*") do set "PATH=%PATH%;%%D"
exit /b 0

:need
echo.
echo This needs %~2.
set "ANSWER="
set /p "ANSWER=Install it now with winget? [y/N] "
if /i not "%ANSWER%"=="y" exit /b 1
winget install --id %~1 --exact
call :paths
exit /b 0
