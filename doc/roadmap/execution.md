# Process 与 Thread 执行模型

本文记录 Zero 的 process、thread、address space、调度状态和执行生命周期约定。

KARCH-005同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-006同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-009同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-010同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-011同步修订状态：`CONFIRMED; EFFECTIVE`

条件边界：KARCH-005/006/009/010已确认执行规则继续有效；最终确认前只有`KARCH-011 Process ABI迁移同步候选`不生效。精确原子
采用/取代集合见`doc/architecture/kernel-architecture.md`第11节矩阵。

## Process 与 Address Space 的基本关系

状态：`CONFIRMED`

### 决定范围

本决策只确定 process、thread 和 address space 的基本归属关系，不决定：

- `fork`、`exec` 或 copy-on-write 语义。
- ELF loader 的实现位置和接口。
- pager 或用户态 page-fault 协议。
- memory object 和 mapping 的具体 API。
- process/thread 的完整状态机和销毁顺序。
- capability table 的内部结构。

### 决策

Zero 长期采用一 process 一 address space 的模型：

- process 是权限、资源和故障隔离的基本容器。
- 每个 process 唯一拥有一个 address space。
- process 内的所有普通 thread 共享该 process 的 address space。
- 一个 thread 必须且只能属于一个 process。
- 不允许两个不同 process 直接绑定或共同拥有同一个 address space。
- 不同 process 需要共享内存时，通过 memory object 在各自 address space 中建立独立 mapping。
- 每个 mapping 独立记录 virtual address、offset、length、protection 和生命周期。
- process 销毁时，其 address space 随 process 进入 teardown；共享 memory object 本身是否销毁由对象引用决定。

基本关系：

```text
process A
    capability space A
    address space A
    thread A0
    thread A1
    mapping A -> shared memory object

process B
    capability space B
    address space B
    thread B0
    mapping B -> shared memory object
```

共享的是 memory object 中承载的页面，不是 address space 本身，也不是对方的用户虚拟地址。

### 采用原因

- process 边界同时对应权限、地址空间和故障隔离边界，模型清晰。
- process 内 thread 共享地址空间，符合多线程程序对代码、堆和共享数据的预期。
- 不需要处理多个独立 process 共同修改同一页表根的权限和 teardown 语义。
- 跨进程共享通过显式 memory object 表达，可以为每个 process 分别限制 virtual address 和 protection。
- process death 至少需要停止本 process 的 thread 并拆除本 address space mappings；如果该 process
  拥有默认 lifetime scope，还必须异步触发其 descendants 的 termination cascade。cascade 不会
  直接销毁其他 process 的页表，而是让每个 descendant 走自己的受控 teardown。
- TLB active CPU tracking、shootdown 和 address-space destroy 可以围绕单一 process owner 设计。

### 不采用的方案

不采用多个 process 共享同一个 address space 的模型。

主要原因：

- 权限容器已经分离，但任一 process 都能通过共享页表影响其他 process 的全部用户映射，隔离边界含糊。
- process exit、mapping revoke、fault 和 address-space destroy 的责任不明确。
- capability rights 与实际可访问虚拟内存可能产生难以审计的不一致。
- 调试和资源记账需要额外区分页表 owner、mapping owner 和 fault owner。
- 需要共享数据时，memory object 已提供更窄且可独立降权的机制。

### 实现不变量

- 每个存活 process 恰好关联一个 address space。
- 每个普通 thread 恰好关联一个 process，并使用该 process 的 address space。
- 一个 address space 不得同时归属于多个 process。
- thread 迁移到另一个 CPU 不改变其 process 或 address space 归属。
- address space 仍被任何 CPU 使用时，不得释放页表或被页表引用的结构。
- address space mapping 变化必须对所有 active CPU 执行所需的 TLB invalidation。
- process teardown 必须先阻止其 thread 再次运行，再完成 address-space destroy。
- 跨 process 不能传递裸用户指针作为共享内存引用。
- 跨 process 共享必须传递 memory object capability 及明确的 offset、length 和 rights。
- 同一 memory object 在不同 process 中可以使用不同 virtual address 和 protection。

### 专题影响

- `memory.md` 需要把 address space 作为 process 唯一拥有的内核结构，把 memory object 作为可跨 process 共享的对象。
- `capability.md` 需要定义 memory object capability 的 map、transfer 和 rights attenuation。
- `ipc.md` 的大块 payload 不能携带裸地址，必须使用 memory object slice。
- `entry-abi.md` 在 context switch 时从 current thread 的 process 获得 address space。
- `phases.md` 拆分现有 `task_t` 时需要建立 `process -> address_space` 和 `thread -> process` 关系。

### 当前 ABI 边界

Process/thread construction的active native contract是Experimental Construction epoch 1，精确syscall、rights、
descriptor和state ordinal见`doc/abi/experimental/construction.md`。Phase 2/4 V1或V2名称只描述历史checkpoint，
不对当前epoch建立兼容义务。

### 未决问题

- `exec` 是替换现有 address space 内容，还是原子创建并切换到新 address space。
- 是否支持 `fork`；如支持，采用 eager copy、copy-on-write 或用户态 process manager 协助。
- 用户态 pager、file-backed mapping 和 page-fault delegation。
- mapping address 的选择由内核、用户 runtime 还是两者协作完成。
- process teardown 中停止 thread、TLB shootdown、mapping detach 和 page-table reclaim 的精确顺序。

## Process、Thread 与 Address Space 的对象可见性

状态：`CONFIRMED`

### 决定范围

本决策只确定三类结构是否为独立 kernel object，以及是否直接通过 capability 暴露，不决定：

- capability handle 编码。
- process/thread 的具体 rights 位。
- process/thread 创建 syscall 的参数。
- 调试器、supervisor 和 process manager 的完整协议。
- address-space mapping API 的具体形式。

### 决策

