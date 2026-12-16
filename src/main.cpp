#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <cwctype>
#include <wchar.h>
#include <filesystem>
#include <string>
#include <vector>
#include "flavor.h"
#include "ipc_protocol.h"
#include "service.h"
#include "client.h"
#include "terminal_detector.h"
#include "uac_bypass.h"

using namespace ACMD;

// 格式化命令行参数辅助函数
static std::vector<std::wstring> GetCommandLineArgs() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args;
    if (argv) {
        for (int i = 0; i < argc; ++i) {
            args.emplace_back(argv[i]);
        }
        LocalFree(argv);
    }
    return args;
}

// 判断 arg 是否为当前形态的"执行命令"开关;命中则设置执行模式并返回 true
static bool MatchExecSwitch(AppFlavor flavor, const std::wstring& arg, ExecMode* execMode, bool* isFileSwitch) {
    if (flavor == AppFlavor::kPowerShell) {
        // pwsh 习惯:-Command 执行后退出,-NoExit 保留窗口,-File 运行脚本
        if (arg == L"-c" || arg == L"-C" || _wcsicmp(arg.c_str(), L"-Command") == 0) {
            *execMode = ExecMode::kCloseAfterRun;
            return true;
        }
        if (arg == L"-k" || arg == L"-K" || _wcsicmp(arg.c_str(), L"-NoExit") == 0) {
            *execMode = ExecMode::kKeepAfterRun;
            return true;
        }
        if (_wcsicmp(arg.c_str(), L"-File") == 0) {
            *execMode = ExecMode::kCloseAfterRun;
            *isFileSwitch = true;
            return true;
        }
    } else if (flavor == AppFlavor::kBash) {
        // bash 习惯:-c 执行后退出;-i 交互(保留窗口,-k 为跨形态统一别名)
        if (arg == L"-c" || arg == L"-C") {
            *execMode = ExecMode::kCloseAfterRun;
            return true;
        }
        if (arg == L"-i" || arg == L"-I" || arg == L"-k" || arg == L"-K") {
            *execMode = ExecMode::kKeepAfterRun;
            return true;
        }
    } else {
        // cmd 习惯:/c 执行后退出,/k 保留窗口
        if (arg == L"/c" || arg == L"-c" || arg == L"/C" || arg == L"-C") {
            *execMode = ExecMode::kCloseAfterRun;
            return true;
        }
        if (arg == L"/k" || arg == L"-k" || arg == L"/K" || arg == L"-K") {
            *execMode = ExecMode::kKeepAfterRun;
            return true;
        }
    }
    return false;
}

// 形态对应的显式开关(用于提权重启时保持形态)
static std::wstring GetFlavorFlag(AppFlavor flavor) {
    if (flavor == AppFlavor::kPowerShell) {
        return L"--pwsh";
    }
    if (flavor == AppFlavor::kBash) {
        return L"--bash";
    }
    return L"--cmd";
}

// ---------------------------------------------------------------------------
// SCM 路径加固应对(Windows 11 新加固)
// 镜像位于用户可写路径的进程,SCM 拒绝其创建/修改/删除服务——
// OpenSCManagerW(CREATE_SERVICE)/ChangeServiceConfig/DeleteService 静默返回
// ACCESS_DENIED,但运行时操作(CONNECT/START/STOP)不受影响。
// 因此 --install/--uninstall 在已提权后,若自身不在管理员可写位置,
// 先中继到规范安装目录的 exe 再执行(部署本来就是安装流程的一部分)。
// ---------------------------------------------------------------------------

// 路径大小写不敏感前缀匹配(要求目录边界:相等或下一字符为 '\')
static bool IsPathUnder(const std::wstring& path, const std::wstring& dir) {
    if (dir.empty() || path.length() < dir.length()) {
        return false;
    }
    if (_wcsnicmp(path.c_str(), dir.c_str(), dir.length()) != 0) {
        return false;
    }
    return path.length() == dir.length() || path[dir.length()] == L'\\';
}

