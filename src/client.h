#pragma once
#include <windows.h>
#include <string>
#include "flavor.h"
#include "ipc_protocol.h"

namespace ACMD {

class Client {
public:
    // 客户端核心启动入口:按形态连接对应服务
    static bool Launch(
        AppFlavor flavor,
        TerminalHost terminalHost = TerminalHost::kAuto,
        ExecMode execMode = ExecMode::kInteractive,
        const std::wstring& customCommand = L"",
        const std::wstring& workingDirectory = L"",
        std::wstring* outLaunchedTerminal = nullptr
    );

    // 零 UAC 自我更新:请求本形态服务以管理员权限重启调用方自身 exe 并附加参数。
    // 用于 --install/--uninstall/--start/--stop 的免弹窗提权(协议 v3 自我提权通道);
    // 服务端为旧版本或不可用时应回退 ICMLuaUtil / runas。
    static bool ElevateSelfViaService(AppFlavor flavor, const std::wstring& arguments);

private:
    // 通过本形态的命名管道向后台服务发送提权启动请求
    static bool LaunchViaPipe(
        AppFlavor flavor,
        TerminalHost terminalHost,
        ExecMode execMode,
        const std::wstring& customCommand,
        const std::wstring& workingDirectory,
        std::wstring* outLaunchedTerminal
    );

    // 服务不可用时的降级回退启动方式(ShellExecute runas,带 UAC 弹窗)
    static bool LaunchFallback(
        AppFlavor flavor,
        TerminalHost terminalHost,
        ExecMode execMode,
        const std::wstring& customCommand,
        const std::wstring& workingDirectory,
        std::wstring* outLaunchedTerminal
    );
};

} // namespace ACMD
