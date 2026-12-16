; ==============================================================================
; ACMD / APWSH Installer Script (NSIS 3.x)
; 同一份二进制,两种完全独立的形态:
;   acmd  -> ACMDService  (%ProgramFiles%\ACMD\acmd.exe)
;   apwsh -> APWSHService (%ProgramFiles%\APWSH\apwsh.exe)
; 安装时可勾选其中一种或两种,各自拥有独立服务/目录/快捷方式。
; ==============================================================================

Unicode True
SetCompressor /SOLID lzma

!include "MUI2.nsh"
!include "FileFunc.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"
!include "nsDialogs.nsh"

; ------------------------------------------------------------------------------
; General Definitions
; ------------------------------------------------------------------------------
!define PRODUCT_NAME "ACMD"
!define PRODUCT_FULL_NAME "ACMD (Admit Command)"
!define PRODUCT_VERSION "0.0.3.0"
!define PRODUCT_PUBLISHER "ACMD Project"
!define PRODUCT_WEB_SITE "https://github.com/heartacker/ACMD"
!define PRODUCT_DIR_REGKEY "Software\ACMD"
!define PRODUCT_UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${PRODUCT_NAME}"

Var InstCmd
Var InstPwsh
Var InstBash
Var LaunchTarget
Var GrantOff
Var GrantUac
Var GrantSys
Var GrantSel
Var GrantSuffix
Var StopWait
Var UseWT
Var UseWTBox

Name "${PRODUCT_FULL_NAME}"
OutFile "acmd_setup.exe"
RequestExecutionLevel admin

; ------------------------------------------------------------------------------
; 等待服务真正进入 STOPPED(升级覆盖的竞态防护):
; sc stop 是异步的;服务又注册了失败自动重启,taskkill 后 5 秒内 SCM 会把进程
; 拉回来 —— 不等待就直接 File 覆盖,会撞文件锁导致二进制没换掉(实测踩坑)。
; ------------------------------------------------------------------------------
!macro WaitServiceStopped SVC
    StrCpy $StopWait 0
    ${Do}
        nsExec::ExecToStack 'sc query ${SVC} | "$SYSDIR\find.exe" /C "STATE"'
        Pop $0
        Pop $1
        ${If} $0 != 0
            ${ExitDo} ; 服务不存在(全新安装)
        ${EndIf}
        nsExec::ExecToStack 'sc query ${SVC} | "$SYSDIR\find.exe" /C "STOPPED"'
        Pop $0
        Pop $1
        ${If} $0 == 0
            ${ExitDo} ; 已停止
        ${EndIf}
        Sleep 500
        IntOp $StopWait $StopWait + 1
    ${LoopUntil} $StopWait > 24
!macroend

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
Page custom FlavorPageCreate FlavorPageLeave
!insertmacro MUI_PAGE_INSTFILES

