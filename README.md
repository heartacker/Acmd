# ACMD (Admit Command)

**ACMD** 是一个轻量、高效的 Windows 免 UAC 秒级提权终端启动工具。

通过利用 Windows 本地系统服务（LocalSystem）与活跃用户桌面会话的 Linked Token 拆分提权机制，实现普通用户双击或在命令行调用时，**无任何 UAC 弹窗干扰，直接秒级拉起具有管理员权限的终端**。

---

## ✨ 核心特性

1. **零 UAC 弹窗秒级提权**：
   - 依赖本地后台服务 `ACMDService`（基于 Session 0 提权中继架构）。
   - 双击或 CLI 调用均无需经历 Windows 系统的 UAC 确认弹窗。
2. **智能检测与无缝兼容**：
   - **默认行为**：启动时自动探测系统中是否安装了 **Windows Terminal (`wt.exe`)**。
   - 若检测到 Windows Terminal，则直接启动高权限的 Windows Terminal 终端；若未安装，则自动优雅回退至系统管理员 **CMD (`cmd.exe`)**。
3. **工作目录智能继承**：
   - 在任意目录下通过命令行执行 `acmd`，打开的管理员终端会自动定位在**当前所在的工作目录**。
4. **多模式灵活调用**：
   - 支持强制启动 CMD (`acmd --cmd`)。
   - 支持强制启动 Windows Terminal (`acmd --wt`)。
   - 支持在管理员终端中执行自定义命令 (`acmd -c <command>`)。
5. **降级保障机制**：
   - 若后台服务未安装或异常停止，程序会自动降级采用标准 `ShellExecute(runas)` 方式提权，确保随时可用。

---

## 🛠️ 底层架构与提权原理

### 1. 提权中继时序图 (Sequence Diagram)

```mermaid
sequenceDiagram
    autonumber
    actor User as 👤 用户 (User)
    participant Client as 💻 acmd.exe (普通用户 Session)
    participant Service as ⚙️ ACMDService (Session 0 / SYSTEM)
    participant Windows as 🛡️ Windows 内核与安全子系统
    participant Terminal as 🚀 管理员终端 (WT / CMD)

    User->>Client: 双击运行或命令行调用 acmd
    Client->>Service: 连接命名管道 \\.\pipe\ACMD_Elevation_Pipe<br/>(发送终端偏好、当前工作目录、自定义命令)
    Note over Service: 接收提权请求并开始执行中继
    Service->>Windows: WTSGetActiveConsoleSessionId() (获取目标桌面 Session)
    Service->>Windows: WTSQueryUserToken() (查询当前登录用户 Token)
    Service->>Windows: GetTokenInformation(TokenLinkedToken) (提取锁存的管理员提权 Token)
    Service->>Windows: DuplicateTokenEx() + SetTokenInformation() (生成 Primary Token)
    Service->>Windows: CreateEnvironmentBlock() (载入当前用户环境变量)
    Service->>Windows: CreateProcessAsUserW() (在 WinSta0\Default 交互桌面拉起进程)
    Windows-->>Terminal: 以高权限 (High IL) 启动进程
    Terminal-->>User: ⚡ 瞬间弹出管理员终端 (0 弹窗 / 0 延迟)
    Service-->>Client: 返回执行成功响应
```

### 2. 架构拓扑图 (Architecture Diagram)

```mermaid
flowchart TD
    subgraph UserSession["🖥️ 普通用户会话 (Interactive Session)"]
        User["👤 用户操作 (双击 acmd.exe / CLI)"] --> Client["acmd.exe (Medium IL)"]
        Client --> PipeClient["Named Pipe Client"]
        TargetTerminal["🚀 管理员终端 (Windows Terminal / CMD)"]
    end

    subgraph SystemSession["⚙️ 系统服务 (Session 0 - NT AUTHORITY\\SYSTEM)"]
        PipeServer["Named Pipe Server<br/>(\\\\.\\pipe\\ACMD_Elevation_Pipe)"]
        TokenManager["Token 提取器<br/>(WTSQueryUserToken ➔ TokenLinkedToken)"]
        ProcessLauncher["进程启动器<br/>(CreateProcessAsUserW on WinSta0\\Default)"]

        PipeServer --> TokenManager
        TokenManager --> ProcessLauncher
    end

    PipeClient -- "发送提权请求 (参数 + 目录)" --> PipeServer
    ProcessLauncher -- "零 UAC 秒级拉起高权限进程" --> TargetTerminal

    style UserSession fill:#f8fafc,stroke:#3b82f6,stroke-width:2px
    style SystemSession fill:#fdfbf7,stroke:#f59e0b,stroke-width:2px
    style TargetTerminal fill:#ecfdf5,stroke:#10b981,stroke-width:2px
```

