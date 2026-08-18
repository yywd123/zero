# 实施阶段与验收 Gate

KARCH-011同步修订状态：`CONFIRMED; EFFECTIVE`

条件边界：当前实现阶段、历史checkpoint和Gate事实始终有效；最终确认前，Phase 3/4中的KARCH-011长期成熟度解释及Device稳定分叉硬件
顺序只作候选。精确原子采用/取代集合见`doc/architecture/kernel-architecture.md`第11节矩阵。

本文将已确认架构转换为单人可持续推进的小阶段。每阶段必须自动验证后才能进入下一阶段。
当前文档中的历史commit、测试数字和实现状态只属于阶段证据，不会覆盖
`microkernel-boundary-audit.md`、专题roadmap或`doc/status/`中的长期边界；发生冲突时，先完成边界review，
再更新阶段顺序，不得用阶段完成倒推架构已确认。

## Phase 0：Concurrency Gate（已闭合，持续回归）

本阶段的权威验收条件见 `concurrency.md`。历史 gate 曾关闭，随后 Release 长压测复现两项
scheduler terminal wake/exit P1 并重新打开。两项 P1 现已整改；相同 Release 100 轮、10 轮
interleaving、fatal-stop 与 xAPIC fallback 均通过，所以当前代码候选的 Concurrency Gate 已
重新闭合。真机和固件支持矩阵仍是独立发布边界，不能由 QEMU 软件 Gate 代替。

- 完成安全 QEMU runner、guest success/panic/watchdog debug-exit。
- 建立 kobject strong reference、`LIVE/CLOSING/DEAD` 和 operation reference。
- 建立 typed bounded deferred reaper。
- 修正每 CPU TSS deny-all IOPB、idle stack和 `#DF/NMI/#MC` IST。
- 保持现有 SMP ownership、wait/wake、IPI和TLB shootdown回归测试。

验收：

- close-vs-operation无 UAF。
- last-ref可在不安全 context排队并最终清理。
- 四核自动测试能成功、panic或watchdog自行退出。
- xAPIC/x2APIC 与 1/2/4/8 CPU matrix 均完成 SMP 生命周期和 TLB 压测。
- address-space residency、dispatch transaction 和 retire/grace/reclaim 不变量均由
  debug assertion 与自动测试验证。

## Phase 1：最小 Ring 3

- 拆分 process、thread、address space。
- 实现每 thread 32 KiB kernel stack与 guard。
- 实现用户 page table、固定 48-bit user range、NX/W^X。
- 实现 RAM memory object create/commit/map/protect/unmap。
- 实现 executable range seal。
- 实现 user-copy exception fixup。
- 实现 `0x80` DPL3 syscall、完整 frame和集中 return validation。
- 实现 minimal bootstrap descriptor和首个 ring 3 test process。
- 实现 user fault -> process teardown。

最小用户 syscall：

```text
debug_write
thread_yield
thread_exit
process_exit
```

process/thread/memory construction 初期可以由内核测试 helper和 init bootstrap path调用同一可信内部实现；正式用户 capability API在 Phase 2完整开放。

验收：

- ring 3 程序可 syscall、yield和退出。
- 不能访问 kernel half、执行 stack或写 sealed code。
- bad user pointer返回 `-EFAULT`。
- 用户 `#PF/#UD/#GP` 只结束目标 process，其他 CPU继续运行。

## Phase 2：Capability 与多线程

- 实现两级稀疏 cap table、32+32 handle和 quota。
- 实现 duplicate/derive/move/close/revoke transaction。
- 实现 derivation tree和 bounded revoke cleanup。
- 正式开放 process/thread/memory construction rights和 syscalls。
- 实现多线程 start、safe-point preemption、exit和多原因 suspend token基础。
- 实现 eager FXSAVE-compatible xstate context switch。

验收：

- stale handle永不命中新 object。
- move失败源 authority不变。
- 同一 thread永不在两个 CPU运行。
- 最后 thread退出自动结束 process。

