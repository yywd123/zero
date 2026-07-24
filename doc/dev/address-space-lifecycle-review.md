# Address space 生命周期与 SMP 回收重构

> 本文保留问题发现和迁移历史。当前已经实现的协议与代码阅读入口见
> `doc/dev/concurrency-architecture.md`；若本文的“目标”描述与当前实现冲突，以该文和
> 代码中的不变量为准。

## 背景

QEMU 集成测试在串行压力下出现 `pages=152/146`，将 ring 3 用例并发启动后又
暴露了 `memory_object_unmap_in()` 页表不一致、进程 finalization panic 和中断
风暴。这些现象不是三个独立缺陷，而是同一个架构缺口的不同表现：process、
thread、address space、TLB 和 reaper 之间没有统一的生命周期协议。

本文记录当前设计评审、目标模型和分阶段迁移计划。实施期间应优先维护这里定义
的不变量，避免针对单次日志增加跨模块特殊分支。

## 当前机制

当前退出路径如下：

```text
thread exit
  -> THREAD_EXITED
  -> scheduler reaper 等待 active_pgd 看似安全
  -> 释放 thread kernel stack
  -> thread_count--
  -> 最后一个 thread 触发 process_finalize_if_quiescent()
  -> 逐个 unmap memory mapping
  -> 销毁 capability table 和 owned object
  -> 直接释放用户页表根
```

这条路径混合了四种不同的“已结束”概念：

1. thread 不再参与调度；
2. CPU 不再执行该 address space；
3. 该 address space 的 TLB 请求全部完成；
4. 页表和 backing object 已可物理释放。

`thread_count == 0` 只证明第一项，不足以证明后三项。

## 主要设计问题

### Address space 不是独立生命周期对象

`address_space_t` 当前只是 process 内嵌的 PGD 和锁。调度器通过 per-CPU
`active_pgd_paddr` 推断页表是否仍被使用，但 paging/process 层不能取得或等待一个
正式的 quiescence 条件。页表销毁因此依赖调用时序，而不是可验证的不变量。

### 锁语义混合

当前 `spinlock_acquire()` 总是保存 RFLAGS 并执行 `cli`。名称没有表达这一点，导致
普通互斥、IRQ-safe 临界区和跨 CPU 等待使用同一种锁。持有这种锁时等待 IPI、EOI
或另一个需要中断推进的 CPU，可能形成不可恢复的循环等待。

目标锁语义：

| 类型 | 修改本地 IF | 允许上下文 | 允许等待 IPI ACK |
|------|-------------|------------|------------------|
| `raw_spinlock_t` | 否 | 已由调用者保证上下文安全 | 仅在证明无锁环时 |
| `irq_spinlock_t` | 保存并关闭 | 线程/中断共享数据 | 否 |
| scheduler mutex | 否，可阻塞 | 可调度线程上下文 | 是 |

迁移期间旧 `spinlock_t` 是 `irq_spinlock_t` 的兼容别名，不得用于新增接口。

### Mapping ownership 分散

一个 mapping 同时存在于 memory object 链表、process 链表和页表中，销毁需要跨
多个锁重建其身份。目标模型是 address space 独占 mapping record；memory object
持 strong reference，必要时维护由统一锁保护的反向索引。

### Reaper 职责过宽

thread reaper 当前还负责判断 PGD 安全、触发 process finalization 和释放地址空间。
目标是拆成两层：

- thread reaper 只处理 thread scheduler 资源；
- address-space/process reaper 在可等待的普通内核上下文完成 drain 和销毁。

## 目标状态机

```text
AS_ACTIVE
  -> AS_DYING       禁止新 mapping 和 CPU attach
  -> AS_DRAINING    请求 active CPU 切回 kernel address space
  -> AS_QUIESCENT   active_cpu_mask == 0，shootdown generation 已确认
  -> AS_DEAD        批量释放 mapping 和用户页表
```

`address_space_t` 最终需要持有：

- 状态和独立引用计数；
- 分离的 user reference 与 active/structural reference；最后一个 user reference 只触发
  drain，最后一个 active reference 才允许释放 PGD；
- `active_cpu_mask` 或等价的 CPU attachment 集合；
- TLB generation 与已确认 generation；
- mapping ownership；
- opaque 页表根。

页表 teardown 采用 gather transaction：在页表锁内使 mapping 不可达并收集待回收
资源，锁外完成对应 generation 的 TLB shootdown，确认后再批量释放。不得在逐对象
finalizer 中交错执行 unmap、等待 IPI 和释放页表页。

上下文切换必须通过统一的 `address_space_attach_cpu()` 和
`address_space_detach_cpu()` 更新 CPU residency。任何代码不得仅凭 thread state
推断 CR3 已不再使用。