; Finish Page
!define MUI_FINISHPAGE_RUN "$LaunchTarget"
!define MUI_FINISHPAGE_RUN_TEXT "立即启动管理员终端 (Launch)"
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
; 形态选择页(完全独立,可同时安装)
; ------------------------------------------------------------------------------
Function FlavorPageCreate
    !insertmacro MUI_HEADER_TEXT "选择安装形态" "acmd / apwsh / abash 完全独立,可同时安装"
    nsDialogs::Create 1018
    Pop $0
    ${If} $0 == 0
        Abort
    ${EndIf}

    ${NSD_CreateLabel} 0 0 100% 12u "选择要安装的命令(各形态完全独立,可同时安装):"
    Pop $0

    ${NSD_CreateCheckbox} 0 16u 100% 12u "acmd —— 秒开管理员 CMD (cmd 习惯: /c /k)"
    Pop $InstCmd
    ${NSD_CreateCheckbox} 0 30u 100% 12u "apwsh —— 秒开管理员 PowerShell (pwsh 习惯: -Command / -NoExit / -File)"
    Pop $InstPwsh
    ${NSD_CreateCheckbox} 0 44u 100% 12u "abash —— 秒开管理员 Git Bash (bash 习惯: -c / -i;需 Git for Windows)"
    Pop $InstBash

    ; WT 开关:默认不勾(部分机器打包应用窗口异常,控制台宿主稳定)
    ${NSD_CreateCheckbox} 0 62u 100% 12u "使用 Windows Terminal 作为提权终端(实验性:部分机器窗口无法显示,默认关闭)"
    Pop $UseWTBox

    ; Grant 模式选择(标准用户免密提权;⚠ 等同本地提权后门,仅限自有受控机器)
    ${NSD_CreateLabel} 0 80u 100% 24u "Grant 模式 —— 让标准用户也能免密开高权限终端(⚠ 等同本地提权后门,仅限自有受控机器):"
    Pop $0
    ${NSD_CreateRadioButton} 0 106u 100% 12u "关闭(默认)"
    Pop $GrantOff
    ${NSD_CreateRadioButton} 0 120u 100% 12u "kUac —— 免密拿'你本人身份'的管理员终端(需域环境;无域自动回退 SYSTEM)"
    Pop $GrantUac
    ${NSD_CreateRadioButton} 0 134u 100% 12u "kSystem —— 直接 SYSTEM 身份终端(零弹窗,域认证失效)"
    Pop $GrantSys

    ; WT 开关:默认不勾(部分机器打包应用窗口异常,控制台宿主稳定)
    ${NSD_CreateCheckbox} 0 164u 100% 12u "使用 Windows Terminal 作为提权终端(实验性:部分机器窗口无法显示,默认关闭)"
    Pop $UseWTBox

    ; 默认勾选 acmd;返回本页时恢复上次选择
    ${If} $InstCmd == ""
        StrCpy $InstCmd 1
    ${EndIf}
    ${If} $InstPwsh == ""
        StrCpy $InstPwsh 0
    ${EndIf}
    ${If} $InstBash == ""
        StrCpy $InstBash 0
    ${EndIf}
    ${If} $InstCmd == 1
        ${NSD_Check} $InstCmd
    ${EndIf}
    ${If} $InstPwsh == 1
        ${NSD_Check} $InstPwsh
    ${EndIf}
    ${If} $InstBash == 1
        ${NSD_Check} $InstBash
    ${EndIf}

    ; Grant 默认 kSystem(用户指定);返回本页时恢复上次选择
    ${If} $GrantSel == ""
        StrCpy $GrantSel 2
    ${EndIf}
    ${If} $GrantSel == 0
        ${NSD_Check} $GrantOff
    ${ElseIf} $GrantSel == 1
        ${NSD_Check} $GrantUac
    ${Else}
        ${NSD_Check} $GrantSys
    ${EndIf}

    ; WT 开关默认关闭;返回本页时恢复上次选择
    ${If} $UseWT == ""
        StrCpy $UseWT 0
    ${EndIf}
    ${If} $UseWT == 1
        ${NSD_Check} $UseWTBox
    ${EndIf}

    nsDialogs::Show
FunctionEnd

Function FlavorPageLeave
    ${NSD_GetState} $InstCmd $1
    ${NSD_GetState} $InstPwsh $2
    ${NSD_GetState} $InstBash $6
    ${If} $1 == 0
    ${AndIf} $2 == 0
    ${AndIf} $6 == 0
        MessageBox MB_ICONEXCLAMATION "请至少选择一种安装形态。"
        Abort
    ${EndIf}
    StrCpy $InstCmd $1
    StrCpy $InstPwsh $2
    StrCpy $InstBash $6

    ${NSD_GetState} $GrantOff $3
    ${NSD_GetState} $GrantUac $4
    ${NSD_GetState} $GrantSys $5
    ${If} $3 == 1
        StrCpy $GrantSel 0
        StrCpy $GrantSuffix ""
    ${ElseIf} $4 == 1
        StrCpy $GrantSel 1
        StrCpy $GrantSuffix " -grant"
    ${Else}
        StrCpy $GrantSel 2
        StrCpy $GrantSuffix " -grantsystem"
    ${EndIf}

    ${NSD_GetState} $UseWTBox $7
    StrCpy $UseWT $7
FunctionEnd

