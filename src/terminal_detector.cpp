#include "terminal_detector.h"
#include <filesystem>
#include <cwctype>
#include <shlwapi.h>

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "advapi32.lib")

namespace ACMD {

bool TerminalDetector::IsWindowsTerminalAvailable(std::wstring* outPath) {
    // 1. 尝试从 PATH 环境中搜索 wt.exe
    WCHAR pathBuf[MAX_PATH] = {0};
    if (SearchPathW(nullptr, L"wt.exe", nullptr, MAX_PATH, pathBuf, nullptr) > 0) {
        if (outPath) {
            *outPath = pathBuf;
        }
        return true;
    }

    // 2. 尝试从 %LOCALAPPDATA%\Microsoft\WindowsApps\wt.exe 探测
    WCHAR localAppBuf[MAX_PATH] = {0};
    if (ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Microsoft\\WindowsApps\\wt.exe", localAppBuf, MAX_PATH) > 0) {
        if (PathFileExistsW(localAppBuf)) {
            if (outPath) {
                *outPath = localAppBuf;
            }
            return true;
        }
    }

    // 3. 尝试从 ProgramFiles\WindowsApps 探测
    WCHAR progFilesBuf[MAX_PATH] = {0};
    if (ExpandEnvironmentStringsW(L"%ProgramFiles%\\WindowsApps", progFilesBuf, MAX_PATH) > 0) {
        try {
            if (std::filesystem::exists(progFilesBuf)) {
                for (const auto& entry : std::filesystem::directory_iterator(progFilesBuf)) {
                    if (entry.is_directory()) {
                        auto name = entry.path().filename().wstring();
                        if (name.find(L"Microsoft.WindowsTerminal") != std::wstring::npos) {
                            auto wtExe = entry.path() / L"wt.exe";
                            if (std::filesystem::exists(wtExe)) {
                                if (outPath) {
                                    *outPath = wtExe.wstring();
                                }
                                return true;
                            }
                        }
                    }
                }
            }
        } catch (...) {
            // 访问 WindowsApps 可能受到权限限制,忽略异常
        }
    }

    return false;
}

std::wstring TerminalDetector::GetSystemCmdPath() {
    WCHAR sysDir[MAX_PATH] = {0};
    GetSystemDirectoryW(sysDir, MAX_PATH);
    return std::wstring(sysDir) + L"\\cmd.exe";
}

bool TerminalDetector::ResolvePowerShellPath(std::wstring* outPath, bool* outIsCore) {
    // 1. PATH 中的 pwsh.exe (PowerShell 7+)
    WCHAR pathBuf[MAX_PATH] = {0};
    if (SearchPathW(nullptr, L"pwsh.exe", nullptr, MAX_PATH, pathBuf, nullptr) > 0) {
        if (outPath) *outPath = pathBuf;
        if (outIsCore) *outIsCore = true;
        return true;
    }

    // 2. %ProgramFiles%\PowerShell\7\bin\pwsh.exe(机器级安装)
    WCHAR ps7Buf[MAX_PATH] = {0};
    if (ExpandEnvironmentStringsW(L"%ProgramFiles%\\PowerShell\\7\\bin\\pwsh.exe", ps7Buf, MAX_PATH) > 0 &&
        PathFileExistsW(ps7Buf)) {
        if (outPath) *outPath = ps7Buf;
        if (outIsCore) *outIsCore = true;
        return true;
    }

    // 3. 回退:系统自带 Windows PowerShell 5.1(任何 Windows 都有)
    WCHAR sysDir[MAX_PATH] = {0};
    if (GetSystemDirectoryW(sysDir, MAX_PATH) > 0) {
        std::wstring winPs = std::wstring(sysDir) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
        if (PathFileExistsW(winPs.c_str())) {
            if (outPath) *outPath = winPs;
            if (outIsCore) *outIsCore = false;
            return true;
        }
    }

    return false;
}

bool TerminalDetector::ResolveBashPath(std::wstring* outPath) {
    // 在给定 Git 安装根目录下找 bash.exe(bin 包装器优先,usr\bin 兜底)
    auto tryGitRoot = [outPath](const std::wstring& root) -> bool {
        if (root.empty()) {
            return false;
        }
        for (PCWSTR sub : { L"\\bin\\bash.exe", L"\\usr\\bin\\bash.exe" }) {
            std::wstring cand = root + sub;
            if (PathFileExistsW(cand.c_str())) {
                if (outPath) {
                    *outPath = cand;
                }
                return true;
            }
        }
        return false;
    };

    // 0. 注册表:Git for Windows 安装器写入 InstallPath(HKLM/HKCU,自定义盘符也能命中)
    for (HKEY hive : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER }) {
        WCHAR regBuf[MAX_PATH] = {0};
        DWORD cb = sizeof(regBuf) - sizeof(WCHAR);
        if (RegGetValueW(hive, L"SOFTWARE\\GitForWindows", L"InstallPath", RRF_RT_REG_SZ, nullptr, regBuf, &cb) == ERROR_SUCCESS && regBuf[0]) {
            std::wstring root = regBuf;
            while (!root.empty() && (root.back() == L'\\' || root.back() == L' ')) {
                root.pop_back();
            }
            if (tryGitRoot(root)) {
                return true;
            }
        }
    }