历史状态（Phase 2 闭合时）：核心阻断项已整改；新增 remote TLB 定向测试后当时的表为 30 项，host
12/12、Release 100 轮 `executed=3000 skipped=0`、interleaving 300 次、AHCI、relocation、xAPIC、
fatal-stop 与双模式 partial-AP 均已按当时测试表复验，软件/QEMU Gate 为 **PASS**。这里不宣称
Phase 2 已正式发布：非 OVMF、多 IOAPIC、非零 BSP
APIC ID、xAPIC/x2APIC 真机和真实 AHCI 异常等硬件证据也仍未完成，正式 manifest 还要求 clean
已提交候选。

## Phase 3：Endpoint、Wait 与 Futex（historical V1 Gate closed; active epoch 1）

Phase 3 V1 endpoint、blocking wait/cancel、immutable memory slice和private futex在clean commit `f58ca02`完成
software/QEMU Gate和milestone snapshot；该段只描述历史checkpoint。Active native接口现为Experimental
Memory Slice、Endpoint和Wait epoch 1；历史低编号当前不分派，精确契约见
`doc/abi/experimental/ipc.md`与`doc/abi/experimental/wait.md`。KARCH-011最终确认时，这些历史编号按其生命周期证明永久占位或在满足
完整复用条件后处置。旧`wqueue`和`ipcbuf`原型已在其正式替代物
完成后物理退役；用户waitset、notification、call和completion保留到Phase 6。

前置 Gate：

- 在 clean、已提交的前置 commit 上完成 `make milestone-snapshot` 和快照归档。
- 完成 fault-safe `copy_to_user` 和 receive result-delivery 设计。
- 完成 capability batch prepare/commit/abort 与 message escrow 设计。

实施顺序：

- 实现每 thread 单 active formal wait registration、deadline 和一次性 wait-token cancel。
- 实现 immutable memory-slice kobject，强制 offset/length 和 maximum protections。
- 实现 capability-backed bounded nonblocking endpoint queue。
- 实现 inline message 和 capability/memory-slice attachments transaction。
- 增加 blocking send/receive + absolute monotonic deadline。
- 实现 private 32-bit futex wait/wake 和 unmap waiter index。
- 实现 endpoint shutdown、authority revoke 和 process/thread teardown cleanup。

Phase 3 不实现用户可见 waitset、notification、async call 或 completion；这些保留在 Phase 6。
receive memory attachment 只安装 slice capability，不自动建立 mapping。

验收：

- queue full/empty、timeout、cancel、close竞态不丢 wake。
- message与attachments全有或全无。
- futex compare mismatch不睡眠，unmap/process death可清 waiter。
- receive output fault不发布 target capability，也不消费 message。
- memory slice不能扩大range或mapping protections。
- cancel-before-arm不丢失，wait token不可复用，terminal event只有一个winner。

## Phase 4.0：Init Mechanism 与 Registry Core（historical V1 milestone）

- Historical V1 ABI、resource/factory authority、descriptor、limits、teardown和测试Gate见
  `doc/abi/checkpoints/phase4-v1.md`；新增 syscall 从35开始，既有 `THREAD_CREATE`/`ENDPOINT_CREATE` 使用
  descriptor V2扩展。
- 启动独立ring 3 production init并安装bootstrap self capabilities。
- 提供组合spawn所需的resource-domain、process/thread construction、memory、capability、endpoint和
  process-wait机制。
- 实现registry wire codec、single-actor状态机、worker backend接口、watch/overflow、generation和
  immutable rescan result core。
- 实现有界restart-backoff policy primitive。
- spawn/bootstrap descriptor只保留opaque process ABI/personality token；本阶段未实现syscall interception时只接受
  native Zero identity。任何native hostcall fast path不进入该descriptor，必须等待独立contract。

验收：

- spawn失败不留下已运行半进程。
- provider death自动撤销publication。
- restart后旧session不指向新实例。
- spawn和registry不新增内核策略syscall；registry control protocol不扩大Phase 3 endpoint attachment
  allowlist。

Phase 4.0不声称存在通用spawn service、native image loader、registry control endpoint/service loop、
process-wait supervisor orchestration或observability service。clean commit `88d9a93`和对应snapshot只证明
kernel mechanisms、production bootstrap、userspace core及测试场景。

