# 调度器

本文解释当前 scheduler 的 thread 状态机、CPU ownership 规则、阻塞/唤醒协议和 deferred reaper。

## 当前实现位置

调度器实现位于 `src/arch/x86_64/kernel/sched.c`，因为 context switch 紧密依赖 x86_64 的 interrupt frame 布局。通用头文件 `include/kernel/sched.h` 定义了 thread 状态和调度 API。

## Thread 状态机

```text
thread_create
    → THREAD_INERT

THREAD_INERT
    已完成上下文和内核栈构造，但尚未加入 run queue。
    → THREAD_READY       thread_start，且没有 suspend token
    → THREAD_SUSPENDED   thread_start，且仍有 suspend token
    → THREAD_DEAD        capability 安装失败或从未启动便被销毁

THREAD_READY
    在 run queue 中等待调度。
    running_cpu == THREAD_CPU_NONE

THREAD_RUNNING
    正在某个 CPU 上执行。
    running_cpu == 实际 CPU APIC ID
    → THREAD_READY     timer 到期或主动 yield
    → THREAD_BLOCKED   等待条件（sched_block_current_on_locked）
    → THREAD_EXITED    thread_exit_current

THREAD_BLOCKED
    在等待队列中等待唤醒。
    switch finish 后 running_cpu == THREAD_CPU_NONE；提交窗口内可能仍保留旧 owner。
    从等待队列移除 ← sched_wake / sched_wake_all
    → THREAD_READY       无 suspend token
    → THREAD_SUSPENDED   wake 已发生，但仍有 suspend token
    → THREAD_EXITED      terminate 按 condition lock → sched_lock 顺序取消等待

THREAD_SUSPENDED
    至少持有一个 suspend token，不在 run queue 中。
    → THREAD_READY       最后一个 token 被 thread_resume 释放

THREAD_EXITED
    已退出，等待 deferred reaper 回收。
    switch finish 后 running_cpu == THREAD_CPU_NONE；提交窗口内仍不得释放内核栈。
    → 进入 reaper queue → 释放 kernel stack → THREAD_DEAD

THREAD_DEAD
    scheduler 资源已经释放，只剩可能仍被 capability 引用的 kobject record。
    最后一个 strong reference 释放后 kfree(thread_t)。
```

`thread_create()` 成功时返回 creator reference，调用者必须转交或释放。
capability create 路径在 entry 安装成功后释放该 creator reference。thread 首次
start 或 inert terminate 时再取得 scheduler reference，该引用一定经由 reaper
释放；因此未启动 thread 的最后 capability 关闭也能进入完整回收。

## CPU Ownership 规则

thread 的 `running_cpu` 字段是调度器最核心的不变量。当前实现允许旧 thread 在
prepare 到 finish 的提交窗口内保守保留 owner，因此准确规则是：

```text
在 ready queue 中
    state == THREAD_READY && running_cpu == THREAD_CPU_NONE

running_cpu != THREAD_CPU_NONE
    thread 不在 ready queue；该 CPU 仍保守拥有其 kernel stack

switch finish 完成后的 BLOCKED / SUSPENDED / EXITED / DEAD
    running_cpu == THREAD_CPU_NONE
```

关键约束：
- 一个 thread 同时最多在一个 CPU 上运行。
- `running_cpu != THREAD_CPU_NONE` 时不能加入 run queue。
- 进入 syscall 或 fault 的 ring 0 路径时 thread 仍然是 `THREAD_RUNNING`，**不会**失去 CPU ownership。

## Context switch 提交协议

切换分为 prepare、commit、finish 三阶段。C scheduler 在 prepare 阶段保存旧 frame，
但不会清除旧 owner 或将旧 thread 重新入队；汇编恢复路径提交 CR3、current thread 和
address-space residency，并递增 switch generation；该 CPU 下一次进入 scheduler 时
先处理 `sched_prev_thread`，再清除 owner、发布 suspend ACK，并按最终状态入队或回收。

因此 ready queue 的可见性永远晚于硬件 switch commit，另一个 CPU 不可能在原 CPU
仍使用旧内核栈时选中同一 thread。完整时序和跨模块关系见
`doc/implementation/concurrency.md`。

远端 CPU 上的 RUNNING thread 被 suspend 时，请求方会分配 stop generation、发送
reschedule IPI，并等待 owning CPU 在调度入口清除 `running_cpu` 且发布对应 ack。
因此 `thread_suspend()` 成功返回后，该 thread 已不再在任何 CPU 上执行。release
写入 ack，请求方在同一 `sched_lock` 临界区中观察状态，避免只看到 token 而未看到停机结果。

## 阻塞协议

`sched_block_current_on_locked()` 需要调用者遵循严格的顺序：

```text
1. 持有条件对象的锁（如某个等待队列的锁）
2. 再次检查等待条件
3. 调用 sched_block_current_on_locked(wait_list)
    把当前 thread 状态改为 BLOCKED 并加入 wait_list
4. 释放条件对象的锁
5. 调用 sched_yield()
6. 被唤醒后重新检查条件（条件可能已被其他线程满足）
```

