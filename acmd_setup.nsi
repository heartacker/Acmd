; ==============================================================================
; ACMD (Admit Command) Installer Script (NSIS 3.x)
; Zero-UAC Elevated Terminal Launcher & System Service Setup
; ==============================================================================

Unicode True
SetCompressor /SOLID lzma

!include "MUI2.nsh"
!include "FileFunc.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"

; ------------------------------------------------------------------------------
; General Definitions
; ------------------------------------------------------------------------------
!define PRODUCT_NAME "ACMD"
!define PRODUCT_FULL_NAME "ACMD (Admit Command)"
!define PRODUCT_VERSION "1.0.0"
!define PRODUCT_PUBLISHER "ACMD Project"
!define PRODUCT_WEB_SITE "https://github.com/heartacker/ACMD"
!define PRODUCT_DIR_REGKEY "Software\ACMD"
!define PRODUCT_UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${PRODUCT_NAME}"

Name "${PRODUCT_FULL_NAME}"
OutFile "acmd_setup.exe"
InstallDir "$PROGRAMFILES64\ACMD"
InstallDirRegKey HKLM "${PRODUCT_DIR_REGKEY}" "InstallDir"
RequestExecutionLevel admin

; ------------------------------------------------------------------------------
; UI / Icons
; ------------------------------------------------------------------------------
!define MUI_ICON "resources\app.ico"
!define MUI_UNICON "resources\app.ico"
!define MUI_ABORTWARNING

; ------------------------------------------------------------------------------
; Installer Pages
; ------------------------------------------------------------------------------
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES

; Finish Page
!define MUI_FINISHPAGE_RUN "$INSTDIR\acmd.exe"
!define MUI_FINISHPAGE_RUN_TEXT "立即启动 ACMD 管理员终端 (Launch ACMD Terminal)"
!insertmacro MUI_PAGE_FINISH

; ------------------------------------------------------------------------------
; Uninstaller Pages
; ------------------------------------------------------------------------------
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH

; ------------------------------------------------------------------------------
; Languages
; ------------------------------------------------------------------------------
!insertmacro MUI_LANGUAGE "SimpChinese"
!insertmacro MUI_LANGUAGE "English"

