# Zero 当前迁移状态

本文只记录当前事实，不保留逐轮 review 流水。历史改动由 Git 追溯；可复用的失效模式和
发布前检查规则统一维护在 `doc/dev/pre-release-review.md`。

## 当前结论

- Phase 0 并发基础、Phase 1 最小 Ring 3 和 Phase 2 capability/多线程代码候选已经完成。
- 当前 dirty tree 的软件与 QEMU Gate 为 **PASS**。
- clean-commit code-candidate manifest 为 **PENDING**。
- 非 OVMF 和真机硬件发布矩阵为 **PENDING**。
- Phase 3 endpoint、immutable memory slice、formal wait registration、一次性 wait token 和 private
  futex 的架构语义已确认；精确 syscall/descriptor/rights/limit 仍待 ABI review，当前只有内部
  `wqueue`/`ipcbuf` 原型且禁止直接公开。用户 waitset 保留到 Phase 6。
- 最新外部复审未发现核心数据结构背离当前设计；主要差距均已标记为 Phase 3 或长期性能目标。
- roadmap 已明确映射长期 `DYING` 到实现 `THREAD_EXITED`，并把内部 `PROCESS_FINALIZING` 归入
  不可逆 teardown；kobject 概念 identity 与完整 deferred-reaper 布局也已区分。
- kobject reaper 已有调用方预算，live lookup 的 lifecycle 线性化成立；suspend 同步域、V1
  process/thread rights 和 retired-slot 观测边界已写入公共/roadmap 契约。

## 已完成能力

- IRQ-safe lock token、ranked lock order 和 debug lockdep。
- per-CPU scheduler、remote reschedule、thread ownership 和 prepare/commit/finish transaction。
- process/thread/address-space 生命周期、operation reference、typed deferred reaper。
- Ring 3、用户异常隔离、user-copy fixup、固定 syscall ABI 和 return-to-user validation。
- memory object whole-object commit、map/protect/unmap、W^X、seal 和页表回收。
- capability table、derive/duplicate/move/close/revoke、quota 和 stale-handle 防护。
- 每 address-space 用户页表锁、共享 kernel paging lock 和 generation-based TLB shootdown。
- buddy、SLUB、kmalloc、EFI memory map、ACPI、APIC/IOAPIC、PCI 和 boot-time AHCI 诊断 Gate。
- fatal IST lane、remote CPU stop ACK、有界 emergency serial 和机器化 release artifact Gate。

## 当前关键协议

### Address Space

```text
ACTIVE -> DRAINING -> QUIESCENT -> DEAD
```

- `active_refs` 同时覆盖 CPU residency 和有界页表操作。
- 最后一个 reference 在发布零值前向 process reaper 交接 ownership。
- return-to-user reader 持续到 CR3/residency 提交完成；exit、protect 和 unmap 使用 writer。
- finalizer 只在 thread、active reference 和 CPU residency 全部静默后释放 PGD。

### Paging/TLB

- 用户低半由每个 `address_space_t::page_table_lock` 保护。
- 共享 kernel 高半和 standalone PGD wrapper 使用全局 `paging_lock`。
- managed user PGD 不得通过自动取得全局锁的 wrapper 修改。
- shootdown 在释放页表 mutation lock 后逐 target 使用 per-CPU mailbox 和 generation ACK。
- odd、switching 或前后变化的 residency snapshot 一律保守选择/刷新，TLB 路径不等待 stable
  snapshot，避免等待被本 IPI 中断的 CR3 commit。
- mailbox/ACK 使用 1 秒 monotonic deadline，并保留 early clocksource 不可用时的固定自旋兜底。
- 空中间页表只在所需 shootdown ACK 后归还 buddy。

### Ownership

- creator、capability、mapping 和 operation 分别持有明确 strong reference。
- `LIVE -> CLOSING -> DEAD` 禁止 closing 后开始新普通操作或发布新 authority。
- last-put 只进入 typed retire queue；物理析构在无 ranked lock 的安全点执行。
- remote mapping 是 target address-space-owned 的 V1 持久效果，source capability close/revoke
  不追溯撤销已提交 mapping。