## Phase 4.1：Production Spawn、Registry Service 与 Supervision（historical milestone; active epoch 1）

- 已建立共享freestanding userspace runtime、受限native image解析/装载和唯一production
  `spawn_transaction`提交/回滚路径；production init与QEMU integration复用同一userspace组件。
- 当前Construction、Wait、Native Image和Registry原生应用编程接口（API）使用实验纪元1身份；Spawn使用实验API纪元1身份。Registry
  Wire V1与Native Image Wire V1是当前字节格式名称，兼容承诺登记没有对应稳定基线。KARCH-011最终确认时，Phase 4.1完成、生产环境使用
  和验证关卡通过都不能自动建立稳定分叉。
- 该历史检查点曾分配`CLOCK_MONOTONIC=38`和基于描述符的`PROCESS_INSPECT=39`。当前
  `CLOCK_MONOTONIC=38`仍是实验主线分配，`PROCESS_INSPECT`已迁移到Construction纪元1的
  `0x7f000202`实验分配；Spawn仍在启动前固定进程身份，不依赖仅供集成测试使用的探针。
- `CLOCK_MONOTONIC=38`没有对应稳定分叉记录，当前未复用或重解释；已移除低编号`9..14`、`20..37`和`39`当前不分派并在分配清单中保持占用。
  KARCH-011最终确认时，其永久占位/复用条件及“历史里程碑和生产环境使用不产生稳定义务”解释按生命周期候选生效。
- production registry actor使用每个enrollment一对单向endpoint（request SEND -> RECEIVE、reply SEND
  -> RECEIVE），request只携带descriptor token；actor映射只读slice并形成actor-owned
  snapshot后再dispatch，不信任跨capability-table裸handle。
- production闭环已完成publish/connect、provider death撤销、process wait、bounded restart和generation 2
  republish；旧session/旧listener保持关闭，不重定向到新provider。
- supervisor lifecycle使用nonblocking `PROCESS_WAIT` poll；terminate、unenroll、source/target capability close
  和失败补偿均可形成有界、可重试cleanup debt，已提交业务状态不因cleanup close失败回滚。
- watch/overflow/rescan core、wire codec、host worker transaction和immutable result-slice事务已完成；当前
  production ready smoke未发送真实`WATCH_CREATE`/`RESCAN`，因此不把该smoke记作production
  watch/rescan端到端证据。
- integration userspace复用production runtime/native image/spawn/registry actor/supervisor runtime；静态
  isolation Gate禁止production kernel/service依赖integration harness，kernel harness只保留fault injection、
  transport驱动和invariant观察。
- Phase 4.1没有引入waitset。ready前仍以固定同步调度一次处理一个enrollment，后台poll/worker数量保持
  固定上限；扩大并发registry/watch/lease处理必须先通过Phase 6 waitset gate。
- observability service未在本阶段启动，不属于Phase 4.1完成范围。

验收：

- init通过共享spawn core创建真实provider和client。
- provider经真实endpoint publish，client经真实endpoint connect并完成一次通信。
- provider death自动撤销publication，supervisor等待稳定exit record后创建新process和新generation。
- 旧session不静默指向新provider；失败路径capability、mapping、process和resource charge回到基线。

clean commit `3fd9aca32dc7d19fbc4c8654fce2c9d959df52f2`已通过完整software/QEMU Gate并归档
milestone snapshot。该状态不宣称非OVMF或真机硬件验证。

## Phase 5：Device 基础与第一个 Driver（Experimental epoch 1 active）

Phase 5 Device V1曾完成重要机制与Gate，但其公共workflow暴露了nested descriptor、逐资源derive、手工
rollback和kernel实现泄漏，因此已经`SUPERSEDED`并物理退役，不提供compatibility alias或可执行regression lane；
下列V1实现说明与数字均为历史背景，不描述active ABI。

- 第一纵切当时建立了environment-independent、固定容量、无malloc的可信device/resource snapshot和claim core；源码现已删除，
  历史精确ABI与host Gate见
  `doc/abi/checkpoints/phase5-device-v1-superseded.md`。
