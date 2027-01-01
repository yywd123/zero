# Production VT-d Deny-all Activation 契约

## 状态与范围

本文冻结Storage Runtime阶段1：把现有host-tested VT-d activation/table/fault transactions接入production QEMU q35 backend。
完成后全部枚举PCI requester在首次translation enable前由legacy deny-all tables覆盖，全部DRHD fault delivery ready，translation
在所有unit统一enable并readback。

当前状态和关闭动作以`doc/status/current.md`与`doc/status/current_todo.md`为准，本文只冻结完整Stage 1契约。

本阶段不创建可用DMA domain，不attach AHCI到allowing domain，不发布AHCI、不开放DMA/pin/IOVA ABI。未知设备可以继续保持
PCI Bus Master，但只能命中VT-d deny-all上下文。

### 覆盖范围（澄清，不放宽实现）

本阶段建立的是**初始default-deny**：`GCMD.TE`写入并逐unit readback `GSTS.TES=1`之后，被DMAR scope覆盖的requester的
后续DMA翻译一律被拒绝（全部context entries指向blocked域，故从未被枚举过的设备同样被拦）。

下列各项不在本阶段覆盖范围，不得据此推断：

- `TE`之前发生的DMA：已完成的访问不会被撤销，已取得翻译而在途的请求不保证被拦；本阶段不以BME清零充当producer
  quiescence，也不接管已active的Bus Master（见“Bus Master进入条件”）；
  （2027-01-01 修订：`doc/roadmap/boot-pci-quiesce.md` 在 activation 外层增加 boot endpoint
  Bus Master quiesce；本阶段事务本身仍不负责该步骤。）
- `TE`之前建立、之后继续被使用的Kernel状态：映像、页表、内核堆、per-CPU/IDT、DMAR拓扑、PCI快照与activation plan
  均不在`TE`之后重建或校验，而activation本身消费这些输入；
- CPU侧访问：驱动写BAR、写PCI config、修改CPU页表都不经过本机制；
- 中断重映射：本阶段未启用；
- 因此“source不可写”只表示“从`TE`起设备不能再写这些页”，**不表示这些页在此之前未被写过**。

### 与Linux对照（为何不宣称整个启动）

Linux v6.14的做法可核对：`drivers/iommu/intel/dmar.c:940`只登记`x86_init.iommu.iommu_init`；
`arch/x86/kernel/pci-dma.c:172-189`以`rootfs_initcall`调用它——在所有驱动probe之前、用户态之前；
`init_dmars()`（`iommu.c:2111`起）读`GSTS.TES`，非kdump情形下若固件已开启则**关掉、重建root table、再开**（`:2143-2180`）；
`intel_iommu_init()`末尾统一`iommu_enable_translation()`（`:3164-3169`）。
`TE`开启后，未attach的设备因context entry不存在而被翻译拒绝——Linux的“deny-all”是“TE已开但还没有domain”的自然中间态，不是独立阶段。

三处差异：固件已开`TE`时Linux选择接管（代价是关→重建→重开之间有一段未翻译窗口），本阶段要求`GSTS.TES=0`否则拒绝；
Linux不审计“每个requester唯一DRHD归属”，本阶段审计并拒绝；Linux从不声称启动source不可变。

结论：`TE`之前的窗口是平台交接的性质，不是IOMMU驱动的性质；Linux同样不覆盖它，只是不做相应声明。
本阶段因此选择更保守的一侧：用拒绝代替接管，用显式覆盖范围代替宣称。
“固件已开`TE`时改为接管”是候选、未定；采用它会引入一段本阶段目前不存在的未翻译窗口。
上述对照为源码阅读记录，未逐条核对Intel VT-d规范。


### 1A/1B 分层（登记，不改变语义）

本阶段按“产生什么”分两层。分层只说明各部分的消费者与推迟次序，不放宽任何现有门禁：

