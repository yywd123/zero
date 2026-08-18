# 并发正确性基础架构

状态：`CODE GATE CLOSED`（真机发布边界另行保留）

KARCH-005同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-006同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-009同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

## 决策

本文保留 Concurrency Gate 的历史决策、不变量和验证方法。历史 gate 曾关闭，随后 Release
长压测复现两项 scheduler terminal wake/exit P1 并重新打开；两项现已修复，相同 Release
100 轮（2700 次）、10 轮 interleaving（270 次）、fatal-stop 和 xAPIC fallback 均通过，代码
Gate 因而重新关闭。后文 4/4、11-test 等数字仍只是历史快照，当前证据以
`doc/status/current.md`、`doc/archive/gates/phase2-core-2026-07-24.md` 和
`doc/gates/build-and-artifact.md` 为准。QEMU Gate 关闭不等于真机/固件发布矩阵完成。

这不是要求“测试中暂时没有复现竞态”。Gate 的含义是：共享状态具有明确 owner，
状态转换具有线性化点，生命周期结束具有可证明的 grace period，等待关系不会依赖
被当前上下文禁止的进度源，并且这些性质有自动化反例测试。

## 为什么必须先完成

IPC、wait queue、driver teardown 和服务重启都会扩大当前 process/thread/address
space 的并发状态空间。在地基不可靠时增加设施，会产生三种不可接受的结果：

1. 新模块把既有竞态固化成 API 语义，之后只能跨层打补丁；
2. 故障远离首个错误点，表现为随机页表损坏、死锁或异常风暴；
3. 测试通过只代表某次时序未命中窗口，不能作为正确性证据。

因此后续功能数量、性能和兼容性均不得优先于本 Gate。

## 借鉴成熟内核的原则

Zero 不复制某个宏内核的对象模型，但采用已经被生产系统验证的并发原则：

- Linux 区分 raw spinlock、IRQ-safe lock、sleeping lock 和 RCU，并要求调用者明确
  execution context；Zero 同样让“是否关闭中断、是否可睡眠”成为类型和 API 的一部分。
- Linux memory model 要求跨 CPU 发布使用明确的 acquire/release 或锁关系；Zero
  不把 x86 TSO、volatile 或偶然的汇编顺序当成通用生命周期协议。
- Linux/FreeBSD 的地址空间与线程调度分离，页表回收依赖 CPU 不再使用该地址空间
  以及 TLB 同步完成；Zero 不再用 `thread_count == 0` 推断页表可释放。
- RCU 的核心经验是“逻辑删除”和“物理释放”分离；Zero 对 thread、capability、
  mapping 和 address space 采用 retire -> grace period -> reclaim。
- seL4 的经验是把状态转换、不变量和失败边界保持得足够小以便验证；Zero 优先使用
  小状态机、单 owner 和有界内核路径，而不是依赖全局锁与隐含调用时序。

这些是设计原则，不表示 Zero 要引入完整 Linux RCU、FreeBSD epoch 或 seL4 调度器。

### Linux 6.14 源码对照结论

本决策已对照本地 Linux 6.14.0 源码，而不只参考概念文档：

- `kernel/sched/core.c` 把切换明确拆成 `prepare_task_switch()`、
  `context_switch()`/`switch_to()`、`finish_task_switch()`；旧 task 的延迟清理在已经
  换栈之后完成，并刻意移出 runqueue lock，注释明确指出持锁执行可能死锁。
- 同一文件在 `rq->curr` 发布、`switch_mm_irqs_off()` 和返回用户态之间写明 memory
  barrier 配对。可见 “current 指针更新了” 并不单独构成完整 dispatch commit。
- `kernel/fork.c` 用 `mm_users` 与 `mm_count` 分开表达用户生命周期和结构/CPU lazy-TLB
  引用；最后 `__mmdrop()` 仍会主动把其他 CPU 从该 mm 切走，随后才释放 PGD。
- `mm/mmap.c` 和 `mm/mmu_gather.c` 使用 `tlb_gather_mmu_fullmm()`：先使 mapping
  不可达并收集待释放页，完成 TLB flush 后才释放页表资源；释放顺序是协议的一部分。
- Linux 甚至为不能在当前上下文安全执行的 `mmput/mmdrop` 提供 async 路径。这支持
  Zero 将“最后引用消失”和“立即同步析构”彻底分离。
- `arch/x86/mm/tlb.c` 不要求 CR3、CPU mask 和 `loaded_mm` 在多条指令间假装原子，
  而是在关中断窗口发布 `LOADED_MM_SWITCHING`。远端 flush 看到该状态时按最坏情况
  刷新，避免恰好在切换窗口漏掉目标 CPU。
- 同一实现同时维护 address-space `tlb_gen`、每 CPU `local_tlb_gen` 和请求的
  `new_tlb_gen`。乱序到达的局部 flush 只有在 generation 连续时才能当作局部刷新；
  缺代时必须 full flush，不能直接把 ACK 跳到最新代。
- task 的最后释放使用 `call_rcu()` 延迟；退出、从 runqueue 消失和物理释放是不同
  事件。`exit_mm()` 也先在内存屏障与关中断保护下解除 task/mm 关系，再降低引用。
- `kernel/printk` 把record提交限制在bounded diagnostic ring；普通发布和UART ownership
  不属于内核日志生产路径。Zero当前同步printk-to-UART和console registry必须删除。

Zero 应采用这些结构性约束，但保持更小的实现：不需要 Linux 的 lazy-TLB 优化、
复杂调度类或通用 workqueue，先实现正确且有界的单一基础路径。

