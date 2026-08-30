#include "service.h"
#include "terminal_detector.h"
#include <wtsapi32.h>
#include <userenv.h>
#include <sddl.h>
#include <shlobj.h>
#include <thread>
#include <vector>
#include <iostream>
#include <filesystem>

#pragma comment(lib, "wtsapi32.lib")
#pragma comment(lib, "userenv.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "version.lib")

namespace ACMD {

std::wstring Service::GetDefaultInstallDir() {
    WCHAR progFiles[MAX_PATH] = {0};
    if (SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, SHGFP_TYPE_CURRENT, progFiles) == S_OK) {
        return std::wstring(progFiles) + L"\\ACMD";
    }
    return L"C:\\Program Files\\ACMD";
}

std::wstring Service::GetDefaultInstallExePath() {
    return GetDefaultInstallDir() + L"\\acmd.exe";
}

// 在桌面创建快捷方式
static void CreateAcmdDesktopShortcut(const std::wstring& exePath) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool coInit = SUCCEEDED(hr);

    IShellLinkW* psl = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (LPVOID*)&psl))) {
        psl->SetPath(exePath.c_str());
        psl->SetDescription(L"ACMD - 免 UAC 秒开管理员终端");
        psl->SetIconLocation(exePath.c_str(), 0);

        IPersistFile* ppf = nullptr;
        if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, (LPVOID*)&ppf))) {
            // 1. 尝试公共桌面
            WCHAR commonDesktop[MAX_PATH] = {0};
            if (SHGetFolderPathW(nullptr, CSIDL_COMMON_DESKTOPDIRECTORY, nullptr, SHGFP_TYPE_CURRENT, commonDesktop) == S_OK) {
                std::wstring linkPath = std::wstring(commonDesktop) + L"\\Acmd.lnk";
                ppf->Save(linkPath.c_str(), TRUE);
            }

            // 2. 尝试用户桌面
            WCHAR userDesktop[MAX_PATH] = {0};
            if (SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, SHGFP_TYPE_CURRENT, userDesktop) == S_OK) {
                std::wstring linkPath = std::wstring(userDesktop) + L"\\Acmd.lnk";
                ppf->Save(linkPath.c_str(), TRUE);
            }

            ppf->Release();
        }
        psl->Release();
    }

    if (coInit) {
        CoUninitialize();
    }
}

ULONGLONG Service::GetFileVersion(const std::wstring& filePath) {
    DWORD dwHandle = 0;
    DWORD dwSize = GetFileVersionInfoSizeW(filePath.c_str(), &dwHandle);
    if (dwSize == 0) {
        return 0;
    }

    std::vector<BYTE> data(dwSize);
    if (!GetFileVersionInfoW(filePath.c_str(), dwHandle, dwSize, data.data())) {
        return 0;
    }

    VS_FIXEDFILEINFO* pFileInfo = nullptr;
    UINT uLen = 0;
    if (VerQueryValueW(data.data(), L"\\", (LPVOID*)&pFileInfo, &uLen) && pFileInfo && uLen >= sizeof(VS_FIXEDFILEINFO)) {
        return ((ULONGLONG)pFileInfo->dwFileVersionMS << 32) | pFileInfo->dwFileVersionLS;
    }

    return 0;
}

std::wstring Service::GetFileVersionString(const std::wstring& filePath) {
    DWORD dwHandle = 0;
    DWORD dwSize = GetFileVersionInfoSizeW(filePath.c_str(), &dwHandle);
    if (dwSize != 0) {
        std::vector<BYTE> data(dwSize);
        if (GetFileVersionInfoW(filePath.c_str(), dwHandle, dwSize, data.data())) {
            // 尝试读取 StringFileInfo 的 FileVersion
            LPWSTR lpszVersion = nullptr;
            UINT uLen = 0;
            if (VerQueryValueW(data.data(), L"\\StringFileInfo\\040904b0\\FileVersion", (LPVOID*)&lpszVersion, &uLen) && lpszVersion && uLen > 0) {
                return std::wstring(lpszVersion);
            }
        }
    }
    // 回退到数字格式化
    return FormatVersion(GetFileVersion(filePath));
}

