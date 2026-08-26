# 当前并发架构

本文描述 Zero 当前已经实现的并发协议。重点不是逐行解释代码，而是说明各模块如何
共同维持正确性，以及修改调度、进程退出、页表或回收代码时必须保留哪些不变量。

## 一条主线

当前架构把一次资源生命周期拆成三个阶段：

```text
publish/attach          retire/drain                 reclaim
允许新使用       ->     禁止新使用、等待旧使用结束  ->  物理释放
```

这个模型分别用于 thread、process、address space、mapping 和 kobject。状态变化只说明
对象在逻辑上不可再使用；物理释放还必须等待 CPU、内核栈、CR3 和短期引用全部静默。

## 事实源和所有者

| 资源 | 唯一事实源 | 主要保护机制 |
|---|---|---|
| 可运行 thread | scheduler ready queue | `sched_lock` |
| thread CPU owner | `thread->running_cpu` | `sched_lock` |
| CPU 当前执行上下文 | `cpu->current_thread` | 汇编 switch commit |
| CPU 当前地址空间 | `address_space_state` + `active_address_space` | 汇编 switch commit、acquire/release |
| 用户 mapping | `address_space->mappings` | `page_table_lock` |
| process 状态和线程集合 | `process->state`、`threads` | `state_lock` |
| thread/process 待回收对象 | 各自 reaper queue | 各自 IRQ-safe queue lock |

不要从相邻状态推导事实。例如 `thread_count == 0` 不代表 CR3 已经切走，process 进入
DYING 也不代表页表可以释放。必须查询对应事实源。

## 调度切换事务

### 为什么不能在 C 调度器中立即重新入队旧线程

调度器 C 代码返回新 frame 时，CPU 仍在旧 thread 的内核栈上。若此时把旧 thread
改为 READY 并加入全局队列，另一个 CPU 可以先选中它，两个 CPU 随即同时使用同一
内核栈。`sched_lock` 只能保护队列操作，不能把锁保护范围延伸到后续汇编恢复路径。

### 当前三阶段协议

```text
1. prepare（C，持 sched_lock）
   - 保存 prev frame
   - prev 保留 running_cpu，不进入 ready queue
   - prev 写入 cpu->sched_prev_thread
   - 为 next address space 取得 active reference
   - next 设为 RUNNING，写入 sched_next_thread/address_space

2. commit（汇编）
   - switch_generation++，发布 odd/in-progress sequence
   - address_space_state = SWITCHING
   - 写 CR3
   - 提交 current_thread、active_address_space
   - address_space_state = KERNEL 或 USER
   - switch_generation++，发布 even/stable sequence
   - sched_transition_stage = OUTSIDE

3. finish（该 CPU 下一次调度入口，持 sched_lock）
   - 先处理 cpu->sched_prev_thread，禁止覆盖未完成槽
   - 清除 prev 的 running_cpu
   - 发布 suspend ACK
   - 根据最终状态入 ready queue、保持 BLOCKED/SUSPENDED，或进入 reaper
   - 释放已经切离的 address-space active reference
```

这里的 `sched_prev_thread` 是每 CPU 单槽提交记录。它不要求在 restore stack 上调用 C，
同时保证旧 thread 只有在硬件切换已经完成后才重新对其他 CPU 可见。下一次调度入口
必须先 finish，再允许产生新的 pending prev，因此单槽不会被覆盖。

### 短暂状态如何理解

在 prepare 和 finish 之间，旧 thread 可能已经是 BLOCKED 或 EXITED，但仍保留
`running_cpu`。这表示 CPU 仍可能使用它的内核栈，或者尚未发布切离结果；它不会在
ready queue 中。因而更准确的不变量是：

```text
在 ready queue 中  => state == READY && running_cpu == NONE
running_cpu != NONE => thread 不在 ready queue，且其栈仍由该 CPU 保守占有
```

远端 suspend 以 `running_cpu` 找到 owner、发送 reschedule IPI，并等待 finish 阶段
清除 owner 和发布 generation ACK，所以成功返回意味着目标确实已经停止。

## 等待队列协议

等待条件锁和 scheduler lock 的固定顺序是：

```text
condition/wait lock（rank 5） -> sched_lock（rank 10）
```

waiter 持条件锁重新检查条件，然后调用 `sched_block_current_on_locked()`，该函数在内部
取得 `sched_lock`、修改状态并加入 wait list。waker 必须持同一个条件锁修改条件并
唤醒。这样“检查条件”和“登记等待”之间没有丢失 wake 的窗口。

若 wake 发生在硬件 switch commit 之前，状态可以先变为 READY，但由于 `running_cpu`
仍存在，waker 不会入队；finish 阶段清除 owner 后完成入队。

## Address space 生命周期

```text
ACTIVE -> DRAINING -> QUIESCENT -> DEAD
```

- scheduler 只能通过 `address_space_try_reserve_active()` 为 ACTIVE 地址空间取得 CPU
  使用引用；DRAINING 后拒绝新的 attach。
- `thread_create()` 和 memory object map/protect/unmap 等会遍历或修改用户页表的有界操作通过
  `address_space_try_reserve_operation()` 取得同一类 PGD 稳定引用，并在验证前
  取得，在最后一次 TLB flush 或失败回滚完成后释放。