- **1A·保护核**：产生“从`TE`起设备不可写”这一事实。包含进入条件、Table Backing、Register Backend的activation白名单、
  Bus Master进入条件、Runtime状态机的`UNAVAILABLE -> PLAN_READY -> PREPARING -> ROOT_COMMITTED -> ACTIVE`、
  Activation线性化第1、2、3、6–13步、Receipt中的拓扑/命令/readback字段、失败分类中的pre-commit可逆项以及
  SRTP/WBF/context/IOTLB/TE/TES失败。
- **1B·观测层**：产生“哪个requester在什么地址被拦”的证据，不改变1A的保护效果。包含Fault MSI Readiness、Handler约束、
  FSTS/FRCD Drain、`FAULT_COMMITTED`与线性化第4、5步、fault相关的fatal-stop、Receipt中的fault mask/drain字段，
  以及为接管fault-event所需的QEMU reset tuple前置核对。

1B当前的消费者是“设备越界记账”，触发条件是第一个allowing domain（第一个真实设备经claim获得DMA授权）。
在那之前1B的实现与host测试保持不变；但1B的失败路径不能当作1A保护效果的证据，1B尚未接线也不能否定1A已成立的事实。

## 进入条件

- DMAR topology proof、全部requester唯一DRHD归属和capability snapshot成功；RMRR存在不阻止activation。全部 RMRR scope 对应的 requester 由 boot preserve domain identity-map（见`doc/roadmap/boot-rmrr-preserve.md`，按 requester 合并 ranges，不按 class 筛选）；device_lease 认领时显式携带并 identity-map 其 RMRR 范围，并可替换匹配的 boot context，普通 `dmar_resolve_requester` 仍以 `-EPERM` 拒绝；
- 全部unit新鲜readback `GSTS.TES=0`、`GSTS.QIES=0`、`GSTS.IRES=0`，legacy 39-bit 或 48-bit AGAW可用（优先39-bit，以`CAP.SAGAW`为准；MGAW/HAW只约束物理输出宽度、不限制表深），required register
  windows完整建立UC alias；
- `ECAP.C=0`时BSP已验证并发布cache writeback primitive，activation期间只有BSP执行writeback；每个AP在启动并可能使用
  该primitive前必须通过既有per-CPU兼容验证，不一致立即fail-stop；
- BSP APIC、IDT和dynamic external vector allocator可用，AP尚未启动，普通timer interrupt尚未开放；
- Activation 不消费 PCI 拓扑：requester 审计已移到设备认领时刻（见下节）。本阶段只要求 DMAR 拓扑证明、
  unit 寄存器 readback 与结构全量的 deny-all 表；不尝试接管、清除或猜测已经 active 的 Bus Master。

任一条件不满足时不得写VT-d寄存器。以上是隔离模式激活的进入条件；隔离模式启用条件不满足或plan在任何硬件状态改写前
被拒绝时，按KARCH-015可回退到未隔离状态并继续启动（结果为`TRUSTED_UNISOLATED`，必须可观察）。Capability-only evidence lane保持原样，不由本阶段静默接管已启用translation的机器。
一旦发生fault/root/TE commit，后续失败仍按本文fatal-stop，不得返回调用者或记为“未启用/无隔离”。激活后未授予allowing domain的
设备DMA被deny-all拒绝是隔离模式的运行时结果，不是启动失败条件。
首个QEMU production lane冻结QEMU `9.2.1`及reset tuple：`FECTL=0x80000000`、`FEUADDR=0`、`FEADDR=0`、`FEDATA=0`。
Fault-event preflight必须读取这些原始寄存器并exact匹配；否则在任何fault register改写前拒绝activation。后续QEMU版本或其他
硬件的accepted reset tuple必须另立review，不能由实现自行扩大。该限制防止
固件旧MSI已投递到未知CPU/vector后被新handler错误接管。

## Requester 审计（认领时刻）

deny-all 表对每个 unit 的 256 个 root entry、每个 256 个 context entry 全部 present，任何 RID 都被拦；
因此**阻挡范围不依赖启动期枚举**。requester 相关证据分两类，归属不同时刻：

- 唯一 DRHD 归属：在设备被认领时用 DMAR scope 与 PCI readback 验证，不满足则拒绝认领。
- TE 时刻 bus master 状态：不再采集，登记为未覆盖（属于 pre-TE 窗口，本阶段从未声称覆盖）。

