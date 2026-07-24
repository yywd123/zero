# 总体架构原则

本文记录 Zero 跨专题适用的总体架构决策。只有经过确认的内容才作为后续实现约定。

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