- process 是独立 kobject，可以被 capability 引用和管理。
- thread 是独立 kobject，可以被 capability 引用和管理。
- thread kobject 的生命周期引用独立于其是否正在运行，但 thread 始终归属于一个 process。
- address space 使用独立的内核结构，具有明确的锁、active CPU tracking、mapping 集合和 teardown 阶段。
- address space 不作为公共 kobject 直接向 ring 3 发放 capability。
- 用户态管理目标 process 的映射时，必须持有具备相应 rights 的 process capability，并通过 process 管理接口间接操作其 address space。
- process capability 的不同 rights 可以分别授权观察、创建 thread、修改映射、启动、停止或终止等操作。
- 持有 thread capability 不自动授予修改其 process address space 的权限。
- 持有 memory object capability 不自动授予把它映射进任意 process 的权限；还必须拥有目标 process 的映射权限。

目标关系：

```text
process capability
    -> process kobject
        -> owned internal address space

thread capability
    -> thread kobject
        -> owning process

memory object capability
    + process mapping right
    -> create mapping in that process address space
```

### 采用原因

- process 和 thread 具有独立等待、观察、控制和生命周期需求，适合作为独立 kobject。
- supervisor 可以持有 process capability，而调试器或调度管理组件可以按需获得 thread capability。
- 隐藏 address-space capability 可以保持 process 与地址空间隔离边界一致。
- 避免出现持有 address-space capability、却不清楚是否可以启动 thread、替换 process image 或控制 process 生命周期的分裂权限模型。
- loader 仍可通过受限 process capability 构造目标 process 的用户映射，不需要直接拥有页表对象。
- 以后如需原子 image replacement，可以增加 process 级 prepare/commit 操作，而不必先公开通用 address-space capability。

### 不采用的方案

不采用 process、thread、address space 三者都直接暴露 capability 的方案。

主要原因：

- 一 process 一 address space 已经确定，公开 address-space capability 不会带来共享复用价值。
- 会增加 process capability 与 address-space capability 之间的授权组合和撤销顺序。
- 容易让通用 map 操作绕开 process 状态检查、quota、image replacement 和 teardown gate。
- process manager 必须额外保证 address space 永远只绑定一个 process，收益不足以抵消复杂度。

也不采用只暴露 process、完全隐藏 thread 的方案。

主要原因：

- thread 需要独立的 start、wait、inspect、suspend 或调度属性管理能力。
- debugger、supervisor 和 runtime 不应只能通过全 process 粒度控制线程。
- thread exit 不一定等于 process exit，二者需要不同的可观察对象。

### 实现不变量

- process 和 thread 的用户态权限只能通过 capability 获得，PID/TID 只用于观察和日志。
- thread capability 必须引用真实 thread kobject，不能只使用可重用全局整数查找。
- address space 的所有公共管理入口必须先验证目标 process capability 和对应 right。
- process 进入 teardown 后，所有新 mapping 和 thread creation 操作必须失败。
- address space 不能脱离 owning process 被重新绑定到另一个 process。
- process kobject 销毁前必须完成 address-space teardown。
- thread kobject 销毁前必须已经停止运行，并与 scheduler、wait object 和 owning process 安全分离。
- memory object mapping 同时受 memory capability rights、target process rights 和 mapping policy 约束。

### 专题影响

- `capability.md` 需要为 process 和 thread 定义分离的 rights，并明确 capability 不继承对象关系产生的隐式权限。
- `memory.md` 的远程 mapping 操作以 target process capability 为授权入口。
- `entry-abi.md` 的 thread 创建和启动接口不能要求用户态传递 address-space handle。
- `services.md` 中 loader/process manager 通过受限 process capability 构造和启动子进程。
- `observability.md` 中 PID/TID 是 debug identity，不是授权凭据。

### 未决问题

- 当前Construction epoch 1已分配process/thread construction、map、start、suspend/resume、terminate和
  inspect rights；未来增加debugger或调度属性时推进experimental epoch或分配明确扩展。
- 创建 process 后，creator 默认获得哪些 capabilities 和 rights。
- process self 和 thread self 是否作为显式 bootstrap capability 提供。
- debugger 如何安全读取或修改目标 thread registers 和 process memory。

## Process 与 Thread 的组合式创建

状态：`CONFIRMED`

### 决定范围

本决策只确定 process/thread 从创建到首次运行的构造流程，不决定：

- syscall 名称、编号和参数布局。
- ELF loader 运行在哪个具体系统服务中。
- 用户 stack、TLS 和 bootstrap block 的最终 ABI。
- capability 安装接口的具体事务格式。
- 已运行 thread 的 suspend/resume 语义。

### 决策

process 和 thread 使用分步构造、显式启动的模型：

- `process_create` 创建一个 inert process。
- process 创建时自动建立其唯一的空 address space 和初始 capability space。
- `process_create` 不隐式创建主 thread。
- process 在没有 thread 时是合法的半构造对象，但不能自行运行。
- thread 必须通过显式 thread creation 操作绑定到目标 process。
- 新 thread 初始处于不可运行的构造状态，不进入 ready queue，也不属于任何 CPU。
- creator 在 thread 启动前配置用户 entry、stack、TLS、初始 registers 和其他启动上下文。
- creator 在 process 启动前建立所需 memory mappings，并安装 bootstrap capabilities。
- 只有显式 `thread_start` 成功后，thread 才进入可调度状态。
- initial start 是一次性状态转换；同一 thread 不能重复执行首次启动。
- 配置或加载失败时，可以关闭未启动 thread/process capability，由内核安全回收半构造对象。

典型流程：

```text
process_create
    -> inert process
    -> empty address space
    -> initial capability space

map image, stack and bootstrap memory
install initial capabilities

thread_create(process)
    -> inert thread

thread_set_context(entry, stack, tls, arguments)
thread_start
    -> READY
    -> scheduler may dispatch
```

### 采用原因

- process、address space、thread 和 bootstrap capability 可以按清晰步骤构造。
- loader 不需要在 thread 已经可运行后继续修改其初始地址空间和 registers。
- 不把 ELF、stack layout 或 runtime bootstrap policy 固化进通用内核 spawn syscall。
- process 可以拥有多个初始 thread，且每个 thread 的启动由 creator 明确控制。
- 任一步失败都能回收尚未运行的对象，不需要撤销已经产生的用户代码副作用。
- 显式 start 点可以集中执行完整的 context、mapping、selector 和权限验证。

