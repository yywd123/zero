# Ring 3 Entry、Exception 与 Syscall ABI

本文记录 Zero 从 ring 3 进入 ring 0、返回用户态、处理用户异常和定义 syscall ABI 时必须遵守的约定。

## 用户同步异常的默认处理策略

状态：`CONFIRMED`

### 决定范围

本决策确定用户态同步异常的分类依据和最终未处理异常的默认故障边界，不决定：

- 用户态 pager 或 exception handler 的具体协议。
- demand paging、copy-on-write 和 file-backed fault 的实现。
- fault record 的精确 ABI。
- core dump、debugger attach 或 restart policy。
- process exit reason 的整数编码。

### 决策

用户态同步异常按“是否可被合法处理”分类，而不是仅按 CPU exception vector 判断严重程度。

处理顺序：

```text
user synchronous exception
    -> validate exception origin and saved user context
    -> attempt kernel-defined recovery when applicable
    -> optionally deliver to a future authorized pager/exception handler
    -> if handled, resume the same thread
    -> if still unhandled, terminate the entire process
```

page fault 的规则：

- 合法的可恢复 page fault 可以由内核内存机制处理，之后恢复原 thread。
- 未来引入 pager、copy-on-write 或 lazy mapping 后，相应 fault 可以进入受控处理协议。
- 无映射、权限冲突、NX violation、非法用户地址或处理失败的 page fault 属于最终未处理 fault。
- 最终未处理的用户 page fault 默认终止整个 process，而不是只终止 faulting thread。

其他同步用户异常的规则：

- 未处理的 invalid opcode `#UD` 默认终止整个 process。
- 未处理的 general protection fault `#GP` 默认终止整个 process。
- divide error、alignment check、stack fault 以及其他无法恢复的同步用户异常遵循相同原则。
- breakpoint/debug exception 是否交给 debugger 或用户 exception handler，以后单独决定；未被处理时也不能进入 kernel panic。

Phase 1 不提供“未处理 page fault 只杀当前 thread”的默认行为。

### 采用原因

- 同一 process 内的 thread 共享 address space、用户锁、堆和运行时状态。
- faulting thread 可能在异常前持有用户态 mutex、修改共享结构或进行半完成事务。
- 仅杀 faulting thread 可能让其他 thread 永久死锁，或继续使用已经不满足不变量的共享状态。
- `#PF`、`#UD` 和 `#GP` 都可能由坏输入、程序 bug 或故意终止触发，vector 本身不能可靠表示影响范围。
- “可恢复则恢复，最终未处理则结束 process”提供统一且可扩展的 Phase 1 语义。
- process death 可以统一触发 capability、IPC、service 和 device resource teardown。

### 不采用的方案

不采用“未处理 `#PF` 只终止 thread，但 `#UD/#GP` 终止 process”的固定 vector 分类。

主要原因：

- 非法 page fault 可能已经破坏 process 内共享状态，其后果不一定比 `#UD` 更局部。
- `#UD` 可能只表示当前 thread 执行了不支持的指令，未必天然比空指针访问更严重。
- 按 vector 固定 fault boundary 会妨碍以后为 page fault、debug trap 或其他异常增加恢复处理。
- thread-only termination 需要用户 runtime 对 robust lock、thread cleanup 和 shared-state recovery 提供更强保证，Phase 1 尚不具备这些机制。

也不采用任何用户异常直接触发 kernel panic 的方案。

用户 process 的错误属于正常隔离边界内故障，不能停止其他 process 或 CPU。

### 实现不变量

- exception entry 必须可靠判断异常来自 CPL3 还是 CPL0。
- CPL3 fault 不得直接进入 kernel panic，除非内核在处理该 fault 时自身发生不可恢复错误。
- CPL0 fault 默认属于 kernel bug，不能伪装成用户 process fault。
- fault handler 在读取用户 RIP、RSP、error code 和 fault address 前必须使用可信的保存 frame。
- 恢复用户 thread 前必须确认 fault 已被唯一处理，且返回 context 和 mapping 满足用户态安全检查。
- 最终未处理 fault 必须原子选择 process exit reason，并使 process 进入 DYING。
- faulting thread 在 process DYING 后不得返回 ring 3。
- 同一 fault 不能同时触发 thread-only exit 和 process-wide exit 两条独立 teardown 路径。
- process exit 必须遵守 `execution.md` 中全部 thread 停止后才能进入 DEAD 的约定。
- fault 日志中的地址、PID/TID 和 debug ID 只用于诊断，不能作为授权凭据。

### Phase 1 最小行为

Phase 1 至少实现：

```text
user #PF, recoverable by current kernel mapping mechanism
    -> handle
    -> resume user thread

user #PF, unhandled
user #UD
user #GP
other unhandled user synchronous exception
    -> record fault
    -> process ACTIVE -> DYING
    -> stop all process threads
    -> process DEAD

kernel #PF/#UD/#GP
    -> kernel panic with diagnostic state
```

Phase 1 可以暂不实现用户 pager 和用户 exception handler，但异常分类和 fault record 应避免阻碍后续扩展。

### 专题影响

- `execution.md` 的 process teardown 必须接受 fault 作为 process DYING 的触发原因。
- `memory.md` 需要定义哪些 page fault 可由当前 mapping mechanism 合法恢复。
- `services.md` 的 supervisor 可以根据 process fault record 决定是否重启服务。
- `device.md` 中 driver process fault 必须触发设备 claim 撤销和硬件 quiesce/reset。
- `observability.md` 需要记录 vector、error code、fault address、user RIP、thread identity 和最终 fault disposition。
- `phases.md` 的 Phase 1 验收必须证明一个用户 process fault 不影响其他 process 和 CPU。