std::wstring Service::FormatVersion(ULONGLONG version) {
    if (version == 0) {
        return L"1.0.0.0";
    }
    DWORD major = (DWORD)(version >> 48) & 0xFFFF;
    DWORD minor = (DWORD)(version >> 32) & 0xFFFF;
    DWORD build = (DWORD)(version >> 16) & 0xFFFF;
    DWORD rev = (DWORD)(version & 0xFFFF);
    return std::to_wstring(major) + L"." + std::to_wstring(minor) + L"." +
           std::to_wstring(build) + L"." + std::to_wstring(rev);
}

bool Service::IsInstalled() {
    SC_HANDLE scManager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scManager) {
        return false;
    }

    SC_HANDLE service = OpenServiceW(scManager, kServiceName, SERVICE_QUERY_CONFIG);
    bool installed = (service != nullptr);
    if (service) {
        CloseServiceHandle(service);
    }
    CloseServiceHandle(scManager);
    return installed;
}

bool Service::Install() {
    WCHAR currentModulePath[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, currentModulePath, MAX_PATH);
    std::wstring currentExe = currentModulePath;
    ULONGLONG currentVer = GetFileVersion(currentExe);
    std::wstring currentVerStr = GetFileVersionString(currentExe);

    std::wstring targetDir = GetDefaultInstallDir();
    std::wstring targetExe = GetDefaultInstallExePath();

    SC_HANDLE scManager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scManager) {
        return false;
    }

    SC_HANDLE service = OpenServiceW(scManager, kServiceName, SERVICE_ALL_ACCESS);

    if (service) {
        // 1. 服务已存在：查询当前已安装服务指向的 EXE 路径和版本
        DWORD bytesNeeded = 0;
        QueryServiceConfigW(service, nullptr, 0, &bytesNeeded);
        std::vector<BYTE> configBuf(bytesNeeded);
        LPQUERY_SERVICE_CONFIGW pConfig = (LPQUERY_SERVICE_CONFIGW)configBuf.data();

        std::wstring existingExePath = targetExe;
        if (QueryServiceConfigW(service, pConfig, bytesNeeded, &bytesNeeded) && pConfig->lpBinaryPathName) {
            std::wstring rawBin = pConfig->lpBinaryPathName;
            // 去除引号和 -service 参数
            size_t firstQuote = rawBin.find(L"\"");
            if (firstQuote != std::wstring::npos) {
                size_t secondQuote = rawBin.find(L"\"", firstQuote + 1);
                if (secondQuote != std::wstring::npos) {
                    existingExePath = rawBin.substr(firstQuote + 1, secondQuote - firstQuote - 1);
                }
            } else {
                size_t space = rawBin.find(L" ");
                if (space != std::wstring::npos) {
                    existingExePath = rawBin.substr(0, space);
                } else {
                    existingExePath = rawBin;
                }
            }
        }

        ULONGLONG installedVer = GetFileVersion(existingExePath);
        std::wstring installedVerStr = GetFileVersionString(existingExePath);

        // 如果当前要安装的版本比已安装的版本低 -> 拒绝降级安装！
        if (currentVer != 0 && installedVer != 0 && currentVer < installedVer) {
            CloseServiceHandle(service);
            CloseServiceHandle(scManager);

            std::wstring msg = L"系统中已安装了更高版本的 ACMD 服务 (" + installedVerStr + L")。\n"
                               L"当前运行版本 (" + currentVerStr + L") 较旧，已拒绝降级回退到旧版本！";
            MessageBoxW(nullptr, msg.c_str(), L"ACMD 安装已被拒绝", MB_ICONWARNING | MB_OK);
            return false;
        }

        // 版本相同或更高 -> 执行平滑更新
        Stop();
        Sleep(500);

        // 若当前 exe 路径与目标路径不一致，将新版本文件覆盖拷贝到目标目录
        if (_wcsicmp(currentExe.c_str(), existingExePath.c_str()) != 0) {
            std::filesystem::create_directories(std::filesystem::path(existingExePath).parent_path());
            CopyFileW(currentExe.c_str(), existingExePath.c_str(), FALSE);
        }

        std::wstring binPath = L"\"" + existingExePath + L"\" -service";
        ChangeServiceConfigW(
            service,
            SERVICE_WIN32_OWN_PROCESS,
            SERVICE_AUTO_START,
            SERVICE_ERROR_NORMAL,
            binPath.c_str(),
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            kServiceDisplayName
        );

        SERVICE_DESCRIPTIONW desc;
        desc.lpDescription = const_cast<LPWSTR>(kServiceDescription);
        ChangeServiceConfig2W(service, SERVICE_CONFIG_DESCRIPTION, &desc);

        SC_ACTION actions[3] = {
            { SC_ACTION_RESTART, 5000 },
            { SC_ACTION_RESTART, 5000 },
            { SC_ACTION_RESTART, 5000 }
        };
        SERVICE_FAILURE_ACTIONSW fa = {0};
        fa.dwResetPeriod = 86400;
        fa.cActions = 3;
        fa.lpsaActions = actions;
        ChangeServiceConfig2W(service, SERVICE_CONFIG_FAILURE_ACTIONS, &fa);

        CloseServiceHandle(service);
        CloseServiceHandle(scManager);

        Start();
        CreateAcmdDesktopShortcut(existingExePath);
        std::wstring msg = L"ACMD 服务已成功更新并启动！\n当前版本: " + currentVerStr;
        MessageBoxW(nullptr, msg.c_str(), L"ACMD 服务更新成功", MB_ICONINFORMATION | MB_OK);
        return true;
    }

    // 2. 没有安装服务的情况：默认安装至 C:\Program Files\ACMD 并启动服务
    std::filesystem::create_directories(targetDir);

    // 复制自身到 C:\Program Files\ACMD\acmd.exe
    if (_wcsicmp(currentExe.c_str(), targetExe.c_str()) != 0) {
        CopyFileW(currentExe.c_str(), targetExe.c_str(), FALSE);
    }

    // 将 C:\Program Files\ACMD 添加至系统 PATH 环境变量
    HKEY hEnvKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment", 0, KEY_READ | KEY_WRITE, &hEnvKey) == ERROR_SUCCESS) {
        WCHAR pathBuf[32768] = {0};
        DWORD pathSize = sizeof(pathBuf);
        if (RegQueryValueExW(hEnvKey, L"Path", nullptr, nullptr, (LPBYTE)pathBuf, &pathSize) == ERROR_SUCCESS) {
            std::wstring fullPath = pathBuf;
            if (fullPath.find(targetDir) == std::wstring::npos) {
                if (!fullPath.empty() && fullPath.back() != L';') {
                    fullPath += L";";
                }
                fullPath += targetDir;
                RegSetValueExW(hEnvKey, L"Path", 0, REG_EXPAND_SZ, (const BYTE*)fullPath.c_str(), (DWORD)((fullPath.length() + 1) * sizeof(wchar_t)));
                SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Environment", SMTO_ABORTIFHUNG, 2000, nullptr);
            }
        }
        RegCloseKey(hEnvKey);
    }

    std::wstring binPath = L"\"" + targetExe + L"\" -service";

    service = CreateServiceW(
        scManager,
        kServiceName,
        kServiceDisplayName,
        SERVICE_ALL_ACCESS,
        SERVICE_WIN32_OWN_PROCESS,
        SERVICE_AUTO_START,
        SERVICE_ERROR_NORMAL,
        binPath.c_str(),
        nullptr,
        nullptr,
        nullptr,
        nullptr, // LocalSystem
        nullptr
    );

    if (!service) {
        CloseServiceHandle(scManager);
        return false;
    }

    SERVICE_DESCRIPTIONW desc;
    desc.lpDescription = const_cast<LPWSTR>(kServiceDescription);
    ChangeServiceConfig2W(service, SERVICE_CONFIG_DESCRIPTION, &desc);

    SC_ACTION actions[3] = {
        { SC_ACTION_RESTART, 5000 },
        { SC_ACTION_RESTART, 5000 },
        { SC_ACTION_RESTART, 5000 }
    };
    SERVICE_FAILURE_ACTIONSW fa = {0};
    fa.dwResetPeriod = 86400;
    fa.cActions = 3;
    fa.lpsaActions = actions;
    ChangeServiceConfig2W(service, SERVICE_CONFIG_FAILURE_ACTIONS, &fa);

    CloseServiceHandle(service);
    CloseServiceHandle(scManager);

    Start();
    CreateAcmdDesktopShortcut(targetExe);
    std::wstring msg = L"ACMD 服务已成功安装至 " + targetDir + L" 并已启动！\n现在直接在任意终端运行 acmd 或双击桌面 Acmd 图标即可秒开管理员终端。";
    MessageBoxW(nullptr, msg.c_str(), L"ACMD 安装成功", MB_ICONINFORMATION | MB_OK);
    return true;
}

