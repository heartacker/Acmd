#pragma once
#include <windows.h>
#include <string>

namespace ACMD {

static inline constexpr WCHAR kServiceName[] = L"ACMDService";
static inline constexpr WCHAR kServiceDisplayName[] = L"ACMD (Admit Command) Service";
static inline constexpr WCHAR kServiceDescription[] =
    L"ACMD 后台服务：为普通用户提供免 UAC 弹窗秒级启动管理员 CMD 和 Windows Terminal 的提权支持。";

static inline constexpr WCHAR kPipeName[] = L"\\\\.\\pipe\\ACMD_Elevation_Pipe";
static inline constexpr WCHAR kLaunchEventName[] = L"Global\\ACMD_Launch_Event";
static inline constexpr DWORD kControlLaunch = 130;

enum class TerminalPreference : DWORD {
    kAuto = 0,     // 优先使用 Windows Terminal (wt.exe)，若未安装则回退至 cmd.exe
    kForceCMD = 1, // 强制启动 cmd.exe
    kForceWT = 2,  // 强制启动 Windows Terminal (wt.exe)
    kCustom = 3    // 自定义执行命令
};

enum class ExecMode : DWORD {
    kInteractive = 0,   // 无命令，纯交互终端
    kCloseAfterRun = 1, // /c 模式：执行后退出
    kKeepAfterRun = 2   // /k 模式：执行后保留窗口
};

#pragma pack(push, 1)
struct LaunchRequest {
    DWORD structSize;
    TerminalPreference preference;
    ExecMode execMode;
    WCHAR workingDirectory[MAX_PATH];
    WCHAR customCommand[2048];
};

struct LaunchResponse {
    DWORD structSize;
    BOOL success;
    DWORD errorCode;
    WCHAR launchedTerminal[MAX_PATH];
};
#pragma pack(pop)

} // namespace ACMD