// 自身镜像是否位于管理员可写位置(Program Files / Windows)
static bool IsAdminWritableImagePath() {
    WCHAR selfPath[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
    std::wstring exe = selfPath;

    WCHAR dir[MAX_PATH] = {0};
    if (SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, SHGFP_TYPE_CURRENT, dir) == S_OK &&
        IsPathUnder(exe, dir)) {
        return true;
    }
    if (SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILESX86, nullptr, SHGFP_TYPE_CURRENT, dir) == S_OK &&
        IsPathUnder(exe, dir)) {
        return true;
    }
    UINT len = GetWindowsDirectoryW(dir, MAX_PATH);
    if (len > 0 && len < MAX_PATH && IsPathUnder(exe, dir)) {
        return true;
    }
    return false;
}

// 原始命令行中 argv[0] 之后的参数(原样透传给中继进程,保留全部开关)
static std::wstring OriginalArgsTail() {
    std::wstring cmd = GetCommandLineW();
    if (!cmd.empty() && cmd[0] == L'"') {
        size_t close = cmd.find(L'"', 1);
        if (close != std::wstring::npos) {
            return cmd.substr(close + 1);
        }
    }
    size_t space = cmd.find(L' ');
    if (space != std::wstring::npos) {
        return cmd.substr(space + 1);
    }
    return L"";
}

// 已提权且自身在用户可写路径时,中继到规范安装目录的 exe 执行:
//   forInstall=true :先停占用中的服务,复制自身到目标(即部署),再中继;
//   forInstall=false:目标 exe 已存在则直接中继(卸载不部署新文件)。
// 返回 true 表示已成功中继新进程,调用方应直接退出。
// 注意:本函数自身的 CopyFileW 在装有调用者路径防护类驱动(如 AliPaladin)
// 的机器上会被拒绝——那类机器由 Client::DeployViaService 走服务终端中继
// 部署,本函数仅作为服务不可用(如首次安装)时的兜底。
static bool RelaunchFromAdminWritablePath(AppFlavor flavor, bool forInstall) {
    if (IsAdminWritableImagePath()) {
        return false;
    }

    std::wstring targetExe = Service::GetDefaultInstallExePath(flavor);
    std::wstring targetDir = Service::GetDefaultInstallDir(flavor);

    WCHAR selfPath[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, selfPath, MAX_PATH);

    if (forInstall) {
        if (_wcsicmp(selfPath, targetExe.c_str()) == 0) {
            return false; // 已在目标位置(防御)
        }
        // 目标可能正被运行中的服务占用:先停(STOP 权限不受路径加固限制)
        if (Service::IsRunning(flavor)) {
            Service::Stop(flavor);
            Sleep(800);
        }
        std::error_code ec;
        std::filesystem::create_directories(targetDir, ec);
        // 服务进程退出可能滞后于 STOPPED 状态,复制带重试
        bool copied = false;
        for (int i = 0; i < 4 && !copied; ++i) {
            copied = CopyFileW(selfPath, targetExe.c_str(), FALSE) != FALSE;
            if (!copied) {
                Sleep(600);
            }
        }
        if (!copied) {
            return false; // 复制失败(占用/权限):交回原流程按既有错误路径处理
        }
    } else {
        if (!std::filesystem::exists(targetExe)) {
            return false; // 未安装过:目标不存在,交回原流程
        }
    }

    std::wstring cmdLine = L"\"" + targetExe + L"\"";
    std::wstring args = OriginalArgsTail();
    if (!args.empty()) {
        cmdLine += L" " + args;
    }
    std::vector<WCHAR> buf(cmdLine.begin(), cmdLine.end());
    buf.push_back(L'\0');

    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {0};
    if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return true;
    }
    return false;
}

