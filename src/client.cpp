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
    std::wstring* outLaunchedTerminal,
    DWORD* outPipeError
) {
    // 1. 优先通过本形态的命名管道零 UAC 请求后台服务
    bool grantArmed = false;
    if (LaunchViaPipe(flavor, terminalHost, execMode, customCommand, workingDirectory, outLaunchedTerminal, &grantArmed, outPipeError)) {
        return true;
    }

    // 2. 服务已安装但未运行:尝试拉起并轮询等待(最多约 3 秒)
    if (Service::IsInstalled(flavor) && !Service::IsRunning(flavor)) {
        if (Service::Start(flavor)) {
            for (int i = 0; i < 10 && !Service::IsRunning(flavor); ++i) {
                Sleep(300);
            }
            if (LaunchViaPipe(flavor, terminalHost, execMode, customCommand, workingDirectory, outLaunchedTerminal, &grantArmed, outPipeError)) {
                return true;
            }
        }
    }

    // 3. 服务未安装或无法连接时,降级回退(带 UAC 弹窗)。
    //    Grant(kUac)模式下服务端已瞬时加组:runas 由 UAC 按当前成员现算管理员
    //    令牌(策略 0 的机器全静默),领牌成功后回执服务端撤组。
    bool launched = LaunchFallback(flavor, terminalHost, execMode, customCommand, workingDirectory, outLaunchedTerminal);
    if (launched && grantArmed) {
        SendGrantDone(flavor);
    }
    return launched;
}

