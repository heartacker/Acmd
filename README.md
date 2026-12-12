# ACMD / APWSH

**ACMD (Admit Command)** 与 **APWSH (Admin PowerShell)** 是一对轻量、高效的 Windows 免 UAC 秒级提权终端启动工具:**同一份代码、同一个二进制**,按 exe 名称提供两种**完全独立**的形态。

- **`acmd.exe`** —— 双击或命令行调用,无 UAC 弹窗秒开**管理员 CMD**(cmd 习惯:`/c` `/k`)
- **`apwsh.exe`** —— 无 UAC 弹窗秒开**管理员 PowerShell**(pwsh 习惯:`-Command` `-NoExit` `-File`)
- **`abash.exe`** —— 无 UAC 弹窗秒开**管理员 Git Bash**(bash 习惯:`-c` `-i`;需 Git for Windows,未安装自动回退 CMD)

两者各自拥有独立的 Windows 服务、命名管道与安装目录,可以**同时安装、独立卸载、互不影响**。

---

## ✨ 核心特性

1. **零 UAC 弹窗秒级提权**:
   - 依赖本地后台服务(`ACMDService` / `APWSHService` / `ABASHService`,基于 Session 0 提权中继架构)。
   - 双击或 CLI 调用均无需经历 Windows 系统的 UAC 确认弹窗。
2. **一份代码三种形态,完全独立**:
   - `acmd` → 独立服务 `ACMDService`、独立管道 `\\.\pipe\ACMD_Elevation_Pipe`、安装于 `C:\Program Files\ACMD`。
   - `apwsh` → 独立服务 `APWSHService`、独立管道 `\\.\pipe\APWSH_Elevation_Pipe`、安装于 `C:\Program Files\APWSH`。
   - `abash` → 独立服务 `ABASHService`、独立管道 `\\.\pipe\ABASH_Elevation_Pipe`、安装于 `C:\Program Files\ABASH`。
   - 可同时安装;卸载/启停其中一个不影响其他。
3. **智能检测与无缝兼容**:
   - 终端宿主:优先 **Windows Terminal (`wt.exe`)**,未安装自动回退普通控制台窗口;`--wt` / `--console` 可强制。
   - PowerShell:优先 **pwsh.exe (PowerShell 7+)**,未安装自动回退系统自带 **powershell.exe**,两者均不可用时最终回退 **cmd.exe**。
   - Git Bash:PATH 中的 bash.exe(排除 System32 的 WSL bash)→ Git\bin 标准位置 → 用户级安装 → 最终回退 **cmd.exe**。
4. **工作目录智能继承**:
   - 在任意目录下执行 `acmd` / `apwsh` / `abash`,打开的管理员终端自动定位在**当前工作目录**。
5. **符合各自 shell 的命令习惯**:
   - `acmd /c`、`acmd /k` 复刻 `cmd /c`、`cmd /k`。
   - `apwsh -c/-Command`、`apwsh -k/-NoExit`、`apwsh -File` 复刻 pwsh 对应语义。
    - `abash -c`、`abash -i` 复刻 bash 语义(命令作为单参数交 bash 解释,`>` `&&` `|` 原生支持)。
   - 开关之后的参数**原文透传**,引号与特殊符号不破坏。
6. **降级保障机制**:
   - 若后台服务未安装或异常停止,自动降级为标准 `ShellExecute(runas)`(带 UAC 弹窗),确保随时可用。
7. **安全加固**(详见下方安全模型):
   - 管道调用者身份校验、协议强校验、超长命令拒绝执行、规范安装路径。

---

## 🛡️ 安全模型(重要,请务必阅读)

本项目在系统上运行一个以 LocalSystem 身份常驻的服务,并通过它拉起管理员权限进程,因此安全性是第一设计目标:

1. **管道调用者身份校验**(核心防线):
   - 服务收到请求后,通过 `GetNamedPipeClientProcessId` → `OpenProcess` → `OpenProcessToken` 取得**客户端进程的真实用户 SID**,与目标桌面会话用户的 SID 比对。
   - **只有同一用户(或 LocalSystem)的进程**可以发起提权请求;本机其他用户(包括低权限恶意进程)的请求一律返回 `ERROR_ACCESS_DENIED` 拒绝执行。
   - 客户端进程在请求期间退出、或无法打开时,同样拒绝(失败关闭)。
