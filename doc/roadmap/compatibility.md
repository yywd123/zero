# 外部用户态 ABI 与应用兼容

本文记录 Zero 对 Linux、Windows 和其他外部用户态 ABI 的长期兼容目标、服务边界、兼容配置档（代码标识保留`profile`）、
加载器/运行时分层、专有应用支持方式以及明确不支持的范围。

## 总体目标

状态：`CONFIRMED`

Zero 长期提供可选、进程级、用户态、服务化的外部 ABI 兼容框架，使选定兼容配置档的未修改
ELF/PE 应用可以在不取得额外 Zero authority 的前提下运行。兼容层不进入 Zero 原生内核 ABI，
也不把 Linux、NT 或 Win32 历史语义固化为内核对象模型。

兼容承诺以版本化配置档表达，不笼统宣称“兼容 Linux/Windows”：

```text
linux-x86_64-v1
windows-x64-console-v1
windows-x64-desktop-v1
windows-x86-dbt-v1
```

每个配置档必须列出可执行格式、处理器执行模型、系统调用/应用编程接口（API）、加载器、运行时、线程、异常、文件、网络、图形、音频、已知限制和
测试矩阵。应用能启动不等于配置档已完成。

优先顺序：

```text
Linux x86-64
    -> Windows x64 console
    -> Windows x64 desktop
    -> 图形、音频和多媒体
    -> 64位动态二进制翻译（DBT）/运行时承载的32位x86应用
```

这里的Windows目标称为Windows x64/Windows用户态兼容；`Win32`仅在明确指
Windows 用户 API 时使用，不能与直接执行 32 位 x86 混淆。

## 明确范围

首要长期目标包括：

- Linux x86-64用户态ELF、动态链接、线程局部存储（TLS）、信号、线程、futex、文件、网络和进程语义。
- Windows x64用户态PE/PE+、运行时DLL、结构化异常处理（SEH）/栈展开、线程、同步、文件、注册表、WinSock，
  后续扩展 USER/GDI、COM、图形和音频。
- 未修改、无源码、不可重新编译的专有应用；应用必须由用户合法取得。
- 每应用前缀、兼容配置、版本化兼容特例规则和权限隔离。
- 64位动态二进制翻译/运行时对旧i386/Windows x86工作负载的可选支持。
- 上述`linux-*`/`windows-*`字符串只是未分配的规划名称，不是当前兼容配置档身份或稳定承诺。

不属于兼容目标：

- Linux内核模块、Windows `.sys`驱动或把真实Linux/NT内核嵌入Zero。
- 允许客体系统调用、Linux root或Windows Administrator绕过Zero能力策略。
- 把Linux文件描述符、Windows `HANDLE`或NT对象直接作为Zero能力句柄。
- 默认支持反作弊、数字版权管理、内核安全产品、未公开驱动协议或所有历史缺陷兼容。
- 由Zero发行版重新分发无权分发的Windows DLL、字体、编解码器、游戏数据或专有测试样本。
- 仅为兼容性开放裸物理地址、任意PIO/MMIO、任意进程调试或其他扩大权限的接口。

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

内核只提供通用进程/线程、内存、异常、能力、IPC、等待、系统调用截获和
安全返回机制。外部ABI的系统调用表、文件描述符/`HANDLE`、信号/SEH、路径/对象命名空间、凭据、
注册表和应用兼容特例规则均由可替换的ring 3运行时/服务端实现。

兼容层应独立于内核开发和部署；可以是独立仓库或独立软件包，但必须通过公开、版本化、实现无关
的协议连接Zero服务。内核和原生服务不得包含Wine/Linux/NT私有头文件，也不得识别其内部对象。

## 进程执行配置

状态：`CONFIRMED`

加载器/监督器在子进程首次启动前绑定不可变进程执行配置（代码标识保留`personality`）。以下只表示配置类别，不是兼容配置档身份、版本或
稳定承诺：

```text
native-zero
foreign-linux-x86_64
foreign-windows-x64
foreign-windows-x86-dbt
```

进程执行配置至少决定：

