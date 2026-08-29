@echo off
chcp 65001 >nul
title ACMD Service Uninstaller
echo ========================================================
echo        ACMD (Admit Command) Service Uninstallation
echo ========================================================
echo.
net session >nul 2>&1
if %errorlevel% neq 0 (
    echo [INFO] Requesting administrator privileges...
    powershell -Command "Start-Process '%~f0' -Verb RunAs"
    exit /b
)

set INSTALL_DIR=%~dp0
if "%INSTALL_DIR:~-1%"=="\" set INSTALL_DIR=%INSTALL_DIR:~0,-1%

echo [1/2] Stopping and deleting ACMDService...
sc stop ACMDService >nul 2>&1
sc delete ACMDService >nul 2>&1

echo [2/2] Removing ACMD from User PATH environment variable...
powershell -Command "$p = [Environment]::GetEnvironmentVariable('Path', 'User'); $newP = ($p -split ';' | Where-Object { $_ -ne '%INSTALL_DIR%' -and $_ -ne '' }) -join ';'; [Environment]::SetEnvironmentVariable('Path', $newP, 'User')"

echo.
echo ========================================================
echo [SUCCESS] ACMD Service uninstalled successfully!
echo ========================================================
echo.
pause