### 未决问题

- 用户 pager 和 exception handler 是 process-wide 还是 thread-specific capability。
- debugger 是否可以截获 fault 并选择 resume、single-step 或 terminate。
- breakpoint `#BP` 和 debug `#DB` 的默认投递规则。
- arithmetic exception 是否允许用户 runtime 注册语言级 handler。
- fault record 的大小、版本和 capability attachment。
- process fault 与并发 process_exit/external terminate 的最终 reason 选择优先级。
- 是否以及何时支持 robust thread-only recovery 模式。

## 每 Thread Kernel Entry Stack

状态：`CONFIRMED`

### 决定范围

本决策确定普通用户 thread 进入 ring 0 时使用的内核栈所有权、TSS `rsp0` 更新规则和栈迁移语义，不决定：

- kernel stack 的最终大小和 page order。
- guard page 的具体虚拟地址布局。
- `SYSCALL/SYSRET` 入口如何完成首次切栈。
- 哪些 exception 使用 IST。
- double fault、NMI、machine check 的紧急栈数量和大小。
- 内核是否允许在任意 syscall 路径中抢占或阻塞。

### 决策

- 每个普通 thread 独占一套 kernel entry stack。
- kernel stack 是 thread architectural/runtime context 的一部分，不属于某个固定 CPU。
- thread 被 dispatch 到 CPU 时，scheduler 必须在允许该 thread 返回 ring 3 前设置：

```text
cpu->tss.rsp0 = thread->kernel_stack_top
```

- 从 CPL3 通过使用 privilege stack switching 的 exception 或 IRQ gate 进入 ring 0 时，CPU 使用当前 thread 的 `TSS.rsp0`。
- thread 在 ring 0 内阻塞、被抢占或主动 yield 时，其内核栈内容和保存的 kernel stack pointer 随 thread context 保留。
- thread 之后可以在另一个 CPU 上恢复；新 CPU 必须先更新自己的 TSS `rsp0`，再恢复或返回该 thread。
- 同一 thread 的 kernel stack 同时只能被 owning CPU 使用。
- per-CPU idle context 使用独立的 per-CPU idle stack，不借用任意 user thread 的 kernel stack。
- NMI、double fault、machine check 等需要保证即使普通 kernel stack 已损坏仍能进入的异常，使用独立 per-CPU emergency/IST stack；具体分配在后续议题确定。

目标关系：

```text
thread A
    user context
    kernel stack A
    saved kernel stack pointer

CPU 0 dispatches thread A
    TSS.rsp0 = top(kernel stack A)

thread A enters ring 0
    uses kernel stack A

thread A blocks in ring 0
    kernel stack A remains owned by thread A

CPU 2 resumes thread A
    CPU 2 TSS.rsp0 = top(kernel stack A)
    restore saved kernel stack pointer
```

### 采用原因

- syscall 或 fault 可以在内核中阻塞，而不需要把整个调用链复制出 per-CPU shared stack。
- ring0 context switch 可以直接保存 stack pointer，延续当前 interrupt-frame based switching 思路。
- thread 迁移时其完整内核调用状态自然随 thread 迁移。
- 不同 thread 的内核栈相互隔离，栈越界更容易通过 guard page 检测。
- TSS `rsp0` 明确指向当前 thread，符合 CPL3 exception/IRQ 的硬件切栈机制。
- idle 不借用 thread stack，避免 CPU 无 current thread 时形成虚假所有权。

### 不采用的方案

不采用所有 thread 共用 per-CPU 普通 kernel stack 的模型。

主要原因：

- thread 在内核中阻塞后，per-CPU stack 不能继续被其他 thread 安全复用，除非复制完整内核 context。
- thread 跨 CPU 恢复需要复杂的 stack relocation 或 continuation 转换。
- 嵌套 interrupt、抢占和 fault recovery 更难保持清晰所有权。
- 当前系统需要支持可阻塞 syscall 和 scheduler entry，每 thread stack 更直接。

Phase 1 也不采用“所有入口先进入通用 per-CPU stack，再切到 thread stack”的两级普通入口模型。

主要原因：

- 会增加汇编入口状态和栈间 frame 转移。
- TSS `rsp0` 已能为 CPL3 exception/IRQ 直接选择当前 thread stack。
- 对 NMI/double fault 的特殊可靠性需求应使用 IST，而不是让全部普通入口承担两级栈复杂度。

### 实现不变量

- 可返回 ring 3 的 current thread 必须拥有有效且已映射的 kernel stack。
- `TSS.rsp0` 必须在 thread 成为当前 CPU 的可返回用户 context 前更新。
- CPU 切换到 idle 时，不得继续把 thread kernel stack 当作当前执行栈使用。
- thread 的 `running_cpu` 与 kernel stack 使用者必须一致。
- 非 owning CPU 不得读取或修改 thread 当前活动的 kernel stack frame，调试接口必须先安全停止 thread。
- thread 在 ring 0 被切出后，其 kernel stack 在恢复或最终退出前不得释放或复用。
- thread 进入 DEAD 前，必须确认没有 CPU 使用其 kernel stack。
- kernel stack 必须 supervisor-only、不可执行，并至少有一侧 guard page。
- 用户地址空间不能映射或直接访问 kernel stack。
- stack pointer 保存和恢复必须保持 ABI 所需对齐，并兼容 exception frame 与 FPU/XSAVE context 管理。
- 从 CPL0 发生普通 nested IRQ 时不会由 TSS 自动切换栈，必须保证当前 thread/idle kernel stack 能容纳受支持的嵌套深度。