- 可执行格式、初始栈、入口ABI和地址空间策略。
- 系统调用/API身份、信号/异常、TLS和加载器/运行时。
- ABI服务端租约、原生控制服务会话、命名空间/应用前缀和兼容服务版本。
- 时间/随机数、区域设置、环境和可见系统身份。

活动进程首版不能自行切换执行配置。客体代码不能把外来系统调用伪装为原生Zero
宿主调用，也不能选择任意服务端扩大权限。具体截获授权和帧规则见
`syscall-interception.md`。

上述进程执行配置语义由用户态加载器/监督器解释。内核只保存不透明令牌、世代、目标/会话
绑定及明确的执行安全属性，不根据`linux-*`、`windows-*`或自定义名称选择加载器、系统调用表、命名空间、信号策略或宿主调用类别。

## ABI服务端与句柄转换

状态：`CONFIRMED`

ABI服务端是Zero原生服务的受限客户端：

```text
Linux openat / Windows NtCreateFile
    -> compatibility server
    -> guest path/object translation
    -> Zero VFS protocol
    -> guest fd/HANDLE table entry
```

- Linux文件描述符、Windows `HANDLE`、PID/TID和NT对象名只存在于兼容环境。
- 转换表项指向已衰减的Zero能力或服务会话，不暴露底层句柄编码。
- 客体复制/继承/关闭/撤销语义不能绕过Zero能力派生和进程策略。
- 服务端死亡必须按兼容配置档产生唯一失败结果；不能把外来系统调用失败后放行到Zero分派器。
- 客体root/Administrator只在其兼容命名空间内有意义，不等于Zero根权限。

Linux与Windows可以共用截获传输、加载器框架、编组、句柄表框架、
VFS/套接字适配器、应用前缀、追踪和测试基础，但不得强行统一以下用户语义：

- 信号与SEH/APC。
- 文件描述符与`HANDLE`。
- POSIX路径与NT对象命名空间。
- `fork/exec`与Windows进程创建。
- futex/epoll与分派器对象/IOCP。
- UID/GID与令牌/安全描述符/模拟身份。
- Unix域套接字与命名管道。

## 加载器与运行时

状态：`CONFIRMED`

Linux兼容配置档最终需要处理ELF程序头、解释器、PIE/ASLR、动态重定位、TLS、auxv、
符号版本、GNU散列、延迟绑定、IFUNC策略和RELRO。只映射段并跳转入口不构成兼容。

Windows不能以不稳定的NT系统调用编号作为主要应用ABI。Windows兼容配置档需要独立的PE/PE+
加载器和兼容运行时DLL层：

```text
application imports
    -> ntdll/kernelbase/kernel32 compatibility runtime
    -> optional user32/gdi32/advapi32/ws2_32/ole32 layers
    -> Windows semantic server
    -> Zero service adapters
```

Windows加载器/运行时逐步处理节、基址重定位、导入/延迟导入、TLS回调、异常目录、x64栈展开、PEB/TEB、加载器锁、API集合、资源和激活
上下文。真实Windows DLL即使
可由用户合法提供，也只能作为可选的逐应用前缀输入，不能成为Zero基础发行的必需组件。

## 客体内存编组

状态：`CONFIRMED`

兼容服务不得信任客体指针，也不得把客体结构体原样转交原生服务：

```text
guest pointer
    -> bounded fault-safe copy
    -> guest ABI schema validation
    -> internal compatibility request
    -> versioned Zero service request
```

必须覆盖指针宽度、对齐、符号/零扩展、嵌套指针、变长数组、溢出、部分复制、输出故障和结构版本。长期使用声明式模式生成编组代码和测试，
避免各服务端散落不一致的手写转换。32位指针规则继续服从`syscall-interception.md`的低4 GiB边界。

## 应用前缀与兼容特例规则

状态：`CONFIRMED`

每个应用或应用组可以绑定独立应用前缀：

```text
compat-prefixes/<application-id>/
    profile
    filesystem namespace
    registry namespace
    environment and locale
    runtime/DLL selection
    compatibility flags
```

应用前缀由能力命名空间落实，不只是字符串路径拼接。默认隔离文件、注册表、网络、图形界面、剪贴板、音频、进程创建和调试权限。

未文档化行为通过有作用域的兼容特例规则库处理：

