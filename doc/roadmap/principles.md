# 总体架构原则

本文记录 Zero 跨专题适用的总体架构决策。只有经过确认的内容才作为后续实现约定。

KARCH-004同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-007同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

## 微内核机制边界

状态：`CONFIRMED`

Zero 是以 capability、消息传递和用户态系统服务为核心的微内核式系统。ring 0 只保留
调度、地址空间、IPC、capability、中断和资源隔离所必需的机制；设备策略、日志发布、
console、terminal、driver lifecycle 和服务编排属于 ring 3。

内核抽象必须由真实的内核职责和至少一个真实消费者证明。不得为假想的多后端、多设备或
未来扩展在 ring 0 预先建立可插拔注册表、多态设备接口、动态生命周期或策略层。只有编译期
架构边界、硬件所有权协议或安全不变量确实需要的最小接口可以保留；出现新的真实消费者后再
重新判断是否需要抽象。

具体约束：

- 内核不提供普通 console 子系统，也不把 framebuffer、UART 或其他设备包装成通用内核
  输出后端。
- `printk()` 只产生内核诊断记录；记录发布、过滤、格式化、持久化和多后端 fan-out 由
  用户态服务负责。
- 架构 fatal dump transport 是不可恢复终态下的最小硬件机制，不构成普通设备模型、服务
  ABI 或长期内核所有权。
- cleanup 可以直接删除无真实消费者的内部抽象、测试和兼容层；历史追溯依赖 Git 和明确
  checkpoint，不为未发布行为保留运行时代码。

### Policy、Safety与事实源

- 文档中的`policy`默认属于ring 3。Kernel职责必须表述为可验证的`safety invariant`、可信
  `hardware fact`、`authority validation`、`ownership arbitration`、`generation check`或
  `revoke postcondition`，不得用模糊的“kernel policy”容纳选择、匹配、重启和用户体验逻辑。
- Kernel不解析driver/package/compatibility manifest，不选择service、driver、ABI profile或地址布局，
  不维护foreign syscall table、filesystem namespace或package dependency。
- 每项安全事实只有一个canonical owner。用于后续revalidation的userspace projection/cache必须携带或不可歧义继承source
  identity/incarnation及相关fact revision；
  Catalog、Registry、manager mirror、receipt和diagnostic view不能成为第二份authority database。
- 只有一个boot-established root policy domain。System component、manager、firmware service、driver和
  compatibility server都是受限委托；签名、profile或firmware evidence本身不能铸造硬件authority。
- Public kobject必须对应独立authority、lifetime、revocation、waitability或硬件effect。不得只为userspace
  workflow阶段、重试记录、presentation或manager内部状态增加kernel object type。
- Rich policy schema必须在userspace解析。Kernel只接受small、typed、bounded的selector/plan并独立验证
  identity、generation、range、rights、target binding、quota及硬件安全约束。

完整审计、blocker和迁移Gate见`microkernel-boundary-audit.md`。

### 六条冻结的微内核思想

以下六条作为跨专题设计前提：

1. **Kernel是安全机制与事实验证器，不是系统策略执行器。** Userspace选择driver、service、协议、profile、
   restart和布局；kernel验证不可绕过的安全谓词并签发/撤销authority。
2. **Capability与已建立effect分离。** 创建mapping、DMA、IRQ、session或其他effect的authority，不自动等于继续
   维持或撤销该effect的authority；每种effect必须有明确owner、generation和terminal revoke语义。
3. **零拷贝是带生命周期的memory ownership transfer。** 它不是共享裸指针；large payload优先使用带rights、quota、
   backpressure和owner-death语义的`memory_object`/slice。按页流式handoff只能作为显式typed机制。
4. **Rich policy和协议解释全部在userspace。** Kernel只接受small、typed、bounded的安全selector/plan，并独立验证
   identity、range、rights、generation、quota和硬件postcondition。
5. **所有异步生命周期统一且有界。** Formal wait使用`wait_operation + participant`和唯一terminal winner；kernel
   deferred work只能是typed、bounded、nonblocking的内部cleanup。
6. **Canonical state、trust root和authority issuer唯一。** 用于revalidation的projection/cache必须绑定typed source
   identity/incarnation和相关revision；只有boot root
   policy建立初始信任链，只有kernel签发硬件authority，userspace manager不能成为第二信任根。

### 默认优化原则

- 任何不改变程序可观察正确性、ownership、ordering、fault、blocking、quota或failure语义的优化，默认由标准
  mechanism自动采用；普通userspace不需要硬件或设备特调才能受益。
- 如果优化改变了上述任一可观察语义，必须由标准typed object/operation显式表达，但不要求应用为每种硬件编写
  特殊代码。通用runtime和service protocol应自动选择该标准能力。
- 缺少某种硬件安全前置条件时，只禁用受影响的优化层，保留其余zero-copy、batch transfer、ownership和capability
  机制；不能因为DMA、cache或IOMMU约束而整体退化为无界copy或另一套隐式通信模型。
- 优化不得成为authority来源。优化路径和保守路径必须得到相同的rights、generation、owner-death、revoke和
  terminal-result证明；无法证明时选择保守路径并记录可审计原因。

## 统一 Ring 3 执行模型

状态：`CONFIRMED`

### 决定范围

本决策只确定长期线程运行域和普通调度对象的边界，不决定：