; ------------------------------------------------------------------------------
; Main Installation Section
; ------------------------------------------------------------------------------
Section "MainSection" SEC01
    SetOutPath "$INSTDIR"
    SetOverwrite on

    ; 1. 停止现有的服务与运行进程
    DetailPrint "正在停止现有 ACMD 进程与服务..."
    nsExec::Exec 'taskkill /F /IM acmd.exe'
    nsExec::Exec 'sc stop ACMDService'
    nsExec::Exec 'sc delete ACMDService'
    Sleep 1000

    ; 2. 复制二进制主程序
    DetailPrint "正在安装主程序文件..."
    File "bin\x64\Release\acmd.exe"

    ; 3. 注册并启动 Windows 后台提权服务
    DetailPrint "正在注册 ACMDService 系统服务..."
    nsExec::Exec 'sc create ACMDService binPath= "\"$INSTDIR\acmd.exe\" -service" start= auto DisplayName= "ACMD (Admit Command) Service"'
    nsExec::Exec 'sc description ACMDService "ACMD 后台服务：为普通用户提供免 UAC 弹窗秒级启动管理员 CMD 和 Windows Terminal 的提权支持。"'
    nsExec::Exec 'sc failure ACMDService reset= 86400 actions= restart/5000/restart/5000/restart/5000'
    DetailPrint "正在启动 ACMDService 系统服务..."
    nsExec::Exec 'sc start ACMDService'

    ; 4. 配置系统环境变量 PATH (支持在任意目录命令行直接输入 acmd)
    DetailPrint "正在将 ACMD 添加到系统 PATH 环境变量..."
    nsExec::Exec 'powershell -NoProfile -Command "$$p = [Environment]::GetEnvironmentVariable(\"Path\", \"Machine\"); if ($$p -notlike \"*$INSTDIR*\") { [Environment]::SetEnvironmentVariable(\"Path\", \"$$p;$INSTDIR\", \"Machine\") }"'

    ; 5. 创建快捷方式
    SetShellVarContext all
    CreateDirectory "$SMPROGRAMS\${PRODUCT_NAME}"
    CreateShortcut "$SMPROGRAMS\${PRODUCT_NAME}\${PRODUCT_FULL_NAME}.lnk" "$INSTDIR\acmd.exe" "" "$INSTDIR\acmd.exe" 0
    CreateShortcut "$SMPROGRAMS\${PRODUCT_NAME}\卸载 ${PRODUCT_NAME}.lnk" "$INSTDIR\uninstall.exe" "" "$INSTDIR\uninstall.exe" 0
    CreateShortcut "$DESKTOP\${PRODUCT_FULL_NAME}.lnk" "$INSTDIR\acmd.exe" "" "$INSTDIR\acmd.exe" 0

    ; 6. 生成卸载程序
    WriteUninstaller "$INSTDIR\uninstall.exe"

    ; 7. 写入控制面板添加/删除程序注册表
    SetRegView 64
    WriteRegStr HKLM "${PRODUCT_DIR_REGKEY}" "InstallDir" "$INSTDIR"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayName" "${PRODUCT_FULL_NAME} (Zero-UAC Terminal Launcher)"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayIcon" '"$INSTDIR\acmd.exe",0'
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayVersion" "${PRODUCT_VERSION}"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "URLInfoAbout" "${PRODUCT_WEB_SITE}"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "Publisher" "${PRODUCT_PUBLISHER}"
    WriteRegDWORD HKLM "${PRODUCT_UNINST_KEY}" "NoModify" 1
    WriteRegDWORD HKLM "${PRODUCT_UNINST_KEY}" "NoRepair" 1

    SetRegView 32
    WriteRegStr HKLM "${PRODUCT_DIR_REGKEY}" "InstallDir" "$INSTDIR"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayName" "${PRODUCT_FULL_NAME} (Zero-UAC Terminal Launcher)"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayIcon" '"$INSTDIR\acmd.exe",0'
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayVersion" "${PRODUCT_VERSION}"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "URLInfoAbout" "${PRODUCT_WEB_SITE}"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "Publisher" "${PRODUCT_PUBLISHER}"
    WriteRegDWORD HKLM "${PRODUCT_UNINST_KEY}" "NoModify" 1
    WriteRegDWORD HKLM "${PRODUCT_UNINST_KEY}" "NoRepair" 1
SectionEnd

; ------------------------------------------------------------------------------
; Uninstaller Section
; ------------------------------------------------------------------------------
Section "Uninstall"
    SetShellVarContext all

    ; 1. 终止进程并停止删除系统服务
    nsExec::Exec 'taskkill /F /IM acmd.exe'
    Sleep 500
    nsExec::Exec 'sc stop ACMDService'
    nsExec::Exec 'sc delete ACMDService'

    ; 2. 删除快捷方式
    Delete "$SMPROGRAMS\${PRODUCT_NAME}\${PRODUCT_FULL_NAME}.lnk"
    Delete "$SMPROGRAMS\${PRODUCT_NAME}\卸载 ${PRODUCT_NAME}.lnk"
    RMDir "$SMPROGRAMS\${PRODUCT_NAME}"
    Delete "$DESKTOP\${PRODUCT_FULL_NAME}.lnk"

    ; 3. 从系统 PATH 中移除
    nsExec::Exec 'powershell -NoProfile -Command "$$p = [Environment]::GetEnvironmentVariable(\"Path\", \"Machine\"); $$newP = ($$p -split \";\" | Where-Object { $$_ -ne \"$INSTDIR\" -and $$_ -ne \"\" }) -join \";\"; [Environment]::SetEnvironmentVariable(\"Path\", $$newP, \"Machine\")"'

    ; 4. 删除文件及目录
    Delete "$INSTDIR\acmd.exe"
    Delete "$INSTDIR\uninstall.exe"
    RMDir "$INSTDIR"

    ; 5. 删除注册表项
    SetRegView 64
    DeleteRegKey HKLM "${PRODUCT_UNINST_KEY}"
    DeleteRegKey HKLM "${PRODUCT_DIR_REGKEY}"
    SetRegView 32
    DeleteRegKey HKLM "${PRODUCT_UNINST_KEY}"
    DeleteRegKey HKLM "${PRODUCT_DIR_REGKEY}"

    SetAutoClose true
SectionEnd