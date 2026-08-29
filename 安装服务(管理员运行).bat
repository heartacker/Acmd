@echo off
chcp 65001 >nul
title ACMD Service Installer
echo ========================================================
echo        ACMD (Admit Command) Service Installation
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

echo [1/3] Registering ACMDService...
sc stop ACMDService >nul 2>&1
sc delete ACMDService >nul 2>&1
sc create ACMDService binPath= "\"%INSTALL_DIR%\acmd.exe\" -service" start= auto DisplayName= "ACMD (Admit Command) Service"
sc description ACMDService "ACMD Service: Zero-UAC Elevated Terminal Provider"
sc failure ACMDService reset= 86400 actions= restart/5000/restart/5000/restart/5000

echo [2/3] Starting ACMDService...
sc start ACMDService

echo [3/3] Adding ACMD to User PATH environment variable...
powershell -Command "$p = [Environment]::GetEnvironmentVariable('Path', 'User'); if ($p -notlike '*%INSTALL_DIR%*') { [Environment]::SetEnvironmentVariable('Path', $p + ';%INSTALL_DIR%', 'User') }"

echo.
echo ========================================================
echo [SUCCESS] ACMD Service installed and started successfully!
echo ========================================================
echo.
pause