bool Service::Uninstall() {
    Stop();

    SC_HANDLE scManager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scManager) {
        return false;
    }

    SC_HANDLE service = OpenServiceW(scManager, kServiceName, DELETE);
    if (!service) {
        CloseServiceHandle(scManager);
        return false;
    }

    BOOL success = DeleteService(service);
    CloseServiceHandle(service);
    CloseServiceHandle(scManager);
    return success != FALSE;
}

bool Service::Start() {
    SC_HANDLE scManager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scManager) {
        return false;
    }

    SC_HANDLE service = OpenServiceW(scManager, kServiceName, SERVICE_START | SERVICE_QUERY_STATUS);
    if (!service) {
        CloseServiceHandle(scManager);
        return false;
    }

    SERVICE_STATUS_PROCESS status;
    DWORD bytesNeeded = 0;
    if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (LPBYTE)&status, sizeof(status), &bytesNeeded)) {
        if (status.dwCurrentState == SERVICE_RUNNING || status.dwCurrentState == SERVICE_START_PENDING) {
            CloseServiceHandle(service);
            CloseServiceHandle(scManager);
            return true;
        }
    }

    BOOL success = StartServiceW(service, 0, nullptr);
    CloseServiceHandle(service);
    CloseServiceHandle(scManager);
    return success != FALSE;
}