## 统一执行上下文模型

每个内核入口必须属于且只属于以下上下文之一：

| 上下文 | 可阻塞 | 可被普通 IRQ 重入 | 允许执行析构 | 允许同步等待 IPI |
|---|---:|---:|---:|---:|
| thread syscall/fault | 条件允许 | 是 | 仅无阻塞小析构 | 仅在 IRQ 开启且无锁环时 |
| hard IRQ | 否 | 否/受优先级约束 | 否 | 否 |
| per-CPU idle | 否 | 是 | 否 | 否 |
| bounded deferred context | 由最终方案定义 | 否 | 是 | 必须显式证明 |
| panic/terminal fault | 否 | 否 | 否 | 否 |

函数若依赖特定上下文，必须在接口名、类型或 debug assertion 中表达。禁止通过
“当前通常从哪里调用”推断上下文。

## 所有权与状态发布

### Thread

- 一个 thread 同时最多有一个 CPU owner。
- `current_thread`、实际 RSP/kernel stack、TSS.rsp0、saved frame 和 CR3 的提交必须
  属于同一个 dispatch transaction。
- C 调度器只能准备 next context；汇编 restore point 是硬件状态生效和
  `current_thread` 发布的唯一线性化点。
- dispatch 固定分为 prepare、arch commit、deferred finish。prepare 持 scheduler
  lock 且不发布旧 thread 为 READY；汇编提交 `current_thread/CR3/address space`；旧
  thread 保存在 per-CPU `sched_prev_thread`，由该 CPU 下一次调度入口在 scheduler lock
  下 finish。这样无需跨汇编 restore 路径持锁或在恢复栈上调用 C。
- reaper 只能回收已经 retire 且所有 CPU 都不再引用的 thread。

### Address space

目标状态机：

```text
ACTIVE -> DYING -> DRAINING -> QUIESCENT -> DEAD
```

- address space 是独立生命周期域，即使暂时仍内嵌于 process。
- address space 至少区分 `user_refs` 与 `active_refs`：前者表示 process/thread/operation
  仍可发起用户 mapping 操作，后者表示 CPU residency、TLB transaction 或 reclaimer
  仍可能访问页表结构。`user_refs == 0` 触发 drain，只有 `active_refs == 0` 才允许 DEAD。
- 每次 CR3 attach/detach 都通过统一 API 更新 per-CPU residency 和 generation。
- `DYING` 后拒绝新 attach 和 mapping 修改；已有 CPU 被请求 detach。
- `QUIESCENT` 必须同时证明 residency 为空且相关 TLB generation 已确认。
- 只有 `QUIESCENT -> DEAD` 的唯一 reclaimer 可以释放页表和 mapping。
- teardown 使用 `mmu_gather` 等价事务：先 under-lock unlink/clear PTE 并收集 retire
  batch，再 release lock、完成对应 generation 的 shootdown，最后释放 data page 和
  page-table page。禁止逐 mapping 交错执行 unlink、IPI wait 和 free。

### Kernel object 和 mapping

- capability lookup 取得 operation reference 后，close/revoke 只能使新 lookup 失败，
  不能释放正在执行的对象。
- mapping record 只有一个结构 owner；反向索引不拥有其生命周期。
- 删除先从可发现结构 unlink，再等待 grace period，最后执行物理释放。
- 析构不得在持有对象公开锁、hard IRQ 或未知调用上下文中同步递归执行。

## 同步原语规则

- `raw_spinlock_t` 不修改 IF；调用者负责上下文安全。
- `irq_spinlock_t` 保存并关闭本地中断；持有期间禁止等待 IPI、timer、scheduler、
  userspace log drain或任何需要本 CPU 中断推进的条件。
- 可阻塞操作最终使用 scheduler-aware mutex/wait primitive，不能用 spin loop 模拟。
- 每把锁必须记录保护字段和全局 lock order；禁止在回调或析构中获取顺序未知的锁。
- 原子变量只用于有文档的状态机或发布协议。`volatile` 不提供跨 CPU 同步语义。
- 所有无界 busy wait 都是缺陷；硬件轮询、IPI ACK 和 teardown 必须有 deadline、
  progress 观测和明确失败终态。

## IPI、TLB 与中断协议

- IPI request 使用单调 generation；request data 在 release publish 之前完成，receiver
  acquire 后处理，再 release ack。
- sender 只等待本次 generation，且不得持有 receiver 完成请求所需的锁。
- CPU offline、terminal fault 和未启动 CPU 必须从 target set 中有显式状态转换，
  不能靠超时假装已确认。
- 外部 IRQ 的 mask/ack/EOI 与业务 handler 成败解耦，所有出口都满足 controller 协议。
- 未处理kernel exception是不可恢复终态：先保存primary context并选出唯一fatal owner，
  再停止其他CPU。诊断代码不获取普通日志锁；stack unwind只能在已知stack范围内有界验证，
  失败立即停止trace，不允许递归fault扩散。

### Zero 最小 address-space/CPU 协议

第一版不实现 PCID、lazy TLB 或按范围跨代合并。每 CPU 只维护：

```text
as_state = CPU_AS_KERNEL
         | CPU_AS_SWITCHING
         | CPU_AS_USER
active_as
observed_tlb_gen
```

`address_space_t` 维护 `resident_cpu_mask` 和单调 `tlb_gen`。所有转换在本 CPU 关中断
状态由唯一的 arch API 完成：

