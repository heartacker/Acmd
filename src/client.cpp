#include "client.h"
#include "service.h"
#include "terminal_detector.h"
#include <shellapi.h>
#include <iostream>

#pragma comment(lib, "shell32.lib")

namespace ACMD {

bool Client::Launch(
    TerminalPreference preference,
    ExecMode execMode,
    const std::wstring& customCommand,
    const std::wstring& workingDirectory,
    std::wstring* outLaunchedTerminal
) {
    // 1. 优先尝试通过命名管道零 UAC 请求后台服务
    if (LaunchViaPipe(preference, execMode, customCommand, workingDirectory, outLaunchedTerminal)) {
        return true;
    }

    // 2. 如果服务未启动，尝试启动服务并重试一次管道连接
    if (!Service::IsRunning()) {
        Service::Start();
        Sleep(300);
        if (LaunchViaPipe(preference, execMode, customCommand, workingDirectory, outLaunchedTerminal)) {
            return true;
        }
    }

    // 3. 服务未安装或无法连接时，执行降级回退 (带 UAC 弹窗)
    return LaunchFallback(preference, execMode, customCommand, workingDirectory, outLaunchedTerminal);
}

bool Client::LaunchViaPipe(
    TerminalPreference preference,
    ExecMode execMode,
    const std::wstring& customCommand,
    const std::wstring& workingDirectory,
    std::wstring* outLaunchedTerminal
) {
    if (!WaitNamedPipeW(kPipeName, 500)) {
        return false;
    }

    HANDLE hPipe = CreateFileW(
        kPipeName,
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr
    );

    if (hPipe == INVALID_HANDLE_VALUE) {
        return false;
    }

    LaunchRequest req = {0};
    req.structSize = sizeof(req);
    req.preference = preference;
    req.execMode = execMode;

    // 获取当前工作目录（如果调用者未显式传递）
    std::wstring effectiveWorkDir = workingDirectory;
    if (effectiveWorkDir.empty()) {
        WCHAR curDir[MAX_PATH] = {0};
        GetCurrentDirectoryW(MAX_PATH, curDir);
        effectiveWorkDir = curDir;
    }

    wcsncpy_s(req.workingDirectory, effectiveWorkDir.c_str(), _TRUNCATE);
    wcsncpy_s(req.customCommand, customCommand.c_str(), _TRUNCATE);

    DWORD bytesWritten = 0;
    if (!WriteFile(hPipe, &req, sizeof(req), &bytesWritten, nullptr) || bytesWritten != sizeof(req)) {
        CloseHandle(hPipe);
        return false;
    }

    LaunchResponse resp = {0};
    DWORD bytesRead = 0;
    BOOL readOk = ReadFile(hPipe, &resp, sizeof(resp), &bytesRead, nullptr);
    CloseHandle(hPipe);

    if (readOk && resp.success) {
        if (outLaunchedTerminal) {
            *outLaunchedTerminal = resp.launchedTerminal;
        }
        return true;
    }

    return false;
}

bool Client::LaunchFallback(
    TerminalPreference preference,
    ExecMode execMode,
    const std::wstring& customCommand,
    const std::wstring& workingDirectory,
    std::wstring* outLaunchedTerminal
) {
    bool useWT = false;

    if (preference == TerminalPreference::kForceWT) {
        useWT = true;
    } else if (preference == TerminalPreference::kForceCMD) {
        useWT = false;
    } else if (preference == TerminalPreference::kAuto) {
        useWT = TerminalDetector::IsWindowsTerminalAvailable();
    }

    std::wstring effectiveWorkDir = workingDirectory;
    if (effectiveWorkDir.empty()) {
        WCHAR curDir[MAX_PATH] = {0};
        GetCurrentDirectoryW(MAX_PATH, curDir);
        effectiveWorkDir = curDir;
    }

    std::wstring cmdSwitch = (execMode == ExecMode::kCloseAfterRun) ? L"/c" : L"/k";
    HINSTANCE hInst = nullptr;

    if (useWT) {
        if (outLaunchedTerminal) {
            *outLaunchedTerminal = L"Windows Terminal (Fallback RunAs)";
        }

        std::wstring params;
        if (!effectiveWorkDir.empty()) {
            params += L"-d \"" + effectiveWorkDir + L"\"";
        }
        if (!customCommand.empty()) {
            if (!params.empty()) params += L" ";
            params += L"cmd.exe " + cmdSwitch + L" " + customCommand;
        }

        hInst = ShellExecuteW(
            nullptr,
            L"runas",
            L"wt.exe",
            params.empty() ? nullptr : params.c_str(),
            effectiveWorkDir.empty() ? nullptr : effectiveWorkDir.c_str(),
            SW_SHOWNORMAL
        );
    } else {
        if (outLaunchedTerminal) {
            *outLaunchedTerminal = L"Command Prompt (Fallback RunAs)";
        }

        std::wstring params;
        if (!customCommand.empty()) {
            params = cmdSwitch + L" " + customCommand;
        }

        std::wstring cmdPath = TerminalDetector::GetSystemCmdPath();
        hInst = ShellExecuteW(
            nullptr,
            L"runas",
            cmdPath.c_str(),
            params.empty() ? nullptr : params.c_str(),
            effectiveWorkDir.empty() ? nullptr : effectiveWorkDir.c_str(),
            SW_SHOWNORMAL
        );
    }

    return (reinterpret_cast<INT_PTR>(hInst) > 32);
}

} // namespace ACMD