plan 中的 `requester_audit_deferred` 标记该状态；activation receipt 的 requester 字段为 0。
启动期不再调用 `dmar_runtime_pci_ready()`，`dmar_runtime_prepare()` 只建立 capability snapshot 与 plan。

## Boot插槽

唯一production调用点位于：

```text
acpi_discover_pci_topology()
    -> initial device-graph catalog summary publication
    -> vtd_runtime_activate_deny_all()
    -> explicit kernel-foundation initialization
    -> scheduler/timer/AP startup
    -> userspace service and contained claim activation
```

此时IDT和BSP APIC已ready，DMAR planning snapshot已冻结；activation调用点会重新capture按值拥有fact的当前PCI snapshot并校验
全部requester identity。此时`IF=0`且AP未启动。Activation失败不得继续foundation初始化、
scheduler或production init。该顺序点不得重新引入`driver_init_all()`或其他builtin probe/bind框架。

## Runtime状态机

DMAR discovery state继续只表达topology/capability事实。新增独立VT-d runtime owner：

```text
UNAVAILABLE
    -> PLAN_READY
    -> PREPARING
    -> FAULT_COMMITTED            [1B]
    -> ROOT_COMMITTED
    -> ACTIVE

PREPARING -> FAILED_PRE_ROOT
PREPARING -> FATAL_STOP
FAULT_COMMITTED/ROOT_COMMITTED -> FATAL_STOP
ACTIVE -> FATAL_STOP
```

规则：

- 不自动retry；
- `FAILED_PRE_ROOT`只允许发生在首次fault-event unmask尝试之前，且pages、handlers、vectors和fault source全部证明清理；
- 第一次尝试清除任一unit `FECTL.IM`前先进入`FAULT_COMMITTED`并记录attempted-unmask mask；从此不再释放handler、runtime、
  vector、windows或tables；
- 所有root physical、register span和backend callback先完成全局preflight；
- 第一次调用任何可能写`RTADDR`的backend前，先发布`ROOT_COMMITTED`和对应commit mask；
- `FAULT_COMMITTED`后的任何setup错误、timeout或readback mismatch均进入不可返回的`FATAL_STOP`；
- `ACTIVE`只表示activation完成；运行期fault handler发生无法完整persist/ack/drain的错误时，先以独立
  `fatal_claim` CAS选出唯一fatal writer，再由该writer发布exactly-once fatal receipt并以release CAS推进到
  `FATAL_STOP`，不能继续系统；其他观察者只能记录已claimed并停止后续硬件操作；
- activation/fatal evidence使用独立seqcount：writer先把sequence推进为odd，填充完整snapshot，再以release store发布下一个even；
  reader以acquire读取相同的非odd sequence前后包围copy，否则重试。Fatal writer先完整发布fatal receipt，再以release store把
  runtime state推进到`FATAL_STOP`作为最后线性化点；
- activation receipt是不可变历史证据，不再称为当前terminal状态；atomic runtime state是authority；
- fatal receipt保留全部table pages、register windows、fault runtimes、handlers和vectors，
  禁止driver/device publication。

## Production Ownership

VT-d runtime单例拥有：

```text
immutable activation plan
per-unit root/context/blocked-root buddy pages
per-unit fault runtime and append-only log
per-unit external vector and handler registration
activation/fault readiness receipts
terminal error, timestamps and topology generation
```

PCI topology是按值拥有fact的`pci_topology_snapshot_t`；capability snapshot和register windows是boot-lifetime immutable input。
Fault commit前可逆失败释放实际取得的
pages并取消尚未注册handler的vector；root commit后任何table page均不可释放。Handler注册成功后vector永远不能cancel：若
rollback成功完成`irq_unregister()`，只能`external_vector_retire()`；若handler不能quiesce，则保留runtime和vector并进入
noreturn fatal-stop。

`FAILED_PRE_ROOT` cleanup baseline允许已注册过的vector进入permanent retired/quarantined allocator state，但不允许vector仍
allocated、handler仍注册或runtime data可能被dispatch。Receipt分别记录cancelled和retired masks。

