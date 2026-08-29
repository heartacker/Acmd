@echo off
chcp 65001 >nul
title ACMD Build Script
echo [ACMD] Building Release x64...

set MSBUILD=D:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe
if not exist "%MSBUILD%" (
    set MSBUILD=C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe
)

"%MSBUILD%" "%~dp0ACMD.vcxproj" /p:Configuration=Release /p:Platform=x64 /m /nologo /v:m
if %errorlevel% neq 0 (
    echo [ERROR] Build failed!
    pause
    exit /b %errorlevel%
)

copy /y "%~dp0bin\x64\Release\acmd.exe" "%~dp0acmd.exe" >nul
echo [SUCCESS] Build completed successfully: %~dp0acmd.exe
echo.
