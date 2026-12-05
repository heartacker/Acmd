@echo off
chcp 65001 >nul
title ACMD / APWSH Service Uninstaller
echo ========================================================
echo        ACMD / APWSH Service Uninstallation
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

echo [1/2] Select flavor to uninstall:
choice /C CPB /N /M "[C]acmd(ACMDService)  [P]apwsh(APWSHService)  [B]Both: "
if errorlevel 3 goto uninstall_both
if errorlevel 2 goto uninstall_pwsh
if errorlevel 1 goto uninstall_cmd

:uninstall_cmd
sc stop ACMDService >nul 2>&1
sc delete ACMDService >nul 2>&1
echo [OK] ACMDService removed.
goto remove_path

:uninstall_pwsh
sc stop APWSHService >nul 2>&1
sc delete APWSHService >nul 2>&1
echo [OK] APWSHService removed.
goto remove_path

:uninstall_both
sc stop ACMDService >nul 2>&1
sc delete ACMDService >nul 2>&1
sc stop APWSHService >nul 2>&1
sc delete APWSHService >nul 2>&1
echo [OK] ACMDService and APWSHService removed.
goto remove_path

:remove_path
echo [2/2] Removing install dir from User PATH environment variable...
powershell -Command "$p = [Environment]::GetEnvironmentVariable('Path', 'User'); $e = '%INSTALL_DIR%'.TrimEnd('\'); $n = (@($p -split ';') | ForEach-Object { $_.Trim().TrimEnd('\') } | Where-Object { $_ -ne $e -and $_ -ne '' }) -join ';'; [Environment]::SetEnvironmentVariable('Path', $n, 'User')"

echo.
echo ========================================================
echo [SUCCESS] Selected service(s) uninstalled!
echo ========================================================
echo.
pause
exit /b 0
