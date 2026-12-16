#include "service.h"
#include "terminal_detector.h"
#include <wtsapi32.h>
#include <userenv.h>
#include <sddl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <lmaccess.h>   // NetLocalGroupAddMembers / DelMembers(Grant 模式瞬时加组)
#include <lmerr.h>      // NERR_Success
#include <ntsecapi.h>   // LsaLogonUser / KERB_S4U_LOGON(Grant kUac 的 S4U 登录)
#ifndef STATUS_SUCCESS
#define STATUS_SUCCESS ((NTSTATUS)0x00000000L)
#endif
#include <thread>
#include <vector>
#include <filesystem>
#include <mutex>
#include <algorithm>
#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <security.h>   // GetUserNameExW / NameUserPrincipal(S4U UPN 解析;内含 sspi/secext)

#pragma comment(lib, "wtsapi32.lib")
#pragma comment(lib, "userenv.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "version.lib")
#pragma comment(lib, "netapi32.lib")
#pragma comment(lib, "secur32.lib") // LsaRegisterLogonProcess / LsaLogonUser

namespace ACMD {

// ---------------------------------------------------------------------------
// 服务日志(远端部署定位用):追加写 %ProgramData%\ACMD\service.log,
// 超 1MB 自动重建。仅记录请求生命周期与关键错误码,便于无调试器的机器排查。
// ---------------------------------------------------------------------------
static void SvcLog(const std::wstring& line) {
    static SRWLOCK logLock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&logLock);
    do {
        WCHAR commonData[MAX_PATH] = {0};
        if (!SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_APPDATA, nullptr, SHGFP_TYPE_CURRENT, commonData))) {
            break;
        }
        std::wstring dir = std::wstring(commonData) + L"\\ACMD";
        CreateDirectoryW(dir.c_str(), nullptr);
        std::wstring logPath = dir + L"\\service.log";
        HANDLE hProbe = CreateFileW(logPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hProbe != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz = {0};
            GetFileSizeEx(hProbe, &sz);
            CloseHandle(hProbe);
            if (sz.QuadPart > 1024 * 1024) {
                DeleteFileW(logPath.c_str());
            }
        }
        HANDLE h = CreateFileW(logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            break;
        }
        SYSTEMTIME st = {0};
        GetLocalTime(&st);
        // pid 入行:三形态服务共用一个日志文件,靠它区分写入者
        WCHAR ts[64] = {0};
        swprintf_s(ts, L"[%04u-%02u-%02u %02u:%02u:%02u.%03u pid=%lu] ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, GetCurrentProcessId());
        std::wstring out = std::wstring(ts) + line + L"\r\n";
        DWORD written = 0;
        WriteFile(h, out.c_str(), (DWORD)(out.size() * sizeof(WCHAR)), &written, nullptr);
        CloseHandle(h);
    } while (false);
    ReleaseSRWLockExclusive(&logLock);
}

static std::wstring Hex32(DWORD v) {
    wchar_t buf[16] = {0};
    swprintf_s(buf, L"0x%08X", v);
    return buf;
}

// ---------------------------------------------------------------------------
// 安装目录与快捷方式
// ---------------------------------------------------------------------------

std::wstring Service::GetDefaultInstallDir(AppFlavor flavor) {
    const FlavorInfo& fl = GetFlavorInfo(flavor);
    WCHAR progFiles[MAX_PATH] = {0};
    if (SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, SHGFP_TYPE_CURRENT, progFiles) == S_OK) {
        return std::wstring(progFiles) + L"\\" + fl.installDirName;
    }
    return std::wstring(L"C:\\Program Files\\") + fl.installDirName;
}

std::wstring Service::GetDefaultInstallExePath(AppFlavor flavor) {
    return GetDefaultInstallDir(flavor) + L"\\" + GetFlavorInfo(flavor).exeName;
}

// ---------------------------------------------------------------------------
// 形态主题图标:三份 .ico 以 RCDATA 内嵌于单二进制,安装时按形态自解压到
// 安装目录,快捷方式引用它(单二进制共享同一个嵌入图标,形态差异由此体现)
// ---------------------------------------------------------------------------

#include "../resources/resource.h"

static PCWSTR FlavorIconResourceId(AppFlavor flavor) {
    switch (flavor) {
        case AppFlavor::kPowerShell: return MAKEINTRESOURCEW(IDR_FLAVOR_ICON_PWSH);
        case AppFlavor::kBash:       return MAKEINTRESOURCEW(IDR_FLAVOR_ICON_BASH);
        default:                     return MAKEINTRESOURCEW(IDR_FLAVOR_ICON_CMD);
    }
}

// 把当前形态的主题图标解压到 exe 旁的 <productName>.ico;失败返回空
static std::wstring ExtractFlavorIcon(AppFlavor flavor, const std::wstring& exePath) {
    size_t slash = exePath.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return L"";
    }
    std::wstring icoPath = exePath.substr(0, slash + 1) + GetFlavorInfo(flavor).productName + L".ico";

    HRSRC hRes = FindResourceW(nullptr, FlavorIconResourceId(flavor), RT_RCDATA);
    if (!hRes) {
        return L"";
    }
    HGLOBAL hData = LoadResource(nullptr, hRes);
    if (!hData) {
        return L"";
    }
    LPVOID p = LockResource(hData);
    DWORD size = SizeofResource(nullptr, hRes);
    if (!p || size == 0) {
        return L"";
    }

    HANDLE hFile = CreateFileW(icoPath.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return L"";
    }
    DWORD written = 0;
    WriteFile(hFile, p, size, &written, nullptr);
    CloseHandle(hFile);
    return (written == size) ? icoPath : L"";
}

// 在桌面创建快捷方式
static void CreateDesktopShortcut(const FlavorInfo& fl, const std::wstring& exePath) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool coInit = SUCCEEDED(hr);

    IShellLinkW* psl = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (LPVOID*)&psl))) {
        std::wstring desc = std::wstring(fl.productName) + L" - 免 UAC 秒开管理员终端";
        // 图标优先用解压出的形态主题图标,失败回退 exe 自带图标
        std::wstring icoPath = ExtractFlavorIcon(fl.flavor, exePath);
        psl->SetPath(exePath.c_str());
        psl->SetDescription(desc.c_str());
        psl->SetIconLocation(icoPath.empty() ? exePath.c_str() : icoPath.c_str(), 0);

        IPersistFile* ppf = nullptr;
        if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, (LPVOID*)&ppf))) {
            // 1. 公共桌面
            WCHAR commonDesktop[MAX_PATH] = {0};
            if (SHGetFolderPathW(nullptr, CSIDL_COMMON_DESKTOPDIRECTORY, nullptr, SHGFP_TYPE_CURRENT, commonDesktop) == S_OK) {
                std::wstring linkPath = std::wstring(commonDesktop) + L"\\" + fl.shortcutName;
                ppf->Save(linkPath.c_str(), TRUE);
            }

            // 2. 用户桌面
            WCHAR userDesktop[MAX_PATH] = {0};
            if (SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, SHGFP_TYPE_CURRENT, userDesktop) == S_OK) {
                std::wstring linkPath = std::wstring(userDesktop) + L"\\" + fl.shortcutName;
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

// 在开始菜单创建快捷方式(公共 + 当前用户),与桌面快捷方式成对出现
static void CreateStartMenuShortcut(const FlavorInfo& fl, const std::wstring& exePath) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool coInit = SUCCEEDED(hr);

    IShellLinkW* psl = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (LPVOID*)&psl))) {
        std::wstring desc = std::wstring(fl.productName) + L" - 免 UAC 秒开管理员终端";
        // 图标优先用解压出的形态主题图标,失败回退 exe 自带图标
        std::wstring icoPath = ExtractFlavorIcon(fl.flavor, exePath);
        psl->SetPath(exePath.c_str());
        psl->SetDescription(desc.c_str());
        psl->SetIconLocation(icoPath.empty() ? exePath.c_str() : icoPath.c_str(), 0);

        IPersistFile* ppf = nullptr;
        if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, (LPVOID*)&ppf))) {
            // 1. 公共开始菜单(所有用户可见): Programs\<ProductName>\<ShortcutName>
            WCHAR commonPrograms[MAX_PATH] = {0};
            if (SHGetFolderPathW(nullptr, CSIDL_COMMON_PROGRAMS, nullptr, SHGFP_TYPE_CURRENT, commonPrograms) == S_OK) {
                std::wstring dir = std::wstring(commonPrograms) + L"\\" + fl.productName;
                std::filesystem::create_directories(dir);
                std::wstring linkPath = dir + L"\\" + fl.shortcutName;
                ppf->Save(linkPath.c_str(), TRUE);
            }

            // 2. 当前用户开始菜单: Programs\<ProductName>\<ShortcutName>
            WCHAR userPrograms[MAX_PATH] = {0};
            if (SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, SHGFP_TYPE_CURRENT, userPrograms) == S_OK) {
                std::wstring dir = std::wstring(userPrograms) + L"\\" + fl.productName;
                std::filesystem::create_directories(dir);
                std::wstring linkPath = dir + L"\\" + fl.shortcutName;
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

// ---------------------------------------------------------------------------
// 版本信息
// ---------------------------------------------------------------------------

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
            LPWSTR lpszVersion = nullptr;
            UINT uLen = 0;
            if (VerQueryValueW(data.data(), L"\\StringFileInfo\\040904b0\\FileVersion", (LPVOID*)&lpszVersion, &uLen) && lpszVersion && uLen > 0) {
                return std::wstring(lpszVersion);
            }
        }
    }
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