这个顺序保证 wake 不会丢失：waker 必须持有同一个锁来改变条件并调用 `sched_wake`。
等待登记还保存 condition lock 和可选 cancel callback。terminate 不直接在
`sched_lock` 下猜测 wait-list ownership，而是先取 condition lock，再安全摘链并执行
该次阻塞操作的引用清理。

deferred switch finish 是这个规则的一部分，而不是例外：若旧 CPU 在下一次调度入口
发现 `sched_prev_thread` 仍为 `THREAD_BLOCKED` 且已经收到 terminate/process-dying
请求，它只能清除 `running_cpu`，不能在只持有 `sched_lock` 时直接推进到
`THREAD_EXITED`。调度器会先保留一份临时 kobject reference，释放 `sched_lock`，再按
`condition lock -> sched_lock` 的顺序重验 `state/wait_lock/terminate_requested`、摘除
`wait_queue_node`、清除 cancel context 并提交 `THREAD_EXITED`。并发 wake 或另一条
terminate 路径可以先完成该提交；失败方只撤销临时引用，不得重复摘链或重复执行 cancel。

这个约束保证以下 terminal Gate 恒成立：`THREAD_EXITED/THREAD_DEAD` 不得仍有
`wait_lock`，也不得仍链接在 condition wait list；`sched_wake()` 对非 BLOCKED 状态的
panic 继续作为状态机破坏检测，不能通过放宽 wake 来掩盖悬空节点。

## Deferred Reaper（延迟回收器）

### 为什么不能直接释放自己

当 thread 调用 `thread_exit_current` 时，它仍在自己的 kernel stack 上执行。它进入 `sched_yield` 后，scheduler 会切到其他 thread。自己的 kernel stack 必须等所有 CPU 不再使用它时才能释放。

### Reaper 队列

```text
THREAD_EXITED thread
    → switch finish 发现 state == THREAD_EXITED
    → 如果尚未入队：加入 intrusive reaper 队列（无固定项数上限）
    → 标记 reaper_queued = true

kernel_reap_deferred(per_domain_budget)
    → sched_reap_threads(budget)
    → 从 reaper 队列取出
    → 检查 quiescent：running_cpu == THREAD_CPU_NONE，且所有 CPU 已切离 stack/address space
    → 未满足：重新放回队列尾部
    → 已满足：释放 kernel stack → 发布 THREAD_DEAD/KOBJECT_DEAD
    → 释放 scheduler reference；capability/operation reference 仍可保留 DEAD record
    → 最后一个 strong reference 消失后由 kobject reaper 调用 thread_release → kfree(thread_t)
    → 递减 process->thread_count → 若为 0 则 retire process
    → process reaper 独立等待 address space QUIESCENT 后 finalize
```

最终 return-to-user 还使用 address-space reader/writer gate。中断返回路径在验证 RIP/RSP
mapping 后持有 reader，直到汇编完成 CR3/current-thread/address-space 发布才释放；process exit、
protect 和 live unmap 持有 writer。若 next thread 在 PICK 到 COMMIT 窗口失效，scheduler 撤销
尚未硬件提交的 selection，按 DYING/SUSPENDED/READY 恢复 thread，并提交 idle context，不能
把合法的远端 terminate 或 mapping 变化升级为内核 panic。

### 为什么有 budget 参数

reaper 不在 `sched_irq_handler` 内执行资源释放。BSP/AP idle 维护循环调用通用
`kernel_reap_deferred()`，由它按固定顺序串行调度 `sched_reap_threads()`、`wait_operation_reap()`、
`process_reap()`、`device_claim_authority_reap()`、`kobject_reap()` 五个 cleanup domain
（kobject 放在最后，由它触发真实的 release）；scheduler只实现`sched_reap_threads()`所表达的thread队列职责。per-domain budget限制每轮每个
domain的处理量，避免一次回收工作占用CPU过久。

`THREAD_EXITED` 的发布和 CPU ownership 的释放可以分属两个线性化点。例如并发
wake/terminate 可以先把线程放入 reaper queue，而旧 CPU 的 deferred switch finish
尚未清除 `running_cpu`。因此 switch generation/address-space residency 不能替代显式的
owner Gate；`sched_thread_quiescent()` 必须先确认 `running_cpu == THREAD_CPU_NONE`，否则
把线程重新排到 reaper 尾部。物理释放前还会断言线程已经脱离 wait list，防止把仍可由
waker 访问的节点变成 `THREAD_DEAD` 存储。

## 优先级调度

- 32 级优先级（`PRIORITY_HIGH = 0` 最高，`PRIORITY_LOW = 31` 最低）。
- 使用 `ready_bitmap` 快速定位有就绪 thread 的最高优先级。
- `sched_prio_active` + `sched_prio_remain` 实现优先级衰减：高优先级运行若干轮后会轮转到低优先级。
- yield 时强制重置 `sched_prio_remain = 0`，立即让出。

## 继续阅读

- 头文件：`include/kernel/sched.h`
- 实现：`src/arch/x86_64/kernel/sched.c`
- 并发架构：`doc/implementation/concurrency.md`