- syscall ABI。
- interrupt/exception entry 的具体汇编布局。
- deferred kernel work 的具体执行机制。
- driver capability 和硬件资源授权方式。
- service manager 和 IPC 协议。

### 决策

Zero 长期采用统一的 ring 3 执行模型：

- 所有普通可调度线程都属于一个 process，并在 ring 3 运行普通代码。
- 普通应用、系统服务、init/service manager 和驱动使用同一种 process/thread 基础模型。
- 系统服务和驱动不会因为职责特殊而获得另一套特权线程模型。
- ring 0 不提供可供一般子系统长期运行普通业务逻辑的 kernel thread 模型。
- 线程进入 syscall、exception 或 interrupt 的 ring 0 路径时，仍然是当前 thread 的内核执行阶段，不会因此变成另一个 kernel thread。
- CPU 没有可运行 thread 时进入 per-CPU idle context；idle context 不是 process/thread 对象。
- 硬中断入口和嵌套中断上下文不是普通调度对象。

目标关系：

```text
ring 3 process/thread
    application
    system service
    init/service manager
    driver

ring 0 execution context
    current thread executing a syscall or fault path
    hardware interrupt context
    per-CPU idle context
    internal bounded deferred work mechanism, form not yet decided
```

### 采用原因

- 只有一套 process/thread 生命周期、调度状态和 fault isolation 规则。
- 系统服务和驱动可以使用相同的 capability、IPC、address space 和监督机制。
- 避免功能逐渐回流到长期驻留的 ring 0 worker，模糊微内核责任边界。
- driver 或 service 的普通代码故障可以按用户进程故障处理，而不是直接成为 kernel fault。
- 调度器不需要同时维护语义不同的 user thread 和一般 kernel thread。
- 服务重启、资源撤销和 peer-death 可以围绕统一 process 模型设计。

### 不采用的方案

不采用长期保留普通 ring 0 kernel worker/thread 的混合模型。

主要原因：

- 容易让文件系统、驱动策略、服务代理等高层功能继续留在 ring 0。
- kernel worker 的阻塞、退出、权限和故障语义会形成第二套执行模型。
- ring 0 worker fault 仍可能破坏整个系统，削弱服务隔离和重启价值。
- 跨 ring0 worker 与 ring3 service 的调用关系会增加死锁和优先级反转分析难度。

这不表示 ring 0 不能推迟必须由内核完成的有限工作。内核仍可能需要处理资源回收、对象析构、RCU 类回调或其他不能在硬中断路径立即完成的任务，但其承载方式必须单独设计，不能默认扩展成通用 kernel service thread。

### 实现不变量

- 一个普通 thread 必须属于且只属于一个 process。
- 一个普通 thread 同时最多由一个 CPU 拥有。
- thread 在 ring 0 执行 syscall/fault 路径时仍保持 RUNNING 所有权。
- 不允许同一 thread 因进入 ring 0 而被另一个 CPU 再次调度。
- idle context 不进入 ready queue，不拥有 capability，不属于 process，也不迁移。
- IRQ context 不作为普通 thread 暴露，不在硬中断栈上运行用户 driver 代码。
- 系统服务和驱动的普通请求处理逻辑必须运行在 ring 3。
- ring 0 中新增长期异步执行机制前，必须明确其用途、边界、阻塞规则和故障处理，不能把它作为通用服务承载层。
- deferred work只能执行typed、bounded、nonblocking的kernel-internal cleanup；不得运行用户callback、普通IPC、
  filesystem/network、driver matching、service policy或可无限递归入队的工作。

### 专题影响

该决策约束后续专题：

- `execution.md` 必须围绕统一的 process/thread 模型设计。
- `entry-abi.md` 必须区分 thread 的 user mode 与 kernel entry mode，但两者共享同一调度所有权。
- `services.md` 中 init、registry、driver manager 等均为普通 ring 3 process。
- `device.md` 中 driver 为 ring 3 process，IRQ 通过内核机制投递，不能直接在 interrupt context 执行 driver。
- `phases.md` 的最小 ring 3 阶段必须成为后续服务和驱动迁移的共同基础。

### 未决问题

- 内核 deferred work 使用每 CPU bounded work context、返回路径协助、专用内核执行上下文还是其他机制。
- process 是否必须始终拥有独立 address space，或是否允许多个 process 共享同一 address space。
- thread 与 process 的精确状态机和销毁顺序。
- 内核抢占模型和 syscall 内可阻塞范围。
- 用户 fault 是终止 thread、终止整个 process，还是允许交给用户态 exception handler。

## KARCH-007启动信任链同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- 一个启动实例只有一个Zero根策略域。外部固件、平台、密钥和签名只认证不可变根策略描述元组；内核一次性引导构造器是唯一权限
  发行者和根域创建者。多个来源冲突或组合不唯一时关闭式失败。
- 内核只解释封闭、有类型、有上限的启动强制元数据和首验证器固定启动描述；丰富签名策略、清单、依赖、加载、组件选择和恢复在
  可信用户态执行。
- 验证结论通过内核签发的一次性、不可扩权“已验证启动授权”绑定精确封印字节、组件身份、根策略实例和能力计划；签名、路径、
  PID或启动顺序本身不授予能力。
- 没有持久单调且抗分叉发行者时，不宣称跨启动抗回滚或重验证旧身份/权限。普通命令行不是根策略或秘密载体。
