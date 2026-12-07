#pragma once
#include <windows.h>
#include <string>
#include <atomic>
#include "flavor.h"
#include "ipc_protocol.h"

namespace ACMD {

// Windows 服务管理 + Session 0 提权拉起引擎。
// 每种形态(acmd/apwsh)拥有完全独立的服务与命名管道。
class Service {
public:
    // 安装并注册指定形态的系统服务(自启动,部署到规范安装目录)
    static bool Install(AppFlavor flavor);

    // 停止并删除指定形态的系统服务
    static bool Uninstall(AppFlavor flavor);

    // 启动 / 停止 / 查询指定形态的服务
    static bool Start(AppFlavor flavor);
    static bool Stop(AppFlavor flavor);
    static bool IsRunning(AppFlavor flavor);
    static bool IsInstalled(AppFlavor flavor);

    // 服务主入口分发(形态由服务自身 exe 名称决定)
    static void RunService(AppFlavor flavor);

    // 获取可执行文件的版本数值(64 位组合,用于大小判断)
    static ULONGLONG GetFileVersion(const std::wstring& filePath);

    // 获取可执行文件的完整版本字符串(包含 -dev/-dirty 后缀)
    static std::wstring GetFileVersionString(const std::wstring& filePath);

    // 将版本数值格式化为可读字符串(如 1.0.0.1)
    static std::wstring FormatVersion(ULONGLONG version);

    // 获取指定形态的规范安装目录与可执行程序完整路径
    static std::wstring GetDefaultInstallDir(AppFlavor flavor);
    static std::wstring GetDefaultInstallExePath(AppFlavor flavor);

private:
    static VOID WINAPI SvcMain(DWORD dwArgc, LPWSTR* lpszArgv);
    static VOID WINAPI SvcCtrlHandler(DWORD dwCtrl);
    static void SvcRun();
    static void PipeServerLoop();
    static void HandlePipeConnection(HANDLE hPipe);

    // 未验证调用者的错误回应:尽力写出后立即断开
    static void WriteErrorResponse(HANDLE hPipe, DWORD errorCode);

    // 在 FILE_FLAG_OVERLAPPED 管道上执行带超时的同步读/写;
    // 同时监听服务停止事件,可被及时取消
    static bool PipeSyncTransfer(
        HANDLE hPipe, bool isRead, void* buffer,
        DWORD size, DWORD timeoutMs, DWORD* transferred);

    // 解析目标交互会话及其用户主 Token(调用方负责 CloseHandle)。
    // 优先管道客户端进程所在会话(RDP 与物理控制台同样工作),其次物理控制台,
    // 最后回退枚举任意 Active 会话。clientPid 为 0 时跳过客户端会话解析。
    static bool ResolveActiveSessionUserToken(DWORD* outSessionId, HANDLE* outToken, DWORD* outError, ULONG clientPid = 0);

    // 取 Token 的用户 SID(LocalAlloc,调用方负责 LocalFree)
    static bool GetTokenUserSid(HANDLE hToken, PSID* outSid);

    // 校验管道客户端身份:必须是目标会话同一用户或 LocalSystem,否则拒绝
    static bool VerifyPipeClientIdentity(HANDLE hPipe, HANDLE hSessionUserToken);

    // 核心:用给定用户 Token 在目标会话中零 UAC 拉起管理员终端
    static bool LaunchElevatedWithToken(
        HANDLE hUserToken,
        DWORD sessionId,
        const std::wstring& shellPathOverride,
        TerminalHost terminalHost,
        ExecMode execMode,
        const std::wstring& customCommand,
        const std::wstring& workingDirectory,
        std::wstring* outLaunchedTerminal,
        DWORD* outErrorCode);

    static void SetSvcStatus(DWORD dwCurrentState, DWORD dwWin32ExitCode, DWORD dwWaitHint);

    static inline AppFlavor g_flavor = AppFlavor::kCmd;
    static inline SERVICE_STATUS g_svcStatus = {};
    static inline SERVICE_STATUS_HANDLE g_svcStatusHandle = nullptr;
    static inline HANDLE g_svcStopEvent = nullptr;
    static inline std::atomic<bool> g_pipeRunning = false;
};

} // namespace ACMD
