#pragma once
#include <windows.h>
#include <shlwapi.h>
#include <wchar.h>

namespace ACMD {

// ---------------------------------------------------------------------------
// 应用形态:同一份二进制按 exe 名称表现为三种独立产品
//   acmd.exe  —— 默认拉起管理员 CMD(cmd 习惯)
//   apwsh.exe —— 默认拉起管理员 PowerShell(pwsh 习惯)
//   abash.exe —— 默认拉起管理员 Git Bash(bash 习惯,需 Git for Windows)
// 各形态各自拥有独立的服务、命名管道、安装目录与快捷方式,可同时安装。
// ---------------------------------------------------------------------------
enum class AppFlavor : DWORD {
    kCmd = 0,        // acmd.exe
    kPowerShell = 1, // apwsh.exe
    kBash = 2,       // abash.exe
};

// 目标 shell 种类(构建最终命令行时使用)
enum class ShellKind : DWORD {
    kCmd = 0,        // cmd.exe
    kPowerShell = 1, // pwsh.exe(优先)→ powershell.exe(回退)→ 均不可用时最终回退 cmd.exe
    kBash = 2,       // bash.exe(Git for Windows;Git\bin 优先)→ 不可用时回退 cmd.exe
};

// 单一形态的全部身份信息
struct FlavorInfo {
    AppFlavor flavor;          // 形态枚举(用于解压对应主题图标等)
    PCWSTR exeName;            // acmd.exe / apwsh.exe
    PCWSTR productName;        // ACMD / APWSH
    PCWSTR installDirName;     // Program Files 下的目录名:ACMD / APWSH
    PCWSTR serviceName;        // ACMDService / APWSHService(完全独立)
    PCWSTR serviceDisplayName;
    PCWSTR serviceDescription;
    PCWSTR pipeName;           // 各自独立的命名管道
    PCWSTR shortcutName;       // Acmd.lnk / Apwsh.lnk
    ShellKind defaultShell;
};

inline const FlavorInfo& GetFlavorInfo(AppFlavor flavor) {
    static const FlavorInfo kCmdFlavor = {
        AppFlavor::kCmd,
        L"acmd.exe",
        L"ACMD",
        L"ACMD",
        L"ACMDService",
        L"ACMD (Admit Command) Service",
        L"ACMD 后台服务:为普通用户提供免 UAC 弹窗秒级启动管理员 CMD 终端的提权支持。",
        L"\\\\.\\pipe\\ACMD_Elevation_Pipe",
        L"Acmd.lnk",
        ShellKind::kCmd,
    };

    static const FlavorInfo kPwshFlavor = {
        AppFlavor::kPowerShell,
        L"apwsh.exe",
        L"APWSH",
        L"APWSH",
        L"APWSHService",
        L"APWSH (Admin PowerShell) Service",
        L"APWSH 后台服务:为普通用户提供免 UAC 弹窗秒级启动管理员 PowerShell 的提权支持。",
        L"\\\\.\\pipe\\APWSH_Elevation_Pipe",
        L"Apwsh.lnk",
        ShellKind::kPowerShell,
    };

    static const FlavorInfo kBashFlavor = {
        AppFlavor::kBash,
        L"abash.exe",
        L"ABASH",
        L"ABASH",
        L"ABASHService",
        L"ABASH (Admin Bash) Service",
        L"ABASH 后台服务:为普通用户提供免 UAC 弹窗秒级启动管理员 Git Bash 终端的提权支持。",
        L"\\\\.\\pipe\\ABASH_Elevation_Pipe",
        L"Abash.lnk",
        ShellKind::kBash,
    };

    if (flavor == AppFlavor::kPowerShell) {
        return kPwshFlavor;
    }
    if (flavor == AppFlavor::kBash) {
        return kBashFlavor;
    }
    return kCmdFlavor;
}

// 根据当前模块文件名检测形态:apwsh.exe → PowerShell 形态,abash.exe → Bash 形态,其余一律按 acmd(CMD)处理
inline AppFlavor DetectFlavorFromModule() {
    WCHAR path[MAX_PATH] = {0};
    if (GetModuleFileNameW(nullptr, path, MAX_PATH) > 0) {
        PCWSTR name = PathFindFileNameW(path);
        if (_wcsicmp(name, L"apwsh.exe") == 0) {
            return AppFlavor::kPowerShell;
        }
        if (_wcsicmp(name, L"abash.exe") == 0) {
            return AppFlavor::kBash;
        }
    }
    return AppFlavor::kCmd;
}

} // namespace ACMD