    // 1. PATH 中的 bash.exe(Git for Windows 通常已把 Git\bin 加入 PATH)
    WCHAR pathBuf[MAX_PATH] = {0};
    if (SearchPathW(nullptr, L"bash.exe", nullptr, MAX_PATH, pathBuf, nullptr) > 0) {
        // 排除 System32 的 WSL bash(C:\Windows\System32\bash.exe——那是 WSL 启动器,
        // 提权语义与 Windows 令牌完全解耦,不是本形态的目标)
        if (wcsstr(pathBuf, L"System32") == nullptr) {
            if (outPath) *outPath = pathBuf;
            return true;
        }
    }

    // 2. %ProgramFiles%\Git\bin\bash.exe(64 位标准安装位置)
    WCHAR gitBuf[MAX_PATH] = {0};
    if (ExpandEnvironmentStringsW(L"%ProgramFiles%\\Git\\bin\\bash.exe", gitBuf, MAX_PATH) > 0 &&
        PathFileExistsW(gitBuf)) {
        if (outPath) *outPath = gitBuf;
        return true;
    }

    // 3. %ProgramFiles(x86)%\Git\bin\bash.exe(32 位 Git 安装位置)
    WCHAR gitBuf2[MAX_PATH] = {0};
    if (ExpandEnvironmentStringsW(L"%ProgramFiles(x86)%\\Git\\bin\\bash.exe", gitBuf2, MAX_PATH) > 0 &&
        PathFileExistsW(gitBuf2)) {
        if (outPath) *outPath = gitBuf2;
        return true;
    }

    // 4. %LocalAppData%\Programs\Git\bin\bash.exe(用户级安装位置)
    WCHAR gitBuf3[MAX_PATH] = {0};
    if (ExpandEnvironmentStringsW(L"%LocalAppData%\\Programs\\Git\\bin\\bash.exe", gitBuf3, MAX_PATH) > 0 &&
        PathFileExistsW(gitBuf3)) {
        if (outPath) *outPath = gitBuf3;
        return true;
    }

    // 5. 全盘符扫描:Git 装在非 C 盘(如 D:\Program Files\Git)或根目录
    WCHAR driveList[512] = {0};
    if (GetLogicalDriveStringsW(511, driveList) > 0 && driveList[0]) {
        for (WCHAR* p = driveList; *p; p += wcslen(p) + 1) {
            if (GetDriveTypeW(p) != DRIVE_FIXED) {
                continue;
            }
            std::wstring drive = p;
            if (drive.size() < 2) {
                continue;
            }
            std::wstring letter = drive.substr(0, 2); // "D:"
            for (PCWSTR rel : { L"\\Program Files\\Git", L"\\Program Files (x86)\\Git", L"\\Git" }) {
                if (tryGitRoot(letter + rel)) {
                    return true;
                }
            }
        }
    }

    return false;
}

ShellTarget TerminalDetector::ResolveShell(ShellKind shell) {
    ShellTarget target;
    if (shell == ShellKind::kPowerShell) {
        if (ResolvePowerShellPath(&target.path, &target.isPsCore)) {
            target.kind = ShellKind::kPowerShell;
            return target;
        }
        // pwsh 与 powershell 均不可用:最终回退系统 cmd.exe(任何 Windows 都存在)
        target.path = GetSystemCmdPath();
        target.isPsCore = false;
        target.kind = ShellKind::kCmd;
        return target;
    }
    if (shell == ShellKind::kBash) {
        if (ResolveBashPath(&target.path)) {
            target.kind = ShellKind::kBash;
            target.isPsCore = false;
            return target;
        }
        // Git Bash 不可用(Git for Windows 未安装):回退系统 cmd.exe
        target.path = GetSystemCmdPath();
        target.isPsCore = false;
        target.kind = ShellKind::kCmd;
        return target;
    }
    target.path = GetSystemCmdPath();
    target.isPsCore = false;
    target.kind = ShellKind::kCmd;
    return target;
}

ShellKind TerminalDetector::ShellKindFromPath(const std::wstring& path) {
    PCWSTR base = PathFindFileNameW(path.c_str());
    if (_wcsicmp(base, L"cmd.exe") == 0) {
        return ShellKind::kCmd;
    }
    if (_wcsicmp(base, L"bash.exe") == 0) {
        return ShellKind::kBash;
    }
    return ShellKind::kPowerShell;
}

// 判断 s 是否以 token 开头且 token 后是边界(空格或结尾),忽略大小写
static bool StartsWithSwitchToken(const std::wstring& s, const wchar_t* token) {
    const size_t len = wcslen(token);
    if (s.size() < len || _wcsnicmp(s.c_str(), token, len) != 0) {
        return false;
    }
    return s.size() == len || iswspace(s[len]);
}