static std::wstring BuildHelpText(AppFlavor flavor) {
    if (flavor == AppFlavor::kPowerShell) {
        return
            L"APWSH (Admin PowerShell) - 免 UAC 秒开管理员 PowerShell 终端\n\n"
            L"用法:\n"
            L"  apwsh.exe                        在当前目录秒开管理员 PowerShell\n"
            L"                                   (shell 顺序:pwsh → powershell → cmd 自动回退)\n"
            L"  apwsh.exe --wt                   强制用 Windows Terminal 打开\n"
            L"  apwsh.exe --console              强制用普通控制台窗口打开\n"
            L"  apwsh.exe -c <命令>              执行命令后退出 (pwsh -Command 语义)\n"
            L"  apwsh.exe -Command <命令>        同上\n"
            L"  apwsh.exe -k <命令>              执行后保留窗口 (pwsh -NoExit 语义)\n"
            L"  apwsh.exe -NoExit <命令>         同上\n"
            L"  apwsh.exe -File <脚本> [参数]    以管理员运行脚本后退出\n"
            L"  apwsh.exe --cmd                  本次切换为 CMD 形态 (等同 acmd)\n"
            L"  apwsh.exe --bash                 本次切换为 Git Bash 形态 (等同 abash)\n\n"
            L"服务管理:\n"
            L"  apwsh.exe --install / --update   安装或更新 APWSH 后台服务(零 UAC 自我更新)\n"
            L"  apwsh.exe --uninstall            停止并卸载 APWSH 后台服务\n"
            L"  apwsh.exe --start / --stop       启动 / 停止后台服务\n"
            L"  apwsh.exe --install --cmd        安装为 acmd (CMD 形态,相互独立)\n"
            L"  apwsh.exe --install --bash       安装为 abash (Git Bash 形态,相互独立)\n\n"
            L"Grant 模式(自担风险,详见 README 安全模型):\n"
            L"  apwsh.exe --install --grant-admin        标准用户免密开管理员终端(S4U 现造令牌)\n"
            L"  apwsh.exe --install --grant-admin=system 终端以 SYSTEM 身份运行(不碰管理员组)";
    }

    if (flavor == AppFlavor::kBash) {
        return
            L"ABASH (Admin Bash) - 免 UAC 秒开管理员 Git Bash 终端\n\n"
            L"用法:\n"
            L"  abash.exe                在当前目录秒开管理员 Git Bash\n"
            L"                          (需 Git for Windows;未安装时回退 CMD)\n"
            L"  abash.exe --wt           强制用 Windows Terminal 打开\n"
            L"  abash.exe --console      强制用普通控制台窗口打开\n"
            L"  abash.exe -c <命令>      执行命令后退出 (bash -c 语义)\n"
            L"  abash.exe -i <命令>      执行后保留交互窗口 (命令完成后 exec bash)\n"
            L"  abash.exe -k <命令>      同上(-k 为跨形态统一别名)\n"
            L"  abash.exe --cmd          本次切换为 CMD 形态 (等同 acmd)\n"
            L"  abash.exe --pwsh         本次切换为 PowerShell 形态 (等同 apwsh)\n\n"
            L"服务管理:\n"
            L"  abash.exe --install / --update   安装或更新 ABASH 后台服务(零 UAC 自我更新)\n"
            L"  abash.exe --uninstall            停止并卸载 ABASH 后台服务\n"
            L"  abash.exe --start / --stop       启动 / 停止后台服务\n"
            L"  abash.exe --install --cmd        安装为 acmd (CMD 形态,相互独立)\n"
            L"  abash.exe --install --pwsh       安装为 apwsh (PowerShell 形态,相互独立)\n\n"
            L"Grant 模式(自担风险,详见 README 安全模型):\n"
            L"  abash.exe --install --grant-admin        标准用户免密开管理员终端(S4U 现造令牌)\n"
            L"  abash.exe --install --grant-admin=system 终端以 SYSTEM 身份运行(不碰管理员组)";
    }

    return
        L"ACMD (Admit Command) - 免 UAC 秒开管理员 CMD 终端\n\n"
        L"用法:\n"
        L"  acmd.exe                 在当前目录秒开管理员 CMD (优先 Windows Terminal)\n"
        L"  acmd.exe --wt            强制用 Windows Terminal 打开\n"
        L"  acmd.exe --console       强制用普通控制台窗口打开\n"
        L"  acmd.exe /c <命令>       在管理员终端执行命令,执行完后关闭窗口 (cmd /c 语义)\n"
        L"  acmd.exe /k <命令>       在管理员终端执行命令,执行完后保留窗口 (cmd /k 语义)\n"
        L"  acmd.exe -c/-k <命令>    等同于 /c /k\n"
        L"  acmd.exe --pwsh          本次切换为 PowerShell 形态 (等同 apwsh)\n"
        L"  acmd.exe --bash          本次切换为 Git Bash 形态 (等同 abash)\n\n"
        L"服务管理:\n"
        L"  acmd.exe --install / --update  安装或更新 ACMD 后台服务(零 UAC 自我更新)\n"
        L"  acmd.exe --uninstall     停止并卸载 ACMD 后台服务\n"
        L"  acmd.exe --start / --stop\n"
        L"  acmd.exe --install --pwsh    安装为 apwsh (PowerShell 形态,相互独立)\n"
        L"  acmd.exe --install --bash    安装为 abash (Git Bash 形态,相互独立)\n\n"
        L"Grant 模式(自担风险,详见 README 安全模型):\n"
        L"  acmd.exe --install --grant-admin        标准用户免密开管理员终端(S4U 现造令牌)\n"
        L"  acmd.exe --install --grant-admin=system 终端以 SYSTEM 身份运行(不碰管理员组)";
}

