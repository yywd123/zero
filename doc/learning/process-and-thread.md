# 进程与线程模型

本文解释 Zero 当前代码中的 process、thread、address space 和它们之间的关系。

## 当前实现概述

当前代码中的对象关系：

```text
process_t
  ├── state          （INERT → ACTIVE → DYING → FINALIZING → DEAD）
  ├── address_space  （持有 pgd_t *，即页表根）
  ├── capabilities   （本 process 独立的 capability table）
  ├── threads         （属于该 process 的 thread 记录）
  ├── thread_count    （尚未完成 thread reaper 的线程数）
  ├── live_thread_count（已启动且尚未进入 EXITED 的线程数）
  ├── lifetime_anchor （owner-death subscriber与cleanup debt finalization gate）
  ├── reap_node       （独立 process reaper 队列节点）
  └── exit_status    （退出码）

thread_t（当前代码中的 thread 记录）
  ├── state          （INERT / READY / RUNNING / BLOCKED / SUSPENDED /
  │                    EXITED / DEAD）
  ├── running_cpu    （占有该 thread 的 CPU APIC ID）
  ├── saved_context  （中断栈帧快照，用于上下文切换）
  ├── kernel_stack   （32 KiB guarded kernel entry stack）
  ├── priority       （调度优先级，0 最高 31 最低）
  └── process        （所属 process）

address_space_t（内嵌于 process，但具有独立生命周期）
  ├── state          （ACTIVE → DRAINING → QUIESCENT → DEAD）
  ├── active_refs    （CPU residency 与有界构造/检查操作引用）
  ├── user_return_gate（最终用户返回 reader / destructive PTE writer）
  ├── pgd            （用户页表根）
  ├── mappings       （该地址空间唯一拥有的 mapping 链表）
  ├── lifecycle_lock （状态和 attach gate）
  └── page_table_lock（用户页表与 mappings）
```

## Process 状态机

```text
PROCESS_INERT
    地址空间和初始资源正在构造，thread 尚不可运行。

    process_create  → INERT
    首个 thread_start 成功提交 → PROCESS_ACTIVE

PROCESS_ACTIVE
    process 已启动，thread 可以被调度。

	process_begin_exit → PROCESS_DYING

PROCESS_DYING
    退出原因（exit_status）已经确定。不再接受新的构造操作。
    address space 进入 DRAINING，拒绝新的 scheduler active reservation。
	thread 逐渐退出；thread reaper 完成后减少 thread_count。
	显式 terminate 会同时请求 INERT、READY、RUNNING、BLOCKED 和 SUSPENDED
	thread 退出；BLOCKED thread 通过其 condition lock 取消 wait registration。
	lifetime anchor 已seal并发布owner death；subscriber cleanup debt全部完成前，
	process不能进入FINALIZING。

    最后一个 thread 完成后 process_retire → process reaper
    lifetime anchor drained、thread_count == 0、active_refs == 0 且 address space QUIESCENT
    → PROCESS_FINALIZING

PROCESS_FINALIZING
    已取得唯一清理权。process reaper 先撤销 address space 中登记的 mapping，再关闭
    capability table，最后释放用户页表。mapping 和 capability 各自持有对象
    strong reference，不需要 process 维护按资源类型分支的析构链。

    清理完成 → PROCESS_DEAD

PROCESS_DEAD
    地址空间与其 mapping/capability reference 已释放。但 process 记录和 exit_status
    仍由 capability strong reference 保持。inspect lookup 可读取最终 state；
    exit_status 已保留在内核记录中，当前 process-inspect syscall 尚只返回 state。
```

## 锁规则

| 锁 | 保护内容 |
|----|----------|
| `state_lock` | process state 转换、threads 成员关系 |
| `address_space.lifecycle_lock` | address-space 状态和 active reservation gate |
| `address_space.page_table_lock` | 用户页表和 `address_space.mappings` |

全局 ranked lock 顺序见 `doc/implementation/concurrency.md`。本模块主要顺序为
`state_lock → address_space.lifecycle_lock → memory_object lock → page_table_lock`。

## Thread 与 Process 的关系

- `thread_t` 通过 `process` 指针关联所属 `process_t`。
- process 通过 `thread_count` 跟踪尚未完成 scheduler 回收的 thread，通过
  `live_thread_count` 跟踪尚未进入 EXITED 的已启动 thread。
- thread 创建并加入 process 的 `threads` 链表时递增 `thread_count`；启动时递增
  `live_thread_count`。
- 首个 `thread_start()` 在 `sched_lock -> process.state_lock -> page_table_lock` 同一事务中
  重新验证入口和用户栈 mapping、取得 scheduler reference，并把 process 从 INERT 原子改为
  ACTIVE；失败不会激活 process 或把 thread 部分加入 ready queue。后续 thread 只能在
  ACTIVE process 上启动。
