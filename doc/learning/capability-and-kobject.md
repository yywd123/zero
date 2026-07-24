# Capability 与 Kernel Object

本文解释当前 Phase 2 capability table、derivation tree 和 kobject strong reference
如何协作，以及 duplicate、derive、move、close、revoke 的区别。

## 解决什么问题

用户态不能把 PID、物理地址或内核指针当作权限。每个 process 因此拥有独立的
capability table，用户只持有一个 64-bit handle。内核在每次操作时重新从 table entry
读取 object type、rights 和 flags。

主要代码：

- `include/kernel/capability.h`：handle、entry 状态和公共操作契约。
- `src/kernel/capability.c`：slot 分配、lookup、duplicate 和 move。
- `include/kernel/kobject.h`、`src/kernel/kobject.c`：公共 strong reference 生命周期。
- `src/mm/memory_capability.c`：memory object 如何通过 capability 使用。

## Handle 与 Entry

Handle 使用固定的 32+32 布局：

```text
high 32 bits: generation
low  32 bits: slot
```

handle 本身不包含可信的 type 或 rights。lookup 会执行：

```text
解码 slot + generation
    -> 找到当前 process 的 entry
    -> 检查 generation 和 slot state
    -> 检查 object type
    -> 检查 required rights
    -> 普通操作检查 object lifecycle == LIVE
    -> 取得 operation strong reference
```

process/thread inspect 使用独立 inspect lookup：它执行相同的 handle、type 和
rights 检查，但允许 lifecycle 已是 DEAD/CLOSING 的记录，并在读取期间
取得 strong reference。因此普通 terminate/map 等操作仍会拒绝死亡对象，
supervisor 则可以通过 inspect 观察最终 process/thread state。

Slot 关闭后可以复用，但每次复用必须增加 generation。旧 handle 因 generation mismatch
返回 stale error，不会命中新安装的 object。由于 syscall 使用“非负成功值、负 errno”约定，
有效 generation 上限是 `INT32_MAX`；达到上限的 slot 进入 `RETIRED`，不再复用，保证
handle 的 bit 63 始终为 0。

当前 handle ABI 允许 32-bit slot，但 table 实现只开放 `CAP_TABLE_MAX_SLOTS` 个 slot。
这是当前内部容量限制，不改变 handle 格式。当前 table 只统计 OCCUPIED quota；达到 generation
上限的 slot 会永久进入 `RETIRED`，但尚未单独统计 retired 数量或提供接近耗尽告警。

Phase 2 thread control rights 已固定为 START、SUSPEND/RESUME、TERMINATE 和 INSPECT。process
right bit 18 与历史 `PROCESS_START` syscall 编号是永久 reserved encoding，不属于可授予的
`CAP_RIGHT_PROCESS_ALL`，对应 syscall 返回 `-ENOTSUP`。

## Strong Reference

`kobject_t.strong_refs` 保证 object 内存仍然存在，但不保证具体操作仍被允许。
对象 lifecycle 和 object 自身状态仍需独立检查。

`kobject_try_get_live()` 的职责是把“operation 是否在 CLOSING 发布前开始”线性化，而不是冻结
concrete object 的全部业务状态。它成功后，process/thread/memory 等操作仍必须在各自同步域中
检查具体 state；这是分层状态机，不是遗漏的第二次通用 lifecycle 检查。

常见引用关系：

```text
object create
    -> 初始 reference

capability_install
    -> derivation node reference；entry 记录 node 的当前位置

capability_lookup
    -> operation reference

capability_close
    -> detach 当前 entry；node 无 entry 且无 children 时才剪枝并释放 reference

operation 完成
    -> kobject_put(operation reference)
```

每个 derivation node 持有一份 object strong reference。entry 本身不单独持有引用，因此关闭
仍有 descendants 的 parent entry 不会立即减少引用；lineage node 会保留到最后一个 child
关闭或 subtree 被 revoke。lookup 成功返回的 operation reference 必须由调用者
`kobject_put()`，否则 object 会永久保留。non-hosted 内核的最后一次 put 先进入公共 retire
queue，再由 `kobject_reap()` 调用 object 的 `release` 回调。

## Duplicate 与 Move

Duplicate 在同一 table 创建新 entry：

- source 保持有效。
- 新 entry 引用同一个 object。
- rights 和 flags 只能减少，不能扩大 authority。

Move 在两个 table 之间转移 entry：

```text
验证 source
    -> 在 target 预留 slot
    -> 成功：安装 target 并清除 source
    -> 失败：回滚 target，source 保持不变
```

两个 table 按地址顺序加锁，因此并发的 A→B 和 B→A move 不会形成 ABBA 死锁。

## Revoke

`capability_revoke()` 使目标 node 与全部 descendants 失效，但不影响 ancestor 或 sibling。
全局 derivation lock 内先标记并隔离 subtree root，再遍历 subtree；遍历过程中按统一
锁顺序逐个取得目标 table lock，清除 entry 并把待释放 node 加入 cleanup list。
derivation lock 释放后才执行 object reference 和 node 内存清理，因此 table teardown
不会与 revoke 并发访问已经释放的 leaf 或 derivation node。
树深限制为 `CAP_DERIVATION_MAX_DEPTH`，table slot 数也有硬上限。

Close 与 revoke 不同：close 只移除当前 entry。即使 parent entry 已 close，仍存在的 child
会继续持有 lineage 和 object reference，直到自身 close 或被 ancestor subtree revoke。

## 当前限制

- memory、process 和 thread 已接入 capability-backed construction 与操作；
  terminate、inspect、derive、move 等入口已接入 syscall dispatcher。
- table 当前是容量受限的固定 root + 按需 leaf，而不是完整 32-bit 稀疏 radix namespace。
- revoke cleanup 当前仍同步完成，全局 derivation lock 覆盖 subtree 关系遍历和 entry
  摘除，但不覆盖 object/node 的实际释放；object-specific revoke callback 和 deferred
  batch 尚未接入。
- process teardown 调用 table destroy 前，依赖上层先停止新的 capability operation。

继续阅读：

- `doc/roadmap/capability.md`：长期 capability 设计。
- `doc/learning/process-and-thread.md`：process 生命周期和 teardown。
- `doc/learning/virtual-memory.md`：memory object 与 mapping。
