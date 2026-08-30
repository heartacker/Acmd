#include "terminal_detector.h"
#include <filesystem>
#include <vector>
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
            // 访问 WindowsApps 可能受到权限限制，忽略异常
        }
    }

    return false;
}

std::wstring TerminalDetector::GetSystemCmdPath() {
    WCHAR sysDir[MAX_PATH] = {0};
    GetSystemDirectoryW(sysDir, MAX_PATH);
    return std::wstring(sysDir) + L"\\cmd.exe";
}

std::wstring TerminalDetector::BuildCommandLine(
    TerminalPreference preference,
    ExecMode execMode,
    const std::wstring& customCommand,
    const std::wstring& workingDirectory,
    std::wstring* outTerminalName
) {
    bool useWT = false;

    if (preference == TerminalPreference::kForceWT) {
        useWT = true;
    } else if (preference == TerminalPreference::kForceCMD) {
        useWT = false;
    } else if (preference == TerminalPreference::kAuto) {
        useWT = IsWindowsTerminalAvailable();
    }

    std::wstring cmdSwitch = (execMode == ExecMode::kCloseAfterRun) ? L"/c" : L"/k";
    std::wstring cmdLine;

    if (useWT) {
        if (outTerminalName) {
            *outTerminalName = L"Windows Terminal (wt.exe)";
        }

        std::wstring wtPath = L"wt.exe";
        cmdLine = L"\"" + wtPath + L"\"";

        if (!workingDirectory.empty()) {
            cmdLine += L" -d \"" + workingDirectory + L"\"";
        }

        if (!customCommand.empty()) {
            cmdLine += L" cmd.exe " + cmdSwitch + L" " + customCommand;
        }
    } else {
        if (outTerminalName) {
            *outTerminalName = L"Command Prompt (cmd.exe)";
        }

        std::wstring cmdPath = GetSystemCmdPath();
        cmdLine = L"\"" + cmdPath + L"\"";

        if (!customCommand.empty()) {
            cmdLine += L" " + cmdSwitch + L" " + customCommand;
        }
    }

    return cmdLine;
}

} // namespace ACMD