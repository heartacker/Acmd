#pragma once
#include <windows.h>
#include <string>
#include "ipc_protocol.h"

namespace ACMD {

class TerminalDetector {
public:
    // 检测系统中是否安装了 Windows Terminal (wt.exe)
    static bool IsWindowsTerminalAvailable(std::wstring* outPath = nullptr);

    // 构建启动命令行
    static std::wstring BuildCommandLine(
        TerminalPreference preference,
        ExecMode execMode,
        const std::wstring& customCommand,
        const std::wstring& workingDirectory,
        std::wstring* outTerminalName = nullptr
    );

    // 获取系统 cmd.exe 绝对路径
    static std::wstring GetSystemCmdPath();
};

} // namespace ACMD