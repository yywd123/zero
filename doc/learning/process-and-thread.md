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

    最后一个 thread 完成后 process_retire → process reaper
    thread_count == 0、active_refs == 0 且 address space QUIESCENT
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

全局 ranked lock 顺序见 `doc/dev/concurrency-architecture.md`。本模块主要顺序为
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
- 旧的独立 `process_start()`/`SYSCALL_PROCESS_START` 编号永久保留为兼容占位，稳定返回
  `-ENOTSUP`；原 capability right bit 18 也只作为 reserved encoding，不再形成第二个激活
  提交点或可授予 authority。
- `thread_create()` 返回 creator strong reference；capability 安装成功后转交它。
  thread 首次 start 或 inert terminate 时另外取得 scheduler reference，由 reaper 释放。
- thread 首次进入退出核算时递减 `live_thread_count`；最后一个 live thread 触发
  `process_begin_exit()`。
- thread reaper 安全释放内核栈并移出 process 后递减 `thread_count`；最后一个完成时
  调用 `process_retire()`，由独立 process reaper 推进地址空间和资源销毁。

## 为什么有两个 Reaper

thread reaper 判断的是“旧 CPU 是否已经切离 thread 内核栈和相关地址空间”；process
reaper 判断的是“全部 thread 是否完成、地址空间 active reference 是否归零、mapping
和页表是否可以销毁”。二者的 grace condition 不同，不能用一次同步 finalization
代替。

## 当前阶段的明确限制

1. **address_space_t 仍内嵌于 process 且暴露 pgd_t**：它已经有独立状态、active
   reference 和 mapping ownership，但还不是可单独引用的不透明对象。
2. **active reference 是保守计数**：它同时覆盖 CPU residency 和有界的页表
   构造/检查操作。CPU 实际提交切离后，引用可在该 CPU 下一次调度入口
   释放。这保证不会过早回收，但可能延迟 process quiescence。
3. 最后一个 active reference 在 `lifecycle_lock` 下先向 process reaper 交接 strong
   ownership，再发布计数为 0；finalizer 也在 `state_lock -> lifecycle_lock` 下检查零引用并
   提交 FINALIZING，因此 release 发布零值后不会继续访问可能已回收的 owner。

## 继续阅读

- 头文件：`include/kernel/process.h`
- 实现：`src/kernel/process.c`
- 调度器：`doc/learning/scheduler.md`
- 当前并发架构：`doc/dev/concurrency-architecture.md`
- 内存对象：`doc/learning/virtual-memory.md`
- Capability：`doc/learning/capability-and-kobject.md`
