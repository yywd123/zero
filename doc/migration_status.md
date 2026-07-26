# Zero 当前迁移状态

本文只记录当前事实，不保留逐轮 review 流水。历史改动由 Git 追溯；可复用的失效模式和
发布前检查规则统一维护在 `doc/dev/pre-release-review.md`。

## 当前结论

- Phase 0 并发基础、Phase 1 最小 Ring 3 和 Phase 2 capability/多线程代码候选已经完成。
- Phase 3 clean commit `f58ca021186dadab535547077a1c2e1b4e395d56` 的软件与 QEMU Gate 为 **PASS**。
- 对应 milestone snapshot 已归档到
  `milestone-snapshots/f58ca021186dadab535547077a1c2e1b4e395d56/`。
- 非 OVMF 和真机硬件发布矩阵为 **PENDING**。
- Phase 3 V1 的 syscall `25..34`、descriptor、rights 和 object type ABI 已冻结并在该里程碑完整
  开放：memory slice `25`、bounded endpoint create/send/receive/shutdown/inspect `26..30`、wait-token
  create/cancel `31/32`、process-private futex wait/wake `33/34`。
- Endpoint WAIT支持absolute monotonic deadline、一次性cancel token和attachment source incarnation
  dependency；deadline、endpoint/futex source、unmap/process death和thread teardown竞争同一formal wait
  terminal CAS。用户waitset、notification、call和completion仍保留到Phase 6。
- 最新外部复审未发现核心数据结构背离当前设计；主要差距均已标记为 Phase 3 或长期性能目标。
- roadmap 已明确映射长期 `DYING` 到实现 `THREAD_EXITED`，并把内部 `PROCESS_FINALIZING` 归入
  不可逆 teardown；kobject 概念 identity 与完整 deferred-reaper 布局也已区分。
- kobject reaper 已有调用方预算，live lookup 的 lifecycle 线性化成立；suspend 同步域、V1
  process/thread rights 和 retired-slot 观测边界已写入公共/roadmap 契约。
- Phase 4.0 clean commit `88d9a93d346bc8ddbdd04d3658ddbad586214a96` 已完成kernel mechanism和
  userspace core candidate：resource domain、`PROCESS_CREATE_V2`、`THREAD_CREATE` V2 initial
  arguments/FS base、stable `PROCESS_WAIT`、owner-bound endpoint V2、production init bootstrap、
  registry状态机/codec/worker core和restart-backoff policy。通用spawn service、native loader、registry
  endpoint loop和真实supervisor lifecycle属于Phase 4.1，不计入该snapshot。milestone snapshot已归档到
  `milestone-snapshots/88d9a93d346bc8ddbdd04d3658ddbad586214a96/`。

## 已完成能力

- IRQ-safe lock token、ranked lock order 和 debug lockdep。
- per-CPU scheduler、remote reschedule、thread ownership 和 prepare/commit/finish transaction。
- process/thread/address-space 生命周期、operation reference、typed deferred reaper。
- Ring 3、用户异常隔离、user-copy fixup、固定 syscall ABI 和 return-to-user validation。
- memory object whole-object commit、map/protect/unmap、W^X、seal 和页表回收。
- capability table、derive/duplicate/move/close/revoke、quota 和 stale-handle 防护。
- immutable memory slice及现有map/protect/unmap适配；独立resource account、creator-owned endpoint
  registry、bounded endpoint queue、blocking/nonblocking send/receive、COPY/MOVE attachment escrow、
  source close/move/revoke dependency和owner-death shutdown。
- Absolute monotonic deadline queue、一次性wait-token cancel、single-owner formal-wait cleanup以及
  process-private aligned 32-bit futex；futex key使用不可复用address-space identity+VA，unmap range
  index在mapping mutation中清除旧waiter。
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
- 当前只支持四级分页并在boot早期拒绝`CR4.LA57`；已删除会误导为部分支持的五级页表分支。未来
  LA57必须重新设计PML5 user/kernel root边界，不能复用四级PML4 `[256,511]`复制逻辑。
- capability derivation 使用全局锁；当前 quota/depth 上限保证有界，但不承诺大规模 SMP 或
  hard real-time。
- AHCI 只做 boot-time IDENTIFY 与 teardown，不绑定设备、不提供块服务。
- `wqueue`/`ipcbuf` 使用全局 ID 且没有 process owner、rights 或 quota；`ipcbuf` 映射固定 RW+NX，
  不存在 executable bypass，但仍绕过 memory-object authority/seal，禁止直接开放给 ring 3。
- weak reference、SLUB adaptive order、通用 object revoke callback 均为后续架构工作。
- 新增formal wait source或实现wait-many/waitset前，必须把当前thread stack-local cleanup编排迁移为
  独立、引用计数的wait operation；scheduler不能继续增加对source/deadline/dependency析构的认识。
- 扩大endpoint capability attachment或增加第二种transport前，必须把当前transport-owned batch
  transaction迁移为capability-owned opaque escrow object，禁止新增capability node到transport storage
  的反向裸指针。
- 第二种owner-bound kobject出现前，应以通用lifetime anchor/death subscription替代process中的
  object-type-specific owner list。
- Phase 3只实现private futex；shared/PI/robust/requeue/wake-op仍未开放。Endpoint不提供waitset、async
  call、reply capability或completion object，这些属于Phase 6。