### 不采用的方案

不采用 `process_create` 自动附带主 thread 的方案。

主要原因：

- process 与 thread 是不同 kobject，不应强制一一创建。
- 自动主 thread 会引入隐式 capability 返回、失败清理和默认 context 规则。
- 服务或 runtime 可能需要先完整构造 process，再决定创建多少 thread。

不采用由内核接受 ELF 并一次性 `spawn` 的基础模型。

主要原因：

- 内核需要理解 ELF policy、解释器、动态链接和 bootstrap layout。
- loader 迭代会扩大 syscall ABI 和 ring 0 复杂度。
- 通用 process/thread/memory/capability 机制足以由 ring 3 loader 组合实现 spawn。

上层 runtime 或 process manager 可以提供便捷的原子式 `spawn` 服务，但它是 ring 3 策略封装，不是内核唯一创建机制。

### 实现不变量

- inert process 不得被 scheduler 直接运行。
- inert thread 不得位于 ready queue，不得设置 `running_cpu`。
- thread 只有在初始 context 验证成功后才能完成首次 start。
- thread start 与 ready-queue enqueue 必须是原子可观察的状态转换。
- 同一 thread 的 initial start 最多成功一次。
- process 进入 teardown 后，不允许再创建或启动 thread。
- thread 启动前，creator 修改其初始 context 时必须持有对应 thread right。
- 修改目标 process mapping 和安装 capability 必须分别验证对应 process rights。
- 关闭最后一个未启动 process reference 时，内核必须能回收其 address space、capability space 和未启动 threads。
- thread 一旦开始运行，其 registers 不能继续通过 construction-only 接口修改。

### 专题影响

- `entry-abi.md` 需要定义首次 start 前必须验证的用户 context。
- `memory.md` 需要支持向 inert process 建立 image、stack 和 bootstrap mappings。
- `capability.md` 需要支持向 inert process 安装经过授权衰减的初始 capabilities。
- `services.md` 中 ring 3 loader/process manager 组合这些机制实现高层 spawn。
- `phases.md` 的 Phase 1 应先实现单 process/single thread 的分步创建路径，再扩展通用管理能力。

### 未决问题

- process 初始 capability space 是否完全为空，还是内核自动安装 process-self capability。
- creator 创建 process 后默认获得哪些 process/thread rights。
- 首个 thread exit 是否默认导致 process exit。
- 无 thread 的已构造 process 是否允许长期存在，或受专门 quota/timeout 限制。
- 高层 spawn 服务如何保证 capability 安装、mapping 和 thread start 对调用者呈现事务语义。

## Thread 调度状态机

状态：`CONFIRMED`

### 决定范围

本决策确定 thread 的长期调度状态类别、执行模式与调度状态的区别，以及必须保持的转换不变量，不决定：

- 状态字段的具体整数编码。
- scheduler lock、thread lock 和 wait-object lock 的精确锁顺序。
- suspend 的跨 CPU 停止握手协议。
- timeout/cancellation 的 wait registration 数据结构。
- process teardown 的完整实现顺序。

### 决策

thread 长期使用以下调度状态：

```text
INERT
READY
RUNNING
BLOCKED
SUSPENDED
DYING
DEAD
```

当前 Phase 2 C 实现把长期语义中的 `DYING` 命名为 `THREAD_EXITED`：退出结果已经确定、不能
重新运行，但 scheduler stack/CPU grace 尚待 deferred reaper 完成。`THREAD_DEAD` 表示 scheduler
资源已回收；kobject record 仍可因 capability/reference 存活。本文后续的 `DYING` 均应按此语义
映射理解，而不是要求实现增加第二个同义状态。

状态含义：

- `INERT`：thread 已创建但尚未完成首次启动，不可调度。
- `READY`：thread 可运行并已被 scheduler 管理，等待某个 CPU dispatch。
- `RUNNING`：thread 由且只由一个 CPU 拥有；它可以正在 ring 3 执行，也可以在该 thread 的 syscall、exception 或 interrupt 内核路径中执行。
- `BLOCKED`：thread 正在等待一个已登记的内核事件、对象条件或 deadline，不在 ready queue，也不被 CPU 拥有。
- `SUSPENDED`：thread 被显式暂停，不因普通 wake 自动变为 READY；暂停原因和原先可恢复状态必须由暂停协议管理。
- `DYING`：thread 已进入不可逆退出流程，不能接受新的普通等待、启动或恢复操作。
- `DEAD`：thread 不再运行，也不再被 scheduler 或 wait object 引用；kobject 可以继续因 capability/reference 存在而保留可观察的退出信息。

ring 3 与 ring 0 是 `RUNNING` thread 的执行模式，不是独立调度状态：

```text
RUNNING + USER_MODE
    -> syscall/exception/interrupt
RUNNING + KERNEL_MODE
    -> return
RUNNING + USER_MODE
```

进入内核不会清除 CPU ownership，也不会把 thread 变成 READY、BLOCKED 或另一个 kernel thread。

### 主要状态转换

允许的基础转换方向：

```text
INERT -> READY

READY -> RUNNING
RUNNING -> READY

RUNNING -> BLOCKED
BLOCKED -> READY

INERT -> SUSPENDED
READY -> SUSPENDED
RUNNING -> SUSPENDED
BLOCKED -> SUSPENDED
SUSPENDED -> INERT / READY / BLOCKED

INERT -> DYING
READY -> DYING
RUNNING -> DYING
BLOCKED -> DYING
SUSPENDED -> DYING

DYING -> DEAD
```

其中 `RUNNING -> SUSPENDED` 不能由远端 CPU 直接改字段完成。远端 suspend 必须先请求 owning CPU 到达安全停止点，再由明确协议完成状态转换。

`SUSPENDED` 恢复到哪个状态取决于暂停前状态和暂停期间发生的事件。例如原先 `BLOCKED` 的 thread 在暂停期间等待条件已经满足，恢复时可以进入 `READY`，不能盲目恢复为 `BLOCKED`。

### 采用原因