; ------------------------------------------------------------------------------
; Main Installation Section
; ------------------------------------------------------------------------------
Section "MainSection" SEC01
    SetOverwrite on
    SetShellVarContext all

    ; 终端宿主开关写入注册表:客户端启动时读取(不勾 = 提权终端一律控制台宿主)
    WriteRegDWORD HKLM "SOFTWARE\ACMD" "UseWT" $UseWT

    ${If} $InstCmd == 1
        Call InstallAcmdFlavor
        StrCpy $LaunchTarget "$PROGRAMFILES64\ACMD\acmd.exe"
    ${EndIf}

    ${If} $InstPwsh == 1
        Call InstallApwshFlavor
        ${If} $LaunchTarget == ""
            StrCpy $LaunchTarget "$PROGRAMFILES64\APWSH\apwsh.exe"
        ${EndIf}
    ${EndIf}

    ${If} $InstBash == 1
        Call InstallAbashFlavor
        ${If} $LaunchTarget == ""
            StrCpy $LaunchTarget "$PROGRAMFILES64\ABASH\abash.exe"
        ${EndIf}
    ${EndIf}

    ; 生成卸载程序与控制面板注册(单一产品入口,卸载会清理全部形态)
    SetRegView 64
    WriteUninstaller "$PROGRAMFILES64\ACMD\uninstall.exe"
    WriteRegStr HKLM "${PRODUCT_DIR_REGKEY}" "InstallDir" "$PROGRAMFILES64\ACMD"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayName" "${PRODUCT_FULL_NAME} (acmd + apwsh + abash, Zero-UAC Terminal Launcher)"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "UninstallString" '"$PROGRAMFILES64\ACMD\uninstall.exe"'
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "InstallLocation" "$PROGRAMFILES64\ACMD"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayIcon" '"$LaunchTarget",0'
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayVersion" "${PRODUCT_VERSION}"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "URLInfoAbout" "${PRODUCT_WEB_SITE}"
    WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "Publisher" "${PRODUCT_PUBLISHER}"
    WriteRegDWORD HKLM "${PRODUCT_UNINST_KEY}" "NoModify" 1
    WriteRegDWORD HKLM "${PRODUCT_UNINST_KEY}" "NoRepair" 1
    SetRegView lastused
SectionEnd

; ------------------------------------------------------------------------------
; acmd 形态安装(独立服务 ACMDService)
; ------------------------------------------------------------------------------
Function InstallAcmdFlavor
    DetailPrint "正在安装 acmd (管理员 CMD 启动器)..."
    nsExec::Exec 'taskkill /F /IM acmd.exe'
    ; 先摘掉失败自动重启(taskkill 后 5 秒内 SCM 会拉回,锁死二进制),再停止并轮询等待
    nsExec::Exec 'sc failure ACMDService reset= 0 actions= '
    nsExec::Exec 'sc stop ACMDService'
    nsExec::Exec 'sc delete ACMDService'
    !insertmacro WaitServiceStopped ACMDService

    SetOutPath "$PROGRAMFILES64\ACMD"
    File "bin\x64\Release\acmd.exe"
    File /oname=ACMD.ico "resources\flavor-cmd.ico"

    DetailPrint "正在注册 ACMDService 系统服务..."
    nsExec::Exec 'sc create ACMDService binPath= "\"$PROGRAMFILES64\ACMD\acmd.exe\" -service$GrantSuffix" start= auto DisplayName= "ACMD (Admit Command) Service"'
    nsExec::Exec 'sc description ACMDService "ACMD Service: Zero-UAC Elevated CMD Terminal Provider"'
    nsExec::Exec 'sc failure ACMDService reset= 86400 actions= restart/5000/restart/5000/restart/5000'
    nsExec::Exec 'sc start ACMDService'

    DetailPrint "正在将 ACMD 添加到系统 PATH..."
    nsExec::Exec "powershell -NoProfile -Command \"$$p = [Environment]::GetEnvironmentVariable('Path', 'Machine'); $$e = '$PROGRAMFILES64\ACMD'.TrimEnd('\'); if ((@($$p -split ';') | ForEach-Object { $$_.Trim().TrimEnd('\') }) -notcontains $$e) { [Environment]::SetEnvironmentVariable('Path', $$p + ';' + $$e, 'Machine') }\""

    CreateDirectory "$SMPROGRAMS\${PRODUCT_NAME}"
    CreateShortcut "$SMPROGRAMS\${PRODUCT_NAME}\Acmd.lnk" "$PROGRAMFILES64\ACMD\acmd.exe" "" "$PROGRAMFILES64\ACMD\ACMD.ico" 0
    CreateShortcut "$DESKTOP\Acmd.lnk" "$PROGRAMFILES64\ACMD\acmd.exe" "" "$PROGRAMFILES64\ACMD\ACMD.ico" 0

    ; 清理旧版安装器遗留的开始菜单条目:
    ; "卸载"入口指向 uninstall.exe(需管理员),开始菜单搜索 acmd 时会命中,标准用户误点即弹管理员密码框
    Delete "$SMPROGRAMS\${PRODUCT_NAME}\卸载 ${PRODUCT_NAME}.lnk"
    Delete "$SMPROGRAMS\${PRODUCT_NAME}\ACMD (Admit Command).lnk"