```text
attach(as):
    state = SWITCHING
    resident_cpu_mask.set(cpu)       // 先成为 shootdown target
    target_gen = acquire(as.tlb_gen) // 再观察已经发布的页表变化
    load CR3, full flush as needed
    observed_tlb_gen = target_gen
    active_as = as
    release(state = USER)

detach(as):
    state = SWITCHING
    load kernel CR3
    active_as = NULL
    release(state = KERNEL)
    resident_cpu_mask.clear(cpu)
```

attach 的关键是“先进入 target mask，再读取 generation”。这样与并发 shootdown
竞态时，要么 sender 看到 CPU mask 并发 IPI，要么 CPU 读到新的 generation；不能两边
都漏掉。`SWITCHING` 是正式状态，不再使用额外 ready flag 猜测是否安全。

页表修改和 shootdown：

```text
under page_table_lock:
    unlink/modify PTE
    new_gen = release_increment(as.tlb_gen)
    snapshot targets conservatively
unlock
send request(as, new_gen, range/full) to targets
wait until every target ack >= new_gen or has detached after observing new_gen
free retired pages for new_gen
```

receiver 规则：

- `KERNEL` 且已不在 target address space：可直接确认；
- `USER(active_as == request.as)`：刷新后更新 `observed_tlb_gen` 并 ACK；
- `SWITCHING`：执行 full flush 或等待本地 switch commit 后服务请求，禁止跳过；
- `local_gen + 1 != request_gen`：第一版一律 full flush，禁止仅按 request range 刷新；
- ACK 只证明对应 generation 的硬件刷新已经完成，不证明对象可释放；reclaimer 还要
  验证 residency/active reference。

所有 CPU mask 操作和 generation 发布必须在文档化的 acquire/release 配对中完成。
实现前先写 litmus-style interleaving 表，至少覆盖 attach-vs-shootdown、
detach-vs-shootdown、two-sender reverse delivery 和 CPU terminal fault。

### Zero 最小 grace-period 协议

第一版不引入完整 RCU。采用 operation reference 加 scheduler quiescent epoch：

- capability/object lookup 先取得 operation reference；零引用只执行 logical retire；
- 每 CPU 在完成一次 context switch、进入 idle kernel CR3、且不持有可跨期裸指针时，
  发布 `quiescent_epoch`；
- retire record 保存 `retire_epoch` 和必须等待的 CPU mask；
- reclaimer 只在 operation reference 为零，且 mask 中 CPU 都越过 retire epoch 后 free；
- thread kernel stack 的释放还必须发生在 per-CPU deferred finish 和对应
  `switch_generation` 之后，不能只依赖通用 epoch；
- address-space 页表释放额外要求 CPU-AS drain 与 TLB generation 完成。

该 epoch 只解决短期只读裸指针的 grace period，不替代对象 refcount、TLB ACK 或锁。
若无法清楚标注 read-side section，就不得使用裸指针，必须持 operation reference。

#### KARCH-005清理与宽限同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- KARCH-005最终确认时，本候选取代“后续横向扩展Gate”中独立且引用计数的`wait_operation`算法限定；Gate仍要求等待操作独立于
  线程栈、具有稳定存储生命周期和有界参与关系，引用计数只是允许的实现。
- 每个可能产生不可丢结果或清理工作的关系在准入时建立唯一结算根。等待参与者、生命周期订阅、回调、脱离分片、终态/墓碑
  和宽限记录共同消耗不可放大的根信用；子域不得各自重置总工作量、重试或隔离保留预算。
- 每次非终态重新排队必须使有限单调剩余量下降，或消耗根级有限重试信用。外部条件变化只能恢复执行资格，不能补充信用；信用
  耗尽时不可逆进入预留的隔离保留、域失败或系统终态。
- 逻辑退役先关闭全部新强引用、回调和宽限读者入口，再冻结有限成员集合；退役后不得新增扩大集合的成员。无法静默的处理器
  服从KARCH-002隔离，其他成员保持对象隔离并继续占用原根信用，禁止按超时释放。
- 通用处理器宽限只证明声明的读者集合静默，不替代对象引用归零、线程最终切换世代、页表刷新、中断处理函数排空或设备静默。
- 生命周期事件发布和结算不得遍历全系统对象或观察者；分片必须具有唯一执行所有者、稳定游标、固定最大触及量和共享根预算。

## 可观测性不是同步机制

- printk 不得用于建立 happens-before，也不得依赖日志改变调度时序才能通过测试。
- 常规日志目标为 per-CPU bounded ring buffer，单独 drain；hard IRQ 只写有界记录。
- 每个等待点记录 reason、owner、generation、deadline 和最后 progress marker。
- watchdog 报告停滞，而不是释放锁、伪造 ACK 或继续执行已损坏状态。

目标日志路径和fatal dump分为两条：

- normal path：`printk()`和受限`SYSCALL_DEBUG_WRITE`只提交到per-CPU bounded record
  ring；capability-protected reader和用户态observability service负责drain与发布；
- fatal path：使用per-CPU预分配context和唯一owner。owner停止其他CPU后终态接管并
  重新初始化COM1，先输出build/image identity、exception、register和有界stack trace，
  再best-effort尝试ring尾部及其他secondary section。

fatal path禁止调用普通`sched_dump()`、allocator、设备栈或对象遍历。frame-pointer unwind
只有在canonical、对齐、单调、已知stack bounds和固定深度全部成立时才允许执行。

## Concurrency Gate 验收条件

以下条件必须全部满足，才能恢复 Phase 3 及后续设施建设：

