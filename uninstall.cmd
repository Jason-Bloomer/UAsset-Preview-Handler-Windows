@echo off
setlocal EnableExtensions
title Unreal Asset Preview - Uninstall
set "REGSVR=%SystemRoot%\System32\regsvr32.exe"
if exist "%SystemRoot%\Sysnative\regsvr32.exe" set "REGSVR=%SystemRoot%\Sysnative\regsvr32.exe"
set "MACHINE=%ProgramFiles%\UAssetPreview"
set "USERDIR=%LOCALAPPDATA%\Programs\UAssetPreview"

if /i "%~1"=="/machine" goto :machine

if exist "%MACHINE%\UAssetPreview.dll" (
    net session >nul 2>&1
    if errorlevel 1 (
        echo Removing the machine-wide install needs admin rights; Windows will ask.
        set "UA_SELF=%~f0"
        powershell -NoProfile -ExecutionPolicy Bypass -Command "$q=[char]34; try { $p = Start-Process -FilePath $env:ComSpec -ArgumentList ('/c ' + $q + $q + $env:UA_SELF + $q + ' /machine' + $q) -Verb RunAs -Wait -PassThru; exit $p.ExitCode } catch { exit 1223 }" <nul
    ) else (
        call :removemachine
    )
)

if exist "%USERDIR%\UAssetPreview.dll" (
    "%REGSVR%" /s /u "%USERDIR%\UAssetPreview.dll"
    taskkill /f /im prevhost.exe >nul 2>&1
    ping -n 2 127.0.0.1 >nul
    del /f /q "%USERDIR%\UAssetPreview*.dll" >nul 2>&1
)
rmdir /s /q "%LOCALAPPDATA%\UAssetPreview" >nul 2>&1

echo.
echo Uninstalled. Any handler another program had registered for .uasset/.umap was restored.
choice /c YN /m "Restart Explorer now so the change takes effect"
if errorlevel 2 goto :done
taskkill /f /im explorer.exe >nul 2>&1
ping -n 2 127.0.0.1 >nul
del /f /q /a "%LOCALAPPDATA%\Microsoft\Windows\Explorer\thumbcache_*.db" >nul 2>&1
start "" explorer.exe
:done
pause
exit /b 0

:machine
call :removemachine
ping -n 3 127.0.0.1 >nul
exit /b 0

:removemachine
"%REGSVR%" /s /u "%MACHINE%\UAssetPreview.dll"
taskkill /f /im prevhost.exe >nul 2>&1
ping -n 2 127.0.0.1 >nul
del /f /q "%MACHINE%\UAssetPreview*.dll" >nul 2>&1
if exist "%MACHINE%\UAssetPreview.dll" (
    echo The DLL is still in use; it will be removable after Explorer restarts:
    echo     "%MACHINE%"
)
exit /b 0