## 当前限制

- memory object metadata 当前最多 128 页，即 512 KiB；超限返回 `-E2BIG`。
- TLB shootdown 仍逐页、逐 target 同步，性能约为 `O(pages * CPUs)`。
- `paging_lock` 是 raw IRQ-safe lock，尚未进入 ranked lockdep。
- `address_space_t` 仍暴露 PGD；resident CPU mask、per-AS generation、range batching、PCID、CPU
  hotplug 和动态 kernel 顶层传播尚未实现。
- capability derivation 使用全局锁；当前 quota/depth 上限保证有界，但不承诺大规模 SMP 或
  hard real-time。
- AHCI 只做 boot-time IDENTIFY 与 teardown，不绑定设备、不提供块服务。
- `wqueue`/`ipcbuf` 使用全局 ID 且没有 process owner、rights 或 quota；`ipcbuf` 映射固定 RW+NX，
  不存在 executable bypass，但仍绕过 memory-object authority/seal，禁止直接开放给 ring 3。
- weak reference、SLUB adaptive order、通用 object revoke callback 均为后续架构工作。

## 当前验证

- `make build-matrix`：GCC/Clang × Debug/Release PASS；每组 host tests `12/12`，LTO、artifact、
  production test-isolation 和 EFI reproducibility PASS。
- `make release-guest-gate`：30 tests × 100，
  `executed=3000 skipped=0 failures=0 pages=131/131`。
- `make release-interleaving-gate`：30 tests × 10，
  `executed=300 skipped=0 failures=0 pages=131/131`。
- `make release-xapic-gate`：`executed=60 skipped=0 failures=0 pages=132/132`。
- `make run-qemu-relocation-gate`：`executed=60 skipped=0 failures=0 pages=131/131`。
- `make release-error-injection-gate`：AHCI masks `8/16/32` 各执行 30 tests；mask `256` 命中预期
  DMA quiesce fatal-stop。
- 普通 fatal-stop 和 x2APIC/xAPIC partial-AP fatal-stop PASS。
- 所有 `scripts/*.sh` 通过 `sh -n`；`git diff --check` PASS。

## 发布边界

正式 code-candidate 只能在已提交且 clean 的工作树运行：

```sh
make phase2-release-candidate
```

当前工作树未提交，因此不能生成或宣称 clean-commit manifest。

QEMU/q35/OVMF Gate 不替代以下外部证据：

- 非 OVMF UEFI 平台。
- 真机 xAPIC/x2APIC、非零 BSP APIC ID、复杂 MADT/IOAPIC/ISO/SCI 拓扑。
- 真实 AHCI HBA timeout、reset、CR/FR stuck 和掉电/重启。
- DMA/IOMMU containment。

## 下一阶段

1. 提交并在 clean tree 运行 `make phase2-release-candidate`。
2. 并行推进并归档正式硬件矩阵；它不替代也不阻塞已经明确的软件架构工作。
3. Review `doc/dev/phase3-v1-abi.md` 中的 `PROPOSED` 编号、layout、rights 和 limit。
4. 按 `doc/dev/phase-workflow.md` 依次落地公共头文件、底层机制、endpoint 和 futex 实现。
5. 扩大 CPU、mapping 或实时目标前，再实施 resident mask、range shootdown 和 derivation lock 分片。

## 相关文档

- 发布前规则：`doc/dev/pre-release-review.md`
- 当前核心 Gate：`doc/dev/phase2-core-architecture-gate.md`
- 构建发布 Gate：`doc/dev/build-release-gate.md`
- 并发协议：`doc/dev/concurrency-architecture.md`
- 当前能力与阅读入口：`README.md`
- 长期设计：`doc/roadmap/`
- Phase 3 API/ABI：`doc/dev/phase3-v1-abi.md`
- Phase 推进流程：`doc/dev/phase-workflow.md`