bool Service::Stop() {
    SC_HANDLE scManager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scManager) {
        return false;
    }

    SC_HANDLE service = OpenServiceW(scManager, kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!service) {
        CloseServiceHandle(scManager);
        return false;
    }

    SERVICE_STATUS status;
    ControlService(service, SERVICE_CONTROL_STOP, &status);

    // 等待服务彻底停止并释放文件句柄
    SERVICE_STATUS_PROCESS ssp;
    DWORD bytesNeeded = 0;
    for (int i = 0; i < 20; ++i) {
        if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (LPBYTE)&ssp, sizeof(ssp), &bytesNeeded)) {
            if (ssp.dwCurrentState == SERVICE_STOPPED) {
                break;
            }
        }
        Sleep(100);
    }

    CloseServiceHandle(service);
    CloseServiceHandle(scManager);
    return true;
}

bool Service::IsRunning() {
    SC_HANDLE scManager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scManager) {
        return false;
    }

    SC_HANDLE service = OpenServiceW(scManager, kServiceName, SERVICE_QUERY_STATUS);
    if (!service) {
        CloseServiceHandle(scManager);
        return false;
    }

    SERVICE_STATUS_PROCESS status;
    DWORD bytesNeeded = 0;
    bool running = false;
    if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (LPBYTE)&status, sizeof(status), &bytesNeeded)) {
        running = (status.dwCurrentState == SERVICE_RUNNING);
    }

    CloseServiceHandle(service);
    CloseServiceHandle(scManager);
    return running;
}

void Service::RunService() {
    WCHAR serviceName[] = L"";
    SERVICE_TABLE_ENTRYW dispatchTable[] = {
        { serviceName, (LPSERVICE_MAIN_FUNCTIONW)SvcMain },
        { nullptr, nullptr }
    };

    StartServiceCtrlDispatcherW(dispatchTable);
}

VOID WINAPI Service::SvcMain(DWORD dwArgc, LPWSTR* lpszArgv) {
    g_svcStatusHandle = RegisterServiceCtrlHandlerW(kServiceName, SvcCtrlHandler);
    if (!g_svcStatusHandle) {
        return;
    }

    g_svcStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_svcStatus.dwServiceSpecificExitCode = 0;

    SetSvcStatus(SERVICE_START_PENDING, NO_ERROR, 3000);

    g_svcStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_svcStopEvent) {
        SetSvcStatus(SERVICE_STOPPED, GetLastError(), 0);
        return;
    }

    SetSvcStatus(SERVICE_RUNNING, NO_ERROR, 0);

    SvcRun();

    SetSvcStatus(SERVICE_STOPPED, NO_ERROR, 0);
}

VOID WINAPI Service::SvcCtrlHandler(DWORD dwCtrl) {
    switch (dwCtrl) {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            SetSvcStatus(SERVICE_STOP_PENDING, NO_ERROR, 0);
            g_pipeRunning = false;
            if (g_svcStopEvent) {
                SetEvent(g_svcStopEvent);
            }
            break;

        case kControlLaunch:
            // 通过标准控制码秒开
            LaunchElevatedProcessOnSession(TerminalPreference::kAuto, ExecMode::kInteractive, L"", L"");
            break;

        case SERVICE_CONTROL_INTERROGATE:
            break;

        default:
            break;
    }
}