// 从原始命令行提取执行开关之后的全部内容,保留原始双引号与特殊符号
static std::wstring ExtractCustomCommand(
    const std::vector<std::wstring>& args,
    int cmdSwitchArgIndex,
    bool isFileSwitch
) {
    std::wstring customCommand;

    std::wstring rawCmdLine = GetCommandLineW();
    const auto& switchStr = args[static_cast<size_t>(cmdSwitchArgIndex)];
    size_t pos = 0;
    while ((pos = rawCmdLine.find(switchStr, pos)) != std::wstring::npos) {
        // 确保找到的是独立参数(前后是空格或边界)
        bool leftBoundary = (pos == 0 || iswspace(rawCmdLine[pos - 1]));
        bool rightBoundary = (pos + switchStr.length() >= rawCmdLine.length() || iswspace(rawCmdLine[pos + switchStr.length()]));
        if (leftBoundary && rightBoundary) {
            size_t cmdStart = pos + switchStr.length();
            while (cmdStart < rawCmdLine.length() && iswspace(rawCmdLine[cmdStart])) {
                cmdStart++;
            }
            if (cmdStart < rawCmdLine.length()) {
                customCommand = rawCmdLine.substr(cmdStart);
            }
            break;
        }
        pos += switchStr.length();
    }

    // 如果通过原始命令行查找失败,回退到 argv 拼接
    if (customCommand.empty() && static_cast<size_t>(cmdSwitchArgIndex + 1) < args.size()) {
        for (size_t i = static_cast<size_t>(cmdSwitchArgIndex + 1); i < args.size(); ++i) {
            if (!customCommand.empty()) {
                customCommand += L" ";
            }
            if (args[i].find(L' ') != std::wstring::npos) {
                customCommand += L"\"" + args[i] + L"\"";
            } else {
                customCommand += args[i];
            }
        }
    }

    // -File 开关:把开关名补回命令开头,pwsh 侧原样透传
    if (isFileSwitch && !customCommand.empty()) {
        customCommand = L"-File " + customCommand;
    }

    // 原样透传,不脱任何引号:带空格路径与内层引号由各 shell 分支自行包裹
    // (cmd 分支外层包一对引号交给 cmd /c 引号规则,见 terminal_detector.cpp)

    return customCommand;
}