- `INERT` 明确区分尚未启动和已启动但暂时不可运行的 thread。
- `SUSPENDED` 与 `BLOCKED` 分离，避免管理操作和对象等待共享含糊状态。
- `DYING` 提供不可逆 teardown gate，阻止退出过程中重新 wake、start 或 attach wait。
- `DEAD` 与 kobject 销毁分离，使 supervisor 可以等待并读取退出结果。
- user/kernel mode 不进入调度状态机，保持 thread 在 syscall 和 fault 路径中的单 CPU ownership。
- 显式状态有利于 invariant checking、panic diagnostics 和竞态审计。

### 不采用的方案

不采用只记录 runnable/blocked/dead 并从其他字段推导其余语义的方案。

主要原因：

- construction、suspension、teardown 和 scheduler ownership 的组合状态难以审计。
- 同一字段组合可能同时表示合法过渡态和状态破坏。
- 异常日志难以直接说明 thread 为什么不能运行。
- wake、suspend、exit 和 timeout 的竞争需要稳定的唯一状态转换结果。

也不把 `USER_MODE` 和 `KERNEL_MODE` 设计为 READY/RUNNING 同级状态。

主要原因：

- thread 在内核入口期间仍由当前 CPU 执行。
- 若进入 ring 0 就离开 RUNNING，会打开同一 thread 被其他 CPU 再调度的窗口。
- 调度状态描述可运行性和 CPU ownership，执行模式描述当前 privilege level，二者是不同维度。

### 实现不变量

- `RUNNING` thread 必须有且只有一个有效 `running_cpu`。
- 非 `RUNNING` thread 的 `running_cpu` 必须为 `CPU_NONE`，但状态转换中的受锁瞬间必须有明确顺序和断言。
- 只有 `READY` thread 可以出现在 ready queue。
- ready queue 中的 thread 不得同时位于 wait queue。
- `BLOCKED` thread 必须关联一个有效且唯一获胜的 wait registration 或明确的内部等待原因。
- `INERT` thread 不得被普通 wake 操作变为 READY；只能通过首次 start。
- 普通 wake 不得绕过 `SUSPENDED` 状态直接 enqueue thread。
- `DYING` 和 `DEAD` thread 不得重新进入 READY、RUNNING 或 BLOCKED。
- `DEAD` 前必须清除 CPU ownership、ready-queue membership 和 wait registration。
- user/kernel mode 切换不得改变 thread 调度状态或 CPU ownership。
- 所有状态转换必须在定义明确的同步域中原子决定，不能由多个锁外字段写入拼成结果。
- wake、timeout、cancel、suspend 和 exit 竞争时，只能有一个转换成为当前事件的获胜结果。

### 专题影响

- `entry-abi.md` 需要单独记录 thread execution mode，不能用调度状态表示 CPL3/CPL0。
- `ipc.md` 和 `memory.md` 的等待操作需要正式 wait registration，不能只把 thread 标记为 BLOCKED。
- `capability.md` 的后续 thread control rights 扩展不能在同一 checkpoint 内静默重解释既有
  start/suspend-resume/terminate/inspect 位；长期兼容义务只由独立稳定分叉记录建立。
- `observability.md` 应输出 thread state、execution mode、running CPU、wait reason 和 exit result。
- `phases.md` 在拆分现有 `task_t` 时需要逐步迁移到该状态机，并保留运行时断言。

### 当前实现补充

- Phase 2 已选择 token 式 suspend：每次 suspend 返回独立 generation token，最后一个 token
  resume 后才恢复；远端 RUNNING thread 在 owning CPU 安全点确认停止。
- `suspend_token_mask`、各 token generation、remote request/ACK generation 和
  `terminate_requested` 全部由 `sched_lock` 保护。等待远端停止的调用者每轮重新取得
  `sched_lock` 检查状态，不依赖把字段声明为 `volatile` 或分散的 atomic load/store。
- 当前Experimental Construction epoch 1 thread rights为`START`、`SUSPEND`（同时授权resume）、
  `TERMINATE`、`INSPECT`，再加明确授予的generic rights。未来若拆分suspend/resume或增加调度属性，
  必须推进epoch或分配新bit，不能重解释现有权利。

### 未决问题

- process 的对应状态机及其与全部 thread 状态的关系。
- `RUNNING -> READY` 的抢占和主动 yield 是否共享同一内部路径。
- 长期 wait registration 完成后，如何表达 suspended blocked thread 的暂停前状态和暂停期间
  wake 结果。
- thread 自行 exit 与被其他 process terminate 的汇合协议。
- `DYING` 阶段由退出 thread 自己完成多少工作，哪些工作交给 deferred reaper。
- DEAD thread 的 exit record 保存多久，以及由哪个 reference 保证可观察性。

## Process 生命周期状态机

状态：`CONFIRMED`

### 决定范围

本决策确定 process 的长期生命周期状态、首次启动边界和不可逆退出边界，不决定：

- 最后一个 thread 退出是否默认触发 process exit。
- process exit status 的字段和编码。
- wait record 的完整 parent/child 兼容语义、waitpid/POSIX zombie 语义；但默认 process lifetime
  scope、父死子死、显式 detach/adopt 和异步 subtree cascade 已属于长期内核 contract，不能再
  被视为纯 userspace process manager 的可选策略。
- teardown 的具体锁顺序和 deferred reaper 实现。
- `exec` 是否允许 ACTIVE process 替换 image。

### 决策

process 使用以下生命周期状态：

```text
INERT
ACTIVE
DYING
DEAD
```

当前 Phase 2 C 实现在 `DYING` 与 `DEAD` 之间增加内部 `PROCESS_FINALIZING`。它不是新的公开
生命周期语义，而是 finalizer 在 `state_lock -> lifecycle_lock` 下取得唯一清理权后的提交标志：
此时新操作早已由 `DYING` gate 拒绝，唯一 finalizer 正在拆 mapping、capability table 和 PGD。
长期观察接口仍应把它归入不可逆 teardown，而不能把内部 ordinal 暴露为 ABI。

状态含义：