FunctionEnd

; ------------------------------------------------------------------------------
; apwsh 形态安装(独立服务 APWSHService)
; ------------------------------------------------------------------------------
Function InstallApwshFlavor
    DetailPrint "正在安装 apwsh (管理员 PowerShell 启动器)..."
    nsExec::Exec 'taskkill /F /IM apwsh.exe'
    nsExec::Exec 'sc failure APWSHService reset= 0 actions= '
    nsExec::Exec 'sc stop APWSHService'
    nsExec::Exec 'sc delete APWSHService'
    !insertmacro WaitServiceStopped APWSHService

    SetOutPath "$PROGRAMFILES64\APWSH"
    File /oname=apwsh.exe "bin\x64\Release\acmd.exe"
    File /oname=APWSH.ico "resources\flavor-pwsh.ico"

    DetailPrint "正在注册 APWSHService 系统服务..."
    nsExec::Exec 'sc create APWSHService binPath= "\"$PROGRAMFILES64\APWSH\apwsh.exe\" -service$GrantSuffix" start= auto DisplayName= "APWSH (Admin PowerShell) Service"'
    nsExec::Exec 'sc description APWSHService "APWSH Service: Zero-UAC Elevated PowerShell Terminal Provider"'
    nsExec::Exec 'sc failure APWSHService reset= 86400 actions= restart/5000/restart/5000/restart/5000'
    nsExec::Exec 'sc start APWSHService'

    DetailPrint "正在将 APWSH 添加到系统 PATH..."
    nsExec::Exec "powershell -NoProfile -Command \"$$p = [Environment]::GetEnvironmentVariable('Path', 'Machine'); $$e = '$PROGRAMFILES64\APWSH'.TrimEnd('\'); if ((@($$p -split ';') | ForEach-Object { $$_.Trim().TrimEnd('\') }) -notcontains $$e) { [Environment]::SetEnvironmentVariable('Path', $$p + ';' + $$e, 'Machine') }\""

    CreateDirectory "$SMPROGRAMS\APWSH"
    CreateShortcut "$SMPROGRAMS\APWSH\Apwsh.lnk" "$PROGRAMFILES64\APWSH\apwsh.exe" "" "$PROGRAMFILES64\APWSH\APWSH.ico" 0
    CreateShortcut "$DESKTOP\Apwsh.lnk" "$PROGRAMFILES64\APWSH\apwsh.exe" "" "$PROGRAMFILES64\APWSH\APWSH.ico" 0
FunctionEnd

; ------------------------------------------------------------------------------
; abash 形态安装(独立服务 ABASHService;需 Git for Windows,未安装时回退 CMD)
; ------------------------------------------------------------------------------
Function InstallAbashFlavor
    DetailPrint "正在安装 abash (管理员 Git Bash 启动器)..."
    nsExec::Exec 'taskkill /F /IM abash.exe'
    nsExec::Exec 'sc failure ABASHService reset= 0 actions= '
    nsExec::Exec 'sc stop ABASHService'
    nsExec::Exec 'sc delete ABASHService'
    !insertmacro WaitServiceStopped ABASHService

    SetOutPath "$PROGRAMFILES64\ABASH"
    File /oname=abash.exe "bin\x64\Release\acmd.exe"
    File /oname=ABASH.ico "resources\flavor-bash.ico"

    DetailPrint "正在注册 ABASHService 系统服务..."
    nsExec::Exec 'sc create ABASHService binPath= "\"$PROGRAMFILES64\ABASH\abash.exe\" -service$GrantSuffix" start= auto DisplayName= "ABASH (Admin Bash) Service"'
    nsExec::Exec 'sc description ABASHService "ABASH Service: Zero-UAC Elevated Git Bash Terminal Provider"'
    nsExec::Exec 'sc failure ABASHService reset= 86400 actions= restart/5000/restart/5000/restart/5000'
    nsExec::Exec 'sc start ABASHService'

    DetailPrint "正在将 ABASH 添加到系统 PATH..."
    nsExec::Exec "powershell -NoProfile -Command \"$$p = [Environment]::GetEnvironmentVariable('Path', 'Machine'); $$e = '$PROGRAMFILES64\ABASH'.TrimEnd('\'); if ((@($$p -split ';') | ForEach-Object { $$_.Trim().TrimEnd('\') }) -notcontains $$e) { [Environment]::SetEnvironmentVariable('Path', $$p + ';' + $$e, 'Machine') }\""

    CreateDirectory "$SMPROGRAMS\ABASH"
    CreateShortcut "$SMPROGRAMS\ABASH\Abash.lnk" "$PROGRAMFILES64\ABASH\abash.exe" "" "$PROGRAMFILES64\ABASH\ABASH.ico" 0
    CreateShortcut "$DESKTOP\Abash.lnk" "$PROGRAMFILES64\ABASH\abash.exe" "" "$PROGRAMFILES64\ABASH\ABASH.ico" 0