- 引用必须在选择 next 时取得，不能等写 CR3 后补记。
- CPU 切离后由 finish 阶段调用 `address_space_release_active()`。
- `active_refs == 0` 且状态为 DRAINING 时才能进入 QUIESCENT。
- 只有 QUIESCENT 地址空间允许 finalizer 拆 mapping 和释放用户页表根。
- 最后一个 active reference 在 `lifecycle_lock` 下先向 process reaper 交接 strong
  ownership，再发布计数为 0；finalizer 用 `state_lock -> lifecycle_lock` 取得唯一清理权。
- return-to-user validation 取得 reader 并由汇编在 residency 发布后释放；process exit 和
  live protect/unmap 取得 writer，阻止已验证 frame 跨过 destructive 页表事务。

每 CPU 的 residency 使用 `KERNEL/SWITCHING/USER` 三态。页表回收和 TLB 路径看到
SWITCHING 时必须保守处理，不能因为 `active_address_space` 的某一瞬间取值就假定安全。

当前 `active_refs` 是 PGD 安全引用而不是精确 CPU mask：除 CPU residency
外还包含短期构造/检查操作。它可能比实际 CR3 使用时间保持得更久，
但不能更短。这选择了安全优先，代价是 quiescence 可能延迟到相关
CPU 的下一次调度入口或最后一个有界操作结束。

## Mapping 和两级回收

mapping 的结构 owner 是 address space，而不是 process。`address_space->mappings` 与
页表修改由同一 `page_table_lock` 保护，避免 finalizer 跨 process/object 链表重新猜测
mapping 身份。

回收分为两层：

```text
thread reaper
  等待 switch_generation/CPU-AS 静默
  释放 thread kernel stack
  最后一个 thread 完成后把 process 提交给 process reaper

process reaper
  推进 DRAINING -> QUIESCENT
  等待 thread_count == 0 && active_refs == 0
  拆除 address-space mappings
  销毁 capability table
  释放用户页表根，发布 PROCESS_DEAD
```

调度中断只做有界的逻辑 retire，不在 IRQ 路径递归执行 process、mapping 和页表析构。

## 锁序

ranked lock 当前全局顺序如下，数字越大越晚获取：

```text
waitset core(4)
  -> wait queue / endpoint/process source(5)
  -> deadline(7)
  -> scheduler(10)
  -> resource domain(15)
  -> process.state(20)
  -> address_space.lifecycle(25)
  -> lifetime(27)
  -> device discovery(28)
  -> memory_object(30)
  -> address_space.page_table(40)
  -> futex range(45)
  -> capability.derivation(60)
  -> capability.table(70)
```

新增跨模块路径前先按此顺序画出获取链。IRQ-safe spinlock 持有期间不得等待需要本地
中断、timer 或 IPI handler 推进的事件。

锁类型的IF语义必须精确区分：

- `raw_spinlock_t`的acquire/release不保存或改变本地IF。调用方若与本CPU IRQ共享状态，必须已经在更外层关闭中断，或改用
  `irq_spinlock_t`；不能假设raw lock会阻止同CPU IRQ重入。
- `irq_spinlock_t`在acquire时保存并关闭本地中断，在release时恢复该调用方保存的IF状态。它仍是不可睡眠的leaf锁，持有期间不得等待
  timer、IPI或本地IRQ推进。
- 不得混用两类API释放同一lock，也不得在文档或review中用“raw IRQ-safe lock”合并其语义。

Phase 6内部同步边界：

- `waitset_core.lock`保护registration slots、active wait和cursor；scan持有rank 4时允许调用
  Endpoint `is_ready`并取得rank 5 source lock，反向顺序禁止。
- `wait_registration.cleanup_lock`、`wait_operation.participant_lock`和Call completion private lock
  是IRQ-safe leaf locks。后两者可由timer/device hard IRQ进入，不能退化为不关中断的整数CAS锁。
- Endpoint、Process和Futex source lock可以在attach/check/arm窗口内取得participant leaf lock；
  participant lock内不取得source、scheduler、deadline或capability lock，也不等待外部进度。
- capability publication callback当前可进入Call completion leaf lock，再进入participant leaf lock；
  这两把leaf lock不参与rank链。若未来需要在其临界区新增其他锁，必须先单独复审callback执行位置，
  不能靠分配高于capability table的临时rank固化现状。
- Device authority reaper queue只允许在其IRQ-safe queue lock内初始化。hard IRQ fault path不得进入
  可能等待同CPU初始化者的无锁lazy-init自旋协议。

## 修改代码时的审查清单

1. 是否新增了第二个事实源，或从错误的相邻状态推导生命周期？
2. thread 是否可能在 switch commit 前进入 ready queue？
3. 地址空间是否在取得 active reference 前就可能被装入 CR3？
4. logical retire 与 physical free 是否仍由 grace condition 分隔？
5. wake-before-switch、remote suspend、terminate 和 process exit 是否共用同一提交协议？
6. 新锁路径是否符合 rank，是否在 irq-off 状态等待外部进度？
7. 1/2/4/8 CPU、xAPIC/x2APIC 和注入点矩阵是否仍通过且页数平衡？

## 代码阅读顺序

1. `include/kernel/sched.h`：thread 状态和公共不变量。
2. `src/arch/x86_64/kernel/sched.c`：prepare、finish、ready queue 和 thread reaper。
3. `src/arch/x86_64/kernel/intr.S`：真正的 switch commit 线性化点。
4. `include/arch/x86_64/kernel/cpu.h`：per-CPU transaction 字段。
5. `include/kernel/process.h`、`src/kernel/process/process.c`：address-space 引用和 process reaper。
6. `src/mm/memory/memory_object.c`：mapping ownership 和 quiescent unmap。
7. `scaffold.toml`的`matrix.concurrency`：并发验收矩阵。
