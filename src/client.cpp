#include "client.h"
#include "service.h"
#include "terminal_detector.h"
#include <shellapi.h>

#pragma comment(lib, "shell32.lib")

namespace ACMD {

bool Client::Launch(
    AppFlavor flavor,
    TerminalHost terminalHost,
    ExecMode execMode,
    const std::wstring& customCommand,
    const std::wstring& workingDirectory,
    std::wstring* outLaunchedTerminal
) {
    // 1. 优先通过本形态的命名管道零 UAC 请求后台服务
    if (LaunchViaPipe(flavor, terminalHost, execMode, customCommand, workingDirectory, outLaunchedTerminal)) {
        return true;
    }

    // 2. 服务已安装但未运行:尝试拉起并轮询等待(最多约 3 秒)
    if (Service::IsInstalled(flavor) && !Service::IsRunning(flavor)) {
        if (Service::Start(flavor)) {
            for (int i = 0; i < 10 && !Service::IsRunning(flavor); ++i) {
                Sleep(300);
            }
            if (LaunchViaPipe(flavor, terminalHost, execMode, customCommand, workingDirectory, outLaunchedTerminal)) {
                return true;
            }
        }
    }

    // 3. 服务未安装或无法连接时,降级回退(带 UAC 弹窗)
    return LaunchFallback(flavor, terminalHost, execMode, customCommand, workingDirectory, outLaunchedTerminal);
}

bool Client::LaunchViaPipe(
    AppFlavor flavor,
    TerminalHost terminalHost,
    ExecMode execMode,
    const std::wstring& customCommand,
    const std::wstring& workingDirectory,
    std::wstring* outLaunchedTerminal
) {
    const FlavorInfo& fl = GetFlavorInfo(flavor);

    if (!WaitNamedPipeW(fl.pipeName, 500)) {
        return false;
    }

    HANDLE hPipe = CreateFileW(
        fl.pipeName,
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
    req.protocolVersion = kTerminalProtocolVersion;
    req.terminalHost = terminalHost;
    req.execMode = execMode;

    // shell 完整路径在用户会话解析(能看到用户级安装的 pwsh),交由服务端优先使用
    ShellTarget shell = TerminalDetector::ResolveShell(fl.defaultShell);
    wcsncpy_s(req.shellPath, shell.path.c_str(), _TRUNCATE);

    // 获取当前工作目录(如果调用者未显式传递)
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

    // 响应强校验:大小与 structSize 不匹配视为服务不可用
    if (readOk && bytesRead == sizeof(resp) && resp.structSize == sizeof(resp) && resp.success) {
        if (outLaunchedTerminal) {
            *outLaunchedTerminal = resp.launchedTerminal;
        }
        return true;
    }

    return false;
}

bool Client::LaunchFallback(
    AppFlavor flavor,
    TerminalHost terminalHost,
    ExecMode execMode,
    const std::wstring& customCommand,
    const std::wstring& workingDirectory,
    std::wstring* outLaunchedTerminal
) {
    // 按形态解析 shell(含 pwsh → powershell → cmd 回退链),参数按实际生效种类构建
    ShellTarget shell = TerminalDetector::ResolveShell(GetFlavorInfo(flavor).defaultShell);
    std::wstring shellArgs = TerminalDetector::BuildShellArgs(shell.kind, execMode, customCommand);

    std::wstring effectiveWorkDir = workingDirectory;
    if (effectiveWorkDir.empty()) {
        WCHAR curDir[MAX_PATH] = {0};
        GetCurrentDirectoryW(MAX_PATH, curDir);
        effectiveWorkDir = curDir;
    }

    bool useWT = (terminalHost == TerminalHost::kWT) ||
                 (terminalHost == TerminalHost::kAuto && TerminalDetector::IsWindowsTerminalAvailable());

    HINSTANCE hInst = nullptr;

    if (useWT) {
        if (outLaunchedTerminal) {
            *outLaunchedTerminal = L"Windows Terminal (Fallback RunAs)";
        }

        std::wstring params;
        if (!effectiveWorkDir.empty()) {
            params = L"-d \"" + effectiveWorkDir + L"\"";
        }
        if (!params.empty()) {
            params += L" ";
        }
        params += L"\"" + shell.path + L"\"";
        if (!shellArgs.empty()) {
            params += L" " + shellArgs;
        }

        hInst = ShellExecuteW(
            nullptr,
            L"runas",
            L"wt.exe",
            params.c_str(),
            effectiveWorkDir.empty() ? nullptr : effectiveWorkDir.c_str(),
            SW_SHOWNORMAL
        );
    } else {
        if (outLaunchedTerminal) {
            *outLaunchedTerminal = (shell.kind == ShellKind::kPowerShell)
                ? L"PowerShell (Fallback RunAs)"
                : L"Command Prompt (Fallback RunAs)";
        }

        hInst = ShellExecuteW(
            nullptr,
            L"runas",
            shell.path.c_str(),
            shellArgs.empty() ? nullptr : shellArgs.c_str(),
            effectiveWorkDir.empty() ? nullptr : effectiveWorkDir.c_str(),
            SW_SHOWNORMAL
        );
    }

    return (reinterpret_cast<INT_PTR>(hInst) > 32);
}


// 零 UAC 自我更新:请求本形态服务以管理员权限重启自身(协议 v3 自我提权通道)。
// 仅 v3 及以上服务端支持;旧服务端按版本不匹配拒绝,调用方应回退 ICMLuaUtil/runas。
bool Client::ElevateSelfViaService(AppFlavor flavor, const std::wstring& arguments) {
    const FlavorInfo& fl = GetFlavorInfo(flavor);

    // 服务管理流程可以稍等:给管道 2 秒的就绪窗口
    if (!WaitNamedPipeW(fl.pipeName, 2000)) {
        return false;
    }

    HANDLE hPipe = CreateFileW(
        fl.pipeName,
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
    req.protocolVersion = kProtocolVersion;
    req.terminalHost = TerminalHost::kConsole;
    req.execMode = ExecMode::kSelfElevate;
    wcsncpy_s(req.customCommand, arguments.c_str(), _TRUNCATE);

    DWORD bytesWritten = 0;
    if (!WriteFile(hPipe, &req, sizeof(req), &bytesWritten, nullptr) || bytesWritten != sizeof(req)) {
        CloseHandle(hPipe);
        return false;
    }

    LaunchResponse resp = {0};
    DWORD bytesRead = 0;
    BOOL readOk = ReadFile(hPipe, &resp, sizeof(resp), &bytesRead, nullptr);
    CloseHandle(hPipe);

    return readOk && bytesRead == sizeof(resp) && resp.structSize == sizeof(resp) && resp.success;
}

} // namespace ACMD