- `INERT`：process 已创建并拥有空或正在构造的 address space、capability space 和零个或多个 inert thread，但尚未有任何 thread 成功首次启动。
- `ACTIVE`：process 至少有一个 thread 曾成功完成首次启动，process 已越过构造边界，可以正常运行、阻塞或暂时没有 runnable thread。
- `DYING`：process 已进入不可逆 teardown，禁止创建或启动 thread、建立新 mapping、安装新 capability、发布服务或获得新设备资源。
- `DEAD`：process 的 thread 已停止，address space 和运行资源已完成安全拆除；process kobject 可以因 capability/reference 存在而继续保存 identity 和 exit record。

基础转换：

```text
INERT -> ACTIVE
INERT -> DYING
ACTIVE -> DYING
DYING -> DEAD
```

`INERT -> ACTIVE` 与首个 thread 的成功 initial start 是同一个原子提交过程。不能出现 thread 已进入 READY，而 process 仍可被其他 CPU 观察为 INERT 的状态。

`ACTIVE` 不表示当前一定有 `RUNNING` 或 `READY` thread。ACTIVE process 的全部 thread 可以暂时处于 BLOCKED 或 SUSPENDED；是否允许零个存活 thread 而继续保持 ACTIVE，由 thread-exit policy 单独决定。

### 采用原因

- `INERT` 为 loader 提供明确的构造期，可以使用 construction-only 管理操作。
- `ACTIVE` 建立首次用户代码可能执行的边界，之后不能再假设 process 没有产生外部副作用。
- `DYING` 是统一 teardown gate，可以让 capability、IPC、memory 和 device 子系统拒绝新操作。
- `DEAD` 与 kobject 最终释放分离，使 supervisor 能通过 capability 等待和读取退出结果。
- capability reference 已提供可观察对象保留机制，不需要在基础内核状态机中增加 POSIX 风格 ZOMBIE 状态。

### 不采用的方案

不采用只记录 `ALIVE/DYING/DEAD` 并从 thread 集合推导构造状态的方案。

主要原因：

- 无法明确区分尚未启动和曾运行但当前没有 runnable thread。
- construction-only context/mapping 操作缺少稳定 gate。
- 首次 start 与 process 对外可见副作用的提交点不清晰。

不在基础状态机中加入独立 `ZOMBIE` 状态。

主要原因：

- process kobject 在 DEAD 后可以由 capability/reference 保留。
- POSIX waitpid/zombie 表现仍可由更高层 process manager 或兼容层提供；但底层 kernel 必须维护
  有界的 lifetime scope 关系并在 parent 退出时终止未显式 detach/adopt 的 descendants。
- 内核只需保证 exit record 在对象被引用期间稳定可读。

### 实现不变量

- 新 process 必须从 `INERT` 开始。
- `INERT -> ACTIVE` 最多发生一次，且与首个 thread start 原子提交。
- `ACTIVE` 不得返回 `INERT`。
- `DYING` 和 `DEAD` 不得返回可运行状态。
- process 进入 `DYING` 后，所有新 thread creation/start、mapping、capability installation 和资源 claim 必须失败。
- process 进入 `DEAD` 前，所有 thread 必须至少进入 DEAD 或已安全脱离 process 的最终销毁路径。
- process 进入 `DEAD` 前，任何 CPU 都不得继续使用其 address space。
- process 进入 `DEAD` 前，必须完成 address-space teardown 或将其交给一个保证不再可运行的受控最终回收阶段。
- `DEAD` process 不拥有可恢复的 service publication、device claim、IRQ binding 或 DMA activity。
- parent 进入退出提交后不得创建新 child；默认 scope 内的 descendants 必须进入异步 cascade，
  只有已原子提交到新 supervisor/service scope 的 child 可以继续运行。
- process kobject 的最终释放必须晚于所有内部资源和 child thread references 的释放。

### 专题影响

- `memory.md`、`capability.md`、`ipc.md` 和 `device.md` 必须把 `DYING` 作为拒绝新资源操作的统一 gate。
- `services.md` 的 supervisor 通过 process capability 观察 DYING/DEAD 和 exit record。
- `entry-abi.md` 的首次 thread start 必须与 process `INERT -> ACTIVE` 协调。
- `observability.md` 应区分 process lifecycle state 和其 thread 的调度状态。
- `phases.md` 需要在 Phase 1 建立最小 INERT/ACTIVE/DYING/DEAD 路径，即使完整资源清理稍后扩展。

### 未决问题

- process self-exit 与 supervisor terminate 的状态竞争协议。
- process exit record 包含哪些 fault、status 和 reason 信息。
- DEAD process 的 identity/debug metadata 保存到何时。
- INERT process 是否允许被转交给另一个 loader/creator 继续构造。
- ACTIVE process 是否允许原子 image replacement，以及如何停止全部 thread。

### Exit Publication 与 Resource Reap 分离

状态：`CONFIRMED DIRECTION; REQUIRED BEFORE RICH SUPERVISION`

当前V1 `PROCESS_WAIT`只在process进入`DEAD`、owner-bound关系和地址空间资源完成teardown后返回。
这提供了强完成语义，但也使supervisor观察退出的延迟受thread reaper、wait cleanup、capability table和
mapping回收进展影响。

在实现需要低延迟death notification、独立reap观察或长期保留tombstone的supervisor前，应评估并
实现两个明确事件：

```text
PROCESS_EXITED
    primary death record不可变并可立即观察

PROCESS_REAPED
    threads、address space、capability table和resource charges完成回收
```

要求：

- primary death record只有一个事实源，不能同时维护可漂移的status副本。
- syscall wire record由adapter从内部death info转换，内部生命周期不直接依赖wire struct布局。
- EXITED publication不能等待持有process capability的waiter释放其自身reference。
- 若保持V1 `PROCESS_WAIT == REAPED`语义，必须另设versioned API才能暴露EXITED，不能静默改变ABI。
- 该分离不要求立即分配新的stable ABI编号，但必须在复杂service supervision和兼容层wait语义前完成review；
  任何新supervisor contract不得把资源回收完成隐含为普通death notification。

