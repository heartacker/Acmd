@echo off
chcp 65001 >nul
title ACMD Build Script
echo [ACMD] Building Release x64...

REM Refuse to build from a dirty tree: the version string would be marked
REM "-dirty" and half-finished builds keep getting deployed across machines.
REM To override intentionally: set ALLOW_DIRTY=1
set "GIT_DIRTY="
for /f "delims=" %%i in ('git status --porcelain') do set "GIT_DIRTY=1"
if defined GIT_DIRTY if /i not "%ALLOW_DIRTY%"=="1" (
    echo [ERROR] Working tree has uncommitted changes. Commit or stash first.
    echo         To override intentionally: set ALLOW_DIRTY=1
    exit /b 1
)

REM Auto-detect MSBuild via vswhere or fallback paths
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
    for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.Component.MSBuild -find MSBuild\**\Bin\MSBuild.exe`) do (
        set "MSBUILD=%%i"
    )
)

if "%MSBUILD%"=="" (
    if exist "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe" (
        set "MSBUILD=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe"
    ) else if exist "D:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe" (
        set "MSBUILD=D:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe"
    ) else (
        set "MSBUILD=C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe"
    )
)

"%MSBUILD%" "%~dp0ACMD.vcxproj" /p:Configuration=Release /p:Platform=x64 /m /nologo /v:m
if %errorlevel% neq 0 (
    echo [ERROR] Build failed!
    pause
    exit /b %errorlevel%
)

copy /y "%~dp0bin\x64\Release\acmd.exe" "%~dp0acmd.exe" >nul
copy /y "%~dp0bin\x64\Release\acmd.exe" "%~dp0apwsh.exe" >nul
copy /y "%~dp0bin\x64\Release\acmd.exe" "%~dp0abash.exe" >nul
echo [SUCCESS] Build completed successfully: %~dp0acmd.exe + %~dp0apwsh.exe + %~dp0abash.exe
echo.

REM Auto-detect NSIS (makensis.exe) for packaging
set "MAKENSIS="
where makensis.exe >nul 2>nul
if %errorlevel% equ 0 set "MAKENSIS=makensis.exe"
if "%MAKENSIS%"=="" if exist "C:\Program Files (x86)\NSIS\makensis.exe" set "MAKENSIS=C:\Program Files (x86)\NSIS\makensis.exe"
if "%MAKENSIS%"=="" if exist "C:\Program Files\NSIS\makensis.exe" set "MAKENSIS=C:\Program Files\NSIS\makensis.exe"
if "%MAKENSIS%"=="" if exist "D:\Program Files (x86)\NSIS\makensis.exe" set "MAKENSIS=D:\Program Files (x86)\NSIS\makensis.exe"
if "%MAKENSIS%"=="" if exist "D:\Program Files\NSIS\makensis.exe" set "MAKENSIS=D:\Program Files\NSIS\makensis.exe"

if "%MAKENSIS%"=="" goto :no_nsis

rem NSIS(Unicode true)要求脚本带 UTF-8 BOM;补丁工具编辑可能剥掉 BOM,这里兜底恢复
powershell -NoProfile -Command "$p='%~dp0acmd_setup.nsi'; $b=[IO.File]::ReadAllBytes($p); if ($b.Length -ge 3 -and $b[0] -eq 0xEF -and $b[1] -eq 0xBB -and $b[2] -eq 0xBF) { exit 0 }; $t=[IO.File]::ReadAllText($p,(New-Object Text.UTF8Encoding $false)); [IO.File]::WriteAllText($p,$t,(New-Object Text.UTF8Encoding $true))"

echo [ACMD] Packaging NSIS installer: acmd_setup.exe ...
"%MAKENSIS%" /V2 "%~dp0acmd_setup.nsi"
if %errorlevel% equ 0 (
    echo [SUCCESS] Installer generated: %~dp0acmd_setup.exe
) else (
    echo [WARNING] NSIS packaging failed!
)
goto :build_done

:no_nsis
echo [INFO] NSIS (makensis.exe) not found. Skipped installer packaging.
echo        To build acmd_setup.exe, please install NSIS or run: winget install NSIS.NSIS

:build_done
echo.
