#include "terminal_detector.h"
#include <filesystem>
#include <cwctype>
#include <shlwapi.h>

#pragma comment(lib, "shlwapi.lib")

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

std::wstring TerminalDetector::BuildShellArgs(ShellKind shell, ExecMode execMode, const std::wstring& customCommand) {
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
    return cmdSwitch + L" " + customCommand;
}

std::wstring TerminalDetector::BuildCommandLine(
    const std::wstring& shellPath,
    ShellKind shell,
    TerminalHost host,
    ExecMode execMode,
    const std::wstring& customCommand,
    const std::wstring& workingDirectory,
    std::wstring* outTerminalName,
    const std::wstring& wtExecutable
) {
    bool useWT = false;
    if (host == TerminalHost::kConsole) {
        useWT = false;
    } else {
        // kWT 强制与 kAuto 均以调用方解析出的 wt 全路径为准;拿不到时降级
        // 普通控制台(SYSTEM 服务环境解析不到每用户别名,硬编码 "wt.exe"
        // 会让 CreateProcessAsUserW 直接 ERROR_FILE_NOT_FOUND)。
        useWT = !wtExecutable.empty();
    }

    std::wstring shellArgs = BuildShellArgs(shell, execMode, customCommand);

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
        cmdLine = L"\"" + wtExecutable + L"\"";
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
