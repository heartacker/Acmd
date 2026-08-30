#pragma once
#include <windows.h>
#include <string>
#include <atomic>
#include "ipc_protocol.h"

namespace ACMD {

class Service {
public:
    // 安装并注册 Windows 服务 (自启动)
    static bool Install();

    // 停止并删除 Windows 服务
    static bool Uninstall();

    // 启动服务
    static bool Start();

    // 停止服务
    static bool Stop();

    // 检查服务是否正在运行
    static bool IsRunning();

    // 服务主入口分发
    static void RunService();

    // 检查服务是否已安装
    static bool IsInstalled();

    // 获取可执行文件的版本数值（64位组合，用于大小判断）
    static ULONGLONG GetFileVersion(const std::wstring& filePath);

    // 获取可执行文件的完整版本字符串 (包含 -dev/-dirty 后缀)
    static std::wstring GetFileVersionString(const std::wstring& filePath);

    // 将版本数值格式化为可读字符串 (如 1.0.0.1)
    static std::wstring FormatVersion(ULONGLONG version);

    // 获取默认安装目录（C:\Program Files\ACMD）与可执行程序完整路径
    static std::wstring GetDefaultInstallDir();
    static std::wstring GetDefaultInstallExePath();

    // 核心零 UAC 提权执行逻辑：在活跃用户会话中拉起管理员终端
    static bool LaunchElevatedProcessOnSession(
        TerminalPreference preference,
        ExecMode execMode,
        const std::wstring& customCommand,
        const std::wstring& workingDirectory,
        std::wstring* outLaunchedTerminal = nullptr,
        DWORD* outErrorCode = nullptr
    );

private:
    static VOID WINAPI SvcMain(DWORD dwArgc, LPWSTR* lpszArgv);
    static VOID WINAPI SvcCtrlHandler(DWORD dwCtrl);
    static void SvcRun();
    static void PipeServerLoop();

    static void SetSvcStatus(DWORD dwCurrentState, DWORD dwWin32ExitCode, DWORD dwWaitHint);

    static inline SERVICE_STATUS g_svcStatus = {};
    static inline SERVICE_STATUS_HANDLE g_svcStatusHandle = nullptr;
    static inline HANDLE g_svcStopEvent = nullptr;
    static inline std::atomic<bool> g_pipeRunning = false;
};

} // namespace ACMD