### 专题影响

- `execution.md` 的 thread 内部结构需要保存 kernel stack mapping、top 和当前 kernel stack pointer。
- `memory.md` 需要提供 supervisor-only stack mapping、guard page 和安全回收规则。
- `phases.md` 的 Phase 1 必须先实现 per-thread kernel stack 和 dispatch-time `TSS.rsp0` 更新，再允许 ring 3 interrupt/fault。
- `observability.md` 的 panic dump 应显示 kernel stack range、saved stack pointer 和 owning CPU。
- `testing.md` 需要覆盖 thread 在 syscall 中阻塞后跨 CPU 恢复，以及 guard page overflow fault。

### 未决问题

- kernel stack 使用固定大小还是按需增长；Phase 1 建议固定大小，但尚未确认。
- kernel stack 的默认大小和 guard page 数量。
- syscall entry 使用 `SYSCALL` 时的 per-CPU scratch stack/寄存器保存方案。
- 是否允许 thread 在任意内核路径迁移，还是仅在明确的 schedule point 迁移。
- nested IRQ 最大深度和是否为普通 IRQ 使用独立 IRQ stack。
- kernel stack overflow 的检测与 panic record。
- thread exit 时当前 CPU 如何切换到 safe stack 后再回收退出 thread 的 kernel stack。

## Per-CPU IST Emergency Stacks

状态：`CONFIRMED`

### 决定范围

本决策确定 Phase 1 起必须使用 IST 的 exception 类别、IST stack 的 per-CPU 所有权和 handler 限制，不决定：

- IST stack 的最终大小。
- guard page 的具体布局。
- 普通 maskable IRQ 是否以后切换到独立 IRQ stack。
- NMI watchdog、machine-check recovery 和 crash dump 的完整策略。
- CET shadow stack 等后续硬件特性。

### 决策

每个 CPU 为以下三类事件分别提供独立 IST stack：

```text
double fault   #DF
non-maskable interrupt   NMI
machine check   #MC
```

约定：

- `#DF`、NMI 和 `#MC` 分别使用不同的 TSS IST slot。
- 三类事件的 stack 不互相复用。
- IST stack 是 per-CPU 资源，不属于当前 thread、process 或 address space。
- CPU 初始化完成并可能接收相应事件前，必须先安装有效 TSS 和全部必需 IST pointers。
- 普通 `#PF/#GP/#UD`、其他同步异常和 maskable IRQ 暂不使用 IST，继续使用当前 thread kernel stack 或 per-CPU idle stack。
- IST handler 不得执行会普通阻塞、sleep 或切换到其他 thread 的路径。
- IST handler 只能执行有界、可审计的紧急处理，并明确选择返回、停止当前 CPU 或进入 panic/crash path。
- `#DF` 默认视为不可恢复 kernel integrity failure，进入 panic/crash path。
- kernel-mode `#MC` 默认进入 panic/crash path；以后只在有明确硬件恢复语义时增加可恢复分支。
- NMI 可以在完成有界处理后返回，但其代码必须满足 NMI-safe 约束。

目标 TSS 关系：

```text
TSS.rsp0   -> current thread kernel stack top
TSS.ist1   -> per-CPU double-fault stack top
TSS.ist2   -> per-CPU NMI stack top
TSS.ist3   -> per-CPU machine-check stack top
```

具体 IST slot 编号可以在实现时调整，但同一架构 ABI 内必须集中定义，不能由各 handler 自行选择。

### 采用原因

- `#DF` 常由当前 stack、TSS 或 exception delivery 已损坏引起，不能继续依赖普通 thread stack。
- NMI 可以在 interrupts disabled 或内核关键路径任意位置到达，需要与当前栈剩余空间解耦。
- machine check 可能发生在普通执行状态不可靠时，需要独立诊断入口。
- 三类事件互不共享 stack，避免 NMI 嵌套 machine check 或紧急 handler 再 fault 时立即覆盖同一栈帧。
- 普通异常继续使用 thread stack，保持 Phase 1 entry 路径简单，并保留 thread-local fault context。

### 不采用的方案

不采用 `#DF`、NMI 和 `#MC` 共用一个 emergency stack 的方案。

主要原因：

- NMI 可以嵌套或在其他紧急 handler 期间到达。
- 共用 stack 会让不同紧急上下文相互覆盖，降低 panic record 可信度。
- 每 CPU 多分配少量固定 stack memory 的成本低于紧急路径损坏的风险。

不采用只有 `#DF` 使用 IST 的方案。

主要原因：

- NMI 和 machine check 同样不能假设当前 thread stack 完整且有足够空间。
- 这两类事件对诊断可靠性要求高，不应依赖普通执行路径。

Phase 1 暂不为所有普通 IRQ 使用 IST。

主要原因：

- 普通 IRQ 使用独立 IRQ stack 是否值得，需要结合抢占模型和嵌套深度评估。
- 将所有 IRQ 立即迁移到 IST 会增加 context switch 与 blocked syscall stack 的交互复杂度。
- 普通 IRQ 栈容量问题可以先通过禁用同级嵌套、有界 handler 和 kernel stack sizing 控制。

### 实现不变量