2. **协议强校验**:
   - 请求与响应均携带 `structSize` + `protocolVersion`,服务端逐连接校验,不匹配一律拒绝执行,客户端也不会消费不匹配的响应。
3. **拒绝静默截断**:
   - 超过 2047 字符的命令在客户端即报错终止,绝不截断成半条命令后以管理员权限执行。
4. **规范安装路径**:
   - 服务二进制永远部署在 `%ProgramFiles%` 下的固定目录(普通用户不可写);更新时对旧服务注册的任意路径**只读**用于版本比较,绝不向其写入,杜绝服务二进制劫持。
5. **PATH 去重**:
   - 安装时按 `;` 拆分逐项精确比较后再追加,避免子串误判导致的 PATH 污染。
6. **零 UAC 自我更新通道(协议 v3)**:`--install / --update / --uninstall / --start / --stop` 在未提权时,优先请求本形态服务以管理员权限重启调用方自身的 exe(目标路径由服务端从管道客户端进程解析,不信任请求内数据),全程无弹窗;服务端为旧版本或不可用时自动回退 ICMLuaUtil / runas。信任边界与既有终端提权一致:仅同一用户(或 LocalSystem)的进程可发起。
7. **RDP 会话支持**:会话解析以管道客户端所在会话优先,其次物理控制台,最后枚举 Active 会话——远程桌面与本地控制台同样可用(旧版仅认物理控制台,RDP 下会因 ERROR_NO_TOKEN 降级弹 UAC)。
8. **关于 `--install` 的自动提权(如实说明)**:
   - 安装服务本身需要管理员权限。`--install` 会优先通过 `ICMLuaUtil` COM 接口自动提权——**它只是让"管理员组成员"免去一次 UAC 确认弹窗**;标准用户账户仍会弹出凭据窗口,必须输入管理员密码才能继续。
   - 它**不能**让标准用户绕过管理员凭据获得提权。
9. **Grant 模式(`--grant-admin`,默认关闭,自担风险)**:
   - 上面第 8 条的边界可以被显式打破——但必须由管理员**在安装时主动开启**:`acmd --install --grant-admin`。开关写入服务启动参数(`sc qc` 一眼可见),不带参数重装即恢复默认关闭。
   - **kUac 机制(S4U 方案)**:标准用户请求终端时,服务端瞬时将其加入本地管理员组 → 通过 LSA 的 Kerberos S4U(Service-for-User)为该用户**现造一个新登录令牌**——新登录会话按 SAM 现算组成员(即含管理员组,实测无缓存延迟),且网络类登录不做 UAC 拆分(管理员组为启用态)→ 立即撤组 → 用新令牌直接拉起终端。全程零 UAC、零密码、零弹窗,终端身份即用户本人(文件归属/用户配置正常);撤组由即取即撤 + 5 分钟看门狗 + 服务重启自愈三层兜底。**S4U 需要域环境(KDC);本地账户/工作组机器上自动回退 kSystem 行为(SYSTEM 身份),保证 Grant 依然可用**。S4U 令牌不含用户凭据,终端内访问域网络资源(共享/单点登录)可能受限,本地管理无碍。
   - 注:v1 曾采用"740 信号 + 客户端 runas 领牌"方案,实测废弃:UAC 的管理员判定基于用户**登录时**的令牌快照,登录后再加组对 UAC 无效,runas 仍会索要管理员密码。
   - **kSystem 变体**(`--grant-admin=system`):不碰管理员组,直接以服务自身的 SYSTEM 令牌开终端——终端身份是 `NT AUTHORITY\SYSTEM`(域网络认证与文件归属均按 SYSTEM 计),适合一次性管理操作而非日常开发。
   - ⚠ **这等同于本地提权后门**:开启后,任何以该用户身份运行的程序(包括恶意软件)都能免密获得管理员/SYSTEM 终端。仅应在自有且受控的机器上使用;在受管控的公司机器上开启可能违反安全策略,后果自负。
10. **已知权衡(诚实声明)**:
    - 任何以**同一用户**身份运行的进程(包括用户会话内的恶意软件)都可以通过该服务请求管理员终端而不触发任何弹窗——这是此类"服务中继免 UAC"工具的固有属性,与同类工具面临相同的权衡。
    - 若在某台机器上这不为你所接受,请执行 `acmd --uninstall` / `apwsh --uninstall` 移除服务,程序将自动降级为带 UAC 弹窗的 `runas` 模式。