## Table Backing

Production allocator使用`buddy_alloc(ZONE_DMA32, 0)`取得4 KiB页，转换为physical和higher-half alias，并复用现有
`vtd_table_storage_allocate()`的对齐、低4 GiB、唯一physical和逆序rollback验证。每unit固定：

```text
1 root page
256 context pages
1 all-zero blocked second-level root
```

Image构造保持全部256 root entries present、全部65536 context entries指向blocked domain和zero-permission second-level root。
Noncoherent unit按`blocked root -> all context pages -> root page`执行range writeback；任一步失败不发布table image。

## Register Backend

Capability discovery translation unit继续只读。Production写backend放在独立owner文件，复用已发布的expanded
`dmar_register_windows_t`，按unit index访问，不接受调用者提交physical base。

每次访问验证：

- unit `< window count`；
- 32/64-bit width及自然对齐；
- `offset + width <= byte_length`且checked arithmetic不溢出；
- offset位于对应backend白名单；
- command write后从同一UC alias bounded poll/readback。

全局preflight还必须在任何VT-d写入前readback legacy command engines idle：全部unit `CCMD.ICC=0`，以及各unit
`ECAP.IRO + 8` IOTLB command的`IVT=0`。任一busy、不可读或不稳定时拒绝activation，不覆盖或合并固件遗留command。

Activation白名单仅含`RTADDR`、`GCMD`、`GSTS` read、`CCMD`和legacy IOTLB register。
【1B】Fault read白名单含`FSTS`、
`FECTL`、`FEDATA`、`FEADDR`、`FEUADDR`及由validated `CAP.FRO/NFR`计算出的全部FRCD low/high。Fault write白名单只含
`FSTS.PFO` exact-bit W1C、`FECTL.IM`、`FEDATA/FEADDR/FEUADDR`和FRCD high的`F` exact-bit W1C；禁止回写raw FRCD high。
IQA/IQH/IQT、IRTA、PMEN、queued invalidation和interrupt remapping不进入本阶段。

## Bus Master进入条件

Generic VT-d activation没有每种设备的stop/reset语义，单纯清除BME不能证明已发出的DMA或posted write已经排空。因此任何
table allocation、构造或writeback前必须遍历`plan.requesters[]`，读取trusted BDF的PCI Command：

1. 每个requester必须能稳定读取PCI Command，并且已在activation plan中获得deny-all上下文；
2. config不可访问、readback不稳定或requester无法纳入DMAR覆盖时，在分配table前拒绝activation；
3. 记录每个requester的observed PCI Command和observation generation；
4. table image publication前、首次fault unmask前和TE command前分别重新readback全部requester，BME可为零或置位，但不能因为未知设备置位而阻止deny-all activation。

本阶段不写PCI Command，也不把BME清零称为producer quiescence。QEMU production lane必须保留默认设备拓扑，用来验证固件已经
开启BME的未知 requester 仍能被deny-all containment接管。设备-specific stop/reset只在后续设备claim或确需安全移除设备时要求，
不能成为全机启动的前置条件。

## Fault MSI Readiness

每个DRHD使用独立dynamic external vector和boot-lifetime runtime，全部固定投递到BSP：

```text
destination APIC ID = apic_get_self_id()
destination ID <= 255
interrupt remapping = disabled
```

不支持扩展x2APIC destination；BSP ID超限时返回`-ENOTSUP`且不写fault-event寄存器。公共interrupt dispatcher负责xAPIC/x2APIC
local EOI，VT-d handler不直接写LAPIC EOI。

进入fault readiness之前，全部requester可读、DMAR覆盖和table image/publication必须已经成功。全局顺序固定为：

```text
all-requester readable/covered readback
table backing/image/writeback
all-requester readable/covered recheck
fault pre-unmask setup
FAULT_COMMITTED at first unmask attempt
fault post-unmask readiness
ROOT_COMMITTED at first RTADDR attempt
root/invalidation/translation activation
```

