#pragma once
#include <windows.h>
#include <string>
#include "flavor.h"
#include "ipc_protocol.h"

namespace ACMD {

// 解析出的目标 shell
struct ShellTarget {
    std::wstring path;
    bool isPsCore = false;          // 仅 PowerShell 家族有意义:true = pwsh.exe (PS7+)
    ShellKind kind = ShellKind::kCmd; // 实际生效的 shell 种类(回退后可能与请求不同)
};

class TerminalDetector {
public:
    // 探测 Windows Terminal (wt.exe) 是否可用
    static bool IsWindowsTerminalAvailable(std::wstring* outPath = nullptr);

    // 系统 cmd.exe 完整路径
    static std::wstring GetSystemCmdPath();

    // 解析 PowerShell:优先 pwsh.exe (PS7+,PATH → Program Files),回退系统自带 powershell.exe
    static bool ResolvePowerShellPath(std::wstring* outPath, bool* outIsCore);

    // 解析 Git Bash:PATH(排除 System32 的 WSL bash)→ Git\bin 标准位置 → 用户级安装
    static bool ResolveBashPath(std::wstring* outPath);

    // 按形态解析默认 shell:PowerShell/Bash 家族不可用时最终回退系统 cmd.exe,
    // 此时 ShellTarget::kind 为 kCmd(参数须按 cmd 语义构建)
    static ShellTarget ResolveShell(ShellKind shell);

    // 按可执行文件完整路径推断实际 shell 种类(cmd.exe → kCmd,bash.exe → kBash,其余视为 PowerShell 家族)。
    // 服务端收到客户端解析的路径后用它确定参数语义,保证回退后行为一致。
    static ShellKind ShellKindFromPath(const std::wstring& path);

    // 构建 shell 参数段(cmd 的 /c /k;pwsh 的 -Command / -NoExit),不含宿主与路径。
    // pwsh 原文若已以 -Command / -File 开头则原样透传,避免重复拼接。
    static std::wstring BuildShellArgs(ShellKind shell, ExecMode execMode, const std::wstring& customCommand);

    // 构建最终完整命令行(含宿主选择:wt.exe 或直接 shell)
    // wtExecutable:调用方解析好的 wt.exe 全路径。SYSTEM 服务的 PATH 与
    // %LOCALAPPDATA% 看不到每用户 Store 别名,须由调用方用目标用户令牌补解析;
    // 拿不到时 kWT/kAuto 一律降级普通控制台,而非硬编码 "wt.exe" 撞
    // ERROR_FILE_NOT_FOUND。
    static std::wstring BuildCommandLine(
        const std::wstring& shellPath,
        ShellKind shell,
        TerminalHost host,
        ExecMode execMode,
        const std::wstring& customCommand,
        const std::wstring& workingDirectory,
        std::wstring* outTerminalName,
        const std::wstring& wtExecutable = L""
    );
};

} // namespace ACMD