int WINAPI wWinMain(
    HINSTANCE hInstance,
    HINSTANCE hPrevInstance,
    LPWSTR lpCmdLine,
    int nShowCmd
) {
    (void)hInstance;
    (void)hPrevInstance;
    (void)lpCmdLine;
    (void)nShowCmd;

    auto args = GetCommandLineArgs();

    // 1. 服务模式:当以 -service 参数启动时(由 SCM 调用),形态由 exe 名称决定。
    //    Grant 模式参数(-grant/-grantsystem)由 --install --grant-admin 写入 binPath。
    if (args.size() > 1 && (args[1] == L"-service" || args[1] == L"--service")) {
        GrantMode grantMode = GrantMode::kOff;
        for (size_t i = 2; i < args.size(); ++i) {
            if (args[i] == L"-grant") {
                grantMode = GrantMode::kUac;
            } else if (args[i] == L"-grantsystem") {
                grantMode = GrantMode::kSystem;
            }
        }
        Service::RunService(DetectFlavorFromModule(), grantMode);
        return 0;
    }

    // 2. 解析全局开关:形态(--cmd/--pwsh)、终端宿主(--wt/--console)与 Grant 模式
    AppFlavor flavor = DetectFlavorFromModule();
    TerminalHost terminalHost = TerminalHost::kAuto;
    GrantMode grantMode = GrantMode::kOff;
    std::wstring verb; // install / uninstall / start / stop / help

    ExecMode execMode = ExecMode::kInteractive;
    int cmdSwitchArgIndex = -1;
    bool isFileSwitch = false;

    for (size_t i = 1; i < args.size(); ++i) {
        const auto& arg = args[i];

        if (cmdSwitchArgIndex != -1) {
            break; // 执行开关之后的所有内容都属于命令,停止解析
        }

        if (arg == L"--cmd" || arg == L"-cmd") {
            flavor = AppFlavor::kCmd;
        } else if (arg == L"--pwsh" || arg == L"-pwsh" || arg == L"--ps" || arg == L"-ps") {
            flavor = AppFlavor::kPowerShell;
        } else if (arg == L"--bash" || arg == L"-bash" || arg == L"--sh" || arg == L"-sh") {
            flavor = AppFlavor::kBash;
        } else if (arg == L"--wt" || arg == L"-wt") {
            terminalHost = TerminalHost::kWT;
        } else if (arg == L"--console" || arg == L"--no-wt") {
            terminalHost = TerminalHost::kConsole;
        } else if (arg == L"--grant-admin" || arg == L"-grant-admin") {
            grantMode = GrantMode::kUac;
        } else if (arg == L"--grant-admin=system" || arg == L"-grant-admin=system" || arg == L"--grant-system") {
            grantMode = GrantMode::kSystem;
        } else if (verb.empty()) {
            if (arg == L"-install" || arg == L"--install" || arg == L"/install" ||
                arg == L"--update" || arg == L"-update" || arg == L"/update") {
                verb = L"install";
            } else if (arg == L"-uninstall" || arg == L"--uninstall" || arg == L"/uninstall") {
                verb = L"uninstall";
            } else if (arg == L"-start" || arg == L"--start" || arg == L"/start") {
                verb = L"start";
            } else if (arg == L"-stop" || arg == L"--stop" || arg == L"/stop") {
                verb = L"stop";
            } else if (arg == L"--help" || arg == L"-h" || arg == L"/?" || arg == L"-?") {
                verb = L"help";
            } else if (MatchExecSwitch(flavor, arg, &execMode, &isFileSwitch)) {
                cmdSwitchArgIndex = static_cast<int>(i);
            }
        }
    }

    // 安装器开关:HKLM\SOFTWARE\ACMD\UseWT(安装页勾选"使用 Windows Terminal",
    // 默认不勾 = 提权终端一律控制台宿主,规避部分机器打包应用窗口异常)。
    // 显式 --wt/--console 参数优先于该开关。
    if (terminalHost == TerminalHost::kAuto) {
        DWORD useWt = 0;
        DWORD cb = sizeof(useWt);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ACMD", L"UseWT",
                         RRF_RT_REG_DWORD, nullptr, &useWt, &cb) != ERROR_SUCCESS || useWt != 1) {
            terminalHost = TerminalHost::kConsole;
        }
    }

    const FlavorInfo& fl = GetFlavorInfo(flavor);

    // 3. 服务管理动词:--cmd/--pwsh 决定操作哪个形态的独立服务
    if (verb == L"install") {
        // Grant 开关必须穿透提权重启的参数链,否则提权后丢失
        std::wstring grantFlag;
        if (grantMode == GrantMode::kUac) {
            grantFlag = L" --grant-admin";
        } else if (grantMode == GrantMode::kSystem) {
            grantFlag = L" --grant-admin=system";
        }
        // 自身在用户可写路径:优先经服务终端中继部署(零 UAC,且免疫调用者
        // 镜像路径防护类驱动——如 AliPaladin:用户路径进程即使提权,写
        // Program Files / 建/改服务也会被静默拒绝,连其子进程都被连坐)。
        // 服务未安装(首次安装)或不可用时走下方旧链。
        if (!IsAdminWritableImagePath() && Client::DeployViaService(flavor, true, grantFlag)) {
            return 0;
        }
        if (!UACBypass::IsElevated()) {
            // 优先走本形态服务的自我提权通道(零 UAC),失败再回退 ICMLuaUtil/runas
            if (Client::ElevateSelfViaService(flavor, GetFlavorFlag(flavor) + L" --install" + grantFlag)) {
                return 0;
            }
            if (UACBypass::ElevateAndRelaunch(GetFlavorFlag(flavor) + L" --install" + grantFlag)) {
                return 0;
            }
        }
        // 兜底迁移(对无路径防护驱动的机器有效):复制自身到规范安装目录
        // 并从受信路径重新执行安装——部署本来就是安装流程的一部分。
        if (RelaunchFromAdminWritablePath(flavor, true)) {
            return 0;
        }
        return Service::Install(flavor, grantMode) ? 0 : 1;
    }

    if (verb == L"uninstall") {
        // 同安装:优先经服务终端中继,由已在受信路径的目标 exe 执行卸载
        // (卸载不做复制;目标不存在时 DeployViaService 因服务不可用自然失败)
        if (!IsAdminWritableImagePath() && Client::DeployViaService(flavor, false)) {
            return 0;
        }
        if (!UACBypass::IsElevated()) {
            // 优先走本形态服务的自我提权通道(零 UAC),失败再回退 ICMLuaUtil/runas
            if (Client::ElevateSelfViaService(flavor, GetFlavorFlag(flavor) + L" --uninstall")) {
                return 0;
            }
            if (UACBypass::ElevateAndRelaunch(GetFlavorFlag(flavor) + L" --uninstall")) {
                return 0;
            }
        }
        // 同上:删除服务注册同样受路径加固限制,中继到已安装的 exe 执行
        if (RelaunchFromAdminWritablePath(flavor, false)) {
            return 0;
        }
        if (Service::Uninstall(flavor)) {
            std::wstring msg = std::wstring(fl.productName) + L" 服务已成功停止并卸载。";
            MessageBoxW(nullptr, msg.c_str(), L"ACMD 卸载成功", MB_ICONINFORMATION | MB_OK);
            return 0;
        }
        MessageBoxW(nullptr, L"卸载服务失败,请重试!", L"ACMD 错误", MB_ICONERROR | MB_OK);
        return 1;
    }

    if (verb == L"start") {
        if (!UACBypass::IsElevated()) {
            // 优先走本形态服务的自我提权通道(零 UAC),失败再回退 ICMLuaUtil/runas
            if (Client::ElevateSelfViaService(flavor, GetFlavorFlag(flavor) + L" --start")) {
                return 0;
            }
            if (UACBypass::ElevateAndRelaunch(GetFlavorFlag(flavor) + L" --start")) {
                return 0;
            }
        }
        Service::Start(flavor);
        return 0;
    }

    if (verb == L"stop") {
        if (!UACBypass::IsElevated()) {
            // 优先走本形态服务的自我提权通道(零 UAC),失败再回退 ICMLuaUtil/runas
            if (Client::ElevateSelfViaService(flavor, GetFlavorFlag(flavor) + L" --stop")) {
                return 0;
            }
            if (UACBypass::ElevateAndRelaunch(GetFlavorFlag(flavor) + L" --stop")) {
                return 0;
            }
        }
        Service::Stop(flavor);
        return 0;
    }

    if (verb == L"help") {
        MessageBoxW(nullptr, BuildHelpText(flavor).c_str(), L"ACMD 帮助说明", MB_ICONINFORMATION | MB_OK);
        return 0;
    }

    // 4. 客户端启动模式:提取执行开关之后的自定义命令
    std::wstring customCommand;
    if (cmdSwitchArgIndex != -1) {
        customCommand = ExtractCustomCommand(args, cmdSwitchArgIndex, isFileSwitch);
    }

    // 5. 长度校验:超长命令直接报错,绝不截断后以管理员权限执行
    if (customCommand.size() >= kMaxCustomCommand) {
        MessageBoxW(
            nullptr,
            L"要执行的命令过长(超过 2047 字符),已取消执行。\n请缩短命令或改用脚本文件。",
            L"ACMD 错误",
            MB_ICONERROR | MB_OK
        );
        return 1;
    }

    // 6. 获取当前调用方目录
    WCHAR curDir[MAX_PATH] = {0};
    GetCurrentDirectoryW(MAX_PATH, curDir);
    std::wstring workDir = curDir;

    // 7. 启动
    DWORD pipeError = 0;
    bool success = Client::Launch(flavor, terminalHost, execMode, customCommand, workDir, nullptr, &pipeError);

    if (!success) {
        std::wstring msg = L"未能成功启动管理员终端。\n提示:如果是首次运行,请先执行 " +
                           std::wstring(fl.exeName) + L" --install 安装后台服务。";
        if (pipeError != 0) {
            msg += L"\n后台服务返回错误码: " + std::to_wstring(pipeError);
        }
        MessageBoxW(nullptr, msg.c_str(), L"ACMD 启动失败", MB_ICONERROR | MB_OK);
        return 1;
    }

    return 0;
}
