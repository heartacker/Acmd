#pragma once
#include <windows.h>
#include <string>
#include <atomic>
#include "flavor.h"
#include "ipc_protocol.h"

namespace ACMD {

// Grant 模式(--install --grant-admin[=system] 安装时显式开启,默认关闭)。
// 解决"标准用户免密秒开管理员终端"的需求——但这等同于本地提权后门:
// 任何以该用户身份运行的进程(包括恶意软件)都可借服务拿到管理员终端。
// 仅应在自有且受控的机器上开启,详见 README 安全模型第 8 条。
enum class GrantMode : DWORD {
    kOff = 0,    // 默认:不干预,标准用户开普通终端(设计上的安全边界)
    kUac = 1,    // 瞬时加组 → 客户端 runas → UAC 按当前成员现算管理员令牌 → 撤组
    kSystem = 2, // 直接用服务自身的 SYSTEM 令牌开终端(身份为 SYSTEM,域认证/文件归属按 SYSTEM 计)
};

// Windows 服务管理 + Session 0 提权拉起引擎。
// 每种形态(acmd/apwsh)拥有完全独立的服务与命名管道。
class Service {
public:
    // 安装并注册指定形态的系统服务(自启动,部署到规范安装目录)。
    // grantMode 会写入服务启动参数(sc qc 可见),重装不带参数即恢复默认关闭。
    static bool Install(AppFlavor flavor, GrantMode grantMode = GrantMode::kOff);

    // 停止并删除指定形态的系统服务
    static bool Uninstall(AppFlavor flavor);

    // 启动 / 停止 / 查询指定形态的服务
    static bool Start(AppFlavor flavor);
    static bool Stop(AppFlavor flavor);
    static bool IsRunning(AppFlavor flavor);
    static bool IsInstalled(AppFlavor flavor);

    // 服务主入口分发(形态由服务自身 exe 名称决定)
    static void RunService(AppFlavor flavor, GrantMode grantMode = GrantMode::kOff);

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

    // 核心:用给定用户 Token 在目标会话中零 UAC 拉起管理员终端。
    // useServiceToken=true(grant=kSystem 模式)时忽略用户 Token 的提权链,
    // 直接以服务自身 SYSTEM 令牌创建进程,环境块仍按用户 Token 构建。
    static bool LaunchElevatedWithToken(
        HANDLE hUserToken,
        DWORD sessionId,
        const std::wstring& shellPathOverride,
        TerminalHost terminalHost,
        ExecMode execMode,
        const std::wstring& customCommand,
        const std::wstring& workingDirectory,
        const std::wstring& terminalExePath,
        std::wstring* outLaunchedTerminal,
        DWORD* outErrorCode,
        bool useServiceToken = false,
        bool watchWtExit = false);

    static void SetSvcStatus(DWORD dwCurrentState, DWORD dwWin32ExitCode, DWORD dwWaitHint);

    static inline AppFlavor g_flavor = AppFlavor::kCmd;
    static inline GrantMode g_grantMode = GrantMode::kOff;
    static inline SERVICE_STATUS g_svcStatus = {};
    static inline SERVICE_STATUS_HANDLE g_svcStatusHandle = nullptr;
    static inline HANDLE g_svcStopEvent = nullptr;
    static inline std::atomic<bool> g_pipeRunning = false;
};

} // namespace ACMD