void Service::SetSvcStatus(DWORD dwCurrentState, DWORD dwWin32ExitCode, DWORD dwWaitHint) {
    static DWORD checkPoint = 1;

    g_svcStatus.dwCurrentState = dwCurrentState;
    g_svcStatus.dwWin32ExitCode = dwWin32ExitCode;
    g_svcStatus.dwWaitHint = dwWaitHint;

    if (dwCurrentState == SERVICE_START_PENDING) {
        g_svcStatus.dwControlsAccepted = 0;
    } else {
        g_svcStatus.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    }

    if (dwCurrentState == SERVICE_RUNNING || dwCurrentState == SERVICE_STOPPED) {
        g_svcStatus.dwCheckPoint = 0;
    } else {
        g_svcStatus.dwCheckPoint = checkPoint++;
    }

    SetServiceStatus(g_svcStatusHandle, &g_svcStatus);
}

void Service::PipeServerLoop() {
    // 创建允许低权限/普通用户连接的 SDDL 安全描述符
    PSECURITY_DESCRIPTOR pSD = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GRGW;;;WD)(A;;GRGW;;;AU)S:(ML;;NW;;;LW)",
            SDDL_REVISION_1,
            &pSD,
            nullptr)) {
        return;
    }

    SECURITY_ATTRIBUTES sa = { sizeof(sa), pSD, FALSE };

    g_pipeRunning = true;

    while (g_pipeRunning) {
        HANDLE hPipe = CreateNamedPipeW(
            kPipeName,
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
            PIPE_UNLIMITED_INSTANCES,
            sizeof(LaunchResponse),
            sizeof(LaunchRequest),
            0,
            &sa
        );

        if (hPipe == INVALID_HANDLE_VALUE) {
            Sleep(500);
            continue;
        }

        OVERLAPPED ol = {0};
        ol.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

        BOOL connected = ConnectNamedPipe(hPipe, &ol);
        if (!connected) {
            DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                HANDLE waitEvents[] = { ol.hEvent, g_svcStopEvent };
                DWORD waitRes = WaitForMultipleObjects(2, waitEvents, FALSE, INFINITE);
                if (waitRes == WAIT_OBJECT_0) {
                    connected = TRUE;
                } else {
                    // 收到停止信号
                    CloseHandle(ol.hEvent);
                    CloseHandle(hPipe);
                    break;
                }
            } else if (err == ERROR_PIPE_CONNECTED) {
                connected = TRUE;
            }
        }

        if (connected) {
            LaunchRequest req = {0};
            DWORD bytesRead = 0;
            if (ReadFile(hPipe, &req, sizeof(req), &bytesRead, nullptr) && bytesRead == sizeof(req)) {
                LaunchResponse resp = {0};
                resp.structSize = sizeof(resp);

                std::wstring customCmd = req.customCommand;
                std::wstring workDir = req.workingDirectory;
                std::wstring launchedTerm;
                DWORD errCode = 0;

                resp.success = LaunchElevatedProcessOnSession(
                    req.preference,
                    req.execMode,
                    customCmd,
                    workDir,
                    &launchedTerm,
                    &errCode
                );
                resp.errorCode = errCode;
                wcsncpy_s(resp.launchedTerminal, launchedTerm.c_str(), _TRUNCATE);

                DWORD bytesWritten = 0;
                WriteFile(hPipe, &resp, sizeof(resp), &bytesWritten, nullptr);
                FlushFileBuffers(hPipe);
            }

            DisconnectNamedPipe(hPipe);
        }

        CloseHandle(ol.hEvent);
        CloseHandle(hPipe);
    }

    if (pSD) {
        LocalFree(pSD);
    }
}

void Service::SvcRun() {
    std::thread pipeThread(PipeServerLoop);

    // 等待服务停止事件
    WaitForSingleObject(g_svcStopEvent, INFINITE);

    g_pipeRunning = false;

    // 唤醒管道并回收线程
    HANDLE hDummy = CreateFileW(kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hDummy != INVALID_HANDLE_VALUE) {
        CloseHandle(hDummy);
    }

    if (pipeThread.joinable()) {
        pipeThread.join();
    }
}