- 每个 online CPU 必须拥有自己独立的 `#DF`、NMI 和 `#MC` stacks。
- 任一 CPU 不得使用其他 CPU 的 IST stack。
- 三类 IST stack 的 mapped ranges 不得重叠。
- IST stack 必须 supervisor-only、不可执行，并配置 guard page。
- IST pointer 必须指向有效 stack top，不能为零、用户地址或已释放内存。
- CPU 发布 online/started 状态前必须完成 TSS load 和 IST 初始化。
- IST handler 不得调用可能 block、wait、获取普通可睡眠锁或触发 scheduler switch 的接口。
- NMI handler 使用的日志和状态采集路径必须 NMI-safe，不能依赖普通 spinlock 一定可获取。
- `#DF` handler 不能尝试返回到已不可信的原执行路径。
- IST stack 在对应 CPU offline 且确认不会再接收事件前不得释放。
- panic dump 必须区分原始 interrupted context 和当前 IST handler context。

### 专题影响

- `execution.md` 的 per-CPU 状态需要记录 idle stack 和三类 IST stack。
- `memory.md` 需要定义 per-CPU supervisor stack mappings 与 guard pages。
- `observability.md` 需要提供不依赖普通 logging lock 的最小 NMI/panic 输出路径。
- `testing.md` 需要验证每 CPU TSS IST pointers、人工触发 `#DF` 测试路径和 stack guard 行为。
- `phases.md` 必须在启用用户态和外部中断前完成每 CPU TSS/IST 初始化。

### 未决问题

- 三类 IST stack 的默认大小和 guard page 数量。
- 是否允许 nested NMI，以及如何检测和限制 nested depth。
- machine-check handler 可以安全读取哪些硬件状态。
- panic 时其他 CPU 的 stop protocol 是否通过 NMI 实现。
- 是否为 debug exception、stack overflow 或 virtualization exception 增加额外 IST。
- 普通 maskable IRQ 是否在以后使用专用 per-CPU IRQ stack。

## Syscall Entry 的分阶段实现

状态：`CONFIRMED`

### 决定范围

本决策确定 Phase 1 使用的 syscall 进入机制，以及未来 `SYSCALL/SYSRET` fast path 与基础 ABI 的关系，不决定：

- syscall vector 的具体编号。
- syscall number 和参数寄存器分配。
- 返回值和 error encoding。
- 哪些 syscall 进入最小集合。
- `SYSCALL` fast path 的 per-CPU scratch stack 实现。
- 最终是否对某些返回条件使用 `IRETQ` 代替 `SYSRETQ`。

### 决策

Phase 1 先使用专用 DPL3 interrupt gate 作为 syscall 入口：

- IDT 中保留一个仅用于 syscall 的 vector。
- 该 gate 允许 CPL3 软件触发，并进入 ring 0。
- CPU 通过当前 CPU 的 TSS `rsp0` 自动切换到 current thread 的 kernel entry stack。
- syscall entry 保存统一 user context，验证来源和参数，然后调用与 entry mechanism 无关的内核 syscall dispatcher。
- syscall return 初期使用经过验证的 `IRETQ` 路径返回 ring 3。
- 普通硬件 IRQ、exception 和 syscall 虽可共享部分 frame/return helper，但必须能可靠区分 entry reason。

后续可以增加 `SYSCALL/SYSRET` fast path：

- `SYSCALL` 只是一种更快的 entry transport，不定义第二套 syscall 语义。
- interrupt-gate path 和 `SYSCALL` path 必须进入同一个 syscall dispatcher。
- syscall number、参数、capability validation、返回值和错误语义在两条路径中保持一致。
- fast path 只有在 per-CPU current-thread state、用户 RSP 保存、canonical address validation 和安全返回路径全部稳定后才启用。
- 对不满足安全 `SYSRETQ` 条件的 context，fast path 必须能够回退到 `IRETQ`。

目标分层：

```text
Phase 1:
    ring3 software interrupt
        -> DPL3 interrupt gate
        -> TSS.rsp0 thread kernel stack
        -> common syscall dispatcher
        -> validated IRETQ

Later:
    ring3 SYSCALL
        -> safe per-CPU/thread stack switch
        -> common syscall dispatcher
        -> SYSRETQ or IRETQ fallback
```

### 采用原因

- interrupt gate 由硬件完成 CPL3 到 `TSS.rsp0` 的可靠切栈，直接使用已确认的 per-thread kernel stack 模型。
- exception/interrupt entry frame 和 `IRETQ` return 可以先建立一条正确、可调试的统一路径。
- 不需要在最初 ring3 bring-up 同时解决 `SYSCALL` 不自动切栈、用户 RSP 暂存和 `SYSRETQ` corner cases。
- syscall ABI 可以独立于优化入口先稳定下来。
- 后续增加 fast path 不要求修改用户可见 syscall 语义或内核 mechanism implementation。

### 不采用的方案

Phase 1 不直接以 `SYSCALL/SYSRET` 作为唯一入口。

主要原因：

- x86_64 `SYSCALL` 不使用 TSS `rsp0` 自动切换 stack。
- entry 必须在仍持有用户 RSP 的早期指令中安全找到 per-CPU/current-thread kernel stack。
- `RCX/R11` 特殊语义、canonical RIP 检查和 `SYSRETQ` fault behavior 增加首版调试难度。
- 当前优先目标是建立正确的 process/thread/fault isolation，而不是 syscall 微基准性能。

也不决定长期只保留 interrupt-gate syscall。

主要原因：

- `SYSCALL` 是 x86_64 的标准快速系统调用机制。
- 在 entry/return 和 per-CPU 状态稳定后，fast path 可以降低常用内核 mechanism 调用开销。
- 保留共同 dispatcher 可以在不分叉语义的前提下增加优化。

### 实现不变量