// ---------------------------------------------------------------------------
// 服务状态查询与控制
// ---------------------------------------------------------------------------

bool Service::IsInstalled(AppFlavor flavor) {
    const FlavorInfo& fl = GetFlavorInfo(flavor);
    SC_HANDLE scManager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scManager) {
        return false;
    }

    SC_HANDLE service = OpenServiceW(scManager, fl.serviceName, SERVICE_QUERY_CONFIG);
    bool installed = (service != nullptr);
    if (service) {
        CloseServiceHandle(service);
    }
    CloseServiceHandle(scManager);
    return installed;
}

bool Service::Start(AppFlavor flavor) {
    const FlavorInfo& fl = GetFlavorInfo(flavor);
    SC_HANDLE scManager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scManager) {
        return false;
    }

    SC_HANDLE service = OpenServiceW(scManager, fl.serviceName, SERVICE_START | SERVICE_QUERY_STATUS);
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

bool Service::Stop(AppFlavor flavor) {
    const FlavorInfo& fl = GetFlavorInfo(flavor);
    SC_HANDLE scManager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scManager) {
        return false;
    }

    SC_HANDLE service = OpenServiceW(scManager, fl.serviceName, SERVICE_STOP | SERVICE_QUERY_STATUS);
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

bool Service::IsRunning(AppFlavor flavor) {
    const FlavorInfo& fl = GetFlavorInfo(flavor);
    SC_HANDLE scManager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scManager) {
        return false;
    }

    SC_HANDLE service = OpenServiceW(scManager, fl.serviceName, SERVICE_QUERY_STATUS);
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

// ---------------------------------------------------------------------------
// 系统环境变量 PATH(按 ';' 拆分逐项精确比较,避免子串误判)
// ---------------------------------------------------------------------------

static bool IsPathEntryPresent(const std::wstring& pathValue, std::wstring dir) {
    while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L' ')) {
        dir.pop_back();
    }
    if (dir.empty()) {
        return false;
    }

    size_t start = 0;
    while (start <= pathValue.size()) {
        size_t end = pathValue.find(L';', start);
        if (end == std::wstring::npos) {
            end = pathValue.size();
        }
        std::wstring entry = pathValue.substr(start, end - start);
        while (!entry.empty() && (entry.back() == L'\\' || entry.back() == L' ')) {
            entry.pop_back();
        }
        if (!_wcsicmp(entry.c_str(), dir.c_str())) {
            return true;
        }
        start = end + 1;
    }
    return false;
}

static void AddDirToSystemPathIfMissing(const std::wstring& dir) {
    HKEY hEnvKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment",
                      0, KEY_READ | KEY_WRITE, &hEnvKey) != ERROR_SUCCESS) {
        return;
    }

    WCHAR pathBuf[32768] = {0};
    DWORD pathSize = sizeof(pathBuf);
    if (RegQueryValueExW(hEnvKey, L"Path", nullptr, nullptr, (LPBYTE)pathBuf, &pathSize) == ERROR_SUCCESS) {
        std::wstring fullPath = pathBuf;
        if (!IsPathEntryPresent(fullPath, dir)) {
            if (!fullPath.empty() && fullPath.back() != L';') {
                fullPath += L";";
            }
            fullPath += dir;
            RegSetValueExW(hEnvKey, L"Path", 0, REG_EXPAND_SZ,
                           (const BYTE*)fullPath.c_str(), (DWORD)((fullPath.length() + 1) * sizeof(wchar_t)));
            SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Environment",
                                SMTO_ABORTIFHUNG, 2000, nullptr);
        }
    }

    RegCloseKey(hEnvKey);
}

// ---------------------------------------------------------------------------
// 服务元数据(描述 + 失败自动重启)
// ---------------------------------------------------------------------------

static void ApplyServiceMetadata(SC_HANDLE service, const FlavorInfo& fl) {
    SERVICE_DESCRIPTIONW desc;
    desc.lpDescription = const_cast<LPWSTR>(fl.serviceDescription);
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
}

// ---------------------------------------------------------------------------
// 安装 / 卸载
// ---------------------------------------------------------------------------

// Grant 模式的服务启动参数后缀(写入 binPath,sc qc 一眼可见,绝不藏注册表)
static std::wstring GrantModeServiceArgs(GrantMode grantMode) {
    switch (grantMode) {
        case GrantMode::kUac:
            return L" -grant";
        case GrantMode::kSystem:
            return L" -grantsystem";
        default:
            return L"";
    }
}

// 安装成功提示里附加 Grant 模式的醒目警告(开启即等于自开本地提权后门)
static std::wstring GrantModeWarningSuffix(GrantMode grantMode) {
    if (grantMode == GrantMode::kOff) {
        return L"";
    }
    if (grantMode == GrantMode::kUac) {
        return L"\n\n⚠ Grant 模式已开启(--grant-admin):\n标准用户将被瞬时加组以获得管理员终端——\n这等同于本地提权后门,任何以该用户身份运行的程序\n(包括恶意软件)都可借道。仅限自有受控机器使用!";
    }
    return L"\n\n⚠ Grant 模式已开启(--grant-admin=system):\n标准用户将获得 SYSTEM 身份的终端——\n这等同于本地提权后门,且终端内文件归属/域认证均按 SYSTEM 计。\n仅限自有受控机器使用!";
}

bool Service::Install(AppFlavor flavor, GrantMode grantMode) {
    const FlavorInfo& fl = GetFlavorInfo(flavor);

    WCHAR currentModulePath[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, currentModulePath, MAX_PATH);
    std::wstring currentExe = currentModulePath;
    ULONGLONG currentVer = GetFileVersion(currentExe);
    std::wstring currentVerStr = GetFileVersionString(currentExe);

    // 规范安装路径:各形态独立目录,且固定在 Program Files 下(不可被普通用户写入)
    std::wstring targetDir = GetDefaultInstallDir(flavor);
    std::wstring targetExe = GetDefaultInstallExePath(flavor);

    SC_HANDLE scManager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
    if (!scManager) {
        return false;
    }

    SC_HANDLE service = OpenServiceW(scManager, fl.serviceName, SERVICE_ALL_ACCESS);

    if (service) {
        // 1. 服务已存在:读取现有 binPath 仅用于版本比较(只读,绝不向其写入)
        std::wstring existingExePath = targetExe;
        DWORD bytesNeeded = 0;
        QueryServiceConfigW(service, nullptr, 0, &bytesNeeded);
        if (bytesNeeded > 0) {
            std::vector<BYTE> configBuf(bytesNeeded);
            LPQUERY_SERVICE_CONFIGW pConfig = (LPQUERY_SERVICE_CONFIGW)configBuf.data();
            if (QueryServiceConfigW(service, pConfig, bytesNeeded, &bytesNeeded) && pConfig->lpBinaryPathName) {
                std::wstring rawBin = pConfig->lpBinaryPathName;
                size_t firstQuote = rawBin.find(L'"');
                if (firstQuote != std::wstring::npos) {
                    size_t secondQuote = rawBin.find(L'"', firstQuote + 1);
                    if (secondQuote != std::wstring::npos) {
                        existingExePath = rawBin.substr(firstQuote + 1, secondQuote - firstQuote - 1);
                    }
                } else {
                    size_t space = rawBin.find(L' ');
                    existingExePath = (space != std::wstring::npos) ? rawBin.substr(0, space) : rawBin;
                }
            }
        }

        ULONGLONG installedVer = GetFileVersion(existingExePath);

        // 2. 拒绝降级安装
        if (currentVer != 0 && installedVer != 0 && currentVer < installedVer) {
            std::wstring installedVerStr = GetFileVersionString(existingExePath);
            CloseServiceHandle(service);
            CloseServiceHandle(scManager);

            std::wstring msg = L"系统中已安装了更高版本的 " + std::wstring(fl.productName) + L" 服务 (" +
                               installedVerStr + L")。\n当前运行版本 (" + currentVerStr + L") 较旧,已拒绝降级!";
            MessageBoxW(nullptr, msg.c_str(), L"ACMD 安装已被拒绝", MB_ICONWARNING | MB_OK);
            return false;
        }

        // 3. 平滑更新:停止服务 → 部署到规范路径 → 重新指向并启动
        Stop(flavor);
        Sleep(500);

        std::filesystem::create_directories(targetDir);
        if (_wcsicmp(currentExe.c_str(), targetExe.c_str()) != 0) {
            CopyFileW(currentExe.c_str(), targetExe.c_str(), FALSE);
        }

        std::wstring binPath = L"\"" + targetExe + L"\" -service" + GrantModeServiceArgs(grantMode);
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
            fl.serviceDisplayName
        );

        ApplyServiceMetadata(service, fl);

        CloseServiceHandle(service);
        CloseServiceHandle(scManager);

        Start(flavor);
        CreateDesktopShortcut(fl, targetExe);
        CreateStartMenuShortcut(fl, targetExe);
        std::wstring msg = L"" + std::wstring(fl.productName) + L" 服务已成功更新并启动!\n当前版本: " + currentVerStr +
                           GrantModeWarningSuffix(grantMode);
        MessageBoxW(nullptr, msg.c_str(), L"ACMD 服务更新成功", MB_ICONINFORMATION | MB_OK);
        return true;
    }

    // 4. 全新安装:部署到规范目录,注册本形态独立服务
    std::filesystem::create_directories(targetDir);
    if (_wcsicmp(currentExe.c_str(), targetExe.c_str()) != 0) {
        CopyFileW(currentExe.c_str(), targetExe.c_str(), FALSE);
    }

    AddDirToSystemPathIfMissing(targetDir);

    std::wstring binPath = L"\"" + targetExe + L"\" -service" + GrantModeServiceArgs(grantMode);

    service = CreateServiceW(
        scManager,
        fl.serviceName,
        fl.serviceDisplayName,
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

    ApplyServiceMetadata(service, fl);

    CloseServiceHandle(service);
    CloseServiceHandle(scManager);

    Start(flavor);
    CreateDesktopShortcut(fl, targetExe);
    CreateStartMenuShortcut(fl, targetExe);
    std::wstring msg = L"" + std::wstring(fl.productName) + L" 服务已成功安装至 " + targetDir + L" 并已启动!\n" +
                       L"现在直接在任意终端运行 " + std::wstring(fl.exeName) + L" 或双击桌面 " +
                       std::wstring(fl.shortcutName) + L" 图标即可秒开管理员终端。" +
                       GrantModeWarningSuffix(grantMode);
    MessageBoxW(nullptr, msg.c_str(), L"ACMD 安装成功", MB_ICONINFORMATION | MB_OK);
    return true;
}