---

## 🚀 快速使用

### 1. 安装

- **命令行安装**(推荐):
  ```cmd
  acmd.exe --install          # 安装 ACMD 形态 → C:\Program Files\ACMD + ACMDService
  acmd.exe --update           # 同 --install:零 UAC 自我更新(优先经服务中继提权重启自身)
  apwsh.exe --install         # 安装 APWSH 形态 → C:\Program Files\APWSH + APWSHService
  acmd.exe --install --pwsh   # 同上(用 acmd 安装 apwsh 形态)

  acmd.exe --install --grant-admin        # Grant 模式:标准用户免密开管理员终端(⚠ 提权后门,自担风险)
  acmd.exe --install --grant-admin=system # Grant 的 SYSTEM 变体:终端身份为 SYSTEM,不碰管理员组
  ```
  - Grant 模式详见安全模型第 9 条;不带参数重装即恢复默认关闭。
  - 两个形态可同时安装,相互独立。
  - 安装会自动:部署到规范目录、注册自启动服务(含失败自动重启)、加入系统 PATH、创建桌面及开始菜单快捷方式。
  - 从用户可写路径(下载/源码目录)发起 `--install`/`--uninstall` 时,若服务已在线,会自动改经**服务中继部署**(服务 spawn 的 cmd 在受信谱系内执行"停服务→复制→安装")。这用于免疫两类"用户路径进程被拒绝写受保护位置"的场景:
    1. **源码/下载目录被打上 Low 强制完整性标签**(本机实测遇到过):exe 带 Low 标签时,即使以管理员令牌启动,进程 IL 也会被压到 Low,写 Program Files / 建改服务全部 ACCESS_DENIED。修复源目录:`icacls <目录> /setintegritylevel medium /t /c /q`。
    2. 主机安全驱动的调用者路径防护(如阿里旺旺捆绑的 AlibabaProtect/AliPaladin):拒绝用户路径进程及其子进程写入受保护位置。
    服务不可用(首次安装)时回退 `CopyFile` 自迁移;场景 1 下迁移同样受限——需先修复目录标签,场景 2 下需手动把 exe 放入受信目录。
  - 首次安装会尝试自动提权(管理员组成员免确认弹窗;标准用户需输入管理员凭据)。
- **NSIS 安装包**:`acmd_setup.exe` 提供"选择安装形态"页面,可勾选 acmd、apwsh、abash 的任意组合。
- **开发场景**:仓库根目录的 `安装服务(管理员运行).bat` 支持选择把当前目录的 exe 注册为服务。

### 2. 日常使用

- **方式一(双击运行)**:双击 `acmd.exe` / `apwsh.exe` 或桌面快捷方式,立即无感秒开对应的管理员终端。
- **方式二(命令行随时调用)**:在任意文件资源管理器地址栏或终端输入 `acmd` / `apwsh` 回车,在当前目录秒开管理员终端。

---

## ⌨️ 命令行参数

### acmd(CMD 习惯)

| 命令 | 说明 |
| :--- | :--- |
| `acmd` | 在当前目录秒开管理员 CMD(优先 Windows Terminal,回退控制台) |
| `acmd --wt` / `acmd --console` | 强制 Windows Terminal / 普通控制台窗口 |
| `acmd /c <命令>` / `acmd -c <命令>` | **复刻 cmd /c**:在管理员终端执行命令,执行完关闭窗口 |
| `acmd /k <命令>` / `acmd -k <命令>` | **复刻 cmd /k**:执行命令后保留窗口 |
| `acmd --pwsh` | 本次调用切换为 PowerShell 形态(等同 apwsh) |
| `acmd --install [--cmd\|--pwsh]` | 安装对应形态的独立服务(默认本形态) |
| `acmd --uninstall` / `--start` / `--stop` | 卸载 / 启动 / 停止本形态服务 |
| `acmd -service` | 供 Windows 服务控制管理器调用的服务入口 |

### apwsh(pwsh 习惯)