初始和fault commit前两次requester coverage/readability Gate失败按可逆ownership cleanup处理。TE command前的第三次复核发生在
commit之后，失败必须发布fatal receipt并进入noreturn fatal-stop。本阶段任何时候都不能通过清PCI Command尝试补救。

### 全局phase顺序

```text
mask all units + readback
allocate all vectors
register all handlers masked
program all FEUADDR/FEADDR/FEDATA + readback
pre-unmask drain all units to stable
publish FAULT_COMMITTED and attempted-unmask bit before each attempt
unmask all units + readback
wait/readback all attempted units FECTL.IM=0 and FECTL.IP=0
post-unmask drain all units to stable
publish FAULT_READY
```

Handler从未注册时vector可cancel。Handler注册后，即使MSI只部分program，也视为hardware-exposed：pre-unmask rollback必须先
mask/readback所有attempted-program unit，再`irq_unregister()`到成功并retire vector，不能交错释放。第一次unmask尝试前先发布
`FAULT_COMMITTED`；从该点起本阶段不提供teardown，所有handler/runtime/vector保持boot lifetime。任一unit unmask/readback或
`IM/IP` wait、unmask readback或post-drain失败时best-effort重新mask所有attempted-unmask unit（包括当前状态未知的unit），
随后进入noreturn fatal-stop。

### Handler约束

Handler运行于固定BSP、interrupt disabled上下文：

- 不分配、不printk、不阻塞、不调度worker；
- 只访问静态runtime、UC register window、固定日志和IRQ-safe atomics；
- 每次drain有固定record和repeat budget；
- drain失败、log overflow或MMIO错误先以release publication sticky记录首次error，再mask `FECTL.IM`并readback；
- 无论source能否成功mask，ACTIVE handler错误都进入noreturn fatal-stop；source mask失败只增加receipt证据；
- 返回时由公共dispatcher执行EOI。

每unit只允许一个drainer：pre/post drain在BSP `IF=0`且unmask handler尚未执行时运行；ACTIVE后只有该unit BSP handler可drain。
Record完整写入后以release store发布sequence/count，receipt reader使用acquire；first-error使用exactly-once atomic publication。
每unit sequence只在unit内单调；跨unit evidence用`timestamp + unit + local sequence`，不声称严格全局总序。

## FSTS/FRCD Drain

Initial、handler、post-unmask和final drain复用同一bounded primitive：

1. 读取并持久化完整`FSTS` snapshot；
2. 仅`PPF=1`时校验FRI范围并以FRI为起点；`PPF=0`时使用固定record 0起点；
3. 对每个valid FRCD先读high/F，再读low，持久化raw 128-bit和FSTS snapshot；
4. 只有persist成功后才向FRCD high写F bit W1C；
5. 全环扫描后重新读`FSTS`；
6. 若观察到`PFO`，先持久化永久hardware-overflow/evidence-loss event，执行exact-bit W1C并readback；该runtime随后仍必须
   fail-stop，不能恢复可信READY；
7. 只有全扫描无valid record、`PPF=0`、`PFO=0`且所有允许清理的status readback完成才可成功；ack/W1C后必须再次稳定扫描；
8. 未支持status bit、FRI越界、budget耗尽、read/persist/ack失败或log满均sticky fail-stop。

Drain不得只信任FRI。Log容量、repeat次数和每handler最大records在实现contract中固定，不能无界循环。

## Activation线性化

线性激活顺序固定如下；每个requester coverage/readability复核都必须是对应后续硬件写入的紧邻前置条件：