bool Service::Uninstall(AppFlavor flavor) {
    const FlavorInfo& fl = GetFlavorInfo(flavor);
    Stop(flavor);

    SC_HANDLE scManager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scManager) {
        return false;
    }

    SC_HANDLE service = OpenServiceW(scManager, fl.serviceName, DELETE);
    if (!service) {
        CloseServiceHandle(scManager);
        return false;
    }

    BOOL success = DeleteService(service);
    CloseServiceHandle(service);
    CloseServiceHandle(scManager);
    return success != FALSE;
}

// ---------------------------------------------------------------------------
// 服务主体
// ---------------------------------------------------------------------------

void Service::RunService(AppFlavor flavor, GrantMode grantMode) {
    g_flavor = flavor;
    g_grantMode = grantMode;
    const FlavorInfo& fl = GetFlavorInfo(flavor);

    WCHAR serviceName[64] = {0};
    wcsncpy_s(serviceName, fl.serviceName, _TRUNCATE);

    SERVICE_TABLE_ENTRYW dispatchTable[] = {
        { serviceName, (LPSERVICE_MAIN_FUNCTIONW)SvcMain },
        { nullptr, nullptr }
    };

    StartServiceCtrlDispatcherW(dispatchTable);
}

VOID WINAPI Service::SvcMain(DWORD dwArgc, LPWSTR* lpszArgv) {
    (void)dwArgc;
    (void)lpszArgv;

    g_svcStatusHandle = RegisterServiceCtrlHandlerW(GetFlavorInfo(g_flavor).serviceName, SvcCtrlHandler);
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

        case kControlLaunch: {
            // 通过标准控制码秒开。SCM 回调线程不可阻塞,
            // 进程创建投递到独立工作线程执行。
            std::thread([] {
                DWORD sessionId = 0;
                HANDLE hUserToken = nullptr;
                DWORD err = 0;
                if (ResolveActiveSessionUserToken(&sessionId, &hUserToken, &err)) {
                    std::wstring terminalName;
                    LaunchElevatedWithToken(
                        hUserToken, sessionId, L"",
                        TerminalHost::kAuto, ExecMode::kInteractive,
                        L"", L"", std::wstring(), &terminalName, nullptr);
                    CloseHandle(hUserToken);
                }
            }).detach();
            break;
        }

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

// 前置声明:Grant 机制区段定义在 CreateProcessInSession 之前,SvcRun 在更早处使用
static void GrantSelfHeal();

void Service::SvcRun() {
    // Grant(kUac)自愈:上次服务进程若在武装窗口内崩溃,状态文件会残留——
    // 启动即补撤组(幂等,普通安装无状态文件时零开销)
    GrantSelfHeal();

    std::thread pipeThread(PipeServerLoop);

    // 等待服务停止事件
    WaitForSingleObject(g_svcStopEvent, INFINITE);

    g_pipeRunning = false;

    // 管道线程在 ConnectNamedPipe 与同步传输中同时监听停止事件,会自行退出
    if (pipeThread.joinable()) {
        pipeThread.join();
    }
}

// ---------------------------------------------------------------------------
// 命名管道服务端(带调用者身份校验)
// ---------------------------------------------------------------------------

void Service::PipeServerLoop() {
    const FlavorInfo& fl = GetFlavorInfo(g_flavor);

    // 收紧的管道安全描述符:Authenticated Users 读写,SYSTEM/管理员完全控制。
    // (真正的调用者身份校验在 HandlePipeConnection 中逐连接进行)
    PSECURITY_DESCRIPTOR pSD = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GRGW;;;AU)(A;;GA;;;SY)(A;;GA;;;BA)S:(ML;;NW;;;LW)",
            SDDL_REVISION_1,
            &pSD,
            nullptr)) {
        return;
    }

    SECURITY_ATTRIBUTES sa = { sizeof(sa), pSD, FALSE };

    g_pipeRunning = true;

    while (g_pipeRunning) {
        HANDLE hPipe = CreateNamedPipeW(
            fl.pipeName,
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

        HANDLE hConnectEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        OVERLAPPED connectOl = {0};
        connectOl.hEvent = hConnectEvent;

        BOOL connected = ConnectNamedPipe(hPipe, &connectOl);
        if (!connected) {
            DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                HANDLE waitHandles[2] = { hConnectEvent, g_svcStopEvent };
                DWORD waitRes = WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
                if (waitRes != WAIT_OBJECT_0) {
                    // 收到停止信号:取消挂起的连接等待后退出
                    CancelIoEx(hPipe, nullptr);
                    DWORD dummy = 0;
                    GetOverlappedResult(hPipe, &connectOl, &dummy, TRUE);
                    CloseHandle(hConnectEvent);
                    CloseHandle(hPipe);
                    break;
                }
                connected = TRUE;
            } else if (err == ERROR_PIPE_CONNECTED) {
                connected = TRUE;
            } else {
                CloseHandle(hConnectEvent);
                CloseHandle(hPipe);
                continue;
            }
        }

        if (connected) {
            HandlePipeConnection(hPipe);
        }

        CloseHandle(hConnectEvent);
        CloseHandle(hPipe);
    }

    if (pSD) {
        LocalFree(pSD);
    }
}

// ---------------------------------------------------------------------------
// Grant 模式(kUac / kSystem):标准用户的"你的名字+管理员章"工牌生产线
//
// kUac:    瞬时把请求用户加入本地管理员组 → 回 740 让客户端走 runas,
//          UAC 按当前组成员现算令牌(L0047 案已实证)→ 客户端回执 kGrantDone 撤组。
// kSystem: 不碰组成员,直接用服务自身 SYSTEM 令牌开终端(身份为 SYSTEM)。
//
// 自愈:加组即写状态文件(<exe>.grant.state);撤组删除;服务启动时发现残留
// → 补撤组。客户端回执丢失/崩溃 → 5 分钟看门狗兜底撤组。武装窗口因此至多
// 存留"领牌耗时 + 5 分钟",绝不长期驻留。
// ---------------------------------------------------------------------------

// 管理员组的规范名(按 Well-Known SID 反查,兼容任何语言的系统)
static bool GetAdministratorsGroupName(std::wstring* outName) {
    BYTE sidBuf[SECURITY_MAX_SID_SIZE];
    DWORD sidSize = sizeof(sidBuf);
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, (PSID)sidBuf, &sidSize)) {
        return false;
    }
    WCHAR name[256] = {0};
    DWORD nameLen = 256;
    WCHAR domain[256] = {0};
    DWORD domainLen = 256;
    SID_NAME_USE use = SidTypeGroup;
    if (!LookupAccountSidW(nullptr, (PSID)sidBuf, name, &nameLen, domain, &domainLen, &use)) {
        return false;
    }
    *outName = name;
    return true;
}

// Token 组列表中是否携带管理员组(含 deny-only——过滤令牌也算管理员谱系)
static bool TokenHasAdminGroup(HANDLE hToken) {
    BYTE adminSidBuf[SECURITY_MAX_SID_SIZE];
    DWORD adminSidSize = sizeof(adminSidBuf);
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, (PSID)adminSidBuf, &adminSidSize)) {
        return false;
    }

    DWORD len = 0;
    GetTokenInformation(hToken, TokenGroups, nullptr, 0, &len);
    if (len == 0) {
        return false;
    }
    std::vector<BYTE> buf(len);
    if (!GetTokenInformation(hToken, TokenGroups, buf.data(), len, &len)) {
        return false;
    }
    auto* groups = reinterpret_cast<TOKEN_GROUPS*>(buf.data());
    for (DWORD i = 0; i < groups->GroupCount; ++i) {
        if (EqualSid(groups->Groups[i].Sid, (PSID)adminSidBuf)) {
            return true;
        }
    }
    return false;
}