- syscall gate 必须是专用 vector，不能与可由硬件任意投递的 IRQ vector 冲突。
- gate DPL 必须允许 CPL3 调用，但其他 exception/IRQ gate 不得因此错误开放给用户态。
- syscall entry 必须验证 saved CS/CPL 确实来自用户态。
- entry 后必须在可信 kernel stack 上保存完整且可验证的用户返回 context。
- syscall dispatcher 不能依赖调用来自 interrupt gate 还是未来 `SYSCALL` path。
- entry mechanism、CPU execution mode、process syscall ABI identity 和 interception policy 必须保持
  正交；software interrupt 或 `SYSCALL` 只说明 transport，不能单独决定使用 Zero、Linux 或模拟
  ABI。
- 用户传入 syscall number、handle、pointer 和 length 在使用前都必须验证。
- 返回 ring 3 前必须验证 RIP、RSP、selectors、RFLAGS 和 canonical/user range。
- 初期 `IRETQ` 路径不得直接信任用户可控 frame 字段。
- syscall 在内核中阻塞时，thread 保持 RUNNING ownership，直到 scheduler 原子完成 RUNNING -> BLOCKED。
- fast path 上线后，同一个 syscall 在两条入口路径必须产生相同可观察结果。
- `SYSCALL` path 出现不安全返回条件时必须回退到可信 `IRETQ`，不能冒险执行 `SYSRETQ`。

### 专题影响

- `execution.md` 的 thread context 需要支持统一 user frame，而不是绑定某一种 entry instruction。
- `capability.md`、`memory.md` 和 `ipc.md` 的 syscall dispatcher 接口必须与 entry assembly 分离。
- `testing.md` 应先覆盖 interrupt-gate ABI 的非法 selector、bad pointer、nested IRQ 和 blocked syscall，再测试 fast path 等价性。
- `phases.md` 的 Phase 1 只要求 interrupt-gate syscall；`SYSCALL/SYSRET` 作为后续优化阶段。
- `observability.md` 应记录 syscall number、entry mechanism 和拒绝原因，但不能泄漏敏感参数。

### 未决问题

- syscall interrupt vector 编号及其与 IRQ vector allocator 的保留范围。
- syscall entry 是否保存全部 GPR，或由 ABI 区分 caller-saved registers。
- initial `IRETQ` return frame 的 canonical/user-range validation helper。
- `SYSCALL` fast path 的 GS/per-CPU scratch state 和用户 RSP 保存方案。
- `SYSRETQ` 允许使用的条件和强制 `IRETQ` fallback 列表。
- 是否长期保留 interrupt-gate path 作为兼容、测试和 fallback 入口。

### Syscall Interception 扩展边界

未来授权的 syscall interception 使用 kernel-owned、versioned architectural frame snapshot，不把
内核栈上的原始 `intr_regs_frame` 布局暴露为用户 ABI。snapshot 可以保存完整用户可见 GPR、RIP、
RSP 和 RFLAGS，但 reply 只能按 session rights、处理阶段和显式 write mask 回写，随后仍经过本文件
定义的集中 user-return validation。

Zero 继续只支持 64 位内核和 64 位用户执行环境。多 ABI 支持不等于加入 x86 compatibility mode：
64 位 runtime/interceptor 可以模拟 i386 syscall calling convention 和 ILP32 data model，但这不提供
ELF32 execution、`SYSENTER`、32 位 `int 0x80` 硬件入口或 32 位 signal/return frame。完整设计和
低 4 GiB guest pointer 规则见 `syscall-interception.md`。

## Syscall Register 与 Error ABI

状态：`CONFIRMED`

### 决定范围

本决策确定 x86_64 syscall number、最多六个直接参数和返回值使用的寄存器，以及基础错误表示，不决定：

- syscall number 的具体分配表。
- 各 syscall 的参数类型和语义。
- 哪些 syscall 使用用户 buffer 或 descriptor。
- libc/runtime 如何把返回值转换为 POSIX `errno`。
- capability handle 的位布局。

### 决策

x86_64 syscall register ABI 为：

```text
RAX    syscall number
RDI    argument 0
RSI    argument 1
RDX    argument 2
R10    argument 3
R8     argument 4
R9     argument 5

RAX    return value
```

返回约定：

- `RAX >= 0` 表示成功结果或零。
- `RAX < 0` 表示负 errno 风格错误码，例如 `-EINVAL`、`-EPERM`、`-EFAULT`。
- 不使用额外 carry flag 或单独 error register 表示 syscall 失败。
- 返回 capability handle 时，handle 的有效编码必须位于非负返回范围，或通过显式 output buffer/descriptor 返回；具体 handle 布局在 capability 专题确定。

Phase 1 的 DPL3 interrupt-gate syscall 入口也使用该寄存器布局。未来切换或增加 `SYSCALL` fast path 时，不改变用户可见 ABI。

系统调用编号位于单一32位命名空间，版本不编码进编号。编号分两段：低端段`0x00000000..0x7effffff`当前不分配给任何系统调用，
调用其中的任何编号都由dispatcher的unknown-syscall路径返回`-ENOSYS`；已实现的原生扩展一律使用按职责划分的`0x7f...` experimental bands。
低端不再保留历史分配或占位规则：编号不复用的正当性只来自真实引用渠道（已发布二进制、持久数据、第三方消费者），这些前提在当前阶段都不成立。
`include/zero/abi.h`因而不再拥有任何系统调用编号。

Experimental编号使用固定编码：

```text
number = 0x7f000000 | (area_id << 8) | operation_id

31              24 23              16 15               8 7                0
+-----------------+------------------+------------------+------------------+
|       0x7f      |       0x00       |     area_id      |   operation_id   |
+-----------------+------------------+------------------+------------------+
```

