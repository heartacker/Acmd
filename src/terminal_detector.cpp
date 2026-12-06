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
    target.path = GetSystemCmdPath();
    target.isPsCore = false;
    target.kind = ShellKind::kCmd;
    return target;
}

ShellKind TerminalDetector::ShellKindFromPath(const std::wstring& path) {
    PCWSTR base = PathFindFileNameW(path.c_str());
    return (_wcsicmp(base, L"cmd.exe") == 0) ? ShellKind::kCmd : ShellKind::kPowerShell;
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
    std::wstring* outTerminalName
) {
    bool useWT = false;
    if (host == TerminalHost::kWT) {
        useWT = true;
    } else if (host == TerminalHost::kConsole) {
        useWT = false;
    } else {
        useWT = IsWindowsTerminalAvailable();
    }

    std::wstring shellArgs = BuildShellArgs(shell, execMode, customCommand);

    std::wstring shellName;
    if (shell == ShellKind::kPowerShell) {
        PCWSTR base = PathFindFileNameW(shellPath.c_str());
        shellName = (_wcsicmp(base, L"pwsh.exe") == 0) ? L"PowerShell 7 (pwsh.exe)"
                                                       : L"Windows PowerShell (powershell.exe)";
    } else {
        shellName = L"Command Prompt (cmd.exe)";
    }

    std::wstring cmdLine;
    if (useWT) {
        cmdLine = L"\"wt.exe\"";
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