// 会话用户经 TokenLinkedToken 提权链后是否仍无管理员(= Grant 模式的适用对象)
static bool SessionTokenNeedsGrant(HANDLE hUserToken) {
    TOKEN_LINKED_TOKEN linked = {0};
    DWORD retLen = 0;
    HANDLE hCheck = hUserToken;
    if (GetTokenInformation(hUserToken, TokenLinkedToken, &linked, sizeof(linked), &retLen) && linked.LinkedToken) {
        hCheck = linked.LinkedToken;
    }
    bool hasAdmin = TokenHasAdminGroup(hCheck);
    if (hCheck != hUserToken) {
        CloseHandle(hCheck);
    }
    return !hasAdmin;
}

// Grant 武装状态(进程内;跨重启自愈靠状态文件)
static SRWLOCK g_grantLock = SRWLOCK_INIT;
static PSID g_grantedSid = nullptr;   // LocalAlloc,武装期间持有
static ULONGLONG g_grantArmTick = 0;  // GetTickCount64,看门狗按它判定是否仍属本轮武装

static std::wstring GrantStateFilePath() {
    WCHAR path[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return std::wstring(path) + L".grant.state";
}

static void GrantWriteStateFile(PSID sid) {
    LPWSTR sddl = nullptr;
    if (ConvertSidToStringSidW(sid, &sddl)) {
        HANDLE h = CreateFileW(GrantStateFilePath().c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(h, sddl, (DWORD)((wcslen(sddl) + 1) * sizeof(WCHAR)), &written, nullptr);
            CloseHandle(h);
        }
        LocalFree(sddl);
    }
}

static void GrantRemoveFromAdmins(PSID sid) {
    std::wstring groupName;
    if (!GetAdministratorsGroupName(&groupName)) {
        return;
    }
    LOCALGROUP_MEMBERS_INFO_0 member = {0};
    member.lgrmi0_sid = sid;
    NetLocalGroupDelMembers(nullptr, (LPWSTR)groupName.c_str(), 0, (LPBYTE)&member, 1);
}

// 撤组(幂等):客户端回执 / 看门狗超时 / 服务启动自愈共用
static void RevokeGrant(bool removeMembership) {
    AcquireSRWLockExclusive(&g_grantLock);
    PSID sid = g_grantedSid;
    g_grantedSid = nullptr;
    ReleaseSRWLockExclusive(&g_grantLock);

    if (!sid) {
        return;
    }
    if (removeMembership) {
        GrantRemoveFromAdmins(sid);
    }
    LocalFree(sid);
    DeleteFileW(GrantStateFilePath().c_str());
}

// ---------------------------------------------------------------------------
// S4U 登录(Grant kUac 的令牌来源)
// 诊断日志说明:Grant/S4U 链路全程留痕(实现见文件头部的 SvcLog,三形态共用,
// 带 pid 区分写入者,超 1MB 轮转)。

// 背景:UAC 的管理员判定基于用户登录时的令牌快照,登录后再加组对 UAC 无效
// (runas 仍会要管理员密码)。因此 kUac 不再走"客户端 runas 领牌",改为:
// 服务端瞬时加组 → S4U 现造该用户的新令牌(组成员按 SAM 现算,即含管理员组;
// S4U 属网络类登录,不做 UAC 拆分,管理员组为启用态)→ 立即撤组 → 用新令牌
// 直接拉起终端。全程零 UAC、零密码,终端身份即用户本人。
// 局限:S4U 令牌不含用户凭据,终端内访问域网络资源(共享/单点登录)可能受限,
// 本地管理操作无碍。
// ---------------------------------------------------------------------------
static bool S4ULogonUser(const std::wstring& userName, const std::wstring& domainName, HANDLE* outPrimaryToken) {
    *outPrimaryToken = nullptr;

    // S4U 需要建立可信 LSA 连接(要求 SE_TCB_NAME,SYSTEM 服务天然具备)
    HANDLE hLsa = nullptr;
    LSA_STRING procName = {0};
    procName.Buffer = const_cast<PCHAR>("ACMDService");
    procName.Length = (USHORT)lstrlenA("ACMDService");
    procName.MaximumLength = procName.Length + 1;
    ULONG lsaMode = 0;
    if (LsaRegisterLogonProcess(&procName, &hLsa, reinterpret_cast<PLSA_OPERATIONAL_MODE>(&lsaMode)) != STATUS_SUCCESS) {
        SvcLog(L"S4U: LsaRegisterLogonProcess failed");
        return false;
    }

    ULONG kerbPackage = 0;
    LSA_STRING pkgName = {0};
    pkgName.Buffer = const_cast<PCHAR>("Kerberos");
    pkgName.Length = (USHORT)lstrlenA("Kerberos");
    pkgName.MaximumLength = pkgName.Length + 1;
    bool ok = false;
    HANDLE hToken = nullptr;
    if (LsaLookupAuthenticationPackage(hLsa, &pkgName, &kerbPackage) == STATUS_SUCCESS) {
        // Kerberos S4U:UPN(域账号)或 SAM 名(本地账号)。
        // 关键:LSA 把认证信息当一整块缓冲拷贝并按偏移重定位内部指针,
        // UNICODE_STRING 的指针必须落在与结构体相同的连续缓冲内——
        // 指向独立堆字符串会被判 STATUS_INVALID_PARAMETER(0xC00000D)。
        ULONG upnBytes = (ULONG)(userName.size() * sizeof(WCHAR));
        ULONG realmBytes = (ULONG)(domainName.size() * sizeof(WCHAR));
        ULONG blobSize = (ULONG)sizeof(KERB_S4U_LOGON) + upnBytes + sizeof(WCHAR)
                         + realmBytes + sizeof(WCHAR);
        std::vector<BYTE> blob(blobSize, 0);
        auto* s4u = reinterpret_cast<KERB_S4U_LOGON*>(blob.data());
        s4u->MessageType = KerbS4ULogon;
        s4u->Flags = 0;
        BYTE* cursor = blob.data() + sizeof(KERB_S4U_LOGON);
        s4u->ClientUpn.Buffer = (PWSTR)cursor;
        if (upnBytes) {
            memcpy(cursor, userName.c_str(), upnBytes);
        }
        s4u->ClientUpn.Length = (USHORT)upnBytes;
        s4u->ClientUpn.MaximumLength = (USHORT)(upnBytes + sizeof(WCHAR));
        cursor += upnBytes + sizeof(WCHAR);
        s4u->ClientRealm.Buffer = (PWSTR)cursor;
        if (realmBytes) {
            memcpy(cursor, domainName.c_str(), realmBytes);
        }
        s4u->ClientRealm.Length = (USHORT)realmBytes;
        s4u->ClientRealm.MaximumLength = (USHORT)(realmBytes + sizeof(WCHAR));

        LSA_STRING origin = {0};
        origin.Buffer = const_cast<PCHAR>("ACMD Grant");
        origin.Length = (USHORT)lstrlenA("ACMD Grant");
        origin.MaximumLength = origin.Length + 1;

        TOKEN_SOURCE src = {0};
        memcpy(src.SourceName, "ACMDs4u ", sizeof(src.SourceName));
        AllocateLocallyUniqueId(&src.SourceIdentifier);

        PVOID profile = nullptr;
        ULONG profileLen = 0;
        LUID logonId = {0};
        QUOTA_LIMITS quotas = {0};
        NTSTATUS subStatus = 0;

        NTSTATUS st = LsaLogonUser(
            hLsa, &origin, Network, kerbPackage,
            blob.data(), (ULONG)blob.size(),
            nullptr, &src,
            &profile, &profileLen, &logonId, &hToken, &quotas, &subStatus
        );
        wchar_t hexBuf[32] = {0};
        swprintf_s(hexBuf, L"0x%08lX", (unsigned long)st);
        SvcLog(std::wstring(L"S4U: LsaLogonUser upn='") + userName + L"' realm='" + domainName + L"' st=" + hexBuf);
        if (profile) {
            LsaFreeReturnBuffer(profile);
        }
        ok = (st == STATUS_SUCCESS && hToken != nullptr);
        if (!ok) {
            SvcLog(L"S4U: LsaLogonUser failed st=" + Hex32((DWORD)st) + L" sub=" + Hex32((DWORD)subStatus));
        }
    }

    LsaDeregisterLogonProcess(hLsa);
    if (!ok) {
        SvcLog(L"S4U: logon failed");
        if (hToken) {
            CloseHandle(hToken);
        }
        return false;
    }

    // LsaLogonUser 返回的令牌统一复制为主令牌供 CreateProcessAsUserW 使用
    HANDLE hPrimary = nullptr;
    if (!DuplicateTokenEx(hToken, TOKEN_ALL_ACCESS, nullptr, SecurityImpersonation, TokenPrimary, &hPrimary)) {
        SvcLog(L"S4U: DuplicateTokenEx failed err=" + Hex32(GetLastError()));
        CloseHandle(hToken);
        return false;
    }
    CloseHandle(hToken);
    *outPrimaryToken = hPrimary;
    return true;
}

// 从用户令牌解析账户名/域并执行 S4U 登录
static bool S4ULogonForToken(HANDLE hUserToken, HANDLE* outPrimaryToken) {
    *outPrimaryToken = nullptr;

    BYTE sidBuf[SECURITY_MAX_SID_SIZE] = {0};
    DWORD need = 0;
    if (!GetTokenInformation(hUserToken, TokenUser, sidBuf, sizeof(sidBuf), &need)) {
        SvcLog(L"S4U: TokenUser query failed err=" + Hex32(GetLastError()));
        return false;
    }
    auto* tu = reinterpret_cast<TOKEN_USER*>(sidBuf);

    WCHAR name[256] = {0};
    WCHAR domain[256] = {0};
    DWORD nameLen = 256, domainLen = 256;
    SID_NAME_USE use;
    if (!LookupAccountSidW(nullptr, tu->User.Sid, name, &nameLen, domain, &domainLen, &use)) {
        SvcLog(L"S4U: LookupAccountSid failed err=" + Hex32(GetLastError()));
        return false;
    }
    SvcLog(std::wstring(L"S4U: account=") + domain + L"\\" + name);
    // 域账号的 Kerberos S4U 对名称格式敏感:ClientUpn 需为 UPN(如 user@dom.com),
    // SAM 裸名常被 KDC 拒绝。临时模拟用户令牌查询标准 UPN,再按
    // UPN+域后缀 → UPN+空 realm → SAM 名 的顺序依次尝试。
    std::wstring upn;
    if (ImpersonateLoggedOnUser(hUserToken)) {
        WCHAR upnBuf[256] = {0};
        ULONG upnLen = 256;
        if (GetUserNameExW(NameUserPrincipal, upnBuf, &upnLen)) {
            upn = upnBuf;
        }
        RevertToSelf();
    }
    SvcLog(L"S4U: queried upn='" + upn + L"'");
    if (!upn.empty()) {
        std::wstring realmFqdn;
        size_t at = upn.find(L'@');
        if (at != std::wstring::npos) {
            realmFqdn = upn.substr(at + 1);
            std::transform(realmFqdn.begin(), realmFqdn.end(), realmFqdn.begin(), towupper);
        }
        if (S4ULogonUser(upn, realmFqdn, outPrimaryToken)) {
            SvcLog(L"S4U: success via UPN+FQDN realm");
            return true;
        }
        if (S4ULogonUser(upn, L"", outPrimaryToken)) {
            SvcLog(L"S4U: success via UPN+empty realm");
            return true;
        }
    }
    if (S4ULogonUser(name, domain, outPrimaryToken)) {
        SvcLog(L"S4U: success via SAM name");
        return true;
    }
    SvcLog(L"S4U: all name formats failed");
    return false;
}

// 5 分钟看门狗:客户端回执丢失(崩溃/被杀)时兜底撤组
static void GrantWatchdog(ULONGLONG armTick) {
    Sleep(5 * 60 * 1000);
    AcquireSRWLockExclusive(&g_grantLock);
    bool stillArmed = (g_grantedSid != nullptr && g_grantArmTick == armTick);
    ReleaseSRWLockExclusive(&g_grantLock);
    if (stillArmed) {
        RevokeGrant(true);
    }
}

// 瞬时武装:把会话用户加入本地管理员组。并发请求只延长窗口,不重复加组。
static bool ArmGrant(HANDLE hUserToken) {
    AcquireSRWLockExclusive(&g_grantLock);
    if (g_grantedSid) {
        g_grantArmTick = GetTickCount64();
        ULONGLONG tick = g_grantArmTick;
        ReleaseSRWLockExclusive(&g_grantLock);
        std::thread(GrantWatchdog, tick).detach();
        return true;
    }
    ReleaseSRWLockExclusive(&g_grantLock);

    // 提取用户 SID(Service::GetTokenUserSid 是私有成员,此处用本地实现)
    DWORD len = 0;
    GetTokenInformation(hUserToken, TokenUser, nullptr, 0, &len);
    if (len == 0) {
        return false;
    }
    std::vector<BYTE> userBuf(len);
    if (!GetTokenInformation(hUserToken, TokenUser, userBuf.data(), len, &len)) {
        return false;
    }
    auto* user = reinterpret_cast<TOKEN_USER*>(userBuf.data());
    DWORD sidLen = GetLengthSid(user->User.Sid);
    PSID sid = (PSID)LocalAlloc(LPTR, sidLen);
    if (!sid || !CopySid(sidLen, sid, user->User.Sid)) {
        if (sid) LocalFree(sid);
        return false;
    }

    std::wstring groupName;
    if (!GetAdministratorsGroupName(&groupName)) {
        SvcLog(L"Grant: GetAdministratorsGroupName failed");
        LocalFree(sid);
        return false;
    }

    LOCALGROUP_MEMBERS_INFO_0 member = {0};
    member.lgrmi0_sid = sid;
    NET_API_STATUS st = NetLocalGroupAddMembers(nullptr, (LPWSTR)groupName.c_str(), 0, (LPBYTE)&member, 1);
    if (st != NERR_Success && st != ERROR_MEMBER_IN_ALIAS) {
        SvcLog(L"Grant: NetLocalGroupAddMembers failed st=" + Hex32((DWORD)st));
        LocalFree(sid);
        return false;
    }

    GrantWriteStateFile(sid);

    AcquireSRWLockExclusive(&g_grantLock);
    g_grantedSid = sid;
    g_grantArmTick = GetTickCount64();
    ULONGLONG tick = g_grantArmTick;
    ReleaseSRWLockExclusive(&g_grantLock);

    std::thread(GrantWatchdog, tick).detach();
    return true;
}

// 服务启动自愈:上次进程在武装窗口内崩溃 → 状态文件残留 → 补撤组(幂等)
static void GrantSelfHeal() {
    std::wstring stateFile = GrantStateFilePath();
    HANDLE h = CreateFileW(stateFile.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return;
    }
    WCHAR buf[256] = {0};
    DWORD bytesRead = 0;
    ReadFile(h, buf, sizeof(buf) - sizeof(WCHAR), &bytesRead, nullptr);
    CloseHandle(h);

    PSID sid = nullptr;
    if (ConvertStringSidToSidW(buf, &sid)) {
        GrantRemoveFromAdmins(sid);
        LocalFree(sid);
    }
    DeleteFileW(stateFile.c_str());
}

// ---------------------------------------------------------------------------
// 进程创建辅助:Linked Token → Primary Token → 绑定目标会话 → CreateProcessAsUserW
// (终端提权启动与自我提权重启共用同一套 Token 机制)
// ---------------------------------------------------------------------------

static bool CreateProcessInSession(
    HANDLE hProcessToken,   // 进程身份令牌(走 TokenLinkedToken 提权链)
    HANDLE hEnvToken,       // 环境块来源令牌(kSystem 模式下传用户 Token,保证 USERPROFILE 等指向用户)
    DWORD sessionId,
    const std::wstring& cmdLine,
    const std::wstring& workingDirectory,
    DWORD* outErrorCode
    , HANDLE* outProcess
) {
    // 1. 提取 Linked Token(拆分提权的管理员 Token);无拆分 Token(禁用 UAC 或本就是管理员)时直接用原 Token
    TOKEN_LINKED_TOKEN linkedToken = {0};
    DWORD retLen = 0;
    HANDLE hTargetToken = nullptr;
    if (GetTokenInformation(hProcessToken, TokenLinkedToken, &linkedToken, sizeof(linkedToken), &retLen) && linkedToken.LinkedToken) {
        hTargetToken = linkedToken.LinkedToken;
    } else {
        hTargetToken = hProcessToken;
    }

    // 2. 复制为 Primary Token
    HANDLE hPrimaryToken = nullptr;
    if (!DuplicateTokenEx(hTargetToken, TOKEN_ALL_ACCESS, nullptr, SecurityImpersonation, TokenPrimary, &hPrimaryToken)) {
        if (outErrorCode) *outErrorCode = GetLastError();
        if (hTargetToken != hProcessToken) CloseHandle(hTargetToken);
        return false;
    }
    if (hTargetToken != hProcessToken) {
        CloseHandle(hTargetToken);
    }

    // 3. 绑定目标桌面会话
    SetTokenInformation(hPrimaryToken, TokenSessionId, &sessionId, sizeof(sessionId));

    // 4. 创建环境块(按环境令牌;kSystem 模式下进程是 SYSTEM 但环境仍是用户的)
    LPVOID pEnv = nullptr;
    CreateEnvironmentBlock(&pEnv, hEnvToken, FALSE);

    // 5. 交互桌面 + CreateProcessAsUserW 零 UAC 拉起
    STARTUPINFOW si = { sizeof(si) };
    si.lpDesktop = const_cast<LPWSTR>(L"WinSta0\\Default");

    std::vector<WCHAR> cmdLineBuf(cmdLine.begin(), cmdLine.end());
    cmdLineBuf.push_back(L'\0');
    LPCWSTR pWorkDir = workingDirectory.empty() ? nullptr : workingDirectory.c_str();

    PROCESS_INFORMATION pi = {0};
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
        if (outProcess) {
            *outProcess = pi.hProcess; // 句柄所有权移交调用者(看门狗需要观察退出)
        } else {
            CloseHandle(pi.hProcess);
        }
        CloseHandle(pi.hThread);
        if (outErrorCode) *outErrorCode = ERROR_SUCCESS;
    }
    SvcLog(L"spawn: created=" + std::wstring(created ? L"1" : L"0") + L" err=" + Hex32(outErrorCode ? *outErrorCode : 0) + L" cmd=" + cmdLine.substr(0, 180));

    if (pEnv) {
        DestroyEnvironmentBlock(pEnv);
    }
    CloseHandle(hPrimaryToken);
    return created != FALSE;
}