---

## 📂 项目结构

```
ACMD/
├── ACMD.sln                       # Visual Studio 解决方案文件
├── ACMD.vcxproj                   # Visual Studio 项目文件
├── acmd.exe                       # 已编译的 x64 Release 二进制程序
├── build.bat                      # 一键编译脚本 (自动调用 MSBuild)
├── 安装服务(管理员运行).bat        # 一键安装并注册后台服务 (含自动配置 PATH)
├── 卸载服务(管理员运行).bat        # 一键停止并注销服务
├── README.md                      # 项目说明文档
├── src/
│   ├── main.cpp                   # 应用程序主入口 (CLI / 客户端 / 服务模式分发)
│   ├── ipc_protocol.h             # 进程间通信 (IPC) 协议与数据结构
│   ├── terminal_detector.h/.cpp   # 终端探测器 (Windows Terminal / CMD / 工作目录构建)
│   ├── service.h/.cpp             # Windows Service 实现 & Token 提权拉起引擎
│   └── client.h/.cpp              # 客户端 IPC 请求与降级调度
└── resources/
    ├── resource.h                 # 资源定义头文件
    ├── ACMD.rc                    # 资源脚本 (版本信息与图标)
    ├── app.ico                    # 程序图标
    └── app.manifest               # asInvoker 清单 (防止客户端被 UAC 拦截)
```

---

## 🚀 快速使用

### 1. 一键免 UAC 安装服务（无需手动管理员权限）
- 直接在终端中执行：
  ```cmd
  acmd.exe --install
  ```
- **黑客提权引擎（UAC Bypass）** 会自动在后台利用 `ICMLuaUtil` COM / `fodhelper` 级联提权手段，自动完成系统服务注册与启动，**无需手动右键以管理员身份运行**。

### 2. 日常使用
- **方式一（双击运行）**：
  - 直接双击 `acmd.exe`，立即无感秒开管理员 Windows Terminal / CMD。
- **方式二（命令行随时调用）**：
  - 在任意文件资源管理器地址栏或终端中输入 `acmd` 并回车，即可在当前目录秒开管理员终端。

---

## ⌨️ 命令行参数

| 命令 | 说明 |
| :--- | :--- |
| `acmd` | 默认启动：优先拉起 Windows Terminal，若未安装则拉起 CMD |
| `acmd --cmd` | 强制拉起管理员 CMD 终端 |
| `acmd --wt` | 强制拉起管理员 Windows Terminal 终端 |
| `acmd /c <命令>` / `acmd -c <命令>` | **复刻 cmd /c**：在管理员终端中执行指定命令，**执行完后立即退出** |
| `acmd /k <命令>` / `acmd -k <命令>` | **复刻 cmd /k**：在管理员终端中执行指定命令，**执行完后保留窗口** |
| `acmd --install` | **自动免 UAC 提权**安装并注册后台系统服务 |
| `acmd --uninstall` | **自动免 UAC 提权**停止并卸载后台服务 |
| `acmd --start` / `acmd --stop` | 启动 / 停止后台服务 |
| `acmd -service` | 供 Windows 服务控制管理器调用的服务入口 |

---

## 🔨 编译构建

本项目使用标准 C++20 与 Win32 API 编写，无第三方外部依赖。

- **一键脚本编译**：直接双击运行项目根目录下的 **`build.bat`** 即可。
- **Visual Studio 编译**：打开 `ACMD.sln` 并选择 `Release | x64` 生成解决方案。
- **MSBuild 命令行编译**：
  ```cmd
  MSBuild ACMD.vcxproj /p:Configuration=Release /p:Platform=x64
  ```