### KARCH-005生命周期同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- 本文既有`DEAD`在不区分执行隔离、退出结果发布、运行资源回收和存储释放时，只作为历史总括术语；新契约必须分别声明等待的
  里程碑。进程`PROCESS_EXITED`表示全部用户执行已隔离且生命周期主结果不可变，`PROCESS_REAPED`表示运行资源已回收或已形成
  明确隔离保留终态；两者都不自动证明对象存储已释放。
- 线程退出结果、调度器脱离、内核栈宽限和线程对象存储释放是不同里程碑。线程对象引用不能授予栈访问；释放栈前先关闭新的栈
  访问取得入口，等待既有存储保护、最终处理器切换世代和特殊上下文静默。
- 最后存活线程移除、进程关闭提交以及线程创建/首次启动入口属于同一线性化事务。创建先胜则新线程计入存活集合；关闭先胜则
  创建和启动稳定失败。
- 订阅、观察者和能力引用不能阻塞`PROCESS_EXITED`结果发布；仍需结算的绑定关系和引用可以阻塞`PROCESS_REAPED`或最终释放。
- 具体实验ABI如何从旧`PROCESS_WAIT == DEAD/REAPED`迁移由KARCH-011决定，不在本同步候选中冻结版本方式。

## Thread Exit 与 Process Exit 的关系

状态：`CONFIRMED`

### 决定范围

本决策确定 thread 正常退出、最后一个 thread 退出、process self-exit 和外部 terminate 的基本关系，不决定：

- exit status、fault reason 和 signal compatibility 的编码。
- 外部 terminate 的权限位。
- 远端 CPU 上 RUNNING thread 的停止握手细节。
- forced termination 是否允许中断任意内核临界区。
- teardown 中各子系统的精确清理顺序。

### 决策

- 普通 `thread_exit` 默认只结束当前 thread。
- 如果 process 中仍有其他非 DEAD thread，process 保持 ACTIVE。
- 如果退出的是 process 中最后一个非 DEAD thread，内核自动开始 process `ACTIVE -> DYING`。
- process 不允许在最后一个 thread 退出后作为空壳 ACTIVE process 等待重新注入 thread。
- `process_exit` 表示当前 process 请求整体退出，并使 process 进入 DYING。
- 外部持有 terminate authority 的 supervisor 可以请求目标 process 进入 DYING。
- process 一旦进入 DYING，内核请求其全部尚未 DEAD 的 thread 进入退出路径。
- 已经退出的 thread 不会因为 process teardown 被重新创建或恢复。
- 全部 thread 停止并完成必要分离后，process 才能进入 DEAD。

典型路径：

```text
non-final thread_exit
    -> current thread DYING
    -> current thread DEAD
    -> process remains ACTIVE

final thread_exit
    -> current thread DYING
    -> process ACTIVE -> DYING
    -> current thread DEAD
    -> process resource teardown
    -> process DEAD

process_exit / external terminate
    -> process ACTIVE or INERT -> DYING
    -> request all threads to stop
    -> all threads DEAD
    -> process resource teardown
    -> process DEAD
```

INERT process 没有已启动 thread，也可以被 creator 关闭或 terminate，并通过 `INERT -> DYING -> DEAD` 回收。

### 采用原因

- 避免没有执行主体却仍可无限保留运行资源的 ACTIVE 空壳 process。
- 普通多线程程序可以独立结束 worker thread，而不影响其他 thread。
- 最后线程退出提供自然且无需额外管理调用的 process 完结点。
- process self-exit 和 supervisor terminate 汇合到同一 DYING teardown gate。
- service 进程主 event loop 返回或退出后，service process 会自动结束并触发资源撤销。
- process manager 不需要为每个最后线程退出再补发显式 terminate。

### 不采用的方案

不采用最后一个 thread 退出后 process 继续保持 ACTIVE 的模型。

主要原因：

- process 已经越过首次启动边界，却没有任何执行主体，状态语义含糊。
- capability、service lease、device claim 和 outstanding IPC 可能在无人处理时继续存活。
- 允许外部重新注入 thread 会形成隐式 process resurrection，增加安全审计和故障恢复复杂度。
- 如需保留配置但重启执行，应由 supervisor 创建新 process 或使用以后明确设计的 image replacement 机制。

不采用每个 process 可配置不同 last-thread policy 的初始方案。

主要原因：

- 生命周期核心语义应保持统一。
- 可配置策略会使 teardown、wait 和 supervisor 行为出现额外分支。
- 当前没有必须支持空进程复活的具体需求。

### 实现不变量

- 非最后 thread 的 exit 不得错误地把 ACTIVE process 置为 DYING。
- 最后一个非 DEAD thread 的判定和 process `ACTIVE -> DYING` 必须在同一同步域中原子决定。
- process 进入 DYING 后，不得再成功创建或首次启动 thread。
- DYING process 的 SUSPENDED 或 BLOCKED thread 也必须被纳入退出请求，不能永久阻止 process DEAD。
- RUNNING thread 只能由 owning CPU 在安全点完成 RUNNING -> DYING；远端只能请求和等待协议结果。
- 同一 thread 只能完成一次 DYING -> DEAD。
- 同一 process 只能有一个最终 exit result；并发 self-exit、fault、last-thread exit 和 external terminate 必须选出唯一结果。
- process 进入 DEAD 前必须确认所有 thread 不再被任何 CPU、ready queue 或 wait registration 引用。
- process DEAD 后不能通过新 thread creation 恢复为 ACTIVE。

### 专题影响

- `entry-abi.md` 的 `thread_exit` 和 `process_exit` 必须是不同操作，但汇入统一 teardown infrastructure。
- `capability.md` 需要定义 thread terminate 与 process terminate 的独立 rights。
- `ipc.md` 需要在 process DYING 时终止或取消其 server/caller 状态。
- `services.md` 可以把 process death 作为 service withdrawal 和 supervisor restart 的基础事件。
- `device.md` 需要在 driver process DYING 时启动 claim revocation，而不是等待所有用户引用自然消失。
- `observability.md` 需要记录触发 process exit 的 winning reason。

### 未决问题