// 自我提权通道(零 UAC 自我更新):以管理员权限重启管道客户端自身的 exe。
// 目标 exe 路径由服务端从客户端进程解析,绝不信任请求内携带的任何路径数据。
static bool RelaunchClientElevated(
    HANDLE hPipe,
    HANDLE hUserToken,
    DWORD sessionId,
    const std::wstring& arguments,
    std::wstring* outLaunchedExe,
    DWORD* outErrorCode
) {
    ULONG clientPid = 0;
    if (!GetNamedPipeClientProcessId(hPipe, &clientPid) || clientPid == 0) {
        if (outErrorCode) *outErrorCode = ERROR_ACCESS_DENIED;
        return false;
    }

    HANDLE hClientProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)clientPid);
    if (!hClientProc) {
        if (outErrorCode) *outErrorCode = GetLastError();
        return false;
    }

    WCHAR clientExe[MAX_PATH] = {0};
    DWORD exeLen = MAX_PATH;
    BOOL ok = QueryFullProcessImageNameW(hClientProc, 0, clientExe, &exeLen);
    CloseHandle(hClientProc);
    if (!ok) {
        if (outErrorCode) *outErrorCode = GetLastError();
        return false;
    }

    std::wstring cmdLine = L"\"" + std::wstring(clientExe) + L"\"";
    if (!arguments.empty()) {
        cmdLine += L" " + arguments;
    }
    if (outLaunchedExe) {
        *outLaunchedExe = clientExe;
    }

    return CreateProcessInSession(hUserToken, hUserToken, sessionId, cmdLine, std::wstring(), outErrorCode, nullptr);
}