- 第一纵切已实现stable identity+generation、typed resource descriptor、isolation/reset/shared dependency
  安全闭包、绑定epoch/member/reason/owner/expiry的proposal capability、一次性accept、exclusive owner、stale/tampered/
  subset拒绝、revoke/driver-death generation更新与resource cleanup plan。
- resource derivation只允许descriptor子范围与rights衰减；kernel adapter通过不可委托的一次性proposal
  capability完成accept，并把claim同时绑定manager authority lineage与driver lifetime owner。
- 历史V1 production和integration复用固定容量ring3 manager、shared spawn和driver image，已完成两代synthetic
  register lifecycle以及COM2真实mediated PIO loopback；不开放裸port或TSS direct IOPB。
- 历史V1 MMIO机制实现了typed resource、专用UC/NX user mapping、address-space teardown和SMP TLB
  shootdown撤销；当时的Integration fixture只验证paging/revoke，production另以quarantined QEMU VGA BAR0
  末页执行真实ring3 load/store。
- claim revoke采用`prepare -> REVOKING cleanup debt -> commit`。硬件/映射cleanup完成前不推进generation，
  不允许derive、operation或reclaim；owner或manager death都进入同一有界reaper路径。
- 历史V1 COM2 IRQ3 masked route、external vector、IRQ resource和ring3 sequence协议已闭环；当时的SMP4
  release integration与production exact marker通过。该状态只声明QEMU软件证据，不替代真机IRQ delivery矩阵。

验收：

- 裸 port/physical address请求无法授权。
- claim扩大明确可见且原子。
- driver death后PIO/MMIO/IRQ全部失效，设备可重新绑定。

当前Experimental Device epoch 1历史状态与证据边界（不构成替代架构authority）：

- Epoch 1历史实现曾包含Catalog/Scan/View、Proposal/Receipt、atomic claim commit、bundle和typed PIO/MMIO/IRQ；
  这些workflow object不进入替代Device ABI authority。
- Active host aggregate及普通Debug/Release kernel/EFI build已验证；旧Device V1 host数字只作为checkpoint历史证据。
- Production ready smoke验证Experimental Catalog open、COM2 PIO/IRQ claim lifecycle、VGA MMIO claim lifecycle、
  exact marker、EFI hash与QMP退出。
- 默认active integration当前运行`51/51`测试，其中2项直接覆盖Experimental Device epoch 1；Bochs VGA publisher和
  profile backend退役后，对应case已从catalog移除。此前56项表的`5600/5600`和54项表的`5400/5400`均为历史证据。
  Device V1 regression profile、构建宏和synthetic payload均已删除。更早的`58/58`、`57/57`、`114/114`、
  interleaving、release和topology数字都是superseded V1机制历史证据，不作为active phase证据。
- 当前证据不外推到DMA、IOMMU、任意PCI BAR或真机IRQ delivery，也不建立稳定分叉。替代graph/Catalog/interrupt
  contract未完成。Clean milestone
  仍为`PENDING`，因为当前工作树包含未提交修改；没有完成硬件发布确认。

## Phase 6：Async Call、Completion 与 Waitset

当前状态：**implementation and software/QEMU acceptance closed; Storage/Manifest Bootstrap runtime profile、外置payload和
Ring 3 supervisor spawn slices implemented**。Seed、iterations、named injection selection、focused profile和首个smoke payload已脱离kernel
artifact；长期运行的用户态COM2 UART service也已完成Device、Waitset、Registry和Supervisor组合闭环。当前仍不是完整硬盘
VFS、block service或任意userspace文件加载；Phase 7 Stage 1 VT-d deny-all activation虽已部分接入production boot路径，但
authority、fault语义和evidence Gate尚未闭合，因此仍未验收。Operational graph/Catalog/interrupt前置contract同样尚未完成。接口仍为experimental，
不构成稳定分叉或真机硬件声明。

Phase 6.0 stage 2状态：**implemented, Endpoint migration complete**。

- 已实现quota-backed、非kobject、独立分配和引用计数的internal `wait_operation`，以及packed terminal
  result/detail CAS、participant attach/settle、deferred detach/retire和pointer-based scheduler API。
