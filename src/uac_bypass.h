#pragma once
#include <windows.h>
#include <string>

namespace ACMD {

// 自动提权辅助:仅用于 --install/--uninstall/--start/--stop 等服务管理操作。
//
// 说明:ICMLuaUtil 提权仅对"管理员组成员"跳过 UAC 确认弹窗(把一次确认
// 变成零次);标准用户账户仍会走 runas 凭据弹窗,输入管理员密码后才能继续。
class UACBypass {
public:
    // 检查当前进程是否已具有管理员权限
    static bool IsElevated();

    // 以管理员权限重新启动自身并附带指定参数。
    // 优先 ICMLuaUtil COM 自动提权,失败则回退 ShellExecute runas(UAC 弹窗)。
    // 返回 true 表示已成功发起提权启动(调用方应随后退出当前进程)。
    static bool ElevateAndRelaunch(const std::wstring& arguments);

private:
    // ICMLuaUtil COM 对象提权(Windows 10/11 通用)
    static bool BypassViaCMLuaUtil(const std::wstring& exePath, const std::wstring& arguments);
};

} // namespace ACMD
