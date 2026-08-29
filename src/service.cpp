#include "service.h"
#include "terminal_detector.h"
#include <wtsapi32.h>
#include <userenv.h>
#include <sddl.h>
#include <thread>
#include <vector>
#include <iostream>

#pragma comment(lib, "wtsapi32.lib")
#pragma comment(lib, "userenv.lib")
#pragma comment(lib, "advapi32.lib")

namespace ACMD {

bool Service::Install() {
    WCHAR modulePath[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, modulePath, MAX_PATH);

    std::wstring binPath = L"\"" + std::wstring(modulePath) + L"\" -service";

    SC_HANDLE scManager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scManager) {
        return false;
    }

    SC_HANDLE service = CreateServiceW(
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
        DWORD err = GetLastError();
        if (err == ERROR_SERVICE_EXISTS) {
            // 服务已存在：打开现有服务并更新配置（路径、描述等）
            service = OpenServiceW(scManager, kServiceName, SERVICE_ALL_ACCESS);
            if (service) {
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
            }
        }
    }

    if (service) {
        SERVICE_DESCRIPTIONW desc;
        desc.lpDescription = const_cast<LPWSTR>(kServiceDescription);
        ChangeServiceConfig2W(service, SERVICE_CONFIG_DESCRIPTION, &desc);

        // 设置崩溃自动重启恢复策略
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
    }

    CloseServiceHandle(scManager);

    // 尝试立即启动服务
    Start();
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

    SC_HANDLE service = OpenServiceW(scManager, kServiceName, SERVICE_STOP);
    if (!service) {
        CloseServiceHandle(scManager);
        return false;
    }

    SERVICE_STATUS status;
    BOOL success = ControlService(service, SERVICE_CONTROL_STOP, &status);
    CloseServiceHandle(service);
    CloseServiceHandle(scManager);
    return success != FALSE;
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
            LaunchElevatedProcessOnSession(TerminalPreference::kAuto, L"", L"");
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