- `PROCESS_WAIT`已迁移为derived heap operation；process source、deadline、wait token和capability dependency使用
  operation-aware并行入口。thread death、source completion、timeout、cancel和revoke共享一个terminal winner。
- 用户Wait ABI未改变；Experimental Endpoint blocking send/receive已迁移为derived
  `endpoint_wait_operation`。operation持有endpoint、descriptor snapshot、token、deadline和send attachment frozen
  authorities/dependencies；blocked send不保留prepared batch transaction，wake后重新prepare并保持COPY/MOVE原子提交。
- Endpoint source collection使用operation reference和participant settlement，detach在callback持有settlement时非阻塞；
  scheduler thread death只执行generic abandon。Endpoint legacy stack-local cleanup adapter已删除。
- Phase 6.0 stage 3状态：**implemented, active Experimental Device migration complete**。
- Receipt/control state wait和IRQ blocking wait已迁移到独立derived `wait_operation`；Device epoch 1 ABI、NONBLOCK、
  delivery identity、ACK和one-waiter语义保持不变。IRQ hard callback不分配/释放或同步drain，thread death由generic
  scheduler abandon处理。
- Phase 6.0 stage 4状态：**implemented, final active migration complete**。
- Private Futex已迁移到独立`futex_wait_operation`；operation拥有address-space lifetime reservation、process-private key、
  bucket/range registration、token、deadline和quota。wake/unmap collection持operation ref，source participant统一结算
  bucket与range，保留word recheck/publication原子性、FIFO/count和unmap/remap ABA语义。
- 当时Device V1 regression wait也完成了迁移；该lane现已退役。Thread legacy registration/generation/token/cleanup字段及
  scheduler generation API已删除；source gate禁止active source重新使用这些surface。该句记录Phase 6.0完成时的顺序；
  后续wait-many/waitset现已实现。
- stage 1不实现waitset、notification、call/reply或completion object；它只关闭后续多源等待所需的内部lifetime和
  scheduler解耦前置条件。
- Phase 6.0 acceptance已重新关闭：focused Process Wait callback-termination profile 30轮`60/60`、pages
  `133/133`；默认active profile 100轮`5600/5600`、pages`133/133`。该阶段当时GCC/Clang host均`35/35`，production smoke与
  release integration artifact Gates通过。
- Phase 6.1已实现ABI-neutral`waitset_core`及public Experimental Waitset epoch 1：caller-owned registrations、
  single active wait、临时multi-source participants、fresh level scan、cursor commit/abort、CREATE/ADD/DELETE/WAIT、
  Endpoint READABLE/完整shape WRITABLE和Process EXITED。copyout failure不提交cursor，waitset authority不可transfer/delegate。

- Phase 6.1先实现minimal waitset：Endpoint READABLE、按完整request shape的WRITABLE和Process EXITED；每次wait使用
  一个临时multi-participant `wait_operation`，registration metadata持久但source waiter不跨调用常驻。单active waiter、
  level-triggered scan、无event history queue；notification保留后续子阶段。设计边界见
  `doc/abi/experimental/waitset-design.md`。
- Phase 6目标“已复审的实验Endpoint/Waitset/Call”已达到，但没有建立稳定分叉。
- Call/completion capability-safe纵切已完成：accepted call publication+enqueue和server receive reply-publication+dequeue
  各自单一commit；reply capability consume-only；reply/cancel/timeout/server death/drop竞争exactly-one terminal；completion
  read immutable/repeatable。
- 收口审查已补上finish后syscall frame ownership、cross-domain Waitset deadline accounting、Call deadline-before-acceptance
  ordering及Waitset disjoint output mapping。Call deadline只在acceptance reservation确认未过期后进入accepted commit，
  commit前超时返回`-ETIMEDOUT`且不发布completion或request。
- Production event-loop service已使用nonblocking maintenance/poll加blocking waitset，并在provider重启后只注册live generation。
- Integration tests按模块suite/profile拆分，NASM guest按`bin/integration/<module>/`归类，runner使用
  backend-neutral contract；当前唯一具体completion backend是QEMU。authoring contract见
  `doc/engineering/integration-test-authoring.md`。