- 多个退出原因竞争时的优先级和最终 exit record 选择规则。
- 当前 thread 调用 process_exit 后，是立即不返回，还是先完成有限同步清理再进入 scheduler。
- external terminate 的 graceful 与 forced 两种模式是否都需要。
- 如何保证持锁或处于不可抢占内核区的 thread 最终到达安全退出点。
- process fault 是终止 faulting thread 还是直接触发整个 process DYING；该问题在 fault policy 中单独决定。

## Thread Context 配置与首次提交

状态：`CONFIRMED`

### 决策

`thread_start` 与当前原型的 `task_submit` 保持相似的职责边界：它只验证并提交一个已经构造完成的 INERT thread，不负责加载 image、分配用户 stack 或隐式填写 context。

流程：

```text
thread_create(process)
    -> INERT thread

caller manually configures
    -> user RIP/RSP/RFLAGS
    -> initial argument registers
    -> user FS base
    -> scheduling attributes

thread_start(thread)
    -> final validation
    -> process INERT -> ACTIVE when this is first start
    -> thread INERT -> READY
    -> enqueue scheduler
```

- start 前允许 caller 多次替换完整 initial user context，便于 loader 重定位、stack 调整和失败重试。
- context setter 是 construction-only operation。
- `thread_start` 成功后，普通 context setter 永久失效。
- 运行后修改 registers 必须通过已确认的 debug capability/stop protocol，不复用 construction API。
- `thread_start` 最多成功一次，失败不得部分 enqueue 或激活 process。

final validation 至少包括：

- process/thread lifecycle 允许 start。
- RIP/RSP/FS base 是 canonical lower-half user address。
- RIP 位于 committed、sealed、user RX mapping。
- RSP 位于 committed、user RW+NX mapping，并满足 ABI alignment。
- CS/SS 使用固定允许的 user selectors。
- RFLAGS 危险位被拒绝或规范化，IOPL 必须为 0。
- kernel stack、xstate 和调度 metadata 已就绪。

### 实现不变量

- start 前 thread 不在 ready queue，`running_cpu == CPU_NONE`。
- context update 与 start 竞争时只能有一个最终 context 被提交。
- start commit 后 caller 不能通过 construction right 修改 context。
- 首个 thread start 与 process activation 原子可见。
- start validation 使用可信 mapping/object metadata，不能只检查地址数值。
- start failure 保持 thread INERT，允许修正 context 后重试，除非失败原因已使 object CLOSING。

## Thread TLS 与 FS/GS 约定

状态：`CONFIRMED`

### 决策

- 用户态 TLS 使用 FS base。
- 每个 thread context 保存独立 `user_fs_base`。
- dispatch/return ring 3 前安装当前 thread 的 FS base。
- kernel GS base 用于 per-CPU state，包括 current CPU、current thread 和 scheduler/TSS metadata。
- 用户 GS base 初期不开放为普通 thread context。
- 从 CPL3 进入 kernel 的 entry path 必须确保 GS 指向可信 kernel per-CPU state；`swapgs` 只能根据可靠的 entry origin 规则执行。
- 初期不向用户开放无约束 `WRFSBASE/WRGSBASE`；以后启用 FSGSBASE feature 前需重新审计 entry/swapgs 路径。

### 实现不变量

- user FS base 必须是 canonical user address或明确允许的零值。
- user FS base 不能指向 kernel half。
- kernel GS base 不能被用户 context setter/debugger 的普通 register right 修改。
- context switch 必须在返回用户态前安装目标 FS base。
- kernel entry/exit 的 GS 状态必须能区分 CPL3 entry、CPL0 nested interrupt 和 idle context。

## IRQ 期间的 Thread Ownership

状态：`CONFIRMED`

### 决策

进入 interrupt/exception/syscall 后，当前 thread 在调度意义上仍为 RUNNING，并继续由当前 CPU 拥有。

```text
before IRQ
    thread state = RUNNING
    running_cpu = CPU X
    execution mode = USER

during IRQ
    thread state = RUNNING
    running_cpu = CPU X
    execution mode = IRQ
```

进入 IRQ 可以停止该 thread 的 user-time accounting，并单独记入 IRQ/kernel time，但不能：

- 清除 `running_cpu`。
- 把 thread 标记为 READY。
- 允许其他 CPU dispatch 同一 thread。
- 把 IRQ frame/kernel stack ownership 与 thread 分离。

如果 IRQ 请求抢占：

```text
IRQ sets need_reschedule
    -> return path enters scheduler
    -> scheduler atomically transitions old thread RUNNING -> READY/BLOCKED/DYING
    -> clear old running_cpu
    -> select and own next thread
```

只有 scheduler 完成该状态转换后，原 thread 才不再运行。

### 采用原因

- IRQ 正在使用当前 thread 的 kernel stack、saved context、address space 和 xstate ownership。
- 提前清除 ownership 会允许同一 thread 在另一 CPU 同时恢复。
- execution mode 与 accounting 可以表达“当前不是用户代码”，无需破坏 scheduler state。

### 实现不变量

- current thread 在任何 CPL0 entry path 中保持唯一 CPU owner，直到 scheduler transition。
- nested IRQ 不能产生第二个 owner。
- accounting state 不得被 scheduler 当作 runnable ownership state。
- idle IRQ 使用 `current_thread = NULL`，不能伪造普通 thread owner。

## FPU/XSAVE 与 Kernel SIMD

状态：`CONFIRMED`

### 决策

- kernel 允许在明确受控的代码段使用 SIMD/FPU。
- 普通 kernel translation unit 默认不得让编译器无约束生成 SIMD/FPU 指令。
- 每 thread 保存独立 xstate buffer；Phase 1 使用 eager context-switch save/restore，不采用 lazy `#NM` ownership switching。
- boot 时根据 CPU features 选择全系统统一支持的 xstate mask、buffer size 和 alignment。
- 若首版暂只可靠支持 FXSAVE，可先使用 FXSAVE/FXRSTOR-compatible state，之后迁移 XSAVE family；公开 thread ABI 不暴露内部 buffer layout。
- thread 初始 xstate 使用架构定义的干净状态。
- kernel SIMD 只能通过明确的 `kernel_simd_begin/end` 类内部 API 进入。

kernel SIMD section 初期规则：