CPU residency 不再由 `active_pgd_ready + active_pgd_paddr` 两个松散字段表达，目标为
`KERNEL/SWITCHING/USER` 三态协议。CR3、active address space 和 resident CPU mask
无法用一条指令同时更新，因此 `SWITCHING` 是必须可被 TLB IPI 观察和保守处理的正式
状态，而不是短暂的“理论上不会发生”窗口。详细顺序见 `doc/roadmap/concurrency.md`。

## 必须维持的不变量

1. `AS_DYING` 之后不能创建 mapping 或 attach 新 CPU。
2. `AS_QUIESCENT` 之前不能释放任何页表页。
3. 页表页释放前，所有相关 TLB generation 必须完成。
4. 关闭中断期间不得等待依赖中断处理推进的事件。
5. APIC EOI 不得依赖 process、mapping 或用户返回验证成功。
6. 一个 mapping record 只有一个结构 owner 和一个销毁入口。
7. thread reaper 不直接执行 address-space 物理销毁。

## 分阶段实施

### 阶段 1：同步原语可见化

- 引入 `raw_spinlock_t` 和 `irq_spinlock_t`；
- 保留旧名称兼容，但禁止新代码继续使用；
- 标注 TLB shootdown、scheduler 和 interrupt 路径的上下文要求；
- 为 irq-off 等待和错误锁顺序增加 debug 断言。

### 阶段 2：CPU residency

- address space 增加状态和 CPU residency；
- CR3 切换集中到 attach/detach API；
- 用 residency 替代 scheduler 中散落的 PGD 比较。

### 阶段 3：异步 drain

- process exit 只转换到 DYING 并提交 drain；
- reschedule IPI 使所有 CPU detach；
- 独立 reaper 等待 QUIESCENT 后销毁页表。

### 阶段 4：Mapping ownership

- mapping record 迁入 address space；
- 批量 unmap 和范围 TLB invalidation；
- 删除 `memory_object_unmap_process_first()` 的二次查找协议。

### 阶段 5：并发测试

- 同一 QEMU 内并发启动所有相互隔离的 ring 3 用例；
- 保留线程控制类用例的独立 phase；
- 页数不平衡必须导致 FAIL；
- 增加并发 process exit、mapping/unmapping 和 remote stop 压力测试。

## 当前结论

process/thread 状态机和 deferred reaper 的方向可以保留。需要重构的是 address
space 缺失的独立生命周期，以及锁、IPI、TLB 与资源销毁之间隐含的时序依赖。
在阶段 2 和阶段 3 完成前，不应默认开启全单元并行测试。

## 实施记录

- 阶段 1 已开始：新增 `raw_spinlock_t` / `irq_spinlock_t`，paging 锁已迁移到
  显式 IRQ 语义。
- 阶段 2 已开始：`address_space_t` 已有 ACTIVE、DRAINING、QUIESCENT、DEAD
  状态；process finalization 同时要求 thread_count 为零和 address space
  QUIESCENT。
- CPU residency 暂时仍使用汇编发布的 `active_pgd_paddr/active_pgd_ready` 作为
  保守硬件握手。后续应把这部分封装为 attach/detach API。
- 压测还观察到 `per_cpu->current_thread` 与实际 kernel RSP 所属 stack 不一致。
  scheduler 现在先发布 `sched_next_thread`，再由返回汇编在切换 CR3 的同一位置
  提交 `current_thread`，避免软件 ownership 领先于实际执行上下文。
- capability subtree revoke 现在会继续裁剪已 detached 且失去最后一个 child 的
  ancestor；100 轮测试结束后的页数已从 152/146 恢复为 146/146。
- console 输出属于 irq-off 临界路径，串口 TX-ready 轮询不得无限等待。early serial
  现在使用有界轮询，设备无响应时丢弃当前字符并释放 console lock，避免日志设备
  故障冻结调度、定时器和 IPI。长期应增加 console drop/error 计数，并把常规日志
  改为 per-CPU buffer 加异步 drain。
- 未处理的内核异常不得返回原故障 RIP，也不得直接遍历未验证的 frame RBP。异常终态
  现在保留首个寄存器/CR2/RIP 现场后 `cli; hlt`，避免诊断代码二次 page fault 或普通
  中断重入演变为异常风暴。QEMU 集成测试固定使用 `-cpu max` 覆盖 x2APIC 路径。
- CPU address-space 观察已从 `active_pgd_ready` 迁移为
  `KERNEL/SWITCHING/USER` 三态；汇编在写 CR3 前发布 SWITCHING，写 CR3 后提交
  `active_address_space` 与终态。paging target 和 reaper 已只读这一事实源。
- TLB transaction、mailbox 和 ACK 的无限等待已加有界失败与 target generation/
  address-space 快照。当前仍是全局串行器，尚未完成 per-address-space generation。
- 可恢复 user-copy kernel page fault 现在先完成 fixup，再进入 fatal exception recursion
  guard；此前 guard 泄漏会让同一 CPU 后续被误判为嵌套异常并永久停机。
