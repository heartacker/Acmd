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
        std::wstring* outLaunchedTerminal = nullptr,
        DWORD* outPipeError = nullptr
    );

    // 零 UAC 自我更新:请求本形态服务以管理员权限重启调用方自身 exe 并附加参数。
    // 用于 --install/--uninstall/--start/--stop 的免弹窗提权(协议 v3 自我提权通道);
    // 服务端为旧版本或不可用时应回退 ICMLuaUtil / runas。
    static bool ElevateSelfViaService(AppFlavor flavor, const std::wstring& arguments);

    // 经服务终端中继完成部署(安装/卸载)。针对调用者镜像路径防护类驱动
    // (如 AliPaladin/AlibabaProtect:拒绝用户可写路径进程及其子进程写入
    // Program Files,即使已提权):服务 spawn 的 cmd.exe 谱系受信,可完成
    // "停服务→复制自身到安装目录→从受信路径执行 --install/--uninstall"。
    // installExtraArgs 为追加到 --install 之后原样透传的参数(如 Grant 开关)。
    static bool DeployViaService(AppFlavor flavor, bool forInstall, const std::wstring& installExtraArgs = L"");

private:
    // 通过本形态的命名管道向后台服务发送提权启动请求。
    // outGrantArmed:服务端以 740(ERROR_ELEVATION_REQUIRED)回应 Grant(kUac)
    // 已瞬时加组时置 true——调用方走 runas 兜底成功后应回执 SendGrantDone。
    static bool LaunchViaPipe(
        AppFlavor flavor,
        TerminalHost terminalHost,
        ExecMode execMode,
        const std::wstring& customCommand,
        const std::wstring& workingDirectory,
        std::wstring* outLaunchedTerminal,
        bool* outGrantArmed = nullptr,
        DWORD* outPipeError = nullptr
    );

    // Grant(kUac)回执(协议 v4):通知服务端 runas 领牌已完成,撤销瞬时加组。
    // 尽力而为,失败由服务端 5 分钟看门狗兜底。
    static bool SendGrantDone(AppFlavor flavor);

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
