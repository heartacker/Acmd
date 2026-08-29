#pragma once
#include <windows.h>
#include <string>

namespace ACMD {

class UACBypass {
public:
    // 检查当前进程是否以管理员权限运行
    static bool IsElevated();

    // 级联尝试多种 UAC Bypass 手法，以管理员权限重启自身并执行指定参数
    // 返回 true 表示已成功发起提权启动（调用方应随后退出当前进程）
    static bool ElevateAndRelaunch(const std::wstring& arguments);

private:
    // 手法 1: ICMLuaUtil COM 对象提权（最可靠，Windows 10/11 通用）
    static bool BypassViaCMLuaUtil(const std::wstring& exePath, const std::wstring& arguments);

    // 手法 2: fodhelper.exe 注册表劫持
    static bool BypassViaFodHelper(const std::wstring& exePath, const std::wstring& arguments);

    // 手法 3: computerdefaults.exe 注册表劫持（备选）
    static bool BypassViaComputerDefaults(const std::wstring& exePath, const std::wstring& arguments);

    // 通用注册表劫持实现 (fodhelper / computerdefaults 共用)
    static bool BypassViaRegistryHijack(
        const std::wstring& hijackerExe,
        const std::wstring& targetExePath,
        const std::wstring& arguments
    );
};

} // namespace ACMD