```text
binary identity + publisher/version/hash -> versioned quirk set
```

每条兼容特例规则必须默认关闭、有应用和版本作用域、有行为测试和原因记录，不得修改Zero原生ABI或降低
其他进程的安全边界。配置档只提交配置、内容摘要和非侵权元数据，不提交专有应用二进制。

## Windows Desktop 与图形

状态：`CONFIRMED`

Windows图形界面兼容运行时不直接获得合成器或GPU全权能力：

```text
user32/gdi32 runtime
    -> Windows user server
    -> Zero window/compositor protocol
```

图形按GDI、OpenGL转换、Direct3D/DXGI转换逐步实现，优先复用独立用户态图形转换
组件和基于Vulkan的Zero图形服务。GUI、COM、字体、音频和Direct3D不阻塞Linux命令行或
Windows控制台兼容配置档。

## 32 位应用

状态：`CONFIRMED`

Zero内核继续只直接执行64位用户代码。旧x86应用通过64位动态二进制翻译/运行时运行：

```text
32-bit application
    -> 64-bit DBT runtime
    -> synthetic 32-bit architectural state
    -> 64-bit compatibility runtime/server
    -> Zero native services
```

动态二进制翻译负责寄存器、低4 GiB地址空间、必要分段语义、x87/SSE、自修改代码、异常、回调和32/64位结构编组。不得把该能力描述成
内核支持兼容模式、ELF32或
直接32位执行。

## 安全不变量

- 兼容进程始终是不可信客体，只获得其应用前缀和应用策略授予的最小能力。
- 外来凭据、root、Administrator、令牌或句柄不能自动映射为Zero全局权限。
- 客体设备路径、`ptrace`、裸套接字或命名空间请求只能映射到已授权的Zero服务，无法授权时返回对应外来ABI错误。
- 兼容服务端/运行时可崩溃、重启和升级，不能成为内核可信计算基。
- 兼容配置档版本升级不静默改变既有应用前缀；应用兼容特例规则不能成为全局安全例外。

## 测试与完成定义

每个兼容配置档维护结构化符合性矩阵。Linux至少覆盖加载器、auxv、TLS、信号、线程、futex、
内存、文件、epoll、套接字、进程、时间和随机数；Windows至少覆盖PE加载器、导入、TLS回调、SEH/栈展开、PEB/TEB、线程、分派器对象、
文件/节、注册表、管道、WinSock、IOCP，桌面
配置档另覆盖COM和USER/GDI。

证据来源可以包括自有最小探针、许可明确的符合性测试套件、开源真实应用、用户合法持有的专有
应用黑盒测试、差分行为测试和畸形二进制模糊测试。禁止以单个应用启动作为整个
兼容配置档的兼容声明。

## 实施顺序

1. 完成Spawn进程执行配置、系统调用截获、原生宿主调用、目标内存编组和ABI服务端生命周期。
2. 在VFS/套接字等基础服务稳定后实现Linux x86-64最小配置档，再扩展动态链接、线程、信号和进程。
3. 实现Windows x64控制台配置档，先闭合PE加载器、运行时、SEH、文件、线程、同步和网络。
4. 扩展Windows桌面、COM、图形、音频和逐应用兼容特例规则。
5. 只有64位配置档稳定且存在真实旧工作负载时实现Windows x86/i386动态二进制翻译配置档。

第三方实现、Wine衍生组件、仓库拆分、许可证和发行版聚合政策见`distribution.md`。

## 兼容配置档生命周期

当前`linux-*`和`windows-*`配置档都只是长期规划，没有已分配的stable profile。真实外部兼容需求出现后，每个受支持范围必须分配独立、
有类型的配置档身份，并明确可执行格式、处理器执行模型、系统调用/API、加载器与运行时、服务依赖、已知限制、符合性测试和支持边界。

每个配置档还必须指定拥有其外部语义到Zero原生服务转换职责的adapter owner。配置档名称、应用前缀、外部root、文件描述符或`HANDLE`
都不能证明支持状态、选择实现、授予Zero权限或扩大authority；无法由精确身份和明确支持范围证明的行为必须拒绝或报告为不支持。
