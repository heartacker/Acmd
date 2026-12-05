#pragma once
#include <windows.h>
#include <string>
#include "flavor.h"
#include "ipc_protocol.h"

namespace ACMD {

// 解析出的目标 shell
struct ShellTarget {
    std::wstring path;
    bool isPsCore = false; // 仅 PowerShell 形态有意义:true = pwsh.exe (PS7+)
};

class TerminalDetector {
public:
    // 探测 Windows Terminal (wt.exe) 是否可用
    static bool IsWindowsTerminalAvailable(std::wstring* outPath = nullptr);

    // 系统 cmd.exe 完整路径
    static std::wstring GetSystemCmdPath();

    // 解析 PowerShell:优先 pwsh.exe (PS7+,PATH → Program Files),回退系统自带 powershell.exe
    static bool ResolvePowerShellPath(std::wstring* outPath, bool* outIsCore);

    // 按形态解析默认 shell
    static ShellTarget ResolveShell(ShellKind shell);

    // 构建 shell 参数段(cmd 的 /c /k;pwsh 的 -Command / -NoExit),不含宿主与路径。
    // pwsh 原文若已以 -Command / -File 开头则原样透传,避免重复拼接。
    static std::wstring BuildShellArgs(ShellKind shell, ExecMode execMode, const std::wstring& customCommand);

    // 构建最终完整命令行(含宿主选择:wt.exe 或直接 shell)
    static std::wstring BuildCommandLine(
        const std::wstring& shellPath,
        ShellKind shell,
        TerminalHost host,
        ExecMode execMode,
        const std::wstring& customCommand,
        const std::wstring& workingDirectory,
        std::wstring* outTerminalName
    );
};

} // namespace ACMD