1. 重新完成全部requester readable/covered和command-engine idle preflight；失败进入`FAILED_PRE_ROOT`；
2. 对全部unit/root执行不写硬件的preflight，构造并发布table image；
3. table publication后再次readback全部requester readable/covered；失败进入`FAILED_PRE_ROOT`；
4. 【1B】完成所有masked fault runtime setup、initial drain和readback；
5. 【1B】在首次fault-event unmask前进入`FAULT_COMMITTED`，然后统一完成fault readiness；
6. 对每个unit N，在调用其root backend前先原子设置root commit bit；首个bit同时把runtime推进到`ROOT_COMMITTED`；
7. 随后为该unit写`RTADDR`，exact readback，发`GCMD.SRTP`，bounded poll `GSTS.RTPS`，再次核对`RTADDR`；
8. `CAP.RWBF=1`时发WBF并等待`GSTS.WBFS=0`；
9. 发legacy global context invalidation，等待ICC清零并验证actual granularity为global；
10. 向`ECAP.IRO + 8`发legacy global IOTLB invalidation，等待IVT清零并验证actual granularity；
11. 在任何`GCMD.TE`写入前第三次readback全部requester readable/covered；失败属于commit后错误，发布fatal receipt并noreturn；
12. 向全部unit发`GCMD.TE`；
13. 逐unit bounded poll `GSTS.TES=1`，最后统一再次readback全部unit；
14. 发布`ACTIVE` terminal receipt。

建议普通command completion timeout固定100 ms，initial drain总timeout固定1 s；具体QEMU证据可收紧但不能通过放宽timeout掩盖失败。
Elapsed-time计算使用减法，poll循环使用`pause`。

`install_root` callback一旦被调用，失败也视为可能已写hardware，不能回到可逆cleanup。当前实现会在调用root backend前发布root commit bit和
`ROOT_COMMITTED`状态；callback失败进入fatal-stop并保留ownership。

## Receipt

Terminal receipt至少记录：

```text
topology generation
unit/requester count
runtime terminal state and first error
started/terminal timestamps
requester-readable/covered observation count/generation
fault masked/vector/handler/programmed/pre-drain/unmasked/post-drain masks
root committed and root readback masks
write-buffer/context/IOTLB completion masks
translation command and TES readback masks
per-unit vector/destination and final FSTS
activation receipt generation, fatal receipt generation and fail-stop flags
```

Machine evidence从receipt和实际readback生成，不能把command前marker当completion。

## 失败分类

### Pre-fault-commit可逆

- table allocation/image/writeback失败；
- 初始或重复requester readable/covered readback失败；
- fault mask/vector/register/program/drain失败且全部source/handler/vector成功清理。

这些失败发布`FAILED_PRE_ROOT`并要求buddy和handler回到基线；vector允许按上述规则进入retired mask，但不能仍allocated。
boot层可按KARCH-015据此转入`TRUSTED_UNISOLATED`继续启动。

### Commit后Fatal-stop

- fault source或handler无法证明清理；
- 首次root commit后的任何错误；
- SRTP/WBF/context/IOTLB/TE/TES timeout或readback mismatch；
- fault log overflow、FSTS/FRCD persist/ack失败；
- 任一unit已unmask但无法重新mask；
- 多unit部分enable。

Fault/root commit后的错误不得以普通error返回调用者；必须发布fatal receipt后进入可信noreturn panic/CPU stop sink。不得释放
tables/vectors/windows，不得发布AHCI、继续generic init或启动production userspace。

## 验收

### Host

- table allocation每页失败、physical重复/越界/未对齐；
- noncoherent writeback每层失败；
- vector allocate/register/program/pre-drain/unmask/post-drain每unit失败；
- handler注册后只retire不cancel，unmask失败remask前序unit；
- FSTS FRI/PPF/PFO、全环扫描、record persist-before-ack、overflow和budget；
- root callback write后失败仍进入fatal receipt并保留ownership；
- SRTP/WBF/context/IOTLB actual-granularity/TE/TES失败矩阵；
- 2及16 unit global phase、distinct vector/runtime和部分失败mask。

### Production QEMU

> **未覆盖（2026-12-05）**：下面这些结构化事实（VTD_ACTIVE / DMAR / IOMMU / receipt / ring 的
> "external mappings installed"）只出现在 fatal dump 的 sidecar/messages/ring 段里；clean-exit 的
> root envelope 按契约不接收附加 ring/sidecar。所以 `production-vtd-deny-all-smoke` 在此之前只
> 断言 `root-main-thread-exit` + `main_source=process-exit` + `main_status=0` +
> `started_cpu_coverage=proven` + `stop_status=complete`，**不构成 VT-d 激活的验收**。
> 要补上，二选一：跑一个"到达 ready 后主动触发 panic"的 VTD profile（dump 带 sidecar/messages），
> 或改契约允许 clean dump 携带 sidecar。两者都需要单独裁定，不在此文的既有范围内。

