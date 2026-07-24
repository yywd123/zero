# Phase 2 核心架构当前 Gate

> 本表只描述 2026-07-24 当前工作树。`full-module-release-audit.md` 保留的发现时
> 现在时不是当前事实源。每次改变下列状态机、所有权或锁序时，必须先更新
> 本表并重跑对应证据。

## 当前结论

| Gate | 当前状态 | 实现证据 | 验证证据/冻结边界 |
|---|---|---|---|
| Scheduler switch ownership | 该子 Gate 通过 | prepare/assembly commit/next-entry finish 三阶段；READY 不与 `running_cpu` 并存 | `remote_stop`、`multithread`、SMP matrix |
| Scheduler wake/exit terminal ordering | 通过 | 两项 Release 长压测发现的 terminal wake/exit P1 已整改，wake 不再把 EXITED/DEAD thread 重新发布 | 相同 Release 100 轮、10 轮 interleaving 与定向 wake/terminate/exit 竞争通过 |
| Process/thread activation | 通过 | 首个 `thread_start()` 在 scheduler/process/page-table 事务中复验 context 并提交 `INERT -> ACTIVE` | `start_revalidate`、`cap_install_fail`；`PROCESS_START` 保留编号但返回 `-ENOTSUP` |
| Process/address-space teardown | 通过 | `ACTIVE -> DRAINING -> QUIESCENT -> DEAD`；operation/CPU residency 共用 PGD stable reference；finalizer 只在 thread/ref 归零后运行 | `remote_map_gate`、`sparse_pt_reclaim`、页计数闭合 |
| Kobject operation lifecycle | 通过 | 不可逆退出点发布 `LIVE -> CLOSING`；普通 lookup 只取 LIVE ref，inspect 可保留终态记录 | `capability_probe`、`memory_op_gate`、`dead_inspect` |
| Capability table destroy | 通过（有存活前置） | destroy 与 table operation 由 derivation/table locks 排序；已返回 operation ref 不再访问 table | `capability_probe` 覆盖 parent table destroy 后 descendant 保留、held inspect ref 与 destroy 解耦。table 嵌入内存必须活到所有 API 调用者离开 |
| Capability derivation serialization | 正确性通过，性能冻结 | 全局 derivation lock 保证 derive/move/revoke/destroy 不观察到半提交 lineage；depth=64、authority nodes=256、table quota=256 给出硬上限 | Phase 2 不宣称 hard real-time/大规模 SMP，不提高上限。扩展前必须按 authority root 分片并重建 revoke latency Gate |
| Memory-object ownership | 通过 | 已删除 `process_adopt_memory_object`/owner list；creator、capability、mapping、operation 只通过 kobject ref 表达所有权 | bootstrap map/install 后显式释放 creator ref；process finalizer 不再按资源类型析构 |
| Remote mapping authority | 通过（V1 效果语义冻结） | 提交同时需 memory `MAP` 和 target process `MAP_MEMORY`；mapping 成为 target address-space-owned 记录并持有 object ref | source close/revoke 不追溯撤销已提交 mapping；`remote_map_gate` 锁定该语义。单 mapping revoke 需新 mapping kobject/handle，不得静默改写 V1 |
| Paging/TLB lock domain | 通过 | 用户低半使用 per-AS `page_table_lock`；kernel/shared 和 standalone wrapper 使用 `paging_lock`；odd/变化中的 residency 保守选为 target/flush | 新增 `remote_tlb` 证明 remote ACK 和 EXEC 撤销；30 项完整 Gate 通过，resident mask/range batch 延后 |
| Syscall authority/ABI | 通过 | 固定宽度 descriptor、独立 ABI state、R10 arg4、self-exit 直接消费外层 frame | host syscall ABI test + ring3 smoke/return-fault tests；未来扩展使用新编号/版本 |

## 锁序与事实源

```text
wait queue(5)
  -> scheduler(10)
  -> process.state(20)
  -> address_space.lifecycle(25)
  -> memory_object(30)
  -> address_space.page_table(40)
  -> capability.derivation(60)
  -> capability.table(70; 同 rank 多实例按地址递增)
```

- scheduler queue 和 `running_cpu` 的事实源是 `sched_lock`。
- process state/thread membership 的事实源是 `state_lock`。
- address-space drain/ref gate 的事实源是 `lifecycle_lock`。
- PTE 和 address-space mapping index 的事实源是 `page_table_lock`；object mapping index
  必须与 object lock 一起作为同一页表事务修改。
- capability entry 的事实源是 table lock，lineage 的事实源是 derivation lock。

## 本轮定向验证

- Debug 全量构建：已通过。
- Host tests：12/12 测试组通过。
- 4-vCPU QEMU short matrix：seed=3、inject=0、2 iterations，当前 30 项用例共执行
  60 次，0 skip/failure，buddy 页计数 `131/131`。
- 新增 `remote_tlb` 会确认目标 address space 已在远端 CPU 运行，撤销代码页 EXEC 后目标
  mailbox ACK 推进，远端随后以用户 `#PF` 退出。
- emergency UART record 共享预算后的普通 fatal-stop 和双模式 partial-AP Gate 通过。
- Release 100 轮：30 项共 `executed=3000 skipped=0 failures=0 pages=131/131`。
- Release interleaving：10 轮共 `executed=300 skipped=0 failures=0 pages=131/131`。
- xAPIC 与 relocation 各 2 轮、`executed=60 skipped=0 failures=0`；AHCI masks
  `8/16/32` 各完成 30 项，mask `256` 命中预期 quiesce fatal-stop。
- 更广的 compiler/artifact、AHCI、fatal-stop 与硬件边界由对应发布 Gate 独立记录。
