@echo off
chcp 65001 >nul
title ACMD / APWSH Service Installer
echo ========================================================
echo        ACMD / APWSH Service Installation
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

echo [1/3] Select flavor to install:
choice /C CPB /N /M "[C]acmd(CMD)  [P]apwsh(PowerShell)  [B]Both: "
if errorlevel 3 goto install_both
if errorlevel 2 goto install_pwsh
if errorlevel 1 goto install_cmd

:install_cmd
call :check_exe acmd
call :register acmd ACMDService "ACMD (Admit Command) Service" "ACMD Service: Zero-UAC Elevated CMD Terminal Provider"
goto add_path

:install_pwsh
call :check_exe apwsh
call :register apwsh APWSHService "APWSH (Admin PowerShell) Service" "APWSH Service: Zero-UAC Elevated PowerShell Terminal Provider"
goto add_path

:install_both
call :check_exe acmd
call :check_exe apwsh
call :register acmd ACMDService "ACMD (Admit Command) Service" "ACMD Service: Zero-UAC Elevated CMD Terminal Provider"
call :register apwsh APWSHService "APWSH (Admin PowerShell) Service" "APWSH Service: Zero-UAC Elevated PowerShell Terminal Provider"
goto add_path

:add_path
echo [2/3] Adding install dir to User PATH environment variable...
powershell -Command "$p = [Environment]::GetEnvironmentVariable('Path', 'User'); $e = '%INSTALL_DIR%'.TrimEnd('\'); if ((@($p -split ';') | ForEach-Object { $_.Trim().TrimEnd('\') }) -notcontains $e) { [Environment]::SetEnvironmentVariable('Path', $p + ';' + $e, 'User') }"

echo.
echo ========================================================
echo [SUCCESS] Selected service(s) installed and started!
echo ========================================================
echo.
pause
exit /b 0

:check_exe
if not exist "%INSTALL_DIR%\%~1.exe" (
    echo [ERROR] %INSTALL_DIR%\%~1.exe not found. Please run build.bat first.
    pause
    exit /b 1
)
goto :eof

:register
echo [3/3] Registering %~2 ...
sc stop %~2 >nul 2>&1
sc delete %~2 >nul 2>&1
sc create %~2 binPath= "\"%INSTALL_DIR%\%~1.exe\" -service" start= auto DisplayName= "%~3"
sc description %~2 "%~4"
sc failure %~2 reset= 86400 actions= restart/5000/restart/5000/restart/5000
sc start %~2
goto :eof