- `area_id`和`operation_id`都是8-bit；每个area独占256个编号，不得借用相邻area的空槽。
- 公共band是`area_id 0x01..0x7f`：所有Zero原生架构对同一编号必须表示同一操作和语义；公共操作不得放进架构私有band。
- 架构私有band是`area_id 0x80..0xff`（共128个area、32768个编号）：它是每个架构的本地命名空间，每个架构的syscall表独立定义自己的area/操作，不要求跨架构的area_id或编号唯一。当前架构未定义的编号走unknown-syscall路径返回`-ENOSYS`。x86_64当前只用`0x80`（`0x7f008000..0x7f0080ff`）；需要更多操作时可继续使用`0x81..0xff`，不受其他架构占用影响。
- `operation_id`只标识area内操作，不编码ABI epoch、descriptor version、object type或rights。
- ABI epoch放在area header和descriptor中。同一编号若改变不兼容语义，必须经过显式ABI重置审查；不得仅提高
  descriptor epoch后让旧调用被静默解释成另一项操作。
- 新area必须先在本表登记唯一`area_id`，再同步迁移公共header、dispatcher、runtime wrapper和ABI行为测试。
- 编号唯一性、历史占位和复用仍必须经过review，但不自动要求由常驻Repository checker实现。
- 当前内核和全部用户程序作为同一artifact同步构建，尚无外置动态用户程序，因此experimental area内编号可在显式
  ABI reset中复用。复用必须同步迁移仓库内header、runtime、guest和测试，不能作为无记录的局部改动。

当前area分配：

| `area_id` | Band | Area | 当前已分配operation |
|---:|---|---|---|
| `0x01` | `0x7f000100..0x7f0001ff` | Device | `0x00..0x18`（0x06/0x10 已退役；0x11/0x12 PIO 已迁至 x86_64 `0x80`） |
| `0x02` | `0x7f000200..0x7f0002ff` | Construction | `0x00..0x0a` |
| `0x03` | `0x7f000300..0x7f0003ff` | Wait/Waitset | `0x00..0x08` |
| `0x04` | `0x7f000400..0x7f0004ff` | Memory Slice | `0x00` |
| `0x05` | `0x7f000500..0x7f0005ff` | Endpoint | `0x00..0x04` |
| `0x06` | `0x7f000600..0x7f0006ff` | Call/Completion | `0x00..0x04` |
| `0x07` | `0x7f000700..0x7f0007ff` | Capability | `0x00..0x04` |
| `0x08` | `0x7f000800..0x7f0008ff` | Memory Object | `0x00..0x04` |
| `0x09` | `0x7f000900..0x7f0009ff` | Execution | `0x00..0x02` |
| `0x0a` | `0x7f000a00..0x7f000aff` | Clock | `0x00` |
| `0x0b` | `0x7f000b00..0x7f000bff` | Debug | `0x00` |
| `0x0c` | `0x7f000c00..0x7f000cff` | Firmware Window | `0x00..0x02` |
| `0x0d` | `0x7f000d00..0x7f000dff` | PCI Window | `0x00..0x03` |
| `0x0e` | `0x7f000e00..0x7f000eff` | Resource Grant | `0x00..0x06` |
| `0x0f` | `0x7f000f00..0x7f000fff` | Device Lease | `0x00..0x05` |
| `0x80` | `0x7f008000..0x7f0080ff` | x86_64 local: PIO | `0x00` PIO read, `0x01` PIO write |
| `0x81..0xff` | — | x86_64 local | 空闲，留给后续 x86_64 操作族 |

`x86_64` 的 `PIO_READ`/`PIO_WRITE` 原先在 Device 区 `0x11`/`0x12`，现已迁到架构私有区
`0x80` 的 `0x00`/`0x01`（`include/zero/experimental/x86_64.h`）；旧槽不再由 dispatcher 处理。
后续其他架构的私有 area 各自维护本地表，不需要跨架构登记或避让；同一 `area_id`/`operation_id` 在不同架构的私有band中可以是不同操作。公共band和私有band都不得跨区借用槽位。

架构私有区在单个架构内按操作族分配：一个操作族占一个 `area_id`（超过256个操作时可连续占多个area），新族从下一个未使用的 `area_id` 开始；`0x80` 只属于 x86_64 的 PIO 族，其余 `0x81..0xff` 仍空闲。这样两个 PIO 编号不会挡住后续已成组的 syscall。

`0x0c`（Firmware Window）和 `0x0d`（PCI Window）本来就带独立descriptor并已实现，
此前漏登记；`0x0e` 是 Resource Grant 的正式区域。

`resource grant` 的五个编号曾短暂落在 `0x01` 的 `0x20..0x24`（违反area独占规则），现已迁到
自己的 `0x0e` 段：`DESCRIBE 0x0e00`、`CREATE 0x0e01`、`RELEASE 0x0e02`、`ROOT_OPEN 0x0e03`、
`INSTALL 0x0e04`；MMIO 映射补 `MMIO_MAP 0x0e05`、`MMIO_UNMAP 0x0e06`。迁移时同步了公共header、dispatcher、ones侧消费者与ABI行为测试；
`0x01` 段的 `0x19..0x3f` 仍空闲，未被占用。