std::wstring TerminalDetector::BuildShellArgs(ShellKind shell, ExecMode execMode, const std::wstring& customCommand, bool wrapCmdCommand) {
    if (customCommand.empty()) {
        return L"";
    }

    if (shell == ShellKind::kPowerShell) {
        // 用户原文已以 -Command / -File 开头时原样透传,避免重复拼接
        if (StartsWithSwitchToken(customCommand, L"-Command") || StartsWithSwitchToken(customCommand, L"-File")) {
            return (execMode == ExecMode::kKeepAfterRun) ? L"-NoExit " + customCommand : customCommand;
        }
        if (execMode == ExecMode::kKeepAfterRun) {
            return L"-NoExit -Command " + customCommand;
        }
        return L"-Command " + customCommand;
    }

    if (shell == ShellKind::kBash) {
        // bash 习惯:-c 的命令必须是"单个参数"(含重定向/管道/&& 都由 bash 解释),
        // 原样文本未自带引号时包裹之;已带引号则原样透传。
        std::wstring cmd = customCommand;
        bool quoted = (cmd.size() >= 2 && cmd.front() == L'"' && cmd.back() == L'"');
        if (!quoted) {
            cmd = L"\"" + cmd + L"\"";
        }
        if (execMode == ExecMode::kKeepAfterRun) {
            // 保留窗口:命令结束后接力交互 bash(exec 必须在引号内)
            if (quoted) {
                cmd = cmd.substr(0, cmd.size() - 1) + L"; exec bash\"";
            } else {
                cmd.insert(cmd.size() - 1, L"; exec bash");
            }
        }
        return L"-c " + cmd;
    }

    // cmd:/c 执行完退出,/k 保留窗口
    std::wstring cmdSwitch = (execMode == ExecMode::kCloseAfterRun) ? L"/c" : L"/k";
    if (wrapCmdCommand) {
        // 仅复合命令(引号数 > 2)需要外层保护:cmd /c 引号规则2会剥掉尾段自己的
        // 首尾引号导致破碎,外层包一对后剥掉的只是保护层,原文原样执行(矩阵 H/I)。
        // 引号数 <= 2 的原文(含重定向/管道)必须保持原样:规则2会正确剥离首尾引号,
        // 而外层包裹反而会把重定向符一起包进"程序名"导致失效(远端实测案例)。
        DWORD quoteCount = 0;
        for (wchar_t ch : customCommand) {
            if (ch == L'"') {
                quoteCount++;
            }
        }
        if (quoteCount > 2) {
            return cmdSwitch + L" \"" + customCommand + L"\"";
        }
    }
    return cmdSwitch + L" " + customCommand;
}

std::wstring TerminalDetector::BuildCommandLine(
    const std::wstring& shellPath,
    ShellKind shell,
    TerminalHost host,
    ExecMode execMode,
    const std::wstring& customCommand,
    const std::wstring& workingDirectory,
    const std::wstring& terminalExePath,
    std::wstring* outTerminalName
) {
    bool useWT = false;
    if (host == TerminalHost::kWT) {
        useWT = true;
    } else if (host == TerminalHost::kConsole) {
        useWT = false;
    } else {
        // 服务端(SYSTEM 上下文)看不到用户级 wt 别名;客户端传入的完整路径优先
        useWT = !terminalExePath.empty() || IsWindowsTerminalAvailable();
    }

    // WT 路径:原文交由 wt 的 argv 重组正确加引号;裸控制台路径:cmd /c 引号规则
    // 会剥引号,需外层保护(见 BuildShellArgs 的 wrapCmdCommand 说明)
    std::wstring shellArgs = BuildShellArgs(shell, execMode, customCommand, /*wrapCmdCommand=*/!useWT);

    std::wstring shellName;
    if (shell == ShellKind::kPowerShell) {
        PCWSTR base = PathFindFileNameW(shellPath.c_str());
        shellName = (_wcsicmp(base, L"pwsh.exe") == 0) ? L"PowerShell 7 (pwsh.exe)"
                                                       : L"Windows PowerShell (powershell.exe)";
    } else if (shell == ShellKind::kBash) {
        shellName = L"Git Bash (bash.exe)";
    } else {
        shellName = L"Command Prompt (cmd.exe)";
    }

    std::wstring cmdLine;
    if (useWT) {
        cmdLine = L"\"" + (terminalExePath.empty() ? std::wstring(L"wt.exe") : terminalExePath) + L"\"";
        if (!workingDirectory.empty()) {
            cmdLine += L" -d \"" + workingDirectory + L"\"";
        }
        cmdLine += L" \"" + shellPath + L"\"";
        if (!shellArgs.empty()) {
            cmdLine += L" " + shellArgs;
        }
        if (outTerminalName) {
            *outTerminalName = L"Windows Terminal + " + shellName;
        }
    } else {
        cmdLine = L"\"" + shellPath + L"\"";
        if (!shellArgs.empty()) {
            cmdLine += L" " + shellArgs;
        }
        if (outTerminalName) {
            *outTerminalName = shellName;
        }
    }

    return cmdLine;
}

} // namespace ACMD