void Service::HandlePipeConnection(HANDLE hPipe) {
    LaunchRequest req = {0};
    DWORD bytesRead = 0;
    if (!PipeSyncTransfer(hPipe, true, &req, sizeof(req), 10000, &bytesRead) || bytesRead != sizeof(req)) {
        // 尺寸不符(旧版客户端或恶意探测):直接断开,不回应
        SvcLog(L"pipe: request read failed or bad size bytes=" + Hex32(bytesRead));
        DisconnectNamedPipe(hPipe);
        return;
    }

    // 1. 解析目标桌面会话与其用户 Token(优先管道客户端所在会话,RDP 与物理控制台通吃)
    ULONG clientPid = 0;
    GetNamedPipeClientProcessId(hPipe, &clientPid);
    DWORD sessionId = 0;
    HANDLE hUserToken = nullptr;
    DWORD resolveError = 0;
    if (!ResolveActiveSessionUserToken(&sessionId, &hUserToken, &resolveError, clientPid)) {
        SvcLog(L"pipe: resolve session failed err=" + Hex32(resolveError) + L" pid=" + Hex32(clientPid));
        WriteErrorResponse(hPipe, resolveError ? resolveError : ERROR_NO_TOKEN);
        return;
    }

    // 2. 调用者身份校验:仅允许目标会话同一用户(或 LocalSystem)发起提权请求。
    //    这是防止任意低权限进程借服务提权的核心防线。
    //    未通过校验的调用者只做尽力回应后立即断开(不等待其读取,防阻塞)。
    if (!VerifyPipeClientIdentity(hPipe, hUserToken)) {
        SvcLog(L"pipe: identity check failed pid=" + Hex32(clientPid));
        CloseHandle(hUserToken);
        WriteErrorResponse(hPipe, ERROR_ACCESS_DENIED);
        return;
    }
    SvcLog(L"pipe: req ver=" + Hex32(req.protocolVersion) + L" exec=" + Hex32((DWORD)req.execMode) + L" host=" + Hex32((DWORD)req.terminalHost) + L" session=" + Hex32(sessionId) + L" grant=" + Hex32((DWORD)g_grantMode));

    LaunchResponse resp = {0};
    resp.structSize = sizeof(resp);

    // 3. 协议强校验:结构大小必须匹配;版本接受 v2(终端)/ v3(自我提权)/ v4(Grant 回执)。
    //    专用模式按各自最低版本放行,防止旧版客户端意外携带新语义。
    bool selfElevate = (req.execMode == ExecMode::kSelfElevate);
    bool grantDone = (req.execMode == ExecMode::kGrantDone);
    DWORD reqVer = req.protocolVersion;
    bool versionOk = (reqVer == kTerminalProtocolVersion || reqVer == kSelfElevateProtocolVersion || reqVer == kProtocolVersion);
    bool modeVersionOk = (!selfElevate || reqVer >= kSelfElevateProtocolVersion) &&
                         (!grantDone || reqVer >= kProtocolVersion);
    if (req.structSize != sizeof(LaunchRequest) || !versionOk || !modeVersionOk) {
        SvcLog(L"pipe: protocol reject size=" + Hex32(req.structSize) + L" want=" + Hex32((DWORD)sizeof(LaunchRequest)) + L" ver=" + Hex32(reqVer));
        resp.success = FALSE;
        resp.errorCode = ERROR_INVALID_PARAMETER;
    } else if (selfElevate) {
        // 4a. 自我提权通道(零 UAC 自我更新):以管理员权限重启调用方自身的 exe
        std::wstring launchedExe;
        DWORD errCode = 0;
        resp.success = RelaunchClientElevated(hPipe, hUserToken, sessionId, req.customCommand, &launchedExe, &errCode);
        resp.errorCode = errCode;
        wcsncpy_s(resp.launchedTerminal, launchedExe.c_str(), _TRUNCATE);
    } else if (grantDone) {
        // 4a-2. Grant(kUac)回执:客户端 runas 领牌完成,撤销瞬时加组(幂等;
        //       未收到时由 5 分钟看门狗兜底)
        RevokeGrant(true);
        resp.success = TRUE;
        resp.errorCode = ERROR_SUCCESS;
    } else {
        // 4b. 终端提权启动
        std::wstring customCmd = req.customCommand;
        std::wstring workDir = req.workingDirectory;
        std::wstring shellPath = req.shellPath;
        std::wstring launchedTerm;
        DWORD errCode = 0;

        // Grant(kUac·S4U 方案):会话用户连提权链都没有管理员组 → 服务端
        // 瞬时加组 → S4U 现造该用户的新令牌(新登录会话按 SAM 现算组成员,即含
        // 管理员组;网络类登录不做 UAC 拆分)→ 立即撤组 → 用新令牌直接拉终端。
        // 全程零 UAC、零密码,终端身份即用户本人。
        // S4U 需要域环境(KDC);本地账户/工作组机器上 S4U 不可用
        // (STATUS_DIRECTORY_SERVICE_REQUIRED)→ 自动回退 kSystem 行为(SYSTEM 身份)。
        // (v1 的"740+客户端 runas 领牌"方案已废弃:UAC 的管理员判定基于
        //  登录时的令牌快照,登录后加组无效,runas 仍会索要管理员密码。)
        if (g_grantMode == GrantMode::kUac && SessionTokenNeedsGrant(hUserToken)) {
            HANDLE hS4u = nullptr;
            bool armed = ArmGrant(hUserToken);
            SvcLog(armed ? L"Grant: ArmGrant ok" : L"Grant: ArmGrant FAILED");
            bool s4uOk = armed && S4ULogonForToken(hUserToken, &hS4u);
            RevokeGrant(true); // 令牌已捕获组成员(或加组失败),立即撤组兜底
            SvcLog(L"grant: armed=" + std::wstring(armed ? L"1" : L"0") + L" s4uOk=" + std::wstring(s4uOk ? L"1" : L"0"));
            if (s4uOk) {
                resp.success = LaunchElevatedWithToken(
                    hS4u,
                    sessionId,
                    shellPath,
                    req.terminalHost,
                    req.execMode,
                    customCmd,
                    workDir,
                    std::wstring(req.terminalExePath),
                    &launchedTerm,
                    &errCode,
                    false,
                    true
                );
                resp.errorCode = errCode;
                if (resp.success) {
                    launchedTerm += L" (Grant·本人身份)";
                }
                CloseHandle(hS4u);
            } else {
                // S4U 不可用(非域环境)→ 回退 SYSTEM 身份,保证 Grant 依然可用
                SvcLog(L"Grant: S4U failed -> SYSTEM fallback (console host)");
                resp.success = LaunchElevatedWithToken(
                    hUserToken,
                    sessionId,
                    shellPath,
                    TerminalHost::kConsole,
                    req.execMode,
                    customCmd,
                    workDir,
                    std::wstring(req.terminalExePath),
                    &launchedTerm,
                    &errCode,
                    true
                );
                resp.errorCode = errCode;
                if (resp.success) {
                    launchedTerm += L" (Grant·SYSTEM 回退)";
                }
            }
            wcsncpy_s(resp.launchedTerminal, launchedTerm.c_str(), _TRUNCATE);
        } else {
            // Grant(kSystem):以服务自身 SYSTEM 令牌开终端(环境块仍按用户 Token)。
            // SYSTEM 上下文不解析用户 MSIX 别名,wt.exe 不可靠,强制 conhost 宿主。
            bool grantSystem = (g_grantMode == GrantMode::kSystem && SessionTokenNeedsGrant(hUserToken));
            resp.success = LaunchElevatedWithToken(
                hUserToken,
                sessionId,
                shellPath,
                grantSystem ? TerminalHost::kConsole : req.terminalHost,
                req.execMode,
                customCmd,
                workDir,
                std::wstring(req.terminalExePath),
                &launchedTerm,
                &errCode,
                grantSystem
            );
            resp.errorCode = errCode;
            wcsncpy_s(resp.launchedTerminal, launchedTerm.c_str(), _TRUNCATE);
        }
    }
    SvcLog(L"pipe: resp success=" + Hex32(resp.success) + L" err=" + Hex32(resp.errorCode) + L" term=" + std::wstring(resp.launchedTerminal));

    CloseHandle(hUserToken);

    // 5. 回应已验证的调用者。
    //    命名管道规范:断开前必须 FlushFileBuffers,否则客户端尚未读走的
    //    缓冲数据会被 DisconnectNamedPipe 丢弃(本调用者已验证为同一用户)。
    DWORD bytesWritten = 0;
    if (PipeSyncTransfer(hPipe, false, &resp, sizeof(resp), 5000, &bytesWritten)) {
        FlushFileBuffers(hPipe);
    }
    DisconnectNamedPipe(hPipe);
}