1. 锁清单完整，旧 `spinlock_t` 调用全部归类；debug build 检查 irq-off wait 和 lock order。
   最小 lockdep 记录 per-CPU context（task/IRQ/fatal）、IRQ disable depth、held-lock class
   stack 和 acquisition site，发现反向边、递归锁或 atomic-context sleep 立即停止测试。
2. dispatch transaction 在汇编/C 边界有明确不变量，压力测试中无双 CPU owner、错栈或
   `current_thread`/CR3 不一致。
3. address-space residency 使用正式 attach/detach + generation，不再扫描 PGD 猜测安全。
   `user_refs` 与 `active_refs` 的归零顺序有断言和并发测试。
4. process/thread/address-space/mapping/capability 均通过 retire/grace/reclaim 路径，
   reaper 不承担跨层同步销毁。
5. TLB shootdown 在 xAPIC、x2APIC、1/2/4/8 CPU 下通过并发 map/unmap/exit 测试，
   无丢 ACK、旧 ACK、mailbox 覆盖和无界等待。
   page-table page 必须在 gather transaction 的 flush generation 完成后才进入 allocator。
6. 用户fault、kernel fault、嵌套fault和UART故障均有界终止，不产生异常风暴。fatal
   primary dump不依赖普通日志锁，只有唯一owner写COM1；注入UART永久busy时仍能进入
   独立panic debug-exit，host receipt证明poll budget耗尽且明确禁止guest PASS。
7. 集成测试支持 deterministic seed、CPU feature matrix、随机 preemption/yield 注入，
   失败能输出首个 fault 与等待图。
8. 至少连续完成规定轮次的 SMP stress，并在每轮验证 allocator、对象、mapping、run
   queue 和 residency 计数平衡；“未复现”不能替代上述结构性断言。

Gate 关闭需要在本文记录证据、测试命令和剩余风险。任何一项仅靠人工观察通过，
都不能将状态改为完成。

## 实施顺序

1. 冻结功能面，完善 fatal path、watchdog 和 per-CPU trace，确保首因可见。
2. 完成锁分类、lock order 和 irq-context assertions，删除无界等待。
3. 把 scheduler dispatch 收敛为单一 transaction，并实现 CPU residency API。
4. 实现最小 quiescent epoch，拆分 retire、grace period、reclaim，迁移
   thread/address-space/mapping/capability。
5. 重写 TLB shootdown target/ack 协议并建立 CPU feature/topology matrix。
6. 建立竞态注入和长压测，逐项关闭 Gate。

## 当前代码差距与迁移批次

本节是 2026-07 的实现审计，不是长期 API。优先级按错误后果排列。

### P0：必须先消除的硬件/生命周期危险

状态：已完成（2026-07-22）。Concurrency Gate 继续进入 P1，尚未关闭。

- `intr.S` 直接写 CR3，而 scheduler/paging/reaper 分别维护或读取
  `active_pgd_paddr`、`active_pgd_ready`。迁移为唯一 `arch_as_switch_commit()`，并用
  `KERNEL/SWITCHING/USER` 取代 ready + PGD 猜测。
- `paging.c` 的 shootdown transaction、mailbox reservation 和 ACK 均可无限自旋。
  在新协议完成前先增加 generation/reason/progress 记录和 fatal deadline；最终删除
  全局 transaction busy，改为每 address-space generation + per-CPU request queue/slot。
- `sched_reap()` 扫描所有 CPU 猜测 PGD quiescence，随后直接释放 kernel stack 并触发
  process finalization。拆成 per-CPU deferred finish、scheduler grace、AS drain 和
  process reclaim 四个阶段。
- `process_finalize_if_quiescent()` 逐 mapping 同步 unmap，再销毁 capability/object/PGD。
  改为唯一 finalizer 获取清理权，构建 mmu-gather batch，TLB generation 完成后再 free。
- normal/fatal printk 共享同步 console。先实现不可递归的 per-CPU fatal record，再迁移
  normal log ring；在此之前任何 kernel fault 压测结果都可能被诊断路径污染。
- NMI/IST 入口必须使用单独验证的 frame ABI。2026-07 的 watchdog NMI 实验把 NMI
  frame 误解析为 vector 0 且寄存器错位，因此在修复 entry stub 前禁止把 NMI 当作
  lockup backtrace 工具；主动 NMI 探针已从测试中移除。

### P1：建立可验证的同步边界

状态：已完成（2026-07-22）。Concurrency Gate 进入 P2 前验证阶段。

- scheduler 的全局 `sched_lock` 明确为 IRQ-safe runqueue lock，并形成固定
  prepare/arch commit/deferred finish 配对；finish 在该 CPU 下一次调度入口处理
  `sched_prev_thread`，不在旧 stack 上执行析构。
- 为 `process.state_lock`、`memory_object.lock`、
  `address_space.page_table_lock`、capability derivation/table lock 建立全局 lock class
  顺序。当前 memory mapping 路径一次获取多把旧 spinlock，是 lockdep 首要覆盖区域。
- allocator、SLUB、interrupt registration、clocksource、ACPI adapter 和 wait queue 的
  旧 `spinlock_t` 逐一标为 raw/IRQ-safe/sleepable；完成分类前禁止新增调用点。
- `kobject_put()`、capability cleanup、memory-object release 等 last-put 路径不得由未知
  context 直接递归析构，统一进入 typed retire queue。

#### 2026-07-22 P1 第一批记录

- scheduler、process state、memory object、address-space page table、
  capability derivation/table 已改用 `ranked_spinlock_t` 的真实 acquire/release API，
  不再依赖首成员布局通过 compatibility `spinlock_t` 绕过检查。
