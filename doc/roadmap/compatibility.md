# 外部用户态 ABI 与应用兼容

KARCH-011同步修订状态：`PROPOSED; EFFECTIVE ONLY WITH KARCH-011 FINAL CONFIRMATION`

条件边界：最终确认前，既有`CONFIRMED`用户态兼容职责、规划顺序和规划名称继续有效；只有`KARCH-011兼容配置档生命周期同步候选`及
显式写为KARCH-011身份澄清的内联句不生效。精确原子采用/取代集合见`doc/architecture/kernel-architecture.md`第11节矩阵。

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
- 上述`linux-*`/`windows-*`字符串只是未分配的规划名称，不是当前兼容配置档身份或稳定承诺；首次建立稳定配置档时必须按KARCH-011
  分配新的类型化身份、签发者、契约内容摘要和版本化基线。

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

## KARCH-011兼容配置档生命周期同步候选

状态：`PROPOSED; EFFECTIVE ONLY WITH KARCH-011 FINAL CONFIRMATION`

- KARCH-011最终确认时，本节在保留前述用户态职责边界的同时，取代前文把规划字符串当作已分配配置档身份、把配置档原地提升为稳定状态，
  以及使用`profile`、`prefix`、`quirk`和`personality`普通英文概念的表述；代码路径和配置键中的既有标识不受此语言替代影响。

- 实验配置档状态`EXPERIMENTAL_PROFILE`始终在实验主线演进，不会原地变成受支持配置档。稳定配置档从一个精确实验修订建立新的类型化
  身份、签发者、契约内容摘要和带不可变目录版本标签的基线目录；新增可观察语义建立新的配置档身份，不在同一身份下递增版本。该目录最低完整保存可执行格式、处理器执行模型、加载器与运行时、系统调用/API、命名空间、
  凭据与安全、进程与同步、线程与异常、时间与随机数、区域设置与环境、文件、注册表、网络、图形、音频、已知限制等职责与接口契约，
  以及公开声明、符合性测试矩阵和发布清单，不冻结具体实现。
- 权威项目配额修订和配置档/应用前缀责任域清单冻结非零数值上限：配置档职责/接口条目和字节、依赖节点/边/深度/字节、前缀清单条目和
  总字节、特例规则/参数/目标/逐规则字节、暂存参与者、可变数据集、源数据字节、目标数据字节、同时暂存字节、事务总复制/验证字节、
  源/目标软件包与构建工件字节、保留旧运行时/读取器/兼容提供者字节、路由/权限元数据字节、查询记录字节、排空峰值活动字节、
  旧`Process`/`Session`关系和并行迁移数，以及解析、摘要验证、排序比较、
  复制/验证、写入者排空、回退/恢复/清理工作单位。完整前缀/迁移事务在任何暂存、封锁或复制前按最坏输入和恢复路径原子预留全部额度；缺失、
  超限或预留失败时确定拒绝且不产生准备状态，提交前中止按持久额度事务幂等释放预留。
- 稳定配置档的发布支持状态可按建立时冻结的规则从`SUPPORTED_PROFILE`进入`DEPRECATED_PROFILE`和`RETIRED_PROFILE`，或经安全复审进入
  `WITHDRAWN_UNSAFE`。这些状态表示正常支持、已公告后继、停止新分发和因不安全而撤回，不修改原基线的可观察语义。
- 应用前缀不可变清单固定所选实验或稳定配置档的类型化身份、实验修订/纪元或稳定身份的不可变目录版本标签、签发者和契约内容摘要，进程执行配置的类型化身份、
  版本和契约内容摘要，所选运行时/
  服务端/兼容提供者的发布内容身份与签发者、完整依赖闭包、特例规则解析器契约摘要、
  每条已解析规则的内容摘要与参数、原生协议、独立线格式和持久数据格式的类型化身份/签发者/契约内容摘要/读写兼容矩阵、命名空间
  权限，以及影响行为的输入和外部依赖内容身份。固定
  发布实例用于复现，不表示稳定基线永久冻结该实现。
- 应用前缀目标权限只由调用者显式迁移授权派生并衰减安装；旧应用前缀、外部系统管理员身份或配置档名称不自动授予权限。规范应用前缀
  责任主体是唯一提交点；软件包、数据副本和权限只在不可见暂存区准备。每个可变数据参与者先封锁旧写入者并等待已接纳写入终止，再
  冻结规范源快照、复制和验证；全部完成后才可提交并原子替换一个命名空间可见的不可变前缀实例指针。
- 新`Process`只使用新前缀实例；既有`Process`/`Session`固定旧实例。升级准入预留完整旧软件包、数据读取器、路由、权限和结果查询直到
  排空，或显式授权终止/隔离；旧实例排空前不清理。提交前可回退，提交后只前滚。
- 应用前缀迁移准入时创建类型化迁移操作身份、持久决策/查询锚、独立查询权限、写入租约封锁和故障域外恢复主体。规范责任主体死亡后，
  恢复主体按同一持久决定执行提交前中止或提交后前滚；提交后不得重新开放旧写入者，暂存、封锁和排空不能永久悬挂。
- 兼容特例规则解析器具有版本化契约，只接受精确二进制内容摘要且不允许通配规则；发布者或版本存在时必须与内容摘要同时匹配。规则绑定
  整个应用前缀或精确主程序/模块/子进程目标；较高优先级覆盖较低优先级，精确目标在同优先级覆盖前缀默认，同目标/优先级/作用域参数
  冲突时失败，相同值去重。继承不跨子进程或应用前缀传播，最终按`(目标身份, 参数键, 规则内容摘要)`排序固定，运行时不重新选择。
- 稳定配置档若依赖实验Zero协议，只能绑定精确共同发布组合。跨Zero版本兼容提供者必须有独立稳定北向契约基线、明确责任主体、支持与
  依赖矩阵、安全撤回规则，以及确定的不可用、责任主体死亡和不兼容结果；具体实现可以替换，但应用前缀固定所选发布实例，底层接口纪元
  换代不得泄漏为同一配置档的不同行为。
- `SUPPORTED_PROFILE`和`DEPRECATED_PROFILE`在预先声明的支持期内持续提供至少一个符合稳定基线的实现和依赖组合。规范构建工件查询只
  返回`AVAILABLE`、带期限和重试规则的`TEMPORARILY_UNAVAILABLE`、`INCOMPATIBLE`、`RETIRED_PROFILE`或`WITHDRAWN_UNSAFE`，不能回退到
  “最新”或“最接近”的基线。每种结果由查询入口责任主体签发并绑定查询授权、精确稳定身份、单调支持/fence epoch、状态、签发/到期时间
  和nonce；旧epoch、过期或签名错误拒绝。`AVAILABLE`还绑定不可变目录/签发者/契约摘要、发布实例/内容摘要、完整依赖及取得条件，只能写入
  暂存清单；应用前缀最终commit向fence owner重验epoch和状态，`WITHDRAWAL_FROZEN`使缓存结果失效。外部root、文件描述符或
  `HANDLE`仍不产生Zero权限。