验收：

- accepted call恰有一个 terminal completion。
- reply/cancel/timeout/server death不双重完成。
- waitset token cancel、source revoke/close和blocked thread death不遗留operation、registration、quota或page。
- GCC/Clang host `39/39`；当前active QEMU表为`51/51`；Release waitset 10轮`60/60`；Release call 10轮`20/20`；
  各lane pages `133/133`。Production Release ready smoke和repository static gate通过。
- clean milestone receipt仍要求提交后的clean tree执行`make milestone-snapshot`。

## Phase 6 后子阶段：Syscall Interception 与 ABI Server

- 依赖稳定的debug authorization lease、target safe-stop/memory authority以及Phase 6
  call/reply/completion terminal semantics。
- 实现target-bound syscall-intercept session、versioned x86-64 architectural frame、entry/exit
  observe/filter/rewrite/emulate和safe detach。
- 支持debug attach与spawn-time child ABI binding两种授权来源，production ABI server不依赖
  `DEBUG_ROOT`，但spawn authority不能attach任意既有process。
- 明确内核可验证的native hostcall防递归路径、deadline、cancel、server death、target death和lease
  revoke策略；不能只依赖秘密vector或trampoline地址。
- 先验证64位自定义ABI/Linux x86-64 server；VFS稳定后再扩大Linux兼容范围。
- i386只允许由64位DBT/runtime提交模拟syscall ABI frame，不加入compatibility mode、ELF32、
  `SYSENTER`或直接32位执行。

验收：

- unauthorized attach、target generation reuse和late reply不能获得控制权。
- rewrite不能修改未授权寄存器或绕过user-return validation。
- timeout/cancel/revoke/server death/target death恰有一个terminal result，blocked target不泄漏。
- interceptor递归、guest伪造native hostcall和非native ABI fail-open被明确阻止。
- 模拟i386 pointer被限制在低4 GiB，并覆盖sign/zero extension、structure marshalling和overflow测试。

## Phase 7：DMA 与 IOMMU

进入策略：**consumer-first，暂不按机制清单直接全面展开**。

- 长期运行的用户态COM2 UART service已完成：Catalog匹配、INERT process、PIO/IRQ claim commit、driver `READY`、
  Registry serial service、独立client及driver crash/revoke/restart/new generation。
- Device epoch 1、Call和Waitset继续冻结非必要surface扩张；只修复真实consumer暴露的正确性、生命周期或可用性缺口。
- 不优先实现通用pre-EBS shim、动态driver bundle resolver或更多无真实consumer的Device profile。
- UART闭环稳定后，选择一个最小DMA隔离块设备纵切，以该driver的具体需求决定首批DMA object、pin、IOVA、
  IOMMU domain和fault surface；不得先为未来AHCI/NVMe场景泛化完整框架。

Phase 7保留`device.md`的D1-D2 epoch 1实施事实；但任何userspace device claim、DMA authority或driver bootstrap
必须先经过operational graph、trusted requester reconciliation、replacement Catalog projection和最小
`INTERRUPT_EVENT` contract。第二异构consumer不再作为旧Device D3 ABI阶段：

1. **D1入口准备**：异步并可重入的spawn/claim事务、可恢复driver manager错误路径、最小lifecycle envelope，以及首个
   DMA consumer最小需求冻结。D1完成前不进入DMA ABI实现。
2. **D2首个DMA consumer**：只实现该consumer需要的DMA object、pin、IOVA、blocked domain、fault、safe group和
   受控PCI config最小surface，闭合bus-master disable到unpin的revoke顺序。
3. **替代contract下的第二个异构consumer**：只有第二个真实设备证明需求后，才按`device-graph.md`泛化多BAR/多IRQ、
   resource subset、optional resource、MSI/MSI-X、WC MMIO和多成员safe group。

Phase 7不包含动态bundle resolver、hotplug生态或稳定分叉；这些必须在provider graph、Catalog reset和通用
`INTERRUPT_EVENT`闭合后由独立contract推进，不再沿用D4/D5 driver-framework阶段名。