- 当前全局顺序为 scheduler → process state → memory object → address space →
  capability derivation → capability table；同 rank 多实例按锁地址递增。
  lockdep 检查递归获取、rank 逆序、同 rank 地址逆序和非 LIFO release。
- ranked acquire 在读取 per-CPU held stack 前先保存 RFLAGS 并关闭 IF，然后获取 raw
  lock；release 先验证/弹出 held stack，再释放 raw lock，最后恢复 acquisition token。
  因此普通 IRQ 不能在 lockdep bookkeeping 与实际 lock acquisition 之间重入。
- 内核 `kobject_put()` 的最后引用只发布 logical retire：对象使用内嵌单链节点进入
  IRQ-safe typed retire queue，不分配 retire record，不同步调用 release。
- `kobject_reap()` 只能在无 ranked lock 的 scheduler/idle 安全点执行；按对象 type
  验证后调用 release。release 产生的后续 last-put 继续排队，不会递归析构。host 单测
  保持同步 release。
- integration resource-balance assertion 显式执行 reclaim checkpoint；不能再把
  `kobject_put()` 返回误解为物理内存已经回收。
- debug build 禁止最后引用在 ranked critical section 内归零，并报告 object id/type 与
  held lock。

验证：

```text
host unit tests: 4/4 groups PASS
4 CPU x2APIC: 100 iterations, failures=0, pages=146/146 PASS
git diff --check: PASS
```

下一批仍需完成 allocator、SLUB、interrupt registration、clocksource、ACPI adapter、
console/log、wait queue 等 compatibility lock 的 raw/IRQ-safe/sleepable 分类，并把
scheduler prepare/commit/finish transaction assertions 从阶段记录提升为强制不变量。

#### 2026-07-22 P1 完成记录

- 删除 `spinlock_t` 和 `spinlock_acquire/try_acquire/release` compatibility ABI。生产树
  的锁必须显式使用 `irq_spinlock_t`、`raw_spinlock_t` 或 `ranked_spinlock_t`。静态搜索
  旧类型/API 为零。
- buddy、SLUB、paging、kernel-stack arena、interrupt registration、clocksource、
  console/log、ACPI adapter、wait queue、IPC buffer、reaper 与 kobject retire queue 均
  显式归类为 IRQ-safe spinlock。raw acquire/release 只用于 ranked lockdep backing 和
  底层汇编实现。
- ACPI mutex/event adapter 当前仍是 IRQ-safe busy-wait 实现，不具备 sleepable 语义。
  未来可睡眠 ACPI 同步必须引入独立 mutex/wait API，禁止用 typedef 把
  `irq_spinlock_t` 重新解释为 sleepable lock。
- scheduler transaction 使用 CAS 强制
  `OUTSIDE -> PREPARE -> PICK -> COMMIT -> OUTSIDE`。idle commit 验证 kernel CR3 与空
  next pair；thread commit 验证 next thread/address-space 成对、RUNNING owner、frame
  identity 和 CR3。汇编只有看到 COMMIT 才发布 switch generation 并回到 OUTSIDE，
  普通 IRQ 不再伪造 stack grace。
- P1 第一批的 ranked lock order、非 LIFO/递归检查和 typed kobject retire 保持启用。

完成验证：

```text
4 CPU x2APIC: 100 iterations, failures=0, pages=146/146 PASS
4 CPU xAPIC:  100 iterations, failures=0, pages=146/146 PASS
host unit tests: 4/4 groups PASS
legacy spinlock type/API static gate: 0 matches
git diff --check: PASS
```

### P2：在正确基础上恢复并发功能

状态：P2 前验证阶段进行中；IPC/wait queue 功能面仍冻结。

本节前文的 `resident_cpu_mask`、per-address-space `tlb_gen`、request queue 和
mmu-gather 描述是长期目标，不是 2026-07 Phase 2 当前实现。当前代码使用每 CPU
`KERNEL/SWITCHING/USER` snapshot、全局 generation 和单槽 mailbox；用户低半由每
address-space `page_table_lock` 保护，共享 kernel 高半和独立 PGD wrapper 由全局
`paging_lock` 保护。

#### 可重放压力配置

QEMU integration build 接受：

- `ZERO_TEST_SEED`：测试 shuffle 与注入决策 seed；
- `ZERO_TEST_ITERATIONS`：每个 guest 的迭代数；
- `--inject boundary,sched-prepare,sched-commit`：选择精确的named test-boundary和scheduler注入点；
- `ZERO_QEMU_SMP`、`ZERO_QEMU_CPU`、`ZERO_QEMU_TIMEOUT`：topology、APIC model 和
  host watchdog。

seed/iterations/named injection selection由ESP中的runtime manifest提供；Scaffold为每次integration run创建私有ESP，并由runner解码、校验和记录
实际manifest值，避免复用canonical kernel时运行错误配置。
guest 的起始、失败和最终行均打印seed及canonical `inject=[...]`；timeout还打印iteration、test index/name、
test-order hash、inject sequence，以及每 CPU 的 AS、scheduler stage、switch generation、
TLB mailbox/generation 和 lock depth。

示例：

```text
./scaffold debug qemu-integration --seed 4660 --iterations 100 \
  --inject boundary,sched-prepare,sched-commit --smp 4 --cpu max
```

完整串行矩阵由 `./scaffold debug-matrix concurrency` 执行。默认使用 3 个 seed，覆盖
1/2/4/8 CPU 和 4 CPU xAPIC。单核跳过明确要求 remote CPU 的 `remote_stop`，其他
topology 运行完整测试。