| 命令 | 说明 |
| :--- | :--- |
| `apwsh` | 在当前目录秒开管理员 PowerShell(shell 顺序:pwsh.exe → powershell.exe → cmd.exe) |
| `apwsh --wt` / `apwsh --console` | 强制 Windows Terminal / 普通控制台窗口 |
| `apwsh -c <命令>` / `apwsh -Command <命令>` | **pwsh -Command 语义**:执行命令后退出 |
| `apwsh -k <命令>` / `apwsh -NoExit <命令>` | **pwsh -NoExit 语义**:执行命令后保留窗口 |
| `apwsh -File <脚本> [参数]` | 以管理员运行 PowerShell 脚本,运行完退出 |
| `apwsh --cmd` | 本次调用切换为 CMD 形态(等同 acmd) |
| `apwsh --install [--pwsh\|--cmd]` | 安装对应形态的独立服务(默认本形态) |
| `apwsh --uninstall` / `--start` / `--stop` | 卸载 / 启动 / 停止本形态服务 |
| `apwsh -service` | 供 Windows 服务控制管理器调用的服务入口 |

### abash(bash 习惯)

| 命令 | 说明 |
|---|---|
| `abash` | 在当前目录秒开管理员 Git Bash(需 Git for Windows;回退链:bash.exe → cmd.exe) |
| `abash --wt` / `abash --console` | 强制 Windows Terminal / 普通控制台窗口 |
| `abash -c <命令>` | **bash -c 语义**:执行命令后退出(命令作为单参数交 bash 解释,`>` `&&` `\|` 原生支持) |
| `abash -i <命令>` | 执行命令后保留交互窗口(命令完成后 `exec bash` 接力) |
| `abash -k <命令>` | 同 `-i`(-k 为跨形态统一别名) |
| `abash --cmd` / `abash --pwsh` | 本次调用切换为 CMD / PowerShell 形态 |
| `abash --install [--bash\|--cmd\|--pwsh]` | 安装对应形态的独立服务(默认本形态) |
| `abash --uninstall` / `--start` / `--stop` | 卸载 / 启动 / 停止本形态服务 |

> 说明:`-c`/`-k` 是两个形态通用的执行语义开关;`-Command`/`-NoExit`/`-File` 是 apwsh 形态的别名。开关之后的全部参数原样透传给目标 shell(引号、管道、重定向等不破坏)。命令超过 2047 字符会直接报错而不是截断执行。

---

## 🛠️ 底层架构与提权原理

### 1. 提权中继时序图(以 acmd 为例,apwsh 同理)

```mermaid
sequenceDiagram
    autonumber
    actor User as 👤 用户 (User)
    participant Client as 💻 acmd.exe (普通用户 Session)
    participant Service as ⚙️ ACMDService (Session 0 / SYSTEM)
    participant Windows as 🛡️ Windows 内核与安全子系统
    participant Terminal as 🚀 管理员终端 (WT + CMD / PowerShell)

    User->>Client: 双击运行或命令行调用 acmd
    Client->>Service: 连接命名管道 \\.\pipe\ACMD_Elevation_Pipe<br/>(发送终端偏好、shell 路径、工作目录、自定义命令)
    Note over Service: ① 协议强校验 (structSize + version)<br/>② 调用者身份校验 (客户端用户 SID == 会话用户 SID)
    Service->>Windows: 解析请求方所在会话 (管道客户端会话优先,RDP/控制台通吃)
    Service->>Windows: WTSQueryUserToken() (查询该会话登录用户 Token)
    Service->>Windows: GetTokenInformation(TokenLinkedToken) (提取锁存的管理员提权 Token)
    Service->>Windows: DuplicateTokenEx() + SetTokenInformation() (生成 Primary Token)
    Service->>Windows: CreateEnvironmentBlock() (载入当前用户环境变量)
    Service->>Windows: CreateProcessAsUserW() (在 WinSta0\Default 交互桌面拉起进程)
    Windows-->>Terminal: 以高权限 (High IL) 启动进程
    Terminal-->>User: ⚡ 瞬间弹出管理员终端 (0 弹窗 / 0 延迟)
    Service-->>Client: 返回执行成功响应
```

### 2. 架构拓扑图(两形态完全独立)