- Deadline由当前100 Hz APIC timer驱动，首次实现保证不提前到期但可能在下一个timer tick完成；若以后
  需要更细粒度，再评估one-shot/TSC deadline优化，不改变absolute deadline语义。

## 当前 Phase 3 验证

- Host tests：`21/21`，含resource account、formal wait cleanup ownership、deadline、wait-token、memory
  slice、endpoint waiter、capability dependency/table teardown、adapter和private futex key。
- 永久QEMU表为`42 tests`。Release 100轮：`executed=4200 skipped=0 failures=0 pages=131/131`；Release
  injection mask `7` 10轮Gate连续通过，并另有30轮`executed=1260`压力通过。
- 1/2/8 CPU Release注入各5轮：单核`executed=170 skipped=40 failures=0 pages=67/67`，remote-only项目
  按设计skip；2核和8核均`executed=210 skipped=0 failures=0`，pages分别`88/88`、`216/216`。
- xAPIC Release 2轮与EFI relocation 2轮均`executed=84 skipped=0 failures=0`；四组合GCC/Clang x
  Debug/Release build、LTO、artifact test-isolation和EFI reproducibility通过。
- Ring3 Phase 3覆盖nonblocking基础、blocking endpoint实际send/receive wake、expired/future timeout、
  cancel、shutdown/owner death、EMSGSIZE/copyout retry，以及futex mismatch/token ordering、FIFO/count、
  unmap/remap ABA、同VA跨address-space隔离和thread/process death cleanup。
- Gate中关闭了formal-wait双cleanup ownership、process exit/user-return barrier、futex invalidation reader
  cycle，以及关中断syscall等待user-return writer时无法响应TLB mailbox的进展环；后者现在协作服务
  本CPU pending TLB request，仍保留完整target/PGD校验和ACK。

## 当前 Phase 4.0 候选验证

- Host tests：`24/24`，新增resource domain、registry/spawn/supervisor V1、capability MOVE层级
  accounting和Phase 4 fault transaction model。
- `88d9a93` snapshot的永久QEMU表为`50 tests`；当前新增thread/address-space独立回收回归后为
  `51 tests`。该snapshot的Release 4 CPU、mask `7` 20轮：
  `executed=1000 skipped=0 failures=0 pages=131/131`。
- Release topology：1 CPU `executed=40 skipped=10 failures=0 pages=67/67`，skip集合严格限定为
  10个`min_cpus=2`项目；2/4/8 CPU均`executed=50 skipped=0 failures=0`，pages分别为
  `88/88`、`131/131`、`216/216`。
- Phase 4 fault Gate：host `hook_hits=fff`、QEMU `hook_hits=3ff`，production artifact isolation通过。
- GCC/Clang x Debug/Release build matrix、LTO、production init静态契约、ELF/PE artifact检查与EFI
  双转换可复现性通过。
- Production init由tracked NASM+C源码构建，实际链接registry core和restart-backoff policy；exact-hash production
  EFI在TCG下启动，普通child不能使用bootstrap-only `DEBUG_WRITE`，init输出唯一ready marker后通过
  futex阻塞。该Gate只证明bootstrap和core smoke，不证明registry/spawn/supervisor service loop。

## Phase 2 历史验证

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

阶段性 milestone snapshot 只能在已提交且 clean 的工作树运行：

```sh
make milestone-snapshot
```

Phase 3 milestone snapshot已绑定clean commit `f58ca021186dadab535547077a1c2e1b4e395d56`；后续代码
修改只有重新提交并完整运行该命令，才能生成新的里程碑快照。

QEMU/q35/OVMF Gate 不替代以下外部证据：

- 非 OVMF UEFI 平台。
- 真机 xAPIC/x2APIC、非零 BSP APIC ID、复杂 MADT/IOAPIC/ISO/SCI 拓扑。
- 真实 AHCI HBA timeout、reset、CR/FR stuck 和掉电/重启。
- DMA/IOMMU containment。

## 下一阶段

1. 按Phase 4.1继续推进受限native image loader、production registry endpoint loop、真实process-wait
   supervisor和服务拆分。
2. Phase 4.1应让integration guest复用production userspace runtime；kernel harness只保留fault injection、
   timeout、leak和底层invariant观察，不再充当registry actor/backend。
3. 并行推进并归档正式硬件矩阵；它不替代也不阻塞已经明确的软件架构工作。
4. waitset/call/completion仍保留到Phase 6，并以前述wait operation重构为前置Gate。
5. Syscall interception和外部ABI兼容只保留已确认roadmap设计，等待Phase 6、VFS和service前置机制。
6. 扩大 CPU、mapping 或实时目标前，再实施 resident mask、range shootdown、kernel paging lock-domain
   cleanup和derivation lock分片。

## 相关文档

- 发布前规则：`doc/dev/pre-release-review.md`
- 当前核心 Gate：`doc/dev/phase2-core-architecture-gate.md`
- 构建发布 Gate：`doc/dev/build-release-gate.md`
- 并发协议：`doc/dev/concurrency-architecture.md`
- 当前能力与阅读入口：`README.md`
- 长期设计：`doc/roadmap/`
- Phase 3 API/ABI：`doc/dev/phase3-v1-abi.md`
- Phase 4 API/ABI：`doc/dev/phase4-v1-abi.md`
- Phase 推进流程：`doc/dev/phase-workflow.md`