固定 seed 能重放测试排列和软件注入决策，不保证 QEMU/SMP 的物理指令交错完全确定；
因此同一 seed 仍需重复运行，不能用一次 replay PASS 否定偶发硬件调度窗口。

当前验证：

```text
seed=4660 inject=7, 20 iterations, 4 CPU x2APIC: pages=146/146 PASS
seed=4660 inject=7, 10 iterations, 4 CPU x2APIC: pages=146/146 PASS
host unit tests: 4/4 groups PASS
```

- 当时的IPC buffer和wait queue原型暂不扩展；先用新的operation reference、lock class和
  cancellation/retire协议重审现有实现。两套原型现已在正式Memory Slice/Endpoint/Wait Operation替代后物理退役。
- 并行 ring-3 单元测试只能在 P0/P1 自动断言通过后启用。届时测试并行化是 Gate 的
  验证工具，不是用来代替协议设计的随机压力源。

#### 2026-07-22 wait queue 生命周期迁移（历史记录，原型已退役）

- `wq_id_t` 已从永久占用的裸 slot 改为 `generation:slot`。destroy 后 slot 可以复用，
  旧 ID 不能访问新对象；generation 只在受 pool lock 保护的 create 线性化点推进。
- 每次 enqueue/dequeue 先在 pool lock 下验证 ID 并取得 operation reference，再释放
  pool lock 后进入队列条件锁。阻塞操作在整个睡眠期间持有 reference，因此 ring 不会
  在 waiter 恢复并观察关闭状态前释放。
- destroy 的线性化点是 pool lock 下 `used -> retired`：此后拒绝新 operation；随后在
  队列条件锁下设置 `closed` 并唤醒读写 waiter。最后一个 operation reference 负责释放
  ring 并把 retired slot 重新开放。逻辑关闭与物理释放不再混为一个事件。
- pool 字段（used/retired/generation/active_ops）与队列字段
  （closed/ring indices/waiters）具有不同且唯一的锁 owner，不再跨锁读写同一状态。
- 队列条件锁进入 lockdep，rank 明确低于 scheduler；合法唤醒顺序固定为
  `wait_queue -> scheduler`。pool lock 不得与队列条件锁或 scheduler lock 嵌套。
- 新增 `wqueue_lifecycle` QEMU case，覆盖空/满非阻塞结果、FIFO、destroy 后陈旧 ID、
  slot generation 复用和逐 case 页数平衡。

当前证据：

```text
seed=4660 inject=7, 20 iterations, 4 CPU x2APIC: 11 tests, pages=146/146 PASS
seed=4661 inject=7, 10 iterations, 4 CPU x2APIC: 11 tests, pages=146/146 PASS
seed=1 inject=7, 20 iterations, 2 CPU x2APIC: 11 tests, pages=87/87 PASS
host unit tests: 4/4 groups PASS
git diff --check: PASS
```

该阶段wait queue仍处于冻结状态。当前kernel ABI没有ring3 wait-queue syscall，动态测试当时尚未
覆盖“线程已阻塞时并发 destroy -> 唤醒返回 `-EPIPE` -> last-reference reclaim”。恢复
ABI 前必须用正式 capability/object 接口暴露队列，并为该路径加入多 CPU cancellation
测试；禁止仅为测试增加绕过capability的临时syscall。后续正式Endpoint/Wait Operation覆盖相关
blocking和thread-death语义后，旧实现及其专属测试已删除。

同批压力还暴露并修复了一个与 wait queue 无关但属于 Gate 的 allocator 竞态：
`buddy_free()` 原先在获取 zone lock 之前检查并设置 `PG_BUDDY`，而 allocation 的 freelist
与 flag 变更在线程持有 zone lock 时完成。free/free 或 alloc/free 因而没有共同的
线性化点，2 CPU seed=1 在第 6 轮由 `memory_object_release()` 触发重复释放。现在 free
在锁外只读取 allocated block 的稳定 order/zone 用于选择唯一 zone lock；入锁后重新验证
flag/order/zone，并在同一 critical section 内完成 allocated -> free、合并和入链。原配置
随后完成 20 轮且页数恢复为 87/87。

`buddy_return_page(page, order, zone)` 已删除。该入口要求 SLUB 在锁外伪造 buddy 私有
metadata，并重复计算 zone，容易绕过上述线性化协议。替代入口
`buddy_free_reclaimed_block(page, order)` 只用于“上层分配器覆盖过 metadata 后归还完整
block”：buddy 自行从 PFN/order 推导 zone，验证 block 对齐、zone 边界、SLUB ownership
已解除及非重复释放，然后直接进入同一个锁内 free 核心。普通 allocated block 继续使用
`buddy_free()`，两个入口不再互相伪装。

QEMU host watchdog 也不再使用固定 30 秒：默认预算以历史30项profile为基线，按iterations、
expected tests per iteration与CPU数缩放，小型focused profile保留30项预算下限。显式
`ZERO_QEMU_TIMEOUT`仍优先，guest单项deadline不变；watchdog通过QMP quit时写入独立timeout
marker，并在QEMU正常结束后被取消。因此QMP `quit`的host status 0不再被误报成含糊的guest失败。

每完成一批，删除对应兼容字段和旧入口；禁止长期同时维护两套 residency、reaper 或
shootdown 协议，否则观察者会再次选择不同的“事实源”。

### 2026-07-22 P0 迁移记录

本批完成：