// 未验证调用者的错误回应:尽力写出后立即断开,绝不等待其读取
void Service::WriteErrorResponse(HANDLE hPipe, DWORD errorCode) {
    LaunchResponse resp = {0};
    resp.structSize = sizeof(resp);
    resp.success = FALSE;
    resp.errorCode = errorCode;
    DWORD bytesWritten = 0;
    PipeSyncTransfer(hPipe, false, &resp, sizeof(resp), 2000, &bytesWritten);
    DisconnectNamedPipe(hPipe);
}

bool Service::PipeSyncTransfer(HANDLE hPipe, bool isRead, void* buffer, DWORD size, DWORD timeoutMs, DWORD* transferred) {
    HANDLE hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!hEvent) {
        return false;
    }

    OVERLAPPED ol = {0};
    ol.hEvent = hEvent;

    // 管道以 FILE_FLAG_OVERLAPPED 创建,读写必须提供 OVERLAPPED:
    // 用事件等待完成,并同时监听服务停止事件,保证可及时退出。
    BOOL started = isRead ? ReadFile(hPipe, buffer, size, nullptr, &ol)
                          : WriteFile(hPipe, buffer, size, nullptr, &ol);

    bool success = false;
    if (started || GetLastError() == ERROR_IO_PENDING) {
        HANDLE waitHandles[2] = { hEvent, g_svcStopEvent };
        DWORD waitRes = WaitForMultipleObjects(2, waitHandles, FALSE, timeoutMs);
        if (waitRes == WAIT_OBJECT_0) {
            DWORD bytes = 0;
            if (GetOverlappedResult(hPipe, &ol, &bytes, FALSE)) {
                success = true;
                if (transferred) {
                    *transferred = bytes;
                }
            }
        } else {
            // 超时或服务停止:取消挂起操作并等待其真正结束,避免句柄悬空
            CancelIoEx(hPipe, nullptr);
            DWORD bytes = 0;
            GetOverlappedResult(hPipe, &ol, &bytes, TRUE);
        }
    }

    CloseHandle(hEvent);
    return success;
}

// ---------------------------------------------------------------------------
// 会话 / 身份解析
// ---------------------------------------------------------------------------

bool Service::ResolveActiveSessionUserToken(DWORD* outSessionId, HANDLE* outToken, DWORD* outError, ULONG clientPid) {
    // 0. 优先:管道客户端进程所在会话 —— 终端/提权进程应出现在请求者所在的会话。
    //    这让 RDP 会话与物理控制台会话同样工作(控制台无登录用户时
    //    WTSQueryUserToken 会失败,正是旧版在 RDP 场景下 NO_TOKEN 的根因)。
    if (clientPid != 0) {
        DWORD clientSession = 0;
        if (ProcessIdToSessionId((DWORD)clientPid, &clientSession) && clientSession != 0) {
            HANDLE hUserToken = nullptr;
            if (WTSQueryUserToken(clientSession, &hUserToken)) {
                *outSessionId = clientSession;
                *outToken = hUserToken;
                return true;
            }
        }
    }

    // 1. 回退:物理控制台会话
    DWORD sessionId = WTSGetActiveConsoleSessionId();
    if (sessionId != 0xFFFFFFFF) {
        HANDLE hUserToken = nullptr;
        if (WTSQueryUserToken(sessionId, &hUserToken)) {
            *outSessionId = sessionId;
            *outToken = hUserToken;
            return true;
        }
    }

    // 2. 回退:枚举所有会话,取任意有登录用户的 Active 会话
    WTS_SESSION_INFOW* pSessions = nullptr;
    DWORD sessionCount = 0;
    if (WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &pSessions, &sessionCount)) {
        for (DWORD i = 0; i < sessionCount; i++) {
            if (pSessions[i].State == WTSActive) {
                HANDLE hUserToken = nullptr;
                if (WTSQueryUserToken(pSessions[i].SessionId, &hUserToken)) {
                    *outSessionId = pSessions[i].SessionId;
                    *outToken = hUserToken;
                    WTSFreeMemory(pSessions);
                    return true;
                }
            }
        }
        WTSFreeMemory(pSessions);
    }

    if (outError) *outError = ERROR_NO_TOKEN;
    return false;
}

bool Service::GetTokenUserSid(HANDLE hToken, PSID* outSid) {
    DWORD needed = 0;
    GetTokenInformation(hToken, TokenUser, nullptr, 0, &needed);
    if (needed == 0) {
        return false;
    }

    std::vector<BYTE> buf(needed);
    TOKEN_USER* pUser = (TOKEN_USER*)buf.data();
    DWORD retLen = 0;
    if (!GetTokenInformation(hToken, TokenUser, pUser, needed, &retLen)) {
        return false;
    }

    DWORD sidLen = GetLengthSid(pUser->User.Sid);
    PSID sid = (PSID)LocalAlloc(LMEM_FIXED, sidLen);
    if (!sid) {
        return false;
    }
    if (!CopySid(sidLen, sid, pUser->User.Sid)) {
        LocalFree(sid);
        return false;
    }

    *outSid = sid;
    return true;
}

bool Service::VerifyPipeClientIdentity(HANDLE hPipe, HANDLE hSessionUserToken) {
    ULONG clientPid = 0;
    if (!GetNamedPipeClientProcessId(hPipe, &clientPid) || clientPid == 0) {
        return false;
    }

    HANDLE hClientProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)clientPid);
    if (!hClientProc) {
        return false; // 客户端进程已退出或无法打开:一律拒绝(失败关闭)
    }

    bool allowed = false;
    HANDLE hClientToken = nullptr;
    if (OpenProcessToken(hClientProc, TOKEN_QUERY, &hClientToken)) {
        PSID clientSid = nullptr;
        PSID sessionSid = nullptr;
        if (GetTokenUserSid(hClientToken, &clientSid) && GetTokenUserSid(hSessionUserToken, &sessionSid)) {
            allowed = EqualSid(clientSid, sessionSid);
            if (!allowed) {
                // LocalSystem 自身放行(例如其他系统组件/服务调用)
                SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
                PSID systemSid = (PSID)LocalAlloc(LMEM_FIXED, SECURITY_MAX_SID_SIZE);
                if (systemSid) {
                    DWORD sidSize = SECURITY_MAX_SID_SIZE;
                    if (CreateWellKnownSid(WinLocalSystemSid, nullptr, systemSid, &sidSize)) {
                        allowed = EqualSid(clientSid, systemSid);
                    }
                    LocalFree(systemSid);
                }
            }
        }
        if (clientSid) LocalFree(clientSid);
        if (sessionSid) LocalFree(sessionSid);
        CloseHandle(hClientToken);
    }

    CloseHandle(hClientProc);
    return allowed;
}

