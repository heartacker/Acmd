#pragma once
#include <windows.h>
#include <string>
#include "ipc_protocol.h"

namespace ACMD {

class Client {
public:
    // 客户端核心启动入口
    static bool Launch(
        TerminalPreference preference = TerminalPreference::kAuto,
        ExecMode execMode = ExecMode::kInteractive,
        const std::wstring& customCommand = L"",
        const std::wstring& workingDirectory = L"",
        std::wstring* outLaunchedTerminal = nullptr
    );

private:
    // 通过命名管道向 ACMDService 发送提权启动请求
    static bool LaunchViaPipe(
        TerminalPreference preference,
        ExecMode execMode,
        const std::wstring& customCommand,
        const std::wstring& workingDirectory,
        std::wstring* outLaunchedTerminal
    );

    // 服务不可用时的降级回退启动方式 (ShellExecute runas)
    static bool LaunchFallback(
        TerminalPreference preference,
        ExecMode execMode,
        const std::wstring& customCommand,
        const std::wstring& workingDirectory,
        std::wstring* outLaunchedTerminal
    );
};

} // namespace ACMD