- 保存当前 thread/user xstate，使用 kernel-owned clean/per-CPU SIMD state。
- 禁止 migration 和 preemption。
- 禁止 block、yield、sleep 或返回用户态。
- 禁止在 NMI、`#DF`、`#MC` 和普通 IRQ top half 中使用。
- nesting 使用 per-CPU depth；只有最外层 begin/end 执行实际 state switch。
- end 时完整恢复 thread xstate。

不再要求每次普通 interrupt entry 都无条件保存/恢复完整 FPU state。xstate 在实际 thread context switch或显式 kernel SIMD section 时处理，以避免高频 IRQ 固定开销。

## KARCH-006地址空间生命周期同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- 进程执行隔离与地址空间资源回收是不同里程碑。`PROCESS_EXITED`不证明页表、TLB、固定页或设备转换可释放；`PROCESS_REAPED`
  要求地址空间资源已经释放，或无法释放部分已进入有费用所有者的隔离保留终态。
- 地址空间生命周期关闭禁止新调度附接、用户返回、缺页、映射变更和固定页取得，并撤销或结算已准备但未提交的附接。
- 地址空间根复用前，全部处理器必须脱离或可信隔离，正在切换者按最坏情况处理，驻留集合为空且活动/转换事务保护归零；随后完成
  全地址空间收集和页表读者宽限。
- 地址空间拆除由内核持有的有类型结算根分片推进，不依赖退出线程栈或死亡进程继续执行。

### 实现不变量

- 任意时刻 SIMD register ownership 必须明确属于 current thread 或 active kernel SIMD section。
- active kernel SIMD section 中不得 schedule。
- thread 被切出前，其用户 xstate 必须已保存到自己的 buffer。
- 恢复 thread 前必须加载该 thread 的 xstate。
- kernel SIMD API 必须在 unsupported context 中断言或稳定失败。
- 不同 CPU 的 xstate feature/layout 必须满足系统统一 mask；不兼容 CPU 不得启动为可调度 CPU。

### 未决问题

- 首版直接使用 XSAVE/XRSTOR，还是先保留 FXSAVE/FXRSTOR 后迁移。
- kernel SIMD state 使用每 CPU buffer还是只保存/恢复 current thread state。
- 哪些 memcpy/crypto/checksum path 首先允许 SIMD 优化。
- 以后是否允许 preemptible kernel SIMD section。

## KARCH-009对端死亡同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- Endpoint、Call、Session和Publication分别声明绑定owner closing还是`PROCESS_EXITED`；`PROCESS_REAPED`只影响资源回收，不应延迟
  低延迟peer-death结果。
- Caller/Server/Provider进程死亡只关闭明确生命周期关系并加入唯一结算根；不递归撤销已转移且未绑定该进程的独立authority。
- Provider restart创建新Process/Provider/Publication/Session；旧Session和pending Call不透明重定向。Supervisor可在`EXITED`后决定
  restart，但资源重绑仍等待claim/effect/session各自终态。

## KARCH-010调试停止与终态同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- Debug suspend使用逐session token并与target exit/其他暂停原因正交；detach只释放本session token，不能错误恢复仍有暂停原因的Thread。
- 撤销时若overlay移除、转换/指令同步或作用结算无法证明，目标保持安全暂停并通知Supervisor；仅凭timeout不能resume或复活目标。
- Fatal/diagnostic terminal owner不可逆关闭正常调度后，系统不得恢复Thread或用户态；CPU capture/ACK证明先于附加ring导出。

## KARCH-011 Process ABI迁移同步候选

状态：`CONFIRMED; EFFECTIVE`

- 下一`Process`/等待实验接口纪元必须分别编码`PROCESS_EXITED`和`PROCESS_REAPED`及其查询/等待语义；旧检查合并编码只留历史检查点。
- `Process`首线程前消费KARCH-007验证器请求、内核签发的一次性已验证启动授权；软件包责任主体声明有界直接依赖，构建/发布事务解析
  原生ABI、运行时API和服务协议传递闭包并与封印执行映像、软件包摘要、执行配置、发布签发者和目标`Process`共同绑定。权威配额修订冻结
  闭包节点、边、深度、编码字节和解析/验证工作单位的非零上限；使用范围覆盖封印
  配置下静态链接、启动或任一允许动态模块/功能分支可能到达的契约；只有证明不可达且不属于允许动态模块的区域才不登记，不同功能选择形成
  不同清单和启动授权。循环、闭包外模块、未声明契约或任一上限超限都在授权签发前中止并释放预留。每项选择实验身份/纪元/摘要，或稳定身份/签发者/不可变目录版本标签/摘要；
  分派器、运行时和服务端不接受缺省绑定、“最近版本”协商、跨基线复用、稳定到实验回退或旧、新描述符双布局。
- 破坏性换代审计先绑定兼容承诺索引和编号清单修订并封锁新承诺，再关闭旧`Process`/等待准入和旧签发者，停止全部旧纪元`Process`。
  既有等待和生命周期关系按创建纪元推进到终止结果或隔离。KARCH-003业务authority的唯一canonical owner在准入时验证source incarnation、
  目标操作、允许字段和恢复委托，并把query issuance authorization、操作、序列、槽、query capability安装槽和`PENDING`写入同一事务；类型化query issuer只能按该授权
  在不可逆commit前把凭据写入caller-owned事务槽，capability/authority domain唯一owner按业务授权建立prepared branch并安装衰减后的query capability；业务operation canonical owner作为唯一协调/恢复记录owner，最终commit原子消费两者并发布业务准入和稳定query locator/凭据/能力到独立、期限/费用有界的query revoke
  domain；这不是capability derive/reparent，原执行authority/签发者撤销不删除
  已承诺查询路径；无法无扩权
  补装时不接纳换代。凭据、结果和有界防重放摘要转交仅有提交/保管/按凭据披露权的故障域外纪元中立责任主体后，才发布新纪元；
  `PENDING`必须占用预留槽并在换代前终止或隔离，不能透明升级句柄或永久保存逐操作墓碑。
- 本迁移只更新实验主线，不建立稳定分叉。未来稳定分叉从某个精确实验修订建立新身份，实验区域继续演进。
