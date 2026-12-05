#pragma once
#include <windows.h>

namespace ACMD {

// ---------------------------------------------------------------------------
// 命名管道协议(v2)
// 客户端与服务端同二进制发布;请求与响应均携带 structSize + protocolVersion,
// 服务端强校验,不匹配一律拒绝执行(客户端随后降级走 runas 回退)。
// ---------------------------------------------------------------------------

static inline constexpr DWORD kProtocolVersion = 2;

// customCommand 缓冲区容量(含结尾 NUL 的数组长度)
static inline constexpr DWORD kMaxCustomCommand = 2048;

// 终端宿主选择
enum class TerminalHost : DWORD {
    kAuto = 0,    // 优先 Windows Terminal,未安装则回退普通控制台窗口
    kConsole = 1, // 强制普通控制台窗口
    kWT = 2,      // 强制 Windows Terminal
};

// 执行模式
enum class ExecMode : DWORD {
    kInteractive = 0,   // 无命令,纯交互终端
    kCloseAfterRun = 1, // 执行完退出(cmd /c、pwsh -Command)
    kKeepAfterRun = 2   // 执行完保留(cmd /k、pwsh -NoExit -Command)
};

// 服务自定义控制码:让服务按自身形态直接拉起一个管理员终端
static inline constexpr DWORD kControlLaunch = 130;

#pragma pack(push, 1)
struct LaunchRequest {
    DWORD structSize;   // 必须等于 sizeof(LaunchRequest)
    DWORD protocolVersion;
    TerminalHost terminalHost;
    ExecMode execMode;
    WCHAR shellPath[MAX_PATH];        // 客户端在用户会话解析的 shell 完整路径(空 = 服务端自行解析)
    WCHAR workingDirectory[MAX_PATH]; // 调用方当前工作目录
    WCHAR customCommand[kMaxCustomCommand]; // 原样透传给 shell 的命令(必须以 NUL 结尾且不超长)
};

struct LaunchResponse {
    DWORD structSize;
    BOOL success;
    DWORD errorCode;
    WCHAR launchedTerminal[MAX_PATH];
};
#pragma pack(pop)

} // namespace ACMD
