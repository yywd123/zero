# 外部用户态 ABI 与应用兼容

本文记录 Zero 对 Linux、Windows 和其他外部用户态 ABI 的长期兼容目标、服务边界、profile、
loader/runtime 分层、专有应用支持方式以及明确不支持的范围。

## 总体目标

状态：`CONFIRMED`

Zero 长期提供可选、进程级、用户态、服务化的外部 ABI 兼容框架，使选定 profile 的未修改
ELF/PE 应用可以在不取得额外 Zero authority 的前提下运行。兼容层不进入 Zero 原生内核 ABI，
也不把 Linux、NT 或 Win32 历史语义固化为内核对象模型。

兼容承诺以版本化 profile 表达，不笼统宣称“兼容 Linux/Windows”：

```text
linux-x86_64-v1
windows-x64-console-v1
windows-x64-desktop-v1
windows-x86-dbt-v1
```

每个 profile 必须列出 executable format、CPU execution model、syscall/API、loader、线程、异常、
文件、网络、图形、音频、已知限制和测试矩阵。应用能启动不等于 profile 已完成。

优先顺序：

```text
Linux x86-64
    -> Windows x64 console
    -> Windows x64 desktop
    -> 图形、音频和多媒体
    -> 64 位 DBT/runtime 承载的 32 位 x86 应用
```

这里的 Windows 目标称为 Windows x64/Windows userspace compatibility；`Win32` 仅在明确指
Windows 用户 API 时使用，不能与直接执行 32 位 x86 混淆。

## 明确范围

首要长期目标包括：

- Linux x86-64 用户态 ELF、动态链接、TLS、signal、thread、futex、文件、网络和进程语义。
- Windows x64 用户态 PE/PE+、runtime DLL、SEH/unwind、thread、同步、文件、registry、WinSock，
  后续扩展 USER/GDI、COM、图形和音频。
- 未修改、无源码、不可重新编译的专有应用；应用必须由用户合法取得。
- 每应用 prefix、兼容配置、版本化 quirk 和权限隔离。
- 64 位 DBT/runtime 对 legacy i386/Windows x86 workload 的可选支持。

不属于兼容目标：

- Linux kernel module、Windows `.sys` driver 或把真实 Linux/NT kernel 嵌入 Zero。
- 允许 guest syscall、Linux root 或 Windows Administrator 绕过 Zero capability policy。
- 把 Linux fd、Windows HANDLE 或 NT object直接作为 Zero capability handle。
- 默认支持反作弊、DRM、内核安全产品、未公开驱动协议或所有历史 bug compatibility。
- 由 Zero 发行版重新分发无权分发的 Windows DLL、字体、codec、游戏数据或专有测试样本。
- 仅为兼容性开放裸 physical address、任意 PIO/MMIO、任意 process debug或其他扩大 authority 的接口。

## 总体分层

状态：`CONFIRMED`

```text
ELF/PE application
    -> executable loader / compatibility runtime
    -> Linux ABI server / Windows API and NT semantic server
    -> versioned Zero compatibility protocols
    -> VFS / process / socket / GUI / audio / registry services
    -> Zero native capability and IPC ABI
    -> Zero kernel
```

内核只提供通用 process/thread、memory、exception、capability、IPC、wait、syscall interception 和
安全返回机制。外部 ABI 的 syscall table、fd/HANDLE、signal/SEH、path/object namespace、credential、
registry 和应用 quirk 均由可替换的 ring 3 runtime/server 实现。

兼容层应独立于内核开发和部署；可以是独立仓库或独立 package，但必须通过公开、版本化、实现无关
的协议连接 Zero 服务。内核和原生服务不得 include Wine/Linux/NT 私有头文件，也不得识别其内部对象。

## Process Personality

状态：`CONFIRMED`

loader/supervisor 在 child 首次启动前绑定 immutable personality：

```text
native-zero
linux-x86_64-v1
windows-x64-v1
windows-x86-dbt-v1
```

personality 至少决定：

- executable format、初始栈、entry ABI 和 address-space policy。
- syscall/API identity、signal/exception、TLS 和 loader/runtime。
- ABI server lease、native control service session、namespace/prefix和兼容服务版本。
- time/random、locale、environment 和可见系统身份。

ACTIVE process 首版不能自行切换 personality。guest 代码不能把 foreign syscall伪装为 native Zero
hostcall，也不能选择任意 server 扩大 authority。具体 interception 授权和 frame 规则见
`syscall-interception.md`。

上述personality语义由userspace loader/supervisor解释。Kernel只保存opaque token、generation、target/session
binding及明确的execution safety attributes，不根据`linux-*`、`windows-*`或custom名称选择loader、syscall table、
namespace、signal policy或hostcall class。

## ABI Server 与 Handle Translation

状态：`CONFIRMED`

ABI server 是 Zero 原生服务的受限客户端：

```text
Linux openat / Windows NtCreateFile
    -> compatibility server
    -> guest path/object translation
    -> Zero VFS protocol
    -> guest fd/HANDLE table entry
```

- Linux fd、Windows HANDLE、PID/TID 和 NT object name 只存在于兼容环境。
- translation table entry 指向 attenuated Zero capability 或 service session，不暴露底层 handle 编码。
- guest duplicate/inherit/close/revoke 语义不能绕过 Zero capability derivation 和 process policy。
- server death必须按 profile 产生唯一失败结果；不能把 foreign syscall fail-open 到 Zero dispatcher。
- guest root/Administrator 只在其兼容 namespace 内有意义，不等于 Zero root authority。

Linux 与 Windows 可以共用 interception transport、loader framework、marshalling、handle-table框架、
VFS/socket adapter、prefix、trace和测试基础，但不得强行统一以下用户语义：

