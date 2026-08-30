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

            return Service::Install() ? 0 : 1;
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
        } else if (cmd == L"--help" || cmd == L"-h" || cmd == L"/?" || cmd == L"-?") {
            std::wstring helpText =
                L"ACMD (Admit Command) - 免 UAC 秒开管理员终端工具\n\n"
                L"用法:\n"
                L"  acmd.exe                 直接启动管理员终端 (优先 WT，回退 CMD)\n"
                L"  acmd.exe --cmd           强制启动管理员 CMD\n"
                L"  acmd.exe --wt            强制启动管理员 Windows Terminal\n"
                L"  acmd.exe /c <命令>       在管理员终端中执行指定命令，执行完后立即退出\n"
                L"  acmd.exe /k <命令>       在管理员终端中执行指定命令，执行完后保留窗口\n"
                L"  acmd.exe -c <命令>       等同于 /c\n"
                L"  acmd.exe -k <命令>       等同于 /k\n\n"
                L"服务管理:\n"
                L"  acmd.exe --install       自动绕过 UAC 并安装注册 ACMD 后台服务\n"
                L"  acmd.exe --uninstall     自动绕过 UAC 并卸载 ACMD 后台服务\n"
                L"  acmd.exe --start         启动 ACMD 后台服务\n"
                L"  acmd.exe --stop          停止 ACMD 后台服务\n";
            MessageBoxW(nullptr, helpText.c_str(), L"ACMD 帮助说明", MB_ICONINFORMATION | MB_OK);
            return 0;
        }
    }

    // 3. 客户端启动模式：解析偏好、执行模式与自定义命令
    TerminalPreference preference = TerminalPreference::kAuto;
    ExecMode execMode = ExecMode::kInteractive;
    std::wstring customCommand;

    // 解析偏好和命令开关，同时提取原始命令行以避免破坏引号
    int cmdSwitchArgIndex = -1;
    for (size_t i = 1; i < args.size(); ++i) {
        const auto& arg = args[i];
        if (arg == L"--cmd" || arg == L"-cmd") {
            preference = TerminalPreference::kForceCMD;
        } else if (arg == L"--wt" || arg == L"-wt") {
            preference = TerminalPreference::kForceWT;
        } else if (arg == L"/c" || arg == L"-c" || arg == L"/C" || arg == L"-C") {
            execMode = ExecMode::kCloseAfterRun;
            cmdSwitchArgIndex = static_cast<int>(i);
            break; // /c 后面全部视作要执行的命令
        } else if (arg == L"/k" || arg == L"-k" || arg == L"/K" || arg == L"-K") {
            execMode = ExecMode::kKeepAfterRun;
            cmdSwitchArgIndex = static_cast<int>(i);
            break; // /k 后面全部视作要执行的命令
        }
    }

    if (cmdSwitchArgIndex != -1) {
        // 从原始命令行完整提取 /c 或 /k 之后的内容，保留原始双引号与特殊符号
        std::wstring rawCmdLine = GetCommandLineW();
        // 查找开关在原始命令行中的位置
        const auto& switchStr = args[cmdSwitchArgIndex];
        size_t pos = 0;
        while ((pos = rawCmdLine.find(switchStr, pos)) != std::wstring::npos) {
            // 确保找到的是独立参数（前后是空格或边界）
            bool leftBoundary = (pos == 0 || iswspace(rawCmdLine[pos - 1]));
            bool rightBoundary = (pos + switchStr.length() >= rawCmdLine.length() || iswspace(rawCmdLine[pos + switchStr.length()]));
            if (leftBoundary && rightBoundary) {
                size_t cmdStart = pos + switchStr.length();
                while (cmdStart < rawCmdLine.length() && iswspace(rawCmdLine[cmdStart])) {
                    cmdStart++;
                }
                if (cmdStart < rawCmdLine.length()) {
                    customCommand = rawCmdLine.substr(cmdStart);
                }
                break;
            }
            pos += switchStr.length();
        }

        // 如果通过原始命令行查找失败，回退到 argv 拼接
        if (customCommand.empty() && static_cast<size_t>(cmdSwitchArgIndex + 1) < args.size()) {
            for (size_t i = cmdSwitchArgIndex + 1; i < args.size(); ++i) {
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
    }

    // 如果指定了 customCommand 但外层被双引号包围且内部没有成对引号破坏，可以去掉一层外围引号或直接透传
    if (customCommand.length() >= 2 && customCommand.front() == L'"' && customCommand.back() == L'"') {
        // 仅当只有首尾引号时脱去外层引号，让 cmd.exe /c "..." 自然处理
        if (customCommand.find(L'"', 1) == customCommand.length() - 1) {
            customCommand = customCommand.substr(1, customCommand.length() - 2);
        }
    }

    // 获取当前调用方目录
    WCHAR curDir[MAX_PATH] = {0};
    GetCurrentDirectoryW(MAX_PATH, curDir);

    std::wstring launchedTerm;
    bool success = Client::Launch(preference, execMode, customCommand, curDir, &launchedTerm);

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