当前Stage 1A已建立独立activation authority、seqcount receipt、fault/root/TE commit masks和exactly-once fatal claim；
capability-only与deny-all由构建变量、object variant和Scaffold profile隔离，boot dump与strict oracle已按实际runtime state对齐。
Host覆盖同一authority从fault readiness续接到`ACTIVE`及commit前后失败矩阵，generic与deny-all artifact均可独立构建。

该状态仍只能称为**Stage 1A部分闭合**，不能称为accepted activation。fault reset tuple、第三次requester复核及generation receipt、
完整`FSTS`稳定drain、`FECTL.IP`/APIC quiet、final drain和invalidation actual-granularity证明尚未完成；production QEMU候选与
隔离`1f75000`基线还共同存在OVMF启动后无内核串口的60秒超时，deny-all happy path尚无QEMU PASS证据。因此不得把当前代码
外推为production DMA containment、blocked-domain acceptance或userspace DMA claim开放。

下一有界包继续完成Stage 1A剩余readback/receipt与QEMU Gate；随后Stage 1B闭合fault-status稳定drain和双epoch真实fault
delivery。Stage 1B通过前Stage 1整体保持未验收。

Stage 1完成后才进入首个DMA consumer所需的DMA object、4 KiB pin accounting、direction、IOVA、requester attach/block和
AHCI只读service；无IOMMU时继续拒绝claim，不提供`TRUSTED_UNISOLATED` fallback。

## Phase 8：VFS 与存储服务

- Phase 7 D2完成首个可靠DMA块设备和block service后进入本阶段；不等待D3收集更多driver，也不以完整
  AHCI/NVMe框架作为VFS前置条件。
- 先按`../implementation/storage-runtime-mainline.md`拆分实现GPT partition view、FAT32 fixed-file view、signed manifest verifier和
  storage-backed Native Image spawn；这些只读纵切完成后再实现registry-backed devfs、VFS namespace、mount、bounded
  path resolution和runtime fd table。
- `open`后直接连接backend service，VFS不代理每次I/O；runtime首个只读MVP提供同步`open/read/close`包装，底层协议保持
  可扩展到async request/completion。Write在出现可写backend需求后单独冻结。
- 第一退出Gate是从真实块服务读取signed manifest和native executable并启动普通应用；随后VFS Gate覆盖
  block/filesystem/VFS任一服务death和restart generation。两者都不以POSIX完整度为目标。
- file-backed pager/mmap、独立page-cache service、POSIX credential和跨filesystem事务在独立子阶段实现。

## Phase 8.1：Native 用户环境与运维工具

- 在VFS最小纵切后扩充freestanding userspace runtime，建立allocator、thread/futex包装、fd table、console/file I/O、
  argv/environment、time/random和一致的错误转换。
- 提供最小command runner或shell，以及process、service、device、claim、log和mount诊断工具；这些工具只通过正式
  capability/session读取状态，不能依赖integration-only probe。
- 本阶段目标是让Zero原生应用可开发、安装、启动和诊断，不追求完整POSIX libc，也不等待Linux ABI兼容层。
- active `exec`、通用pager和复杂shell job control继续由真实需求触发，不作为最小用户环境退出条件。

## Phase 8.2：第二个DMA Consumer、网络与 Socket

- Storage/VFS与Phase 8.1 native runtime完成后，第二个异构DMA/PCI consumer固定先实现modern virtio-blk只读backend，
  验证queue DMA、PCI capability subrange和block抽象泛化；只有该consumer证明需求后才按replacement device graph扩展resource集合和
  interrupt surface。网络设备作为其后的异构consumer，不是storage/VFS前置条件。
- 先建立network device service，再依次闭合Ethernet、ARP/NDP、IP、UDP、TCP、DNS和socket service；每层使用有界
  queue、deadline、peer-death和restart语义。
- runtime可以把socket session包装为fd，但复杂控制继续使用typed protocol，不以无限扩张的`ioctl`替代接口设计。
- 网络完成不是VFS MVP的前置条件，但Linux实用profile和Windows x64 console网络支持必须等待socket service Gate。