使用独立`./scaffold debug production-vtd-deny-all-smoke`；capability-only lane继续独立。冻结QEMU `9.2.1`并在运行前检查
`-device intel-iommu,help`参数surface；显式固定39-bit HAW、interrupt remapping/scalable/PASID关闭、DMA translation/drain
开启。QEMU即使发布`ECAP.QI`也只要求`GSTS.QIES=0`，不得写IQA/IQH/IQT或`GCMD.QIE`。要求：

```text
all requesters readable and covered by deny-all contexts
all unit fault readiness readback complete
all unit RTADDR/SRTP/context/IOTLB complete
all unit initial QIES/IRES = 0
all unit fault-event preflight reset-compatible
all unit TES = 1
state = ACTIVE, fatal = 0
generic production ready exactly once
before first userspace claim activation, all enumerated requesters remain readable and covered by the active deny-all plan
```

### Integration Fault Delivery

真实fault MSI/handler/EOI由独立integration artifact证明，不向production generic加入test hook：QEMU显式添加独立次级
`ich9-ahci`，integration-only kernel injector先确认AHCI `PxCMD.ST=0`、`PxCI=0`、`PxSACT=0`，再启用该function Bus Master
并触发一次被阻断的DMA fetch。随后按固定顺序写`PxCMD.ST=0`并readback、发`HBA.GHC.HR`并bounded poll `HR=0`、readback
`PxCMD.ST=0/PxCI=0/PxSACT=0`，再disable/readback Bus Master；该stop/reset/readback序列作为producer-quiescent cut，
并要求controller reset完成后对AHCI status/BAR posted-write观察点完成一次UC readback，才可继续。保持fault source unmasked，等待对应handler
completion、dispatcher EOI generation、`FECTL.IP=0`及LAPIC IRR/ISR无该vector。之后才mask source并readback，再次确认
`IP=0`和APIC quiet，最后final drain。任一pending状态不能闭合时fail-stop，不允许通过先mask把待投递MSI永久压住。
Epoch 1确认至少一个匹配RID/access的fault及全部
records persist/ack后才触发epoch 2；重复两个epoch要求同vector两次delivery、每epoch至少一个可归属fault、全部额外record均可
解释、最终bounded quiet window内`PPF/PFO=0`且无late record。Injector code、marker和secondary controller依赖不得进入
production artifact。

该lane只证明fault delivery和EOI，不构成AHCI claim、allowing domain或block service证据。

## Static/Artifact Gate

- capability discovery owner继续禁止VT-d写；production写backend必须位于独立translation unit和offset whitelist；
- deny-all production artifact必须禁用/跳过legacy builtin AHCI diagnostic；D2 containment完成前任何class `01/06/01`
  production probe不得进入`PCI_COMMAND_BUS_MASTER`写路径；
- stage 1期间所有production driver均不得在contained claim外获得allowing DMA mappings；首次userspace claim activation前必须再次
  scan/readback全部plan requester，任一requester脱离deny-all coverage立即fatal-stop；
- production generic/q35 artifact不含integration injector、marker或secondary-AHCI test policy；
- capability-only lane仍要求TES disabled，deny-all lane要求TES enabled，两者不可混用oracle；
- AHCI production profile仍保持`-ENOTSUP`且Catalog不发布AHCI；
- stage 1不新增public syscall、object type、rights或userspace wrapper。

## 停止条件

- 需要queued invalidation、interrupt remapping、scalable mode或BSP APIC ID大于255；
- 任一RID不能在enable前由blocked context覆盖；
- fault source、handler quiescence、root ownership commit或invalidation completion不能有界证明；
- 需要启用任意production Bus Master才能宣称activation成功；
- 为通过QEMU必须放宽timeout、跳过readback、覆盖旧fault evidence或释放fatal-retained resources。
