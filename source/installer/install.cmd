@echo off
setlocal EnableExtensions
title Unreal Asset Preview - Install
set "HERE=%~dp0"
set "REGSVR=%SystemRoot%\System32\regsvr32.exe"
if exist "%SystemRoot%\Sysnative\regsvr32.exe" set "REGSVR=%SystemRoot%\Sysnative\regsvr32.exe"

rem Elevated re-entry: do the machine-wide part only, then return to the original window.
if /i "%~1"=="/machine" goto :machine

if not exist "%HERE%UAssetPreview.dll" (
    echo ERROR: UAssetPreview.dll was not found next to this script.
    echo        Extract the whole zip first, then run install.cmd from the extracted folder.
    pause
    exit /b 1
)
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" (
    echo ERROR: This build is for x64 Windows. ARM64 Windows is not supported.
    pause
    exit /b 1
)

echo Unreal Asset Preview v1.0 - installing machine-wide (Windows will ask for admin rights).
echo.
net session >nul 2>&1
if not errorlevel 1 (
    rem Already running as administrator.
    call :install "%ProgramFiles%\UAssetPreview"
    if errorlevel 1 goto :failed
    set "ELEVATED_SELF=1"
    goto :restart
)

set "UA_SELF=%~f0"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$q=[char]34; try { $p = Start-Process -FilePath $env:ComSpec -ArgumentList ('/c ' + $q + $q + $env:UA_SELF + $q + ' /machine' + $q) -Verb RunAs -Wait -PassThru; exit $p.ExitCode } catch { exit 1223 }" <nul
set "RC=%errorlevel%"
if "%RC%"=="0" goto :restart
if "%RC%"=="1223" (
    echo Admin rights were declined. Installing for your user account only instead.
) else (
    echo The machine-wide install failed ^(code %RC%^). Installing for your user account only instead.
)
call :install "%LOCALAPPDATA%\Programs\UAssetPreview"
if errorlevel 1 goto :failed
goto :restart

rem ---------------------------------------------------------------------------
:machine
call :install "%ProgramFiles%\UAssetPreview"
set "RC=%errorlevel%"
if "%RC%"=="0" (echo Machine-wide install complete. This window will close.) else (echo Machine-wide install FAILED. & pause)
ping -n 3 127.0.0.1 >nul
exit /b %RC%

rem ---------------------------------------------------------------------------
:install
set "DEST=%~1"
echo Installing to "%DEST%" ...
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-ChildItem -LiteralPath $env:HERE -File | Unblock-File" <nul >nul 2>&1
taskkill /f /im prevhost.exe >nul 2>&1
if not exist "%DEST%" mkdir "%DEST%"
if not exist "%DEST%" (echo ERROR: cannot create "%DEST%". & exit /b 2)
del /f /q "%DEST%\UAssetPreview.old*.dll" >nul 2>&1
rem A loaded DLL can be renamed but not overwritten; move the old one aside first.
if exist "%DEST%\UAssetPreview.dll" move /y "%DEST%\UAssetPreview.dll" "%DEST%\UAssetPreview.old%RANDOM%.dll" >nul 2>&1
copy /y "%HERE%UAssetPreview.dll" "%DEST%\UAssetPreview.dll" >nul
if errorlevel 1 (echo ERROR: could not copy the DLL to "%DEST%". & exit /b 3)
if exist "%HERE%uninstall.cmd" copy /y "%HERE%uninstall.cmd" "%DEST%\uninstall.cmd" >nul 2>&1
"%REGSVR%" /s "%DEST%\UAssetPreview.dll"
if errorlevel 1 (
    echo ERROR: registration failed. See %%LOCALAPPDATA%%\UAssetPreview\log.txt
    exit /b 4
)
echo Registered "%DEST%\UAssetPreview.dll"
exit /b 0

rem ---------------------------------------------------------------------------
:restart
echo.
echo Installed. Explorer must be restarted to pick up the new handlers ^(your Explorer
echo windows close and reopen; other programs are not affected^). The thumbnail cache
echo is cleared at the same time so .uasset files get fresh thumbnails.
echo.
choice /c YN /m "Restart Explorer now"
if errorlevel 2 goto :later
taskkill /f /im explorer.exe >nul 2>&1
ping -n 2 127.0.0.1 >nul
del /f /q /a "%LOCALAPPDATA%\Microsoft\Windows\Explorer\thumbcache_*.db" >nul 2>&1
if defined ELEVATED_SELF (
    rem Running as admin: let Windows restart the shell itself so Explorer doesn't run elevated.
    ping -n 4 127.0.0.1 >nul
    tasklist /fi "imagename eq explorer.exe" | find /i "explorer.exe" >nul
    if errorlevel 1 start "" explorer.exe
) else (
    start "" explorer.exe
)
echo.
echo Done. Open a project's Content folder, switch to Large icons, and press Alt+P for the
echo preview pane.
pause
exit /b 0

:later
echo Restart Explorer ^(or sign out and back in^) when convenient.
pause
exit /b 0

:failed
echo.
echo Installation failed. The log is at %LOCALAPPDATA%\UAssetPreview\log.txt
pause
exit /b 1