bool Client::LaunchViaPipe(
    AppFlavor flavor,
    TerminalHost terminalHost,
    ExecMode execMode,
    const std::wstring& customCommand,
    const std::wstring& workingDirectory,
    std::wstring* outLaunchedTerminal,
    bool* outGrantArmed,
    DWORD* outPipeError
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

    // Windows Terminal 完整路径同样在用户会话解析:服务端(SYSTEM)看不到
    // 用户级 MSIX 别名,自行解析必然失败并降级为裸控制台窗口
    if (req.terminalHost != TerminalHost::kConsole) {
        std::wstring wtPath;
        if (TerminalDetector::IsWindowsTerminalAvailable(&wtPath)) {
            wcsncpy_s(req.terminalExePath, wtPath.c_str(), _TRUNCATE);
        }
    }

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
    if (readOk && bytesRead == sizeof(resp) && resp.structSize == sizeof(resp)) {
        if (resp.success) {
            if (outLaunchedTerminal) {
                *outLaunchedTerminal = resp.launchedTerminal;
            }
            return true;
        }
        // Grant(kUac)信号:服务端已瞬时加组,要求本客户端走 runas 领牌
        if (resp.errorCode == ERROR_ELEVATION_REQUIRED && outGrantArmed) {
            *outGrantArmed = true;
        }
        if (outPipeError) {
            // 服务端明确回应(拒绝/启动失败/Grant 信号):把原因带给调用方,
            // 不再静默丢失——失败弹窗可据此提示具体错误码。
            *outPipeError = resp.errorCode;
        }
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

    std::wstring effectiveWorkDir = workingDirectory;
    if (effectiveWorkDir.empty()) {
        WCHAR curDir[MAX_PATH] = {0};
        GetCurrentDirectoryW(MAX_PATH, curDir);
        effectiveWorkDir = curDir;
    }

    // Windows Terminal 仅在解析到全路径时尝试:裸别名 "wt.exe" 的 PATH 命中
    // 依赖调用者环境(每用户 WindowsApps 目录不在提权/SYSTEM 的 PATH 里),
    // 且 Store 应用别名经 runas 提权会被 Windows 拒绝。
    std::wstring wtPath;
    bool useWT = (terminalHost != TerminalHost::kConsole) &&
                 TerminalDetector::IsWindowsTerminalAvailable(&wtPath);
    // 与服务端同规则:WT 路径原文(交由 wt 重组引号),裸控制台路径外层保护
    std::wstring shellArgs = TerminalDetector::BuildShellArgs(shell.kind, execMode, customCommand, /*wrapCmdCommand=*/!useWT);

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
            wtPath.c_str(),
            params.c_str(),
            effectiveWorkDir.empty() ? nullptr : effectiveWorkDir.c_str(),
            SW_SHOWNORMAL
        );
    }

    if (reinterpret_cast<INT_PTR>(hInst) <= 32) {
        // WT 不可用或经 runas 拉起失败:降级为直接以管理员打开 shell 控制台,
        // 兜底永远可用,不再整体失败。
        useWT = false;
        hInst = nullptr;
        if (outLaunchedTerminal) {
            if (shell.kind == ShellKind::kPowerShell) {
                *outLaunchedTerminal = L"PowerShell (Fallback RunAs)";
            } else if (shell.kind == ShellKind::kBash) {
                *outLaunchedTerminal = L"Git Bash (Fallback RunAs)";
            } else {
                *outLaunchedTerminal = L"Command Prompt (Fallback RunAs)";
            }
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
    req.protocolVersion = kSelfElevateProtocolVersion; // v3:自我提权只需 v3+,新老服务端通吃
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

// 经服务终端中继完成部署(安装/卸载)。
// 背景:部分主机安全驱动(如 AliPaladin/AlibabaProtect)按"调用者镜像路径"
// 拦截对受保护位置的写入——镜像位于用户可写路径的进程即使已提权,其
// CopyFileW/OpenSCManager(CREATE_SERVICE) 也会被静默 ACCESS_DENIED,
// 且其子进程同样被连坐。唯一可靠的载体是服务直接 spawn 的进程:
// 服务镜像在安装目录(受信),spawn 出的 cmd.exe(系统目录镜像)整条
// 谱系受信,可以完成部署与 SCM 操作。
// 请求走 v2 终端协议(所有在线服务端均接受),命令为:
//   安装:net stop <svc> 2>nul & copy /y <自身> <目标> && <目标> <形态> --install [附加参数]
//   卸载:<目标> <形态> --uninstall(目标已在受信路径,无需复制)
bool Client::DeployViaService(AppFlavor flavor, bool forInstall, const std::wstring& installExtraArgs) {
    const FlavorInfo& fl = GetFlavorInfo(flavor);

    std::wstring selfPath;
    WCHAR selfBuf[MAX_PATH] = {0};
    if (GetModuleFileNameW(nullptr, selfBuf, MAX_PATH) > 0) {
        selfPath = selfBuf;
    }
    std::wstring targetExe = Service::GetDefaultInstallExePath(flavor);
    std::wstring flavorFlag;
    if (flavor == AppFlavor::kPowerShell) {
        flavorFlag = L"--pwsh";
    } else if (flavor == AppFlavor::kBash) {
        flavorFlag = L"--bash";
    } else {
        flavorFlag = L"--cmd";
    }

    WCHAR sysDir[MAX_PATH] = {0};
    GetSystemDirectoryW(sysDir, MAX_PATH);
    std::wstring cmdExe = std::wstring(sysDir) + L"\\cmd.exe";

    std::wstring cmd;
    if (forInstall) {
        if (selfPath.empty()) {
            return false;
        }
        // net stop 不因服务已停止而中断(& 连接);复制成功(&&)才继续执行安装
        cmd = L"net stop " + std::wstring(fl.serviceName) + L" 2>nul & copy /y \""
              + selfPath + L"\" \"" + targetExe + L"\" && \""
              + targetExe + L"\" " + flavorFlag + L" --install";
        if (!installExtraArgs.empty()) {
            cmd += installExtraArgs; // 调用方传入的参数已带前导空格
        }
    } else {
        cmd = L"\"" + targetExe + L"\" " + flavorFlag + L" --uninstall";
    }

    auto tryPipe = [&]() -> bool {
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
        req.protocolVersion = kTerminalProtocolVersion; // v2:所有在线服务端均接受
        req.terminalHost = TerminalHost::kConsole;      // 固定普通控制台,排除 wt 变量
        req.execMode = ExecMode::kCloseAfterRun;        // cmd /c 执行完退出
        wcsncpy_s(req.shellPath, cmdExe.c_str(), _TRUNCATE);
        wcsncpy_s(req.customCommand, cmd.c_str(), _TRUNCATE);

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
    };

    if (tryPipe()) {
        return true;
    }

    // 服务已安装但未运行:先拉起再重试(START 权限不受调用者路径防护限制)
    if (Service::IsInstalled(flavor) && !Service::IsRunning(flavor)) {
        if (Service::Start(flavor)) {
            for (int i = 0; i < 10; ++i) {
                if (WaitNamedPipeW(fl.pipeName, 300)) {
                    break;
                }
                Sleep(300);
            }
            return tryPipe();
        }
    }

    return false;
}

// Grant(kUac)回执(协议 v4):通知服务端 runas 领牌完成,撤销瞬时加组。
// 尽力而为——失败不影响结果,服务端 5 分钟看门狗会兜底。
bool Client::SendGrantDone(AppFlavor flavor) {    const FlavorInfo& fl = GetFlavorInfo(flavor);

    if (!WaitNamedPipeW(fl.pipeName, 1000)) {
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
    req.protocolVersion = kProtocolVersion; // v4:kGrantDone 仅 v4 服务端接受
    req.terminalHost = TerminalHost::kConsole;
    req.execMode = ExecMode::kGrantDone;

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