`0x07..0x0b`这五个区域承载从低端段迁入的已实现编号：Capability（`cap_close`/`cap_duplicate`/`cap_revoke`/`cap_derive`/`cap_move`）、
Memory Object（`memory_create`/`memory_map`/`memory_unmap`/`memory_protect`/`memory_seal`）、Execution（`thread_yield`/`thread_exit`/`process_exit`）、
Clock（`clock_monotonic`）和Debug（`debug_write`）。它们的owner头文件与宏名保持各自职责的命名，不引入额外的聚合前缀。
这些操作都不带descriptor，没有版本字段需要协商，因此不定义ABI epoch。Debug区域的唯一入口（`debug_write`）**尚未**在`doc/status/current_todo.md`登记删除条目：
此前这里的说法与待办清单不一致，现已改为实际情况。它目前靠
`process->bootstrap_debug_write_authorized` 这个不可撤、不可审计的 bool 放行；
要么在待办里登记"删除该入口"，要么把它改成可撤销的能力，二选一，不得悬空。

`SUPERSEDED`（2026-12-13）：按第一支关闭。`doc/status/current_todo.md` 的 `DEV-011` 登记并完成删除，`process->bootstrap_debug_write_authorized` 随之消失，area `0x0b` 整段回收。替代：`doc/status/current_todo.md`。

当前artifact模型不会把旧用户程序与新内核组合：测试guest、production init和service image都随kernel一起构建。因此
历史experimental编号不需要生产dispatcher维护显式tombstone。未来一旦支持外置程序或独立升级，编号误复用会使旧调用
被新kernel解释成不同操作，可能形成silent semantic aliasing；届时必须冻结已分发编号，并为版本不匹配保留fail-closed
行为。

选择 `R10` 而不是 `RCX` 传递第四个参数，是为了兼容 x86_64 `SYSCALL` 会把用户 RIP 写入 `RCX` 的硬件语义。

syscall ABI 是独立的 kernel entry ABI，不等同于用户态 C 函数调用 ABI。用户 runtime stub 负责在普通函数调用约定和 syscall register ABI 之间搬运寄存器。

### 预留族与消费者归属

`ones` 是唯一有真实驱动的仓库。按宏名统计，下列族在 `ones` 里零命中——但"零命中"
不等于"该删"，必须先归类。**注意口径**：这里的计数是宏名命中，通过 runtime wrapper
调用的族会漏计（Firmware Window 就是这种），所以逐条确认过才填表。

| 族 | 编号 | 归类 | 消费者与验收 gate |
|---|---|---|---|
| View revalidate / Receipt open / Receipt forget / Control state read / Bundle describe | `0x01` `0x03` `0x06` `0x09` `0x0e` `0x10` | **随 claim 退役** | 不补消费者。随 G4 删除 claim/catalog/PUBLISH 一起移除，编号回收 |
| IRQ mask | `0x01` `0x17` | 现有消费者将改写 | `ones/drivers/ps2` 的驱动在 A2-c 接线后通过 grant 句柄调用 |
| Wait token create / cancel、futex wait / wake、waitset create / add / delete / wait | `0x03` `0x00..0x08` | 有 gate | 事件循环与调度等待：dispatcher 切片需要 waitset；futex 供用户态同步库。gate = dispatcher 或用户态线程库落地 |
| Memory slice create | `0x04` `0x00` | 有 gate | 设备窗口直通（framebuffer/队列）或大块共享内存；gate = 第一个"直写窗口"消费者出现 |
| Call submit / receive / reply / completion read / cancel | `0x06` `0x00..0x04` | 有 gate | 跨进程请求-回复框架（registry/supervisor 的服务端）。gate = 第一个跨进程服务上线；此前它只是 ABI 形状 |
| Cap duplicate / revoke / move | `0x07` `0x01` `0x02` `0x04` | 有 gate | init/registry 的授权管理；gate = 出现跨进程撤销需求（grant RELEASE 落地后才会出现） |
| Thread yield | `0x09` `0x00` | 有 gate | 用户态调度礼节；gate = 第一个长跑用户态循环（dispatcher） |
| Firmware window describe / map / unmap | `0x0c` `0x00..0x02` | **实为在用（wrapper 漏计）** | `ones/runtime/src/uacpi_osl.c` 通过 wrapper 调用；不出现在宏名统计里 |
| PCI window open / describe / map / unmap | `0x0d` `0x00..0x03` | 有 gate | PCI 设备驱动；当前只有 `ones/tests/pci_window_probe` 探针，不进入生产链。gate = 第一个 PCI 驱动 |
| Quota domain create | `0x02` `0x09` | 有 gate | init 给服务分域；gate = 服务隔离需求（当前所有进程共享根域） |

三类只有三种处理：**随退役删除**、**写明 gate 与消费者**、**降低到"无 gate"则删**。
不允许停留在"没有消费者也没有归属"的状态——那与死接口在设计上等价。

### 参数设计原则

最多六个寄存器参数不表示应该设计复杂的多标量 syscall。公共 syscall 优先接受：

- scalar value。
- capability handle。
- flags 和 enum。
- 用户地址与显式 byte length 对。
- 固定版本的单层 descriptor。

避免直接接受：

- compiler-dependent C struct layout。
- 嵌套用户指针图。
- 无长度字符串。
- 用户提供的内核对象地址。
- 把 rights 编码在 handle 外并要求内核信任。

复杂操作可以通过固定头部 descriptor、memory object 或 IPC protocol 组合实现。

公共 descriptor 的 V1 头为固定宽度 `size/version/flags/reserved` 语义，不嵌入 kernel
pointer、`size_t`、内部 enum 或 compiler-dependent bitfield。已知 version 的 `size` 可以大于
内核已知最小尺寸，旧内核只复制并解释已知前缀，从而允许兼容尾部扩展；小于最小尺寸返回
`-EINVAL`，超过 4096 bytes 返回 `-E2BIG`，未知 version 返回
`-EABIEPOCH`，未知 flags 或非零 reserved 返回 `-EINVAL`。当前
当前Experimental Construction epoch 1的`THREAD_CREATE` request是96 bytes，精确layout以
`include/zero/experimental/construction.h`为事实源。历史72-byte V1只存在于Phase 4 checkpoint，
active dispatcher不接受双layout。

