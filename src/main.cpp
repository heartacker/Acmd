#include <windows.h>
#include <string>
#include <vector>
#include "ipc_protocol.h"
#include "service.h"
#include "client.h"
#include "terminal_detector.h"
#include "uac_bypass.h"

using namespace ACMD;

// 格式化命令行参数辅助函数
std::vector<std::wstring> GetCommandLineArgs() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args;
    if (argv) {
        for (int i = 0; i < argc; ++i) {
            args.emplace_back(argv[i]);
        }
        LocalFree(argv);
    }
    return args;
}

int WINAPI wWinMain(
    HINSTANCE hInstance,
    HINSTANCE hPrevInstance,
    LPWSTR lpCmdLine,
    int nShowCmd
) {
    auto args = GetCommandLineArgs();

    // 1. 服务模式：当以 -service 参数启动时（由 SCM 调用）
    if (args.size() > 1 && (args[1] == L"-service" || args[1] == L"--service")) {
        Service::RunService();
        return 0;
    }

    // 2. 服务管理参数
    if (args.size() > 1) {
        const auto& cmd = args[1];
        if (cmd == L"-install" || cmd == L"--install" || cmd == L"/install") {
            // 如果不是管理员权限，自动利用黑客手法 (UAC Bypass) 提权运行
            if (!UACBypass::IsElevated()) {
                if (UACBypass::ElevateAndRelaunch(L"--install")) {
                    return 0;
                }
            }

            if (Service::Install()) {
                MessageBoxW(nullptr, L"ACMD 服务已成功安装并启动！\n现在双击 acmd.exe 即可秒开免 UAC 管理员终端。", L"ACMD 安装成功", MB_ICONINFORMATION | MB_OK);
                return 0;
            } else {
                MessageBoxW(nullptr, L"安装 ACMD 服务失败，请重试！", L"ACMD 错误", MB_ICONERROR | MB_OK);
                return 1;
            }
        } else if (cmd == L"-uninstall" || cmd == L"--uninstall" || cmd == L"/uninstall") {
            // 卸载也同样支持免手动提权
            if (!UACBypass::IsElevated()) {
                if (UACBypass::ElevateAndRelaunch(L"--uninstall")) {
                    return 0;
                }
            }

            if (Service::Uninstall()) {
                MessageBoxW(nullptr, L"ACMD 服务已成功停止并卸载。", L"ACMD 卸载成功", MB_ICONINFORMATION | MB_OK);
                return 0;
            } else {
                MessageBoxW(nullptr, L"卸载 ACMD 服务失败，请重试！", L"ACMD 错误", MB_ICONERROR | MB_OK);
                return 1;
            }
        } else if (cmd == L"-start" || cmd == L"--start") {
            if (!UACBypass::IsElevated()) {
                if (UACBypass::ElevateAndRelaunch(L"--start")) {
                    return 0;
                }
            }
            Service::Start();
            return 0;
        } else if (cmd == L"-stop" || cmd == L"--stop") {
            if (!UACBypass::IsElevated()) {
                if (UACBypass::ElevateAndRelaunch(L"--stop")) {
                    return 0;
                }
            }
            Service::Stop();
            return 0;
        } else if (cmd == L"--help" || cmd == L"-h" || cmd == L"/?") {
            std::wstring helpText =
                L"ACMD (Admit Command) - 免 UAC 秒开管理员终端工具\n\n"
                L"用法:\n"
                L"  acmd.exe                 直接启动管理员终端 (优先 WT，回退 CMD)\n"
                L"  acmd.exe --cmd           强制启动管理员 CMD\n"
                L"  acmd.exe --wt            强制启动管理员 Windows Terminal\n"
                L"  acmd.exe -c <命令>       在管理员终端中执行指定命令\n"
                L"  acmd.exe --install       自动绕过 UAC 并安装注册 ACMD 后台服务\n"
                L"  acmd.exe --uninstall     自动绕过 UAC 并卸载 ACMD 后台服务\n";
            MessageBoxW(nullptr, helpText.c_str(), L"ACMD 帮助说明", MB_ICONINFORMATION | MB_OK);
            return 0;
        }
    }

    // 3. 客户端启动模式：解析偏好与自定义参数
    TerminalPreference preference = TerminalPreference::kAuto;
    std::wstring customCommand;
    size_t startIndex = 1;

    if (args.size() > 1) {
        if (args[1] == L"--cmd" || args[1] == L"-cmd") {
            preference = TerminalPreference::kForceCMD;
            startIndex = 2;
        } else if (args[1] == L"--wt" || args[1] == L"-wt") {
            preference = TerminalPreference::kForceWT;
            startIndex = 2;
        } else if (args[1] == L"-c" || args[1] == L"/c" || args[1] == L"-k") {
            startIndex = 2;
        }

        // 拼接后续自定义命令
        for (size_t i = startIndex; i < args.size(); ++i) {
            if (!customCommand.empty()) {
                customCommand += L" ";
            }
            if (args[i].find(L' ') != std::wstring::npos) {
                customCommand += L"\"" + args[i] + L"\"";
            } else {
                customCommand += args[i];
            }
        }
    }

    // 获取当前调用方目录
    WCHAR curDir[MAX_PATH] = {0};
    GetCurrentDirectoryW(MAX_PATH, curDir);

    std::wstring launchedTerm;
    bool success = Client::Launch(preference, customCommand, curDir, &launchedTerm);

    if (!success) {
        MessageBoxW(
            nullptr,
            L"未能成功启动管理员终端。\n提示：如果是首次运行，请右键以管理员运行一次安装服务脚本。",
            L"ACMD 启动失败",
            MB_ICONERROR | MB_OK
        );
        return 1;
    }

    return 0;
}