## Phase 8.3：Observability 与 Debug 工具链

- observability service的实时收集、格式化和COM2输出可以从Device D1开始作为并行小纵切推进；日志持久化等待VFS。
- VFS和native诊断环境可用后，实现debug boot、`DEBUG_ROOT`交付、target-bound capability、authorization lease、safe stop、
  register/memory inspect和manager death safe detach。
- software breakpoint、single-step、sealed code overlay和GDB frontend按真实调试需求后续加入，不阻塞基础inspect Gate。
- observability/debug机制不得成为正确性依赖，也不得因测试便利放宽W^X、seal、capability或device authority。

## Phase 8 后：外部用户态 ABI 兼容

- 先完成opaque personality/session transport、userspace syscall marshalling和ABI server supervision；interception实现依赖
  formal wait/exit terminal semantics、基础safe-stop/debug lease以及稳定loader/supervisor。Foreign syscall table、ABI
  policy和native hostcall class在`microkernel-boundary-audit.md`对应contract完成前不得进入kernel ABI。
- 首个实用profile为Linux x86-64，闭合ELF loader、动态链接、thread/signal/futex、文件和网络。
- 随后实现Windows x64 console profile，包括PE loader、runtime DLL、SEH、文件、线程、同步和WinSock。
- Windows desktop、COM、USER/GDI、图形和音频作为后续子阶段，不阻塞console profile。
- 32位Linux/Windows应用只通过64位DBT/runtime支持，不加入内核compatibility mode。
- compatibility provider独立于内核，以可选package由发行版聚合；Wine衍生实现必须位于明确许可证域。

验收：

- profile有版本化支持表和conformance matrix，不能以单个应用启动宣称兼容完成。
- guest fd/HANDLE、root/Administrator和quirk不能扩大Zero capability authority。
- provider death、timeout、cancel和target death只有一个terminal result，foreign syscall不fail-open。
- 发行版可追溯每个第三方文件、许可证、上游commit、本地patch和对应源码。

架构见`compatibility.md`，第三方与发行版政策见`distribution.md`。

## 主线切换规则

以下顺序表达单人开发的默认主线，不是日历承诺；安全修复、回归和小型observability工作可并行，但不能同时展开多个
未闭合的大型机制阶段：

```text
firmware provider/device graph/reconciliation
    -> replacement Catalog projection + minimum INTERRUPT_EVENT
    -> Device D1 claim workflow reset
    -> Device D2 first DMA block consumer
    -> Phase 8 storage/VFS MVP
    -> Phase 8.1 native runtime and tools
    -> virtio-blk second consumer and resource-contract generalization
    -> Phase 8.2 network/socket
    -> Phase 8.3 debug foundation
    -> syscall interception and Linux x86-64 profile
    -> Windows x64 console
    -> provider/hotplug ecosystem and later desktop/media work
    -> Device替代ABI硬件验证与稳定分叉评估
```

- 一个可靠块设备足以触发主线从Device D2切到VFS，不继续为了“填满框架”增加无消费方driver。
- 第二个异构consumer足以触发replacement resource contract按证据泛化；bundle/hotplug生态仍等待该consumer退出Gate。
- 真机证据从各阶段开始持续积累；Device替代ABI只有在其硬件矩阵、长期压力和故障注入闭合后才讨论稳定分叉。纯软件ABI、服务协议、
  线格式或兼容配置档只服从各自生命周期门槛；仅当其稳定承诺明确包含硬件支持时，相关硬件证据才成为准入条件。涉及自治DMA撤回的支持矩阵
  必须至少具备以下一项可验证机制：跨warm reset硬件fence、固件前可信撤回锚消费级、复位物理停止全部相关DMA的证明；三项均不具备的平台
  必须从支持矩阵排除。

## 性能阶段

只有基线测试和 profile支持时加入：

- `SYSCALL/SYSRET` fast path。
- direct TSS IOPB。
- shared/PI/robust futex。
- ASLR、JIT、debug overlay。
- XSAVE/AVX kernel SIMD优化。
- 通用 weak references。

所有 fast path必须与基础路径语义等价，并保留可靠 fallback。