// ---------------------------------------------------------------------------
// MSIX 别名(AppExecLink 重解析点)→ 真实包内 exe 路径
// ---------------------------------------------------------------------------
// WindowsApps 下的 wt.exe/pwsh.exe 等别名不是普通文件,而是 AppExecLink
// 重解析点,数据内嵌本机本版本的真实 exe 完整路径(商店更新时由 AppX 部署
// 服务自动改写)。某些重启后别名激活链失效:启动器进程创建成功(created=1)
// 但真实进程不出现,窗口静默丢失。直接按解析出的真实路径拉起,绕过打包应用
// 激活层;解析失败一律回退原别名路径,行为与旧版完全一致。
#ifndef IO_REPARSE_TAG_APPEXECLINK
#define IO_REPARSE_TAG_APPEXECLINK (0x8000001BL)
#endif
static bool ResolveAppExecLinkPath(const std::wstring& aliasPath, std::wstring* outRealPath) {
    HANDLE h = CreateFileW(
        aliasPath.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    std::vector<BYTE> buf(16 * 1024, 0);
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(
        h, FSCTL_GET_REPARSE_POINT, nullptr, 0, buf.data(), (DWORD)buf.size(), &bytes, nullptr);
    CloseHandle(h);
    if (!ok || bytes < 8) {
        return false;
    }
    ULONG tag = 0;
    memcpy(&tag, buf.data(), sizeof(tag));
    if (tag != IO_REPARSE_TAG_APPEXECLINK) {
        return false;
    }
    // 载荷:[4字节版本] + 若干以 \0 结尾的宽字符串(包族 / 入口点 AUMID /
    // 真实exe路径 / 应用类型)。自校验:取形如 "X:\..." 且以 .exe 结尾的字段,
    // 不依赖字段顺序,跨格式修订稳健。
    const wchar_t* p = reinterpret_cast<const wchar_t*>(buf.data() + 8);
    const wchar_t* end = reinterpret_cast<const wchar_t*>(buf.data() + bytes);
    while (p < end) {
        size_t len = wcsnlen(p, (size_t)(end - p));
        if (p + len >= end) {
            break;
        }
        std::wstring field(p, len);
        p += len + 1;
        if (field.size() > 3 && field.size() <= 1024 &&
            field[1] == L':' && field[2] == L'\\' &&
            _wcsnicmp(field.c_str() + field.size() - 4, L".exe", 4) == 0) {
            if (PathFileExistsW(field.c_str())) {
                if (outRealPath) {
                    *outRealPath = field;
                }
                return true;
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// 核心提权拉起
// ---------------------------------------------------------------------------

bool Service::LaunchElevatedWithToken(
    HANDLE hUserToken,
    DWORD sessionId,
    const std::wstring& shellPathOverride,
    TerminalHost terminalHost,
    ExecMode execMode,
    const std::wstring& customCommand,
    const std::wstring& workingDirectory,
    const std::wstring& terminalExePath,
    std::wstring* outLaunchedTerminal,
    DWORD* outErrorCode,
    bool useServiceToken,
    bool watchWtExit
) {
    // 5. shell 路径:客户端在用户会话解析的完整路径优先(能看到用户级 pwsh),
    //    无效时在本服务上下文重新解析(含 pwsh → powershell → cmd 回退链)
    const FlavorInfo& fl = GetFlavorInfo(g_flavor);
    std::wstring shellPath = shellPathOverride;
    if (shellPath.empty() || shellPath.find(L'\\') == std::wstring::npos || !PathFileExistsW(shellPath.c_str())) {
        shellPath = TerminalDetector::ResolveShell(fl.defaultShell).path;
    }
    // 实际生效的 shell 种类按最终路径推断:PowerShell 家族全部缺失而回退 cmd.exe 时,
    // 参数与提示名必须同步切换为 cmd 语义(/c /k 而不是 -Command/-NoExit)
    ShellKind shell = TerminalDetector::ShellKindFromPath(shellPath);
    // 服务令牌路径(Grant kSystem/SYSTEM 回退):MSIX 别名(商店版 pwsh)无法以
    // SYSTEM spawn(实测 0x780),替换为系统自带 Windows PowerShell(参数语义一致)
    if (useServiceToken && shellPath.find(L"\\WindowsApps\\") != std::wstring::npos) {
        WCHAR sysDir[MAX_PATH] = {0};
        if (GetSystemDirectoryW(sysDir, MAX_PATH)) {
            std::wstring ps51 = std::wstring(sysDir) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
            if (PathFileExistsW(ps51.c_str())) {
                SvcLog(L"launch: service-token path, WindowsApps alias -> powershell.exe");
                shellPath = ps51;
                shell = ShellKind::kPowerShell;
            }
        }
    }

    // 命令行构建(桌面/Token 机制统一由 CreateProcessInSession 处理)。
    // wt.exe 全路径解析:SYSTEM 服务的 PATH/%LOCALAPPDATA% 看不到每用户
    // Store 别名,先用目标用户资料目录补探测,失败再走服务端常规探测;
    // 仍拿不到则 kWT/kAuto 降级普通控制台,不再硬编码 "wt.exe"。

    std::wstring wtExe;
    {
        wchar_t profileDir[MAX_PATH] = {0};
        DWORD profLen = MAX_PATH;
        if (GetUserProfileDirectoryW(hUserToken, profileDir, &profLen)) {
            std::wstring userAlias =
                std::wstring(profileDir) + L"\\AppData\\Local\\Microsoft\\WindowsApps\\wt.exe";
            if (PathFileExistsW(userAlias.c_str())) {
                wtExe = userAlias;
            }
        }
        if (wtExe.empty()) {
            TerminalDetector::IsWindowsTerminalAvailable(&wtExe);
        }
    }

    std::wstring terminalName;
    // 终端与 shell 路径先尝试别名解析(见 ResolveAppExecLinkPath 注释)
    std::wstring termExe = terminalExePath;
    {
        std::wstring resolved;
        if (!termExe.empty() && ResolveAppExecLinkPath(termExe, &resolved)) {
            SvcLog((L"launch: terminal alias -> " + resolved).c_str());
            termExe = resolved;
        }
    }
    {
        std::wstring resolved;
        if (ResolveAppExecLinkPath(shellPath, &resolved)) {
            SvcLog((L"launch: shell alias -> " + resolved).c_str());
            shellPath = resolved;
            shell = TerminalDetector::ShellKindFromPath(shellPath);
        }
    }
    // 客户端(v5)应已带 wt 全路径;为空(旧客户端/用户会话解析失败)时用
    // 服务端探测兜底:目标用户资料目录的别名 → 服务侧常规探测。仍为空则
    // BuildCommandLine 按 kWT/kAuto 降级控制台。
    if (termExe.empty() && terminalHost != TerminalHost::kConsole) {
        termExe = wtExe;
    }
    std::wstring cmdLine = TerminalDetector::BuildCommandLine(
        shellPath,
        shell,
        terminalHost,
        execMode,
        customCommand,
        workingDirectory,
        termExe,
        &terminalName
    );

    if (outLaunchedTerminal) {
        *outLaunchedTerminal = terminalName;
    }

    if (useServiceToken) {
        // Grant(kSystem):以服务自身 SYSTEM 令牌创建进程(提权链对 SYSTEM Token
        // 无意义,CreateProcessInSession 会直接用原令牌),环境块仍按用户 Token 构建
        HANDLE hSvcToken = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &hSvcToken)) {
            if (outErrorCode) *outErrorCode = GetLastError();
            return false;
        }
        bool ok = CreateProcessInSession(hSvcToken, hUserToken, sessionId, cmdLine, workingDirectory, outErrorCode, nullptr);
        CloseHandle(hSvcToken);
        if (ok && outLaunchedTerminal) {
            *outLaunchedTerminal += L" (SYSTEM 身份)";
        }
        return ok;
    }

    // Linked Token / S4U Token → Primary Token → 绑定会话 → CreateProcessAsUserW 零 UAC 拉起
    HANDLE hSpawned = nullptr;
    bool ok = CreateProcessInSession(
        hUserToken, hUserToken, sessionId, cmdLine, workingDirectory, outErrorCode,
        watchWtExit ? &hSpawned : nullptr);
    if (ok && watchWtExit && terminalHost == TerminalHost::kWT && execMode != ExecMode::kCloseAfterRun && hSpawned) {
        // WT 窗口存活看门狗:S4U(网络型登录)令牌下,部分机器的打包应用窗口
        // 创建失败,且有两种形态:启动即崩(进程消失)/ 活着但永远不建窗。
        // 检测 = 秒退观察(2.5s)+ WaitForInputIdle(5s 内无窗口进入输入空闲
        // = 没有创建任何可见窗)→ 任一命中即自动改用控制台宿主重拉,任何
        // 机器都保底可用;WT 正常的机器仅响应晚数秒,窗口不受任何影响。
        DWORD w = WaitForSingleObject(hSpawned, 2500);
        bool dead = (w == WAIT_OBJECT_0);
        bool noWindow = false;
        if (!dead) {
            noWindow = (WaitForInputIdle(hSpawned, 5000) == WAIT_TIMEOUT);
        }
        if (dead || noWindow) {
            SvcLog(dead
                ? L"launch: wt exited within 2.5s (crash), fallback to console host"
                : L"launch: wt created no window in 5s (input-idle timeout), fallback to console host");
            std::wstring fbName;
            std::wstring fbCmd = TerminalDetector::BuildCommandLine(
                shellPath, shell, TerminalHost::kConsole, execMode, customCommand,
                workingDirectory, termExe, &fbName);
            if (outLaunchedTerminal) {
                *outLaunchedTerminal = fbName;
            }
            ok = CreateProcessInSession(hUserToken, hUserToken, sessionId, fbCmd, workingDirectory, outErrorCode, nullptr);
        }
    }
    if (hSpawned) {
        CloseHandle(hSpawned);
    }
    return ok;
}

} // namespace ACMD