```mermaid
flowchart TD
    subgraph UserSession["🖥️ 普通用户会话 (Interactive Session)"]
        User["👤 双击 / CLI"] --> ClientCmd["acmd.exe (Medium IL)"]
        User --> ClientPs["apwsh.exe (Medium IL)"]
        TargetCmd["🚀 管理员 CMD"]
        TargetPs["🚀 管理员 PowerShell"]
    end

    subgraph SystemSession["⚙️ 系统服务 (Session 0 - NT AUTHORITY\\SYSTEM, 两服务独立)"]
        PipeCmd["ACMDService<br/>\\\\.\\pipe\\ACMD_Elevation_Pipe"]
        PipePs["APWSHService<br/>\\\\.\\pipe\\APWSH_Elevation_Pipe"]
        TokenManager["Token 提取器<br/>身份校验 ➔ TokenLinkedToken ➔ CreateProcessAsUserW"]
        PipeCmd --> TokenManager
        PipePs --> TokenManager
    end

    ClientCmd -- "提权请求" --> PipeCmd
    ClientPs -- "提权请求" --> PipePs
    TokenManager -- "零 UAC 秒开高权限进程" --> TargetCmd
    TokenManager -- "零 UAC 秒开高权限进程" --> TargetPs

    style UserSession fill:#f8fafc,stroke:#3b82f6,stroke-width:2px
    style SystemSession fill:#fdfbf7,stroke:#f59e0b,stroke-width:2px
    style TargetCmd fill:#ecfdf5,stroke:#10b981,stroke-width:2px
    style TargetPs fill:#ecfdf5,stroke:#10b981,stroke-width:2px
```

---

## 📂 项目结构

```
ACMD/
├── ACMD.sln                       # Visual Studio 解决方案文件
├── ACMD.vcxproj                   # Visual Studio 项目文件
├── build.bat                      # 一键编译脚本 (产出 acmd.exe + apwsh.exe)
├── acmd_setup.nsi                 # NSIS 安装包脚本 (支持勾选安装 acmd / apwsh)
├── 安装服务(管理员运行).bat        # 开发场景:选择形态注册仓库目录下的服务
├── 卸载服务(管理员运行).bat        # 开发场景:选择形态停止并注销服务
├── README.md
├── src/
│   ├── flavor.h                   # 双形态定义 (exe 名 / 服务名 / 管道 / 安装目录)
│   ├── main.cpp                   # 主入口 (形态检测 / CLI 解析 / 模式分发)
│   ├── ipc_protocol.h             # 管道协议 v2 (强校验字段)
│   ├── terminal_detector.h/.cpp   # 终端与 shell 探测 (WT / CMD / pwsh / powershell)
│   ├── service.h/.cpp             # 服务实现 & Token 提权引擎 & 身份校验
│   ├── client.h/.cpp              # 客户端 IPC 请求与降级调度
│   └── uac_bypass.h/.cpp          # ICMLuaUtil 自动提权 + runas 回退
├── resources/                     # 图标、清单 (asInvoker)、版本资源
└── tools/update_version.ps1       # 构建时从 git tag 生成 version.h
```

---

## 🔨 编译构建

本项目使用标准 C++20 与 Win32 API 编写,无第三方外部依赖。

- **一键脚本编译**:直接运行项目根目录的 **`build.bat`**,同时产出 `acmd.exe` 与 `apwsh.exe`(同一二进制,两个名字)。
- **Visual Studio 编译**:打开 `ACMD.sln` 并选择 `Release | x64` 生成解决方案。
- **MSBuild 命令行编译**:
  ```cmd
  MSBuild ACMD.vcxproj /p:Configuration=Release /p:Platform=x64
  ```
- 构建产物 `acmd.exe` 直接复制/重命名为 `apwsh.exe` 即可获得 PowerShell 形态,二者行为完全一致(按文件名区分)。

---

## ❓ 常见问题

- **`acmd --cmd` 的行为和旧版本不一样了?**
  旧版本 `--cmd` 表示"强制用 cmd 而不是 Windows Terminal";新版本中 shell 种类(`--cmd`/`--pwsh`)与终端宿主(`--wt`/`--console`)是两个正交开关,旧的"不要 WT"语义现在用 `--console` 表达。
- **没有安装 PowerShell 7 会怎样?**
  apwsh 自动回退到系统自带的 Windows PowerShell 5.1(`powershell.exe`),任何 Windows 都可用;若连 Windows PowerShell 也缺失(极端精简系统),最终回退 `cmd.exe`,命令开关语义自动切换为 cmd 习惯(`/c` `/k`)。
- **卸载会删除另一个形态吗?**
  不会。`acmd --uninstall` 只删除 `ACMDService`,`apwsh --uninstall` 只删除 `APWSHService`,`abash --uninstall` 只删除 `ABASHService`,三者完全独立。NSIS 控制面板卸载则会同时清理全部形态。