- signal 与 SEH/APC。
- fd 与 HANDLE。
- POSIX path 与 NT object namespace。
- `fork/exec` 与 Windows process creation。
- futex/epoll 与 dispatcher object/IOCP。
- UID/GID 与 token/security descriptor/impersonation。
- Unix domain socket 与 named pipe。

## Loader 与 Runtime

状态：`CONFIRMED`

Linux profile 最终需要处理 ELF program header、interpreter、PIE/ASLR、dynamic relocation、TLS、auxv、
symbol versioning、GNU hash、lazy binding、IFUNC policy和RELRO。只映射segment并跳转entry不构成兼容。

Windows 不能以不稳定的 NT syscall number作为主要应用 ABI。Windows profile需要独立的 PE/PE+
loader和兼容runtime DLL层：

```text
application imports
    -> ntdll/kernelbase/kernel32 compatibility runtime
    -> optional user32/gdi32/advapi32/ws2_32/ole32 layers
    -> Windows semantic server
    -> Zero service adapters
```

Windows loader/runtime逐步处理section、base relocation、import/delay import、TLS callback、exception
directory、x64 unwind、PEB/TEB、loader lock、API set、resource和activation context。真实Windows DLL即使
可由用户合法提供，也只能作为可选per-prefix输入，不能成为Zero基础发行的必需组件。

## Guest Memory Marshalling

状态：`CONFIRMED`

兼容服务不得信任guest pointer，也不得把guest struct原样转交原生服务：

```text
guest pointer
    -> bounded fault-safe copy
    -> guest ABI schema validation
    -> internal compatibility request
    -> versioned Zero service request
```

必须覆盖pointer width、alignment、sign/zero extension、nested pointer、variable-length array、overflow、
partial copy、output fault和structure version。长期使用声明式schema生成marshalling代码和测试，避免
各server散落不一致的手写转换。32位pointer规则继续服从`syscall-interception.md`的低4 GiB边界。

## Per-App Prefix 与 Quirk

状态：`CONFIRMED`

每个应用或应用组可以绑定独立prefix：

```text
compat-prefixes/<application-id>/
    profile
    filesystem namespace
    registry namespace
    environment and locale
    runtime/DLL selection
    compatibility flags
```

prefix由capability namespace落实，不只是字符串路径拼接。默认隔离文件、registry、network、GUI、
clipboard、audio、process creation和debug authority。

未文档化行为通过有作用域的quirk database处理：

```text
binary identity + publisher/version/hash -> versioned quirk set
```

每个quirk必须默认关闭、有应用和版本作用域、有行为测试和原因记录，不得修改Zero native ABI或降低
其他process的安全边界。profile只提交配置、hash和非侵权元数据，不提交专有应用二进制。

## Windows Desktop 与图形

状态：`CONFIRMED`

Windows GUI compatibility runtime不直接获得compositor或GPU全权capability：

```text
user32/gdi32 runtime
    -> Windows user server
    -> Zero window/compositor protocol
```

图形按GDI、OpenGL translation、Direct3D/DXGI translation逐步实现，优先复用独立用户态图形转换
组件和Vulkan-backed Zero graphics service。GUI、COM、字体、音频和Direct3D不阻塞Linux CLI或
Windows console profile。

## 32 位应用

状态：`CONFIRMED`

Zero内核继续只直接执行64位用户代码。legacy x86应用通过64位DBT/runtime运行：

```text
32-bit application
    -> 64-bit DBT runtime
    -> synthetic 32-bit architectural state
    -> 64-bit compatibility runtime/server
    -> Zero native services
```

DBT负责寄存器、低4 GiB address space、必要segmentation语义、x87/SSE、self-modifying code、异常、
callback和32/64位structure marshalling。不得把该能力描述成内核支持compatibility mode、ELF32或
直接32位执行。

## 安全不变量

- compatibility process始终是不可信guest，只获得其prefix和应用策略授予的最小capability。
- foreign credential、root、Administrator、token或handle不能自动映射为Zero全局authority。
- guest设备路径、`ptrace`、raw socket或namespace请求只能映射到已授权的Zero服务，无法授权时返回
  对应foreign ABI错误。
- compatibility server/runtime可崩溃、重启和升级，不能成为内核trusted computing base。
- profile版本升级不静默改变既有prefix；应用quirk不能成为全局安全例外。

## 测试与完成定义

每个profile维护结构化conformance matrix。Linux至少覆盖loader、auxv、TLS、signal、thread、futex、
memory、file、epoll、socket、process、time和random；Windows至少覆盖PE loader、import、TLS callback、
SEH/unwind、PEB/TEB、thread、dispatcher object、file/section、registry、pipe、WinSock、IOCP，desktop
profile另覆盖COM和USER/GDI。

证据来源可以包括自有最小probe、许可明确的conformance suite、开源真实应用、用户合法持有的专有
应用黑盒测试、differential behavior test和malformed binary fuzzing。禁止以单个应用启动作为整个
profile的兼容声明。

## 实施顺序

1. 完成spawn personality、interception、native hostcall、target memory marshalling和ABI server生命周期。
2. 在VFS/socket等基础服务稳定后实现Linux x86-64最小profile，再扩展动态链接、thread、signal和process。
3. 实现Windows x64 console profile，先闭合PE loader、runtime、SEH、文件、线程、同步和网络。
4. 扩展Windows desktop、COM、图形、音频和per-title quirk。
5. 只有64位profile稳定且存在真实legacy workload时实现Windows x86/i386 DBT profile。

第三方实现、Wine衍生组件、仓库拆分、许可证和发行版聚合政策见`distribution.md`。