- 历史 `SYSCALL_PROCESS_START` 低位编号是不可复用 tombstone，dispatcher 返回 `-ENOSYS`；内部
  `process_start()` 废弃 helper 返回 `-ENOTSUP`，二者不是同一 ABI 入口。process rights 命名空间的
  bit 18 不再形成第二个激活提交点或可授予 authority；resource-domain rights 是独立命名空间，
  epoch 1 可将其 bit 18 用于 `CREATE_WAITSET`。
- `thread_create()` 返回 creator strong reference；capability 安装成功后转交它。
  thread 首次 start 或 inert terminate 时另外取得 scheduler reference，由 reaper 释放。
- thread 首次进入退出核算时递减 `live_thread_count`；最后一个 live thread 触发
  `process_begin_exit()`。
- thread reaper 安全释放内核栈并移出 process 后递减 `thread_count`；最后一个完成时
  调用 `process_retire()`，由独立 process reaper 推进地址空间和资源销毁。

## Process Lifetime Scope

普通 process 默认属于创建它的 process lifetime scope。这里的 parent/child 关系是生命周期
和故障传播关系，不是 capability derivation tree，也不要求 parent 持有 child 的普通 strong
reference。

默认契约如下：

- parent 首次进入退出提交后，不能再创建新的 child。
- parent 退出会导致其 scope 内的全部 descendants 进入异步 termination cascade；不能只回收
  parent 而让未声明的 child 继续运行。
- cascade 先发布有界的 terminating 状态并取得 subtree work ownership，再由 scheduler/process
  reaper 分批请求 child termination。不得在任意 process lock 内同步递归杀树。
- cascade 必须幂等；已经 DYING、DEAD 或正在被其他 supervisor terminate 的 descendant 只合并
  已有请求，不重复执行退出提交。
- child 若需要在 parent 退出后继续运行，必须通过显式 detach/adopt 脱离原 scope，并归属于
  另一个明确的 supervisor/service scope。默认不提供隐式 daemonize 或 orphan survival。
- scope owner 的退出、detach、adopt、cascade 和最终回收必须可被 wait/reconcile 观察；失败的
  cleanup debt 进入 typed reaper/watchdog，不能静默遗留。

当前实现仍只有 process 内部 thread/address-space lifecycle 和 userspace supervisor 的局部
child bookkeeping，尚未实现通用 kernel process scope、detach/adopt ABI 或 descendant cascade。
后续实现必须先冻结 scope ownership、创建/转移原子性、递归深度/数量上限、退出状态传播、
wait 语义和 cleanup watchdog，再修改 process ABI。

## 分层 Reaper

thread reaper 判断的是“旧 CPU 是否已经切离 thread 内核栈和相关地址空间”；process
reaper 判断的是“全部 thread 是否完成、地址空间 active reference 是否归零、mapping
和页表是否可以销毁”。二者的 grace condition 不同，不能用一次同步 finalization
代替。

当前调度reap路径还会推动device typed reaper和generic kobject reaper：

```text
thread reaper
    CPU/stack/switch generation静默

process reaper
    thread、address space和lifetime cleanup debt静默

device typed reaper
    PIO/MMIO/IRQ硬件或mapping cleanup debt重试

kobject reaper
    strong_refs归零后的最终release callback
```

process reaper还有一个当前阶段的特殊ownership：普通路径由queue持有strong reference；INERT process在
last-put时若仍有cleanup debt，可把`strong_refs == 0`的allocation ownership直接交给process reaper。该特殊
handoff必须由具名状态和断言保护，不能被理解为一般对象允许在零引用后重新取得operation reference。

## 当前阶段的明确限制

1. **address_space_t 仍内嵌于 process 且暴露 pgd_t**：它已经有独立状态、active
   reference 和 mapping ownership，但还不是可单独引用的不透明对象。
2. **active reference 是保守计数**：它同时覆盖 CPU residency 和有界的页表
   构造/检查操作。CPU 实际提交切离后，引用可在该 CPU 下一次调度入口
   释放。这保证不会过早回收，但可能延迟 process quiescence。
3. 最后一个 active reference 在 `lifecycle_lock` 下先向 process reaper 交接 strong
   ownership，再发布计数为 0；finalizer 也在 `state_lock -> lifecycle_lock` 下检查零引用并
   提交 FINALIZING，因此 release 发布零值后不会继续访问可能已回收的 owner。
4. lifetime cleanup debt当前是process finalization的正式gate。owner-death callback若不能同步完成cleanup，
   必须先把subscriber交给可靠的typed reaper；成功后调用cleanup-complete并重新推动process reaper。

## 继续阅读

- 头文件：`include/kernel/process.h`
- 实现：`src/kernel/process/process.c`
- 调度器：`doc/learning/scheduler.md`
- 当前并发架构：`doc/implementation/concurrency.md`
- 内存对象：`doc/learning/virtual-memory.md`
- Capability：`doc/learning/capability-and-kobject.md`
- Process scope 与 supervisor spawn：`doc/implementation/integration-supervisor-manifest-spawn.md`