FunctionEnd

; ------------------------------------------------------------------------------
; Uninstaller Section
; ------------------------------------------------------------------------------
Section "Uninstall"
    SetShellVarContext all

    ; 1. 终止进程并停止删除三个独立服务
    nsExec::Exec 'taskkill /F /IM acmd.exe'
    nsExec::Exec 'taskkill /F /IM apwsh.exe'
    nsExec::Exec 'taskkill /F /IM abash.exe'
    Sleep 500
    nsExec::Exec 'sc stop ACMDService'
    nsExec::Exec 'sc delete ACMDService'
    nsExec::Exec 'sc stop APWSHService'
    nsExec::Exec 'sc delete APWSHService'
    nsExec::Exec 'sc stop ABASHService'
    nsExec::Exec 'sc delete ABASHService'

    ; 1b. 清理终端宿主开关
    DeleteRegValue HKLM "SOFTWARE\ACMD" "UseWT"
    DeleteRegKey /ifempty HKLM "SOFTWARE\ACMD"

    ; 2. 删除快捷方式
    Delete "$SMPROGRAMS\${PRODUCT_NAME}\Acmd.lnk"
    Delete "$SMPROGRAMS\${PRODUCT_NAME}\卸载 ${PRODUCT_NAME}.lnk"
    RMDir "$SMPROGRAMS\${PRODUCT_NAME}"
    Delete "$SMPROGRAMS\APWSH\Apwsh.lnk"
    RMDir "$SMPROGRAMS\APWSH"
    Delete "$SMPROGRAMS\ABASH\Abash.lnk"
    RMDir "$SMPROGRAMS\ABASH"
    Delete "$DESKTOP\Acmd.lnk"
    Delete "$DESKTOP\Apwsh.lnk"
    Delete "$DESKTOP\Abash.lnk"

    ; 3. 从系统 PATH 中移除三个目录
    nsExec::Exec "powershell -NoProfile -Command \"$$p = [Environment]::GetEnvironmentVariable('Path', 'Machine'); $$n = (@($$p -split ';') | ForEach-Object { $$_.Trim().TrimEnd('\') } | Where-Object { $$_ -ne '$PROGRAMFILES64\ACMD' -and $$_ -ne '$PROGRAMFILES64\APWSH' -and $$_ -ne '$PROGRAMFILES64\ABASH' -and $$_ -ne '' }) -join ';'; [Environment]::SetEnvironmentVariable('Path', $$n, 'Machine')\""

    ; 4. 删除文件及目录(含 Grant 模式可能残留的状态文件)
    Delete "$PROGRAMFILES64\ACMD\acmd.exe"
    Delete "$PROGRAMFILES64\ACMD\acmd.exe.grant.state"
    Delete "$PROGRAMFILES64\ACMD\ACMD.ico"
    Delete "$PROGRAMFILES64\ACMD\uninstall.exe"
    RMDir "$PROGRAMFILES64\ACMD"
    Delete "$PROGRAMFILES64\APWSH\apwsh.exe"
    Delete "$PROGRAMFILES64\APWSH\apwsh.exe.grant.state"
    Delete "$PROGRAMFILES64\APWSH\APWSH.ico"
    RMDir "$PROGRAMFILES64\APWSH"
    Delete "$PROGRAMFILES64\ABASH\abash.exe"
    Delete "$PROGRAMFILES64\ABASH\abash.exe.grant.state"
    Delete "$PROGRAMFILES64\ABASH\ABASH.ico"
    RMDir "$PROGRAMFILES64\ABASH"

    ; 5. 删除注册表项
    SetRegView 64
    DeleteRegKey HKLM "${PRODUCT_UNINST_KEY}"
    DeleteRegKey HKLM "${PRODUCT_DIR_REGKEY}"
    SetRegView lastused

    SetAutoClose true
SectionEnd
