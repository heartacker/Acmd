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