`PROCESS_INSPECT` 和 `THREAD_INSPECT` 返回独立显式编码，不返回 C 内部 enum ordinal。下列数值是当前Experimental Construction epoch 1
的精确契约，不代表已经建立稳定基线；改变这些数值必须按当前有效生命周期规则完成审计、接口纪元处置和消费者同步。
process 编码为 `INERT=1, ACTIVE=2, TERMINATING=3, EXITED=4`，其中内部
`DYING/FINALIZING` 合并为 `TERMINATING`；thread 编码为
`INERT=1, RUNNABLE=2, RUNNING=3, BLOCKED=4, SUSPENDED=5, EXITED=6`，其中内部
`EXITED/DEAD` 合并为 `EXITED`。在当前实验纪元内增加 exit/fault record 使用新versioned output descriptor或新syscall，不静默改变这些
scalar；跨实验纪元变化按当时有效的生命周期规则处理。

当前实验接口的错误号精确集合为 `include/zero/abi.h` 的 `syscall_error_number` 中列出的全部符号，不按是否与外部 ABI 的取值重合来划分（分区原则见 `doc/abi/lifecycle.md` 第10.7节）；
`include/zero/errno.h` 只提供内核代码使用的无前缀别名，不重复定义数值，因此内核返回的负值与 userspace 观察到的
`-SYSCALL_E*` 是同一组符号，不需要任何转换。这项精确性用于阻止实现漂移，不构成稳定基线或跨纪元兼容承诺；
新增错误码不会自动成为当前用户ABI，必须先加入该显式集合并按实验纪元规则审查。

Phase 3 V1 已确认需要表达 queue/futex retry、message size 和显式 wait cancel；建议加入
Linux-compatible `EAGAIN=11`、`EMSGSIZE=90`、`ECANCELED=125`。这些数值和 Phase 3 syscall
连续区间在该 checkpoint 中标为 `PROPOSED`，见 `doc/abi/checkpoints/phase3-v1.md`；完成 review 和
static assertion 前不得写入公共 ABI。Phase 3 的 in/out receive descriptor 还必须在 authority
commit 前保证结果可交付，不能先改变 capability/message 状态再执行可能失败的普通 user copy。

### 采用原因

- 与成熟的 x86_64 syscall register practice 一致，工具链和汇编 stub 容易实现。
- 天然兼容未来 `SYSCALL` 对 `RCX/R11` 的特殊使用。
- 六个参数足以表达基础 kernel mechanism syscall，同时鼓励接口保持简单。
- 负 errno 允许单寄存器返回结果和失败，dispatcher 实现直接。
- interrupt-gate 和 fast path 共享 ABI，避免用户 runtime 检测入口机制。

### 不采用的方案

不采用普通 SysV C ABI 的 `RCX` 作为第四参数。

主要原因：

- 未来 `SYSCALL` 会覆盖 `RCX`，需要单独 ABI 或 entry stub 额外恢复。
- 从一开始使用 `R10` 可以保持两条 entry path 完全一致。

不采用 `RDI` 永远指向通用 syscall descriptor 的单指针 ABI。

主要原因：

- yield、exit、cap close 等简单 syscall 也被迫执行用户内存读取。
- descriptor copy/validation 增加常用小操作开销。
- 固定六寄存器 ABI 仍允许个别复杂 syscall 显式传入 descriptor pointer 和 size。

不采用 carry flag 表示失败。

主要原因：

- 返回路径还原 RFLAGS 时更容易产生歧义。
- 单一 `RAX` 结果符合内核内部 `status_t` 和现有 errno 风格。

### 实现不变量

- interrupt-gate 和未来 `SYSCALL` path 必须按相同寄存器读取 syscall number 和参数。
- entry stub 在调用 C dispatcher 前必须把六个参数保存到可信 frame 或按内部 C ABI 正确搬运。
- dispatcher 不得直接引用仍可被用户并发修改的 descriptor 内容；需要时必须 copy/validate 或 pin 明确范围。
- 用户 pointer 与 length 必须同时验证 overflow、canonical address、用户范围和访问权限。
- syscall number 越界必须稳定返回 `-ENOSYS`。
- 未使用或保留参数不得影响 syscall 结果。
- 内核返回的错误必须是已定义负 errno，不能泄漏内核指针或未初始化值。
- syscall return path 不得允许用户通过输入 frame 控制内核 RFLAGS 或 selector。
- runtime 不能假设除 ABI 明确保证的寄存器外，其他 caller-saved 状态在 syscall 后保持不变。
- capability syscall 必须先验证 handle table entry、generation 和 rights，再访问对象。

### 专题影响

- `capability.md` 需要确保 cap handle 能安全作为 64-bit scalar 参数传递。
- `memory.md` 的 map/copy syscall 需要明确 pointer/length 和 overflow validation。
- `ipc.md` 的小消息 submit 可以使用 handle、descriptor pointer 和 explicit size 组合。
- `testing.md` 需要覆盖六参数传递、未知 syscall、所有负 errno、bad pointer 和 register preservation contract。
- `observability.md` 可以记录 syscall number 和 status，但敏感 pointer/handle 参数默认不完整输出。

### 未决问题

- 返回多个 scalar 或 capability 时使用 output descriptor 还是专门结果对象。