- CPU address-space residency 已使用 `KERNEL/SWITCHING/USER` 三态和正式
  `active_address_space` 指针；汇编恢复路径按 prepare、CR3、publish、commit 顺序发布，
  reaper 与 TLB target 不再读取旧 `active_pgd_ready`。
- TLB transaction/mailbox/ACK 的旧无界等待已有 fatal deadline，超时记录 target、
  generation、request/ack 和 CPU-AS 状态。该措施用于阻止静默死锁，不代表最终 request
  queue 协议已经完成。
- remote suspend 从 excluding-self broadcast 改为对 `running_cpu` 的定向 reschedule
  IPI。等待具有 deadline；失败时在 `sched_lock` 下回滚本次 token 并返回
  `-ETIMEDOUT`，不再无限自旋或持续扩大 IPI 压力。
- 内核 exception recursion guard 在已注册 handler 正常返回时清零。旧路径会永久遗留
  `exception_active=1`，使同一 CPU 的下一次内核异常被误判为递归并停机。
- 明确 x86 CPL0-to-CPL0 interrupt frame 没有硬件 RSP/SS；诊断代码必须通过 frame
  kind 解释栈位置，不能把 frame 后续内存当成 RSP。NMI/DF/MC 仍需独立 paranoid entry。
- 增加 per-CPU scheduler transaction stage（outside/prepare/pick/commit），fatal dump
  可区分调度 C transaction 与汇编 commit 窗口。

当前证据：

```text
./scaffold debug qemu-integration
test: complete iterations=100 failures=0 pages=146/146 PASS
```

测试为 4 CPU、x2APIC、100 iterations。迁移前同一配置分别复现过 remote suspend
无界停滞，以及 CPU 先发生 kernel fault、随后 TLB ACK 超时的二次故障。一次 PASS 不能
关闭 Gate；仍需连续重复、xAPIC/x2APIC 和 1/2/4/8 CPU matrix，并完成 NMI paranoid
entry、per-CPU deferred stack retire 与最终 TLB request queue。

### 2026-07-22 P0 完成记录

在上一批基础上完成以下关闭项：

- NMI/#DF/#MC 使用独立 IST fatal lane，不读取 GS、不保存 FPU、不进入 scheduler，也不
  获取普通日志/console 锁；固定长度记录经有界 emergency UART 输出后停机。
- 除 #BP/#OF 外的 CPU exception gate 改为 interrupt gate，由硬件在压入 frame 时立即
  清 IF。此前 fault 使用 trap gate，timer/reschedule 可在软件 `cli` 前重入异常入口，
  最终耗尽 32 KiB thread kernel stack 并触发 #DF；fatal lane 捕获的首故障 RIP 位于
  `intr_handler` 序言，验证了该因果链。
- 每 CPU 汇编 switch commit 发布 `switch_generation`。退出线程记录原 CPU 与所需下一
  generation，reaper 在该 CPU 越过 commit 前不得释放旧 kernel stack，取代仅凭 PGD
  residency 推测 stack grace 的旧做法。
- 删除全局 TLB transaction busy。shootdown 按目标逐槽完成，不同时持有多个 CPU
  mailbox；payload release-publish，generation ACK 后立即释放目标槽，消除多发起者的
  环形 mailbox wait。
- process finalizer 只在唯一 `FINALIZING + ADDRESS_SPACE_QUIESCENT` 条件下批量摘除
  mapping PTE；不再逐页同步 shootdown。全部 mapping/object detach 完成后才释放页表页。
- remote suspend 使用定向目标 IPI和有界等待；单核 reschedule 使用 self IPI，多核使用
  excluding-self broadcast。测试用例声明 `min_cpus`，单核不伪装覆盖 remote-stop。
- QEMU runner 可通过 `ZERO_QEMU_SMP`、`ZERO_QEMU_CPU`、`ZERO_QEMU_TIMEOUT` 构建
  topology/APIC matrix。

P0 验证矩阵（每项 100 iterations）：

```text
1 CPU, x2APIC: failures=0 pages=58/58 PASS
2 CPU, x2APIC: failures=0 pages=87/87 PASS
4 CPU, x2APIC: failures=0 pages=146/146 PASS
4 CPU, xAPIC:  failures=0 pages=146/146 PASS
8 CPU, x2APIC: failures=0 pages=263/263 PASS
host unit tests: 4/4 groups PASS
git diff --check: PASS
```

单核矩阵运行 9 个通用测试；`remote_stop` 明确要求至少 2 CPU。2/4/8 CPU 运行完整
10 项。P0 完成不授权恢复被冻结的设施建设；下一批必须先完成 P1 锁分类、lock order、
last-put typed retire 和 scheduler transaction assertions。

### 2026-07-22 scheduler commit 补充约束

- `sched_next_thread` 与 `sched_next_address_space` 是一次性 commit mailbox，不是当前状态。
  只有 `CPU_SCHED_COMMIT` 的汇编返回路径可以将其发布到 `current_thread` 和
  `active_address_space`，发布后必须清空 mailbox。普通中断仅恢复 frame 中的 CR3，禁止
  重复发布旧 mailbox。此前的无条件发布会在下一次 timer interrupt 把 current 清为 NULL，
  同时继续运行用户 CR3，最终在 return-to-user 校验中以内核 #PF 表现出来。
- return-to-user 校验按 transaction stage 选择事实源：`OUTSIDE` 使用 `current_thread`，
  `COMMIT` 使用 `sched_next_thread`；PREPARE/PICK 不允许返回用户态。被选择线程必须仍为
  RUNNING、owner 为本 CPU，且 code/stack 权限来自同一个 address space。
