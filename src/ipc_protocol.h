#pragma once
#include <windows.h>

namespace ACMD {

// ---------------------------------------------------------------------------
// 命名管道协议(v4)
// 客户端与服务端同二进制发布;请求与响应均携带 structSize + protocolVersion,
// 服务端强校验,不匹配一律拒绝执行(客户端随后降级走 runas 回退)。
//
// 版本兼容矩阵:
//   v2 —— 终端启动子集(Client::LaunchViaPipe 使用):v2 / v3 / v4 服务端均接受
//   v3 —— 自我提权通道(ExecMode::kSelfElevate):v3 / v4 服务端接受
//   v4 —— Grant 回执(ExecMode::kGrantDone):仅 v4 服务端接受
// 请求结构体尺寸自 v2 起保持不变,新旧版本可安全互相拒绝而非错读。
//
// Grant 模式(kUac)信号约定:服务端瞬时加组后以 success=FALSE +
// errorCode=ERROR_ELEVATION_REQUIRED(740) 回应,客户端转走 runas 兜底
// (UAC 按当前组成员现算管理员令牌),成功后发 kGrantDone 通知服务端撤组。
// ---------------------------------------------------------------------------

static inline constexpr DWORD kProtocolVersion = 4;              // 当前协议版本(v4)
static inline constexpr DWORD kTerminalProtocolVersion = 2;      // 终端启动子集(向后兼容 v2 服务端)
static inline constexpr DWORD kSelfElevateProtocolVersion = 3;   // 自我提权子集(向后兼容 v3 服务端)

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
    kKeepAfterRun = 2,  // 执行完保留(cmd /k、pwsh -NoExit -Command)
    // v3 自我提权通道:服务以管理员权限重启调用方自身的 exe,
    // customCommand 作为重启参数(acmd --install/--update 零 UAC 自我更新)。
    // 仅在 protocolVersion >= v3 的请求上合法;服务端对 v2 请求携带该值一律拒绝。
    kSelfElevate = 3,
    // v4 Grant 回执:客户端在 runas 领牌成功后通知服务端撤销瞬时加组。
    // 仅在 protocolVersion >= v4 的请求上合法;负载字段全部忽略。
    kGrantDone = 4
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