bool Service::LaunchElevatedProcessOnSession(
    TerminalPreference preference,
    ExecMode execMode,
    const std::wstring& customCommand,
    const std::wstring& workingDirectory,
    std::wstring* outLaunchedTerminal,
    DWORD* outErrorCode
) {
    // 1. 获取活跃交互式控制台会话 ID
    DWORD sessionId = WTSGetActiveConsoleSessionId();
    if (sessionId == 0xFFFFFFFF) {
        WTS_SESSION_INFOW* pSessions = nullptr;
        DWORD sessionCount = 0;
        if (WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &pSessions, &sessionCount)) {
            for (DWORD i = 0; i < sessionCount; i++) {
                if (pSessions[i].State == WTSActive) {
                    sessionId = pSessions[i].SessionId;
                    break;
                }
            }
            WTSFreeMemory(pSessions);
        }
    }

    if (sessionId == 0xFFFFFFFF) {
        if (outErrorCode) *outErrorCode = ERROR_NO_TOKEN;
        return false;
    }

    // 2. 查询该会话的用户主 Token
    HANDLE hUserToken = nullptr;
    if (!WTSQueryUserToken(sessionId, &hUserToken)) {
        if (outErrorCode) *outErrorCode = GetLastError();
        return false;
    }

    // 3. 提取 LinkedToken (提权管理员 Token)
    TOKEN_LINKED_TOKEN linkedToken = {0};
    DWORD retLen = 0;
    HANDLE hTargetToken = nullptr;

    if (GetTokenInformation(hUserToken, TokenLinkedToken, &linkedToken, sizeof(linkedToken), &retLen) && linkedToken.LinkedToken) {
        hTargetToken = linkedToken.LinkedToken;
    } else {
        // 若没有拆分 Token（例如禁用 UAC 或已是管理员），直接复制原 Token
        hTargetToken = hUserToken;
    }

    // 4. 复制为 Primary Token 并赋予全部访问权限
    HANDLE hPrimaryToken = nullptr;
    if (!DuplicateTokenEx(hTargetToken, TOKEN_ALL_ACCESS, nullptr, SecurityImpersonation, TokenPrimary, &hPrimaryToken)) {
        if (outErrorCode) *outErrorCode = GetLastError();
        if (hTargetToken != hUserToken) CloseHandle(hTargetToken);
        CloseHandle(hUserToken);
        return false;
    }

    if (hTargetToken != hUserToken) {
        CloseHandle(hTargetToken);
    }
    CloseHandle(hUserToken);

    // 5. 设置 Token Session 为当前目标桌面 Session
    SetTokenInformation(hPrimaryToken, TokenSessionId, &sessionId, sizeof(sessionId));

    // 6. 创建对应用户环境块
    LPVOID pEnv = nullptr;
    CreateEnvironmentBlock(&pEnv, hPrimaryToken, FALSE);

    // 7. 配置启动信息并指定 WinSta0\Default 交互桌面
    STARTUPINFOW si = { sizeof(si) };
    si.lpDesktop = const_cast<LPWSTR>(L"WinSta0\\Default");

    // 8. 构建最终命令行
    std::wstring terminalName;
    std::wstring cmdLine = TerminalDetector::BuildCommandLine(
        preference,
        execMode,
        customCommand,
        workingDirectory,
        &terminalName
    );

    if (outLaunchedTerminal) {
        *outLaunchedTerminal = terminalName;
    }

    // 9. 调用 CreateProcessAsUserW 零 UAC 拉起终端
    PROCESS_INFORMATION pi = {0};
    std::vector<WCHAR> cmdLineBuf(cmdLine.begin(), cmdLine.end());
    cmdLineBuf.push_back(L'\0');

    LPCWSTR pWorkDir = workingDirectory.empty() ? nullptr : workingDirectory.c_str();

    BOOL created = CreateProcessAsUserW(
        hPrimaryToken,
        nullptr,
        cmdLineBuf.data(),
        nullptr,
        nullptr,
        FALSE,
        NORMAL_PRIORITY_CLASS | CREATE_UNICODE_ENVIRONMENT,
        pEnv,
        pWorkDir,
        &si,
        &pi
    );

    if (!created) {
        if (outErrorCode) *outErrorCode = GetLastError();
    } else {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        if (outErrorCode) *outErrorCode = ERROR_SUCCESS;
    }

    if (pEnv) {
        DestroyEnvironmentBlock(pEnv);
    }
    CloseHandle(hPrimaryToken);

    return created != FALSE;
}

} // namespace ACMD