- idle resume frame 必须是每 CPU 自有快照。指向 idle stack 上某次 CPL0 interrupt frame
  的裸指针不是持久上下文，该栈再次进入中断后会覆盖 frame 和 FXSAVE 区。
- deferred reaper queue 与 scheduler lifecycle 的锁域仍需进一步收敛。一次将 reaper pop
  直接并入全局 `sched_lock` 的实验扩大了临界区并更早触发停滞，已撤回；在有 PICK 子阶段
  观测和明确 lock order 证据前，禁止用合锁或拆锁猜测性修补。
- panic路径不得调用HPET busy-wait、speaker等普通驱动服务。owner在停止其他CPU并终态
  接管COM1后先输出primary dump；普通ring flush不是debug-exit前置条件，secondary ring
  dump失败也不能掩盖首故障或阻止停机。
- 可归责的 ring3 fault 是进程生命周期事件，不是内核 fatal diagnostic。正常路径直接将
  process 标为 DYING 并切走；禁止为每次测试故障打印完整寄存器转储，否则串口 I/O 会主导
  时序、拖垮 watchdog，并制造“中断风暴”假象。未处理的 CPL0 exception 仍保留完整首故障
  记录。

## 后续横向扩展 Gate

当前Concurrency Gate对已实现Phase 3/4.0路径保持关闭，但以下结构性收敛是对应扩展前的强制条件：

- Phase 6 waitset/wait-many或新增formal wait source前，实现独立、引用计数的`wait_operation`，禁止
  scheduler继续承担source/deadline/capability-specific cleanup ownership。
- capability-owned opaque escrow已经实现，lineage node和target reservation到transport/caller storage的反向
  裸指针已删除；后续attachment或transport扩展必须复用该单向ownership模型。
- 通用lifetime anchor/death subscription已经实现，并由Endpoint和Experimental Device claim使用；后续
  owner-bound object必须复用该机制，process不得增加新的object-type-specific owner list。
- richer supervisor、低延迟death observation或兼容wait语义实现前，review并机械区分process EXITED
  publication与resource REAPED completion。
- Service场景复用production userspace runtime的要求已实现；integration harness机械拆分也已完成。
  `src/arch/x86_64/integration/entry.c`只保留架构入口，模块case位于`src/integration/tests/`并由catalog
  组合。后续扩展仍必须遵守`testing.md`的一模块一suite、backend-neutral和资源基线规则。

这些项目不重新打开已经通过的Phase 3/4.0 Gate，也不要求现在重写稳定协议；它们阻止现有阶段性
耦合被新的功能横向复制和固化。

## 参考资料

- [Linux kernel lock types](https://docs.kernel.org/locking/locktypes.html)
- [Linux kernel memory barriers](https://docs.kernel.org/core-api/wrappers/memory-barriers.html)
- [Linux RCU concepts](https://docs.kernel.org/RCU/whatisRCU.html)
- [Linux active MM documentation](https://docs.kernel.org/mm/active_mm.html)
- [FreeBSD SMP architecture](https://docs.freebsd.org/en/books/arch-handbook/smp/)
- [seL4 whitepaper and verification overview](https://sel4.systems/About/seL4-whitepaper.pdf)

本地源码对照版本：Linux 6.14.0，重点文件为 `kernel/sched/core.c`、
`kernel/fork.c`、`mm/mmap.c`、`mm/mmu_gather.c`、
`Documentation/locking/locktypes.rst` 和 `Documentation/RCU/whatisRCU.rst`。

## KARCH-006转换与复用同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- KARCH-006最终确认时，本候选取代上文仅凭“先写resident mask、再读generation”即可关闭双漏的断言。附接与刷新快照必须共享
  串行化域，或采用经过内存模型证明的全序栅栏/等价握手；不同原子位置上的普通release/acquire不足以排除双方都读到旧值。
- TLB目标集合覆盖驻留、正在切换和仍可保留旧上下文标签的处理器；确认不能跳过未知世代，缺代执行覆盖旧代的刷新。上下文标签
  复用前完成全上下文失效或使用不可混淆的新实例。
- 地址空间拆除关闭新附接/用户返回/缺页/映射参与者，结算已准备附接，等待全部处理器脱离及活动事务保护归零，再完成全地址空间
  收集、页表读者宽限和根释放。普通区间拆除不要求全体处理器脱离。
- TLB确认只证明对应处理器转换失效；软件页表读者、页表结构缓存、固定页、IOMMU、设备转换、处理函数和设备来源分别需要专用
  证明。超时不能替代任一证明。
- 收集批次、目标快照、失效记录、终态和隔离保留共同消费KARCH-003唯一结算根信用；容量不足时有界中间刷新，不能丢失退役项。

## KARCH-009 IPC公平与根信用同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- 在依赖健康、准入负载和容量周期性可用条件下，同优先级已接纳Endpoint等待者不能无限饥饿；等待年龄跨唤醒/重试保持，单次容量
  释放只唤醒固定上限参与者。大请求若容量可用不能被小请求无限跨越。
- Endpoint及每个Message、Call/Completion、Connect、Session、Publication、Watch/snapshot和业务Operation在首次准入时建立各自不可
  放大settlement root；全部escrow、wait、result、tombstone和cleanup消费对应根。关系转换只能转移/合并剩余信用且总量不增加。
- 满载语义按类型固定：消息/调用/会话/发布准入前背压，Watch用预留sticky overflow后rescan，不可丢terminal使用预留槽或升级
  domain failure，settlement/quarantine耗尽进入预定域或系统终态。
