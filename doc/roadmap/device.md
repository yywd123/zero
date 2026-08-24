# Device、PIO、MMIO、IRQ 与 DMA

本文记录 Zero 的用户态 driver、device ownership、传统 port I/O、MMIO、IRQ、DMA 和 IOMMU 约定。

KARCH-004同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-006同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-007同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-008同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-011同步修订状态：`CONFIRMED; EFFECTIVE`

条件边界：KARCH-006/008已确认Device职责、作用和终态规则继续有效；最终确认前只有`KARCH-011 Device ABI重置同步候选`不生效。
精确原子采用/取代集合见`doc/architecture/kernel-architecture.md`第11节矩阵。

> 当前成熟度：Device V1 公共 workflow 已被取代，本文只冻结长期安全语义，不冻结新 experimental
> ABI 的 syscall、record、rights 或 object allocation。近期实现先采用 mediated PIO、typed MMIO/IRQ、
> scan/device/proposal、atomic claim commit 和 resource bundle；direct TSS IOPB 是后续优化，不是第一轮
> experimental Device ABI 的前置目标。精确成熟度规则见 `../abi/lifecycle.md`。

## 近期实施节奏

状态：`TRANSITIONAL EPOCH 1; REPLACEMENT CONTRACT REQUIRED`

- Phase 6软件/QEMU clean baseline、Storage/Manifest Bootstrap runtime profile/payload/supervisor纵切和长期运行的用户态
  COM2 UART consumer均已完成。
- Epoch 1历史consumer曾按`Catalog匹配 -> INERT process -> claim commit -> driver启动 -> READY -> service publish`
  推进；替代contract必须改为读取带operational-graph source identity/incarnation、snapshot/reconciliation anchor和有界dependency集合或owner-issued validation
  token的graph Catalog projection并提交bounded claim request，
  不把该workflow固化为kernel ABI。discovery不等于authority，Catalog publication不等于claim，claim成功也不等于service ready。
- UART纵切已覆盖独立client、driver crash、owner-bound revoke、service撤销、restart和new generation。
- 当前以固定ICH9 AHCI最小DMA隔离块设备driver驱动Phase 7 D2契约。IOMMU、DMA pin/IOVA/fault仍由内核
  掌握隔离authority，用户态driver只获得绑定claim generation的最小资源。
- 长期production不包含`builtin_driver`段或任何driver image。EFI只能搬运外部bundle的opaque bytes；kernel只验证handoff边界、
  bootstrap system-component identity及root policy。`device_manager`验证/选择driver并编排其生命周期，但只有kernel可按
  device-graph facts、ownership/isolation和revoke safety constraints，通过claim transaction签发PIO/MMIO/IRQ/DMA/VT-d authority。
- 通用pre-EBS shim、动态bundle resolver、额外Device profile和完整AHCI/NVMe框架均不属于当前入口条件。

### 长期Driver Authority边界

- 任何driver image、provider或profile均是外部数据；文件来源、ESP路径或manifest存在本身不授予执行权或设备权。
- `device_manager`是每个受权管理域中的userspace driver-orchestrator role：验证signed member、读取graph projection、
  创建INERT child、申请claim、验证READY并发布service。它不要求全系统只有一个固定process，kernel graph也不依赖其存活。
- manager只有不可转授的manager authority；kernel将manager authority、operational-graph source/entity incarnation、精确有界
  resource/relation dependency或owner-issued validation token、resource bounds和claim/effect incarnation一并验证后才创建具体
  device authority。Userspace profile只能缩减请求，不能铸造authority；driver不能直接以普通用户态请求
  获得raw BAR、BDF、IOVA或Bus Master。
- manager/driver death、manager authority revoke或bundle policy失效必须阻止新claim，并以现有owner-bound claim cleanup回收或quarantine旧claim。

## Epoch 1实施记录与迁移里程碑

状态：`TRANSITIONAL`

以下D0-D2保留已完成或正在进行的epoch 1事实与Gate；D3-D5中的旧Catalog、kernel profile backend和driver framework
推广目标均由`device-graph.md`取代。迁移期间新抽象仍必须由真实consumer提出，不得扩大待重置的Experimental Device ABI。

### D0：PIO/MMIO/IRQ纵切基线

状态：`COMPLETED`

范围：

- COM2 UART证明`Catalog -> INERT process -> atomic claim -> READY -> Registry publish -> resident Supervisor`，并覆盖
  PIO、GSI IRQ、malformed request隔离、owner death、generation 1/2/3和长期restart。
- QEMU Bochs VGA证明已审计单页UC MMIO、physical lease、mapping revoke和claim terminal release。
- 通用core不得识别COM2/VGA identity；具体publication validator和`prepare/quiesce`留在profile backend。

退出Gate：

- GCC/Clang host、repository static、generic/q35 production smoke和Clang q35 artifact通过。
- q35 COM2 service-owned字节流精确，generic不产生`uart-`输出。
- 当前结果只冻结epoch 1窄机制，不宣称一般PCI、DMA或真机支持。

### D1：Phase 7入口准备

当前进度：持久化`spawn_transaction`、Device claim step接口、Supervisor双slot非阻塞推进、COM2持久化service
record及其pre-start/post-start补偿已完成；VGA one-shot adapter已复用同一spawn/claim事务完成可恢复错误补偿。首个DMA
block consumer需求已冻结为独立次级QEMU ICH9 AHCI单扇区只读service。

状态：`COMPLETED`

目标是在引入DMA authority前消除会阻塞慢设备构造和多设备并发的基础限制：

- 将`spawn_transaction`与Device claim prepare/commit/rollback持久化为可重入异步事务；driver manager等待claim、IOMMU或
  hardware prepare时不能阻塞Registry、其他Supervisor slot或waitset。
- 让COM2/VGA production adapter中的可恢复错误返回slot policy，而不是由`fail()`终止整个init；保留不可恢复bootstrap
  不变量的fail-stop。
- 明确production driver manager的owner-local service state：stable device identity、spawn transaction、claim、Registry
  enrollment、Supervisor token和waitset registrations；它不扩大最小公共lifecycle envelope，COM2继续是首个实现，不能复制
  第三套生命周期状态机。
- 选定一个最小DMA隔离块设备consumer，并冻结其最小需求表：PCI identity、BAR、IRQ方式、DMA direction、最大segment、
  reset/quiesce、IOMMU requester和fault模型。不得先按AHCI/NVMe全集设计。

进入条件：D0 clean baseline存在，COM2 generation 3保持resident。

退出Gate：

- claim/spawn任一异步阶段失败、timeout、manager death或target death都只有一个terminal结果，并可重试清理。
- 至少两个Supervisor slot在其中一个device prepare长期pending时仍能推进请求和process death。
- 首个DMA consumer需求文档获得review，所有新增ABI surface都能追溯到具体安全需求。

#### D1冻结consumer：ICH9 AHCI单扇区只读service

首个D2 consumer固定为QEMU q35上显式添加的独立次级`ich9-ahci` function，不使用默认southbridge
`0000:00:1f.2`。acceptance lane预期将其固定在`0000:00:04.0`、segment 0、requester ID `0x0020`，并要求trusted
topology计算出的minimum safe group恰好只有该function；任一结果不符都拒绝claim，不能由driver提交BDF/requester作为authority。

冻结的最小功能面：

- identity为`8086:2922`和PCI class/subclass/prog-if `01/06/01`；只授予BAR5一页`0x1000` UC、RW、NX MMIO，BAR4和
  raw PCI config不授予driver。
- 只使用port 0、slot 0、非NCQ polling；`GHC.IE=0`、`PxIE=0`，不申请INTx、MSI或MSI-X资源。
- startup执行一次`IDENTIFY DEVICE`；service只接受LBA48 `READ DMA EXT`，每次恰好一个512-byte sector、一个PRDT和一个
  active request，不支持write、flush、discard、hotplug或多port。
- IOVA仅使用低4 GiB、4 KiB页粒度。持久DMA角色只有command list `1024/1024`、received FIS `256/256`、command table
  `256/256`和一个4 KiB data page；data command只允许修改该页`[0, 511]`，其余字节由canary Gate验证。
- direction固定为command table `memory-to-device`、received FIS和read data `device-to-memory`、command list
  `bidirectional`。direction是IOMMU permission，不是日志metadata。
- 无IOMMU时D2 claim必须拒绝，PCI bus master不得开启，BAR不得安装到不可信driver；D2不提供
  `TRUSTED_UNISOLATED` fallback。
- bus master只能在blocked domain、requester attach、全部IOVA map和IOTLB completion之后最后开启。revoke时先阻止driver
  继续执行或撤销其BAR访问，再mask interrupt、关闭并readback bus master、停止/reset HBA、block/detach requester、等待
  IOTLB completion，最后才unmap、unpin并发布terminal receipt。
- 不能证明requester deny-all、IOTLB completion或bus-master disable时必须quarantine/fail-stop并保留pins，不能伪装
  `TERMINAL_RELEASED`。

详细数值约束、fault record、reset/quiesce顺序、正负测试矩阵和明确非目标见
[`../gates/d2-ahci-dma-isolation.md`](../gates/d2-ahci-dma-isolation.md)。该冻结只确定consumer安全需求，不冻结DMA/IOMMU
syscall编号、rights位或wire record布局。

### D2：首个DMA隔离consumer

状态：`IN PROGRESS - STAGE 1A DENY-ALL ACTIVE; STAGE 1B FAULT CLOSURE NEXT`

当前状态覆盖下方按时间累积的host-only实现记录：

- ~~production DMA32 backing、deny-all image/writeback和register backend尚未接入。~~
- ~~fault vector/handler/MSI、FRCD persist-before-ack和fault-event寄存器尚无production路径。~~
- ~~`RTADDR/SRTP`、WBF、context/IOTLB invalidation及`TE/TES`尚未接入真实硬件。~~
- ~~production QEMU只能证明capability-only、不能形成deny-all ACTIVE证据。~~

以上Stage 1A路径现已接入并通过`production-vtd-deny-all-smoke`。仍未完成的是Stage 1B完整fault状态稳定drain、APIC quiet/final
drain、双epoch真实fault delivery，以及后续allowing domain、AHCI attach和DMA ABI。

<details>
<summary>历史增量记录，已被上方当前状态覆盖</summary>

当前完成kernel-private DMAR结构解析、DRHD/RMRR和PCI endpoint/bridge scope规范化、冻结PCI bridge bus routing、
唯一DRHD/requester/RMRR topology proof，以及精确`0000:00:04.0`/`0x0020`、`8086:2922`、`01/06/01`的direct-root
singleton binding生成。PCI topology冻结后，kernel对全部DRHD register page设置UC并只读`VER`、`CAP`、`ECAP`和`GSTS`；
只有全部unit观测`GSTS.TES=0`才发布capability snapshot。未知或当前不支持的remapping structure会阻止requester proof，
capability读取失败或已启用translation会记录`capability-rejected/translation=unknown`，不会修改硬件接管它。AHCI prepare仍明确返回`-ENOTSUP`，
production不发布AHCI。该状态不代表DMA、blocked domain、translation activation、invalidation、fault handling或bus-master控制已实现，
也不声称通用ACS/reset group语义。`production-efi-ready-smoke`只验证真实QEMU逐unit capability evidence和
`translation=disabled`，不能作为DMA containment证据。

Capability snapshot之上现已建立immutable activation plan builder：首版只选择legacy 39/48-bit AGAW、4 KiB leaf策略，
要求全部unit coherent、无RMRR且所有枚举PCI requester可唯一解析到DRHD；未来每unit预留1张root、256张context和1张
全零blocked second-level root，从activation前覆盖全部RID。该plan不包含物理地址，不分配页面、不写`RTADDR/GCMD`。
当前QEMU `ECAP.C=0`；x86 cache maintenance现按CPUID选择`CLWB`、`CLFLUSHOPT`或保守`CLFLUSH`，对overflow-safe range执行
逐line writeback和前后`SFENCE`，并验证全部CPU兼容。因此当前QEMU可形成plan ready。该primitive只解决CPU dirty line写回，
不能替代VT-d context/IOTLB invalidation、write-buffer flush或fault readiness。

Activation plan之上现增加可注入allocator的table-backing transaction：按每unit冻结预算取得DMA32、4 KiB对齐且
物理地址唯一的root/context/blocked-root页面，清零全部backing，并在任一步失败时只逆序释放实际已取得页面。该事务
当前只由host测试驱动，不接production buddy、不保存runtime物理页，也不写VT-d寄存器；它证明后续activation所需
storage可以全有或全无地建立，但不表示table entry、fault handling、invalidation或translation已经完成。

同一host-only路径现在可以在完整storage上构造legacy deny-all table image：256个root entry覆盖全部bus，全部
65536个context entry绑定独立blocked domain并指向全零second-level root。构造前先验证完整预算、DMA32地址、物理页
唯一性和全部alias存在，验证失败不修改table image。该image尚未执行noncoherent writeback、fault readiness、context/
IOTLB invalidation或`RTADDR/GCMD`发布，因此仍不构成硬件deny-all证据。

Table image现可经过host-only publication transaction：coherent unit直接完成软件publication，noncoherent unit必须按
blocked second-level root、全部context table、最后root table的依赖顺序完成每页writeback；任一步失败都不发布部分
result。该transaction尚未执行IOMMU write-buffer flush、context/IOTLB invalidation或寄存器安装，production也仍不调用。

Published image之上现有host-only activation sequencing transaction，冻结跨unit全局phase：全部fault handling ready、全部
root install、按`CAP.RWBF`完成全部必要write-buffer flush、全部context invalidation、全部IOTLB invalidation，最后向全部unit
发enable translation并统一readback。root install前失败
可作为未激活失败返回；任一root安装后失败的receipt必须设置`quarantine_required`并保留各phase完成mask，禁止伪装成已回滚。
当前backend仍为测试注入，不包含真实MMIO、timeout或硬件fault record drain。

Fault readiness现先建立固定容量、append-only的raw fault log底座：每条记录绑定sequence、topology generation、unit、segment、
register base、timestamp和硬件原始128-bit record。日志满或sequence耗尽后进入sticky overflow/fail-stop状态，不覆盖旧证据。
当前尚未连接VT-d fault interrupt、`FSTS`/record drain、requester/IOVA解码或claim generation，因此仍不能声明fault handling ready。

Raw log之上现有可注入fault drain transaction：按unit的capability记录数逐槽读取，只有raw record成功持久化后才允许ack对应
硬件槽；读取、日志容量或ack任一步失败都返回`fail_stop_required`和已inspect/persist/ack计数。当前valid-bit判定和ack仍由
host backend注入，尚未连接真实fault register或中断。

Legacy FRCD现有register-I/O适配器：按`FRO + record*16`计算offset，先读high并检查bit 63 `F`，未置位时不读low；置位时
读取low、进入persist-first drain，最后只向high写`F`位完成W1C ack。该访问顺序已按QEMU 9.2实现验证，但register I/O仍为
测试注入，production没有`mmio_write64()`路径。

Fault MSI readiness现有可注入资源事务：每unit先保持设备侧masked，再分配dynamic vector、注册长期handler、编程MSI、执行
initial drain；全部unit完成后才进入统一unmask phase。首次unmask前失败会逆序撤销handler，未编程vector可cancel，已编程
vector必须retire；unmask开始后的失败直接标记quarantine。当前尚未连接真实external vector、IDT handler或`FECTL/FE*`。

Fault-event寄存器写面现由纯构造器和注入式32-bit I/O限定：xAPIC MSI只接受8-bit destination，生成`FEADDR=0xfee00000 |
apic_id<<12`、`FEUADDR=0`、`FEDATA=vector`；program transaction先读取并设置`FECTL.IM`，再依次写upper/address/data，unmask
只清`IM`且保留其他status位。Production仍未提供真实register I/O，因此capability-only路径继续无MMIO write。

Raw FRCD现可独立解码为present、读写方向、PASID valid、fault reason、requester ID、PASID和page-aligned fault information；
解码不改变raw log，也不把driver提供的BDF用于authority判断。后续fault handler仍需绑定claim generation、校验segment/unit
拓扑、持久化immutable decoded view并完成requester block/invalidation。

DMAR runtime register访问现由长期per-DRHD window snapshot承载，不再依赖栈上单unit reader。Capability discovery先为全部unit
建立4 KiB UC window；activation plan ready后按各unit `required_register_bytes`事务性重建完整window snapshot。后续fault
handler将只按unit索引使用这些固定alias；当前仍未安装handler或执行寄存器写入。

每个unit现有长期fault runtime object，绑定immutable activation plan、register I/O、append-only raw log和fail-stop状态；handler
调用只执行该unit legacy drain并增加interrupt计数，失败后sticky拒绝后续处理。它不执行EOI、FECTL清除、vector管理或requester
quarantine，尚未注册到IDT，故production仍没有fault MSI投递路径。

</details>

只实现上述ICH9 AHCI单扇区只读consumer闭环所需机制：

- 固定D2角色的DMA object、4 KiB page pin accounting、direction和owner/claim generation绑定；不实现通用scatter/gather。
- blocked IOMMU domain、IOVA allocation/map/unmap、IOTLB flush、requester attach和IOMMU fault record。
- minimum safe group至少覆盖该consumer的IOMMU/reset/shared-resource依赖；proposal必须展示扩大原因和risk。
- 受控PCI config最小surface，只允许该profile需要的bus-master、BAR验证、interrupt mode和reset操作；不暴露raw config。
- revoke顺序必须覆盖停止新I/O、mask interrupt、disable bus master、quiesce/reset、detach/block domain、unpin和terminal receipt。
- 无IOMMU时D2拒绝claim，不提供`TRUSTED_UNISOLATED` fallback。

退出Gate：

- 合法DMA只访问已pin并映射的页；越界DMA产生IOMMU fault，不能破坏任意内存。
- driver crash、manager death、timeout、IOMMU fault和reset失败均验证containment；无法证明停止DMA时必须fail-stop，不能假装
  `TERMINAL_RELEASED`。
- pin、IOVA、domain、capability、physical lease和cleanup debt回到基线。
- 首个块服务完成多次I/O、重启和新generation，但该结果不自动推广为通用AHCI/NVMe支持。

### D3：第二个异构consumer与资源模型泛化

状态：`SUPERSEDED AS ABI STAGE; SECOND-CONSUMER GATE RETAINED`

Storage/VFS和native runtime MVP之后，第二个真实consumer固定为modern virtio-blk只读backend；只有它提出并证明的需求才扩展：

- authority从“每类最多一个resource object”迁到per-resource集合，支持多BAR、多PIO window和多个IRQ capability。
- profile可以选择view resource安全子集；实现真正的`OPTIONAL` resource和bundle后续open，不破坏required atomic commit。
- safe group从单成员扩展到PCI multifunction、reset group、IOMMU group和shared-resource expansion。
- 在consumer确实需要时增加MSI/MSI-X、多个queue/vector、WC/prefetchable MMIO和更完整受控PCI config。
- virtio首版要求`VIRTIO_F_VERSION_1`、`VIRTIO_F_ACCESS_PLATFORM`和`VIRTIO_BLK_F_RO`，每个claim generation使用独立
  IOMMU domain/IOVA ledger；该选择不把OVMF ESP virtio disk当作Zero block证据。
- driver匹配profile演进为userspace签名声明/注册表；kernel只按device graph、resource arbiter和claim policy验证最终authority，
  不把profile声明当作硬件事实。

退出Gate：

- 两个异构DMA/PCI consumer共用同一manager、claim和revoke机制，没有按设备复制transaction状态机。
- resource顺序变化、额外未请求BAR、optional资源分配失败和部分MSI vector失败不能形成部分authority。
- unsupported identity即使resource shape相同也必须拒绝，generic core仍不得按shape猜profile。

### D4：Driver manager与bundle生态

状态：`SUPERSEDED AS DRIVER-FRAMEWORK STAGE`

- 引入版本化driver manifest、bundle resolver、profile/ABI兼容选择和独立driver package生命周期。
- 支持设备事件、hotplug/remove、driver update、rolling restart和service handoff；manager不代理正常数据面I/O。
- 建立devfs/Registry可见性、policy/audit和资源配额接口。

D4不得早于D3；在只有两个hardcoded profile时建设动态resolver会固化错误抽象。

### D5：真机与稳定分叉

状态：`SUPERSEDED AS DEVICE-V1 PROMOTION STAGE`

- 非OVMF UEFI和至少两类真实机器拓扑。
- 真实IOAPIC/ISO、MSI/MSI-X、IOMMU group、fault、reset和hot-remove证据。
- certified IRQ vector reclaim，覆盖LAPIC IRR/ISR、IOAPIC remote-IRR和旧delivery ABA；此前继续永久quarantine。
- 长期压力、故障注入和硬件异常矩阵通过后，才讨论从指定Device实验修订建立设备目录/图和中断事件ABI的稳定分叉。

### 持续不变量

- discovery不授予authority；claim不等于service ready。
- userspace claim request只能缩减于其管理域已有授权；kernel最终提交的authority必须独立匹配精确graph source/entity incarnation、
  有固定上限的resource/relation revision dependency或owner-issued validation token、safe group、range和revoke safety constraints，
  不接受userspace proposal作为硬件事实。
- 具体硬件identity、register、quiesce/reset和publication policy不得进入generic claim/discovery core。
- DMA containment、interrupt disable和bus-master revoke必须由内核可验证，不能依赖driver自报完成。
- 新设备优先新增显式profile和consumer Gate；只有第二个consumer重复暴露同一需求时才提取新通用机制。

## Ring 3 Driver 的 TSS I/O Permission Bitmap

状态：`CONFIRMED`

### 决定范围

本决策确定 ring 3 driver 是否可以直接执行传统 x86 port I/O 指令，以及 TSS I/O permission bitmap 的所有权、切换和撤销原则，不决定：

- PIO resource capability 的最终 rights 编码。
- I/O port interval allocator 的具体数据结构。
- grant/revoke syscall 的名称和参数。
- Phase 1 是否立即实现 direct PIO。
- virtual machine 或 nested virtualization 的 I/O interception。

### 决策

Zero 长期保留 ring 3 driver 直接执行传统 x86 port I/O 指令的能力，但权限必须由 capability 和 TSS I/O permission bitmap 精确限制。

基本模型：

- 默认所有 ring 3 process 禁止全部 port I/O。
- driver manager 不能仅凭 port number 授权；它必须持有对应 device/PIO resource capability。
- 内核根据合法 resource capability，为目标 driver process 建立或更新 PIO permission set。
- PIO permission 归属于 process，而不是单个 thread；同一 process 的 thread 共享 address space、capability space 和直接 PIO 权限。
- 每个 CPU 拥有自己的 TSS 和实际供硬件读取的 I/O permission bitmap。
- scheduler dispatch 用户 thread 时，确保当前 CPU TSS bitmap 与该 thread 所属 process 的 PIO permission set 和 generation 一致。
- CPU idle 或运行无 direct-PIO authority 的 process 时，TSS bitmap 必须处于 deny-all 状态。
- 用户态始终保持 `IOPL=0`，不通过提高 IOPL 允许通用 I/O。

硬件不会修改 I/O permission bitmap，因此 context switch 不需要从 TSS “保存”变化。切换操作是把目标 process 的授权状态安装或同步到当前 CPU 的 per-CPU TSS bitmap：

```text
process PIO policy
    ports/ranges + generation

CPU dispatches thread from process
    -> compare installed process/generation
    -> if different, install target bitmap into this CPU TSS
    -> return to ring 3

ring 3 driver
    -> IN/OUT instruction
    -> CPU consults current TSS IOPB
    -> allowed port executes directly
    -> denied port raises #GP
```

禁止访问的 port 产生用户态 `#GP`，并遵守 `entry-abi.md` 的用户 fault policy。未被合法处理时，默认终止整个 driver process并触发 device resource revocation。

### TSS 与 Bitmap 规则

- TSS `iopb` offset 必须显式设置。
- deny-all 场景可以使用完整全 1 bitmap，或把 `iopb` 设置到 TSS limit 之外；实际实现必须统一，不能保留默认零值。
- 允许 direct PIO 时，TSS limit 必须覆盖 bitmap 和 x86 要求的结尾 sentinel byte。
- bitmap 中 bit 为 0 表示允许对应 port，bit 为 1 表示拒绝。
- bitmap 尾部必须提供值为 `0xff` 的额外 terminator/sentinel byte，防止跨边界访问绕过检查。
- 8/16/32-bit I/O 必须要求操作覆盖的全部 port bytes 都被授权。
- string I/O 指令和 REP I/O 若被允许，仍只能访问 bitmap 授权的 port；是否在初期主动禁止或限制以后单独决定。

### Context Switch 与缓存

process 的 PIO policy 可以用规范化 port interval set 和 materialized bitmap 表达。每次 thread switch 不必无条件复制完整 bitmap：

- per-CPU状态记录当前安装的exact typed process identity/incarnation和non-wrapping PIO-policy incarnation；debug ID不得参与该fence。
- 切换到同一process incarnation的另一个thread，且PIO-policy incarnation未变化时，不需要重新安装bitmap。
- 切换到不同process incarnation、PIO-policy incarnation改变或进入idle时，必须更新为目标bitmap或deny-all。
- bitmap 更新必须在返回 ring 3 之前完成。
- 初期可以直接复制完整 bitmap以优先保证正确性；后续再使用 dirty-word/range update 等优化。

不能让 TSS bitmap 直接指向 process 内可被其他 CPU 并发修改的共享内存，因为硬件读取与 policy update 之间需要明确同步。每 CPU TSS 使用自己的稳定 bitmap storage。

### Grant 与 Revocation

授权流程：

```text
validate device/PIO resource capability
    -> validate requested port range is within resource
    -> reject overlap/conflicting ownership
    -> update process PIO policy
    -> increment policy generation
    -> synchronize CPUs running that process
    -> permission visible on next safe return to ring 3
```

撤销流程：

```text
mark PIO authority revoked
    -> prevent new grants/uses through kernel API
    -> increment policy generation
    -> identify CPUs running target process
    -> request owning CPUs enter kernel/safe point
    -> install deny-all or updated bitmap
    -> acknowledge synchronization
    -> only then consider direct PIO access revoked
```

- 撤销不能只更新 process metadata并等待未来自然 context switch。
- driver process 可能正在其他 CPU 的 ring 3 中直接执行 `IN/OUT`，因此 revoke 必须同步 active CPUs。
- device reset、driver death、claim revocation 和 process DYING 都必须触发 PIO revocation。
- 对正在执行的单条 I/O 指令无法“回滚”；撤销保证是在同步完成后不再允许新的 direct I/O。
- process DYING 后不得返回 ring 3 继续使用旧 bitmap。

### 保留与禁止范围

direct PIO capability 只能覆盖 driver 实际拥有的 device port ranges。即使在 debug mode 或 driver process 中，也不能默认开放平台全局端口。

默认禁止直接授权：

- PCI configuration mechanism `0xcf8/0xcfc`。
- PIC、PIT 等由内核全局拥有且会影响系统调度/中断的端口，除非未来明确移交整个控制器。
- system reset、power-management 和 firmware global-control ports。
- 可影响其他 device/resource domain 的 bridge 或 platform control ports。
- 任何未由 resource manager 证明归属目标 device claim 的范围。

PCI config、MSI、bus master、BAR 和 power state 继续通过受控 kernel mechanism/broker 管理，不能因 driver 获得某个 PIO BAR 就开放任意 PCI config access。

### Mediated PIO 与 Direct PIO 的关系

初期可以先提供 mediated syscall：

```text
pio_read8/16/32
pio_write8/16/32
```

mediated PIO 和 direct IOPB PIO 使用同一 resource capability 与 ownership policy：

- mediated path 适合早期实现、低频访问、审计和不希望安装 direct bitmap 的 driver。
- direct path 适合性能敏感或大量传统 I/O 的 ring 3 driver。
- direct path 是优化后的授权执行方式，不是绕过 capability 的第二套权限系统。
- driver protocol 不应假设所有架构都支持 x86 IOPB；跨架构 runtime 可以回退到 mediated mechanism。

### 采用原因

- 传统串口、PS/2、部分 ACPI/平台设备和 legacy PCI device 仍依赖 port I/O。
- 逐次 syscall 代理高频 `IN/OUT` 会产生不必要的 entry/exit 开销。
- TSS IOPB 能以单 port 粒度在 CPL3 执行硬件检查，同时保持 IOPL=0。
- process-owned policy 与 per-CPU installed bitmap 适配当前统一 process/thread 和 per-CPU TSS 模型。
- generation 检查避免同 process thread switch 时重复复制完整 8 KiB bitmap。
- 保留 mediated fallback 可以分阶段实现，并支持审计或非 x86 平台。

### 不采用的方案

不采用给 driver 设置 `IOPL=3`。

主要原因：

- driver 将可以访问全部 65536 个 I/O ports。
- capability 和 device resource ownership 无法限制实际硬件访问。
- driver compromise 可以修改系统全局控制器、PCI config 和 reset port。

不采用每个 thread 独立拥有 PIO policy 的默认模型。

主要原因：

- device claim 和 driver authority属于 process 资源域。
- 同一 driver process 内线程通常需要一致硬件权限。
- per-thread bitmap 增加 memory 和 context-switch cost，却没有当前具体隔离需求。
- 如未来需要 worker 级最小权限，应通过拆分 driver process/执行域或另行确认 thread-scoped authority。

不采用仅更新共享 policy、等待下次普通调度时自然撤销。

主要原因：

- target driver 可能持续在 ring 3 运行并执行 direct I/O。
- revoke 返回后权限仍实际有效会破坏 capability revocation 语义。

### 实现不变量

- 所有 CPU 的 TSS IOPB 默认 deny-all。
- user RFLAGS 返回路径必须强制 `IOPL=0`。
- direct PIO grant 必须来源于目标 process 有权接收的 device/PIO resource capability。
- process policy 和 per-CPU installed bitmap 必须有 generation 或等价一致性标识。
- CPU 返回 ring 3 前，installed bitmap 必须匹配 current process 和当前 policy generation。
- bitmap copy/update 期间不得返回用户态，也不得让硬件读取半更新 policy。
- revoke 完成前必须同步所有正在运行目标 process 的 CPUs。
- process DYING/DEAD、device claim revoked 或 driver death 后，不能保留 direct PIO authority。
- 16/32-bit 和 string I/O 不得跨越未授权 port bit。
- denied I/O 产生用户 `#GP`，不能升级为 kernel fault。
- debug capability 不自动赋予 PIO authority。
- direct PIO 不自动赋予 MMIO、PCI config、IRQ、DMA 或 reset authority。
- CPU offline/online 和 TSS reinitialization 后必须恢复 deny-all，直到 scheduler 安装合法 policy。

### 专题影响

- `execution.md` 的 process 需要 PIO policy/generation，per-CPU state 需要 installed owner/generation。
- `entry-abi.md` 必须在用户返回路径强制 IOPL=0，并把 denied PIO `#GP` 作为用户 process fault。
- `capability.md` 需要定义 PIO resource capability、rights attenuation、process grant 和 revocation。
- `services.md` 的 driver manager 负责根据 device claim 派生最小 PIO ranges。
- `debugging.md` 的 driver debugging 不得绕过 PIO resource authority。
- `testing.md` 需要覆盖 allow/deny、跨宽度访问、SMP revoke、same-process switch cache 和 driver death cleanup。
- `phases.md` 可以先实现 mediated PIO，再加入 process policy 与 per-CPU IOPB direct path。

### 未决问题

- direct PIO 首次进入哪个实施阶段。
- process PIO policy 使用完整 bitmap、interval set，还是同时维护二者。
- grant/revoke 是否允许 process 自己用已持有 resource capability配置，还是只能由 driver manager 操作。
- string I/O 和 REP I/O 是否在首版 direct PIO 中开放。
- policy update 时采用 stop-the-world、targeted IPI safe point 还是 return-to-user lazy barrier；无论选择哪种，revoke 返回前必须完成同步。
- direct PIO 操作是否需要可选 trace/audit hardware support 或 sampling。

## Device Tree、Claim 与 Resource Capability 的分层

状态：`SUPERSEDED`

本节保留早期“description、claim、resource capability、hardware enforcement分层”的讨论记录；
其中单一device tree、ACPI/PCI/platform归一化、ring 0/ring 3归属未决及专用IRQ接口已经被
`device-graph.md`中的provider-owned attachment、kernel operational graph、Catalog ABI reset、
userspace uACPI和通用`INTERRUPT_EVENT`确认决策取代。后续实现不得继续从本节推导builtin driver、
raw ACPI node、扁平Catalog或每IRQ专用wait ABI。

本`SUPERSEDED`节以下直至下一项`CONFIRMED`章节之前的世代、登记表、设备树所有者及同步未决项全部是历史语义，不属于
KARCH-004同步候选，也不得与后续已确认的声明组规则合并解释。长期替代语义只来自`device-graph.md`、本文非历史章节及后续
KARCH-006/KARCH-008。

### 历史范围

本节原本讨论从ACPI/PCI/platform信息构造device tree并参与driver匹配和资源授权。其ring 0/ring 3归属、
ACPI namespace迁移、claim/resource enumeration和isolation/reset group边界现均由`device-graph.md`接管；
未在该权威文档冻结的精确ABI与算法只能在后续ABI/implementation contract中决定。

### 决策

设备访问分为四层：

```text
device tree / descriptor
    discovery and description

device claim
    exclusive ownership and lifecycle boundary

resource capability
    actual process-bound authority

hardware enforcement mechanism
    TSS IOPB / page table / IRQ object / IOMMU
```

#### Device Tree 与 Descriptor

内核启动期或可信 device manager 根据 ACPI、PCI 和 platform discovery 构造规范化 device graph。device node 可以包含：

```text
identity
    ACPI path, HID, CID, UID
    PCI segment:BDF, vendor/device/class
    platform identity

state
    discovered, unbound, claimed, active, quiescing, failed, removed

resources
    PIO ranges
    MMIO ranges/BARs
    IRQ/GSI/MSI possibilities
    DMA constraints
    controlled PCI config operations
    reset/power dependencies

relationships
    parent/children
    isolation group
    reset group
    shared resource dependencies
```

device descriptor 只说明系统发现了什么，不直接授予访问权限。用户态不能把自报的 descriptor、physical address、GSI 或 port number 当作 authority。

ACPI `_CRS`、PCI BAR 和 platform 固定资源应尽量归一化为 typed resource descriptor：

```text
RESOURCE_PIO
RESOURCE_MMIO
RESOURCE_IRQ
RESOURCE_DMA_CONSTRAINT
RESOURCE_BUS_CONFIG
RESOURCE_RESET
RESOURCE_POWER
```

descriptor 中可以包含 base/length、trigger/polarity、cache policy、address width 等数据，但 driver 必须持有相应 capability 才能实际使用。

#### Device Manager 与 Claim

ring 3 device/driver manager 负责：

- 枚举其有权管理的 device namespace。
- 根据 identity、properties 和 driver manifest 匹配 driver。
- 请求 claim 目标 device。
- 启动 driver process。
- 将经过衰减的 device/resource capabilities 作为 bootstrap capabilities 传入。
- 观察 driver death 并决定 restart/rebind policy。

claim 成功前，内核可信机制至少验证：

- device 当前允许被 claim。
- 没有冲突 owner。
- isolation group 是否可安全分配。
- reset group 和共享资源依赖是否允许独立控制。
- resource ranges 与全局 resource ownership database 一致。
- 当前 generation/state 未发生变化。

device claim capability 表示对该 device 当前 claim generation 的所有权，不是设备树节点指针，也不是全局 device ID。

#### Resource Capability 派生

claim owner 可以在 policy 允许范围内获得或派生该 device 的资源 capability，例如：

```text
device claim capability
    -> PIO resource capability
    -> MMIO resource capability
    -> IRQ capability
    -> DMA/domain authority
    -> controlled PCI config capability
    -> reset capability
```

driver 通常获得驱动该设备所需的完整资源集合，但不是无条件获得 node 下所有描述内容：

- inspect-only identity/property 不等于操作 authority。
- shared/global resource 需要单独仲裁。
- parent bridge、controller 或 platform-global resource 不因 claim child 自动下放。
- capability 可以只覆盖 resource 的子范围或 rights 子集。
- resource capability 必须绑定 device claim generation；reset、remove 或 rebind 后旧 capability 失效。

普通 driver 默认只获得：

- 自己的 device capability。
- 启动和协议所需的只读 descriptor/properties。
- 已派生给自己的 resource capabilities。
- policy 明确允许的有限 parent relationship 信息。

普通 driver 不默认获得完整 device tree 的枚举和管理能力。

#### Hardware Enforcement

不同 resource capability 使用不同内核机制落实：

```text
PIO capability
    -> mediated pio syscall
    -> or process PIO policy + per-CPU TSS IOPB

MMIO capability
    -> trusted physical resource registry lookup by resource identity
    -> descriptor/registry generation, interval, granularity, cache consistency
    -> validated user mapping with resource bounds + NX + cache type

IRQ capability
    -> IRQ object
    -> notification/waitset + ack/unmask

DMA authority
    -> DMA object
    -> page pin + IOVA + IOMMU domain

PCI config capability
    -> filtered broker operations
    -> no raw ECAM/CF8-CFC access
```

device tree 是描述/发现平面，claim 是所有权边界，resource capability 是实际授权，IOPB/page table/IRQ/IOMMU 是执行机制。

### 示例

Legacy UART：

```text
platform.uart0
    PIO [0x3f8, 8]
    IRQ 4

device manager atomically commits platform.uart0 claim
    -> uart claim capability
    -> resource bundle

kernel opens typed resources from the bundle
    -> PIO capability for 0x3f8-0x3ff
    -> IRQ capability for IRQ 4

driver bootstrap receives local handles
    -> install direct PIO or use mediated PIO
    -> bind IRQ notification
```

PCI MMIO device：

```text
pci:0000:00:02.0
    BAR0 MMIO [base, length], prefetchable
    MSI capability

device manager atomically commits function claim
    -> device claim
    -> resource bundle

driver opens typed bundle members
    -> BAR0 resource capability
    -> IRQ/MSI capability

driver maps BAR0
    -> offset/length checked
    -> user RW or R, NX
    -> UC/WC selected by resource policy
```

driver 不获得 BAR 外的 physical range，也不能因持有 BAR capability 访问任意 PCI config、其他 function 或 parent bridge。

### Shared 与 Global Resource

以下资源不能因 claim 一个 node 自动全部下放：

- parent PCI bridge configuration 和 windows。
- 整个 PCI ECAM 或 `0xcf8/0xcfc`。
- LAPIC、IOAPIC 和 platform interrupt controller。
- ACPI PM/SMI global registers。
- shared GPIO、clock、reset 或 power controller。
- 同一 IOMMU/reset/isolation group 中其他 function 的资源。
- system reset 和全局 power control。

这些资源需要：

- 保留在 kernel mechanism 中。
- 由专门 controller service 拥有并提供协议。
- 或通过更高层 group claim 整体分配。

具体选择在各 resource/controller 专题确认。

### Trust Boundary

即使未来 ACPI namespace 和完整 device manager 运行在 ring 3，最终硬件授权仍由内核可信资源控制层验证。

ring 3 service 可以提出：

```text
claim this discovered device
open the MMIO/PIO/IRQ resource matching this reviewed selector
map this typed MMIO resource subrange
```

但不能仅声明：

```text
this process should access physical address X
this driver owns port Y
deliver GSI Z to me
```

内核需要根据可信 discovery snapshot、受控 PCI config、resource ownership database、generation 和 claim state 重新验证。

### 采用原因

- 设备发现信息和实际权限明确分离。
- driver manager 可以执行灵活匹配策略，而内核保持最终资源安全边界。
- resource capability 精确表达最小权限和 generation，支持撤销、reset 和 rebind。
- driver 不需要访问完整 device tree 即可操作自己的设备。
- ACPI、PCI 和 platform device 可以通过统一 typed resource model 进入后续授权流程。
- 专用硬件机制保留 PIO/MMIO/IRQ/DMA 各自正确的隔离与生命周期。

### 不采用的方案

不采用把 device tree node pointer 或全部裸 resource address 直接交给 driver。

主要原因：

- pointer 不是 capability，也无法稳定跨 address space。
- node 生命周期、generation 和 reset 后 stale reference 难以控制。
- driver 可以绕过 resource bounds、cache policy 和 shared-resource arbitration。

不采用仅凭 device tree 可见性自动获得 resource authority。

主要原因：

- 可发现不等于可访问。
- `/sys`、registry 或 inspect protocol 暴露节点后不能隐式扩大硬件权限。
- 多个 driver 都可能看到同一 node，但只有 claim owner 可以使用资源。

不采用让 ring 3 ACPI/device service 自报任意物理资源后内核无条件映射。

主要原因：

- compromised service 可以请求 kernel memory、其他 device BAR 或平台控制资源。
- ring 3 policy service 不能成为物理资源真实性的唯一信任根。

### 实现不变量

- device descriptor 和 resource descriptor 本身不是授权凭据。
- device claim 必须绑定 object identity 和 generation，不能只使用全局整数 ID。
- 同一独占 device generation 同时最多有一个 claim owner。
- resource capability 必须来源于有效 claim 或明确的上级 controller authority。
- typed resource capability 的 range 必须是可信 resource record 的子集。
- rights delegation 只能减少。
- reset、remove、claim revoke 和 rebind 必须递增 generation，使旧 resource capability 失效。
- shared/global resource 不得因 child claim 隐式授权。
- driver process 只能使用安装在其 capability space 中的 local handles。
- MMIO/PIO/IRQ/DMA 的最终内核操作必须重新验证 capability、generation 和 target process。
- MMIO descriptor base 不是物理地址信任根；只有不与RAM/buddy/kernel/firmware重叠、无interval/cache alias且
  descriptor逐字段匹配的kernel registry publication才能成为mapping authority。
- driver death/process DYING 必须启动 resource revoke，而不是等待 capability 自然关闭。
- device manager 的完整树管理 authority 不得默认转移给 driver。
- debug capability 不自动赋予 device tree 管理或 resource access authority。

### 专题影响

- `capability.md` 需要定义 device claim、resource bundle/typed authority、generation 和 revocation tree。
- `services.md` 需要定义 device manager、driver manifest、bootstrap capability 和 restart policy。
- `memory.md` 的 MMIO mapping 只接受 MMIO resource capability，不接受裸 physical address。
- `ipc.md` 可以传递 attenuated resource capability，但 transfer 必须服从 claim policy。
- `vfs.md` 的 `/dev` 和 `/sys` node 只提供命名/inspect/connect，不直接包含 kernel pointer 或隐式 resource authority。
- `testing.md` 需要覆盖 conflicting claim、stale generation、subrange derivation、driver death 和 shared resource denial。
- `phases.md` 应先保留可信内核 discovery，再逐步把匹配和 device manager policy 移到 ring 3。

### 未决问题

- device tree 的 authoritative object 存储在内核还是 ring 3 device manager，及二者如何同步 generation。
- resource record 的稳定 framing、selector 和 typed bundle open ABI。
- driver bootstrap 如何原子接收 claim、resource bundle和其他启动capability，不暴露安装顺序或手工rollback。
- shared controller resource 使用代理 service、subresource capability 还是 group ownership。
- hotplug/remove 的 event、quiesce deadline 和 forced revoke 协议。

## 最小安全 Device Claim Group

状态：`CONFIRMED`

### 决定范围

本决策确定 caller 请求单个 device 时，内核如何决定实际 claim/revoke 单位，以及扩大到 group 时的显式确认要求，不决定：

- PCI ACS、IOMMU group 和 reset dependency 的具体探测算法。
- group descriptor 的最终序列化格式。
- 一个 group 内由单 process 还是同 supervisor 下多个 process 协作。
- SR-IOV、PASID、SVA 等高级隔离模型。
- 无 IOMMU 平台的最终 trusted-driver policy。

### 决策

device manager 可以按单个 device node/function 发起 claim 请求，但该 node 只是请求目标，不保证是最终安全分配单位。

内核可信 resource/isolation layer 计算包含目标 device 的最小安全 claim group。计算至少考虑：

- IOMMU requester/domain isolation capability。
- PCIe ACS 与 peer-to-peer forwarding 路径。
- multifunction device 和共享 requester behavior。
- reset dependency，包括 FLR、device-specific reset、secondary bus reset 和 platform reset 范围。
- shared MMIO/PIO/IRQ/controller resource。
- firmware reserved memory/RMRR 和不可分割 ownership constraint。
- bridge、bus mastering 和 hotplug dependency。

实际 claim 单位是该最小安全 group：

```text
request claim(device A)
    -> compute minimum safe group G
    -> return group members, reasons and resource summary
    -> device manager explicitly accepts or rejects G
    -> claim all members of G atomically
```

如果 group 只包含请求 device，可以直接继续普通单设备 claim。

如果 group 包含额外 device/function：

- 内核不能静默把额外成员和权限附带给 requester。
- 必须向 device manager 明确返回完整成员集合、扩大原因和主要资源影响。
- device manager 必须显式接受整个 group 后才能完成 claim。
- group 内成员必须整体进入 compatible ownership domain。
- group 的 claim、IOMMU attach、bus-master enable、quiesce、reset、revoke 和 release 按整体协调。
- 不能把同一不可安全隔离 group 的成员同时分配给互不信任的 owner。

claim group capability表示当前group claim incarnation的所有权。单member resource capability从该group claim派生，但不能脱离其生命周期继续有效。

### Group 生命周期

```text
DISCOVERED/UNBOUND group
    -> immutable claim proposal
    -> atomic claim commit + authority installation
    -> CLAIMED
    -> configure blocked/new IOMMU domain
    -> open typed member resources from bundle
    -> ACTIVE

driver death / revoke / remove / reset
    -> group QUIESCING
    -> stop all member resource access
    -> mask/disable member IRQs
    -> disable bus mastering for all affected members
    -> detach/block IOMMU group
    -> perform required group reset
    -> revoke all member capabilities
    -> 退役旧声明实例；重新接纳时创建新实例
    -> UNBOUND / FAILED / REMOVED
```

如果 group reset 会影响 group 外 device，说明当前 group 计算不完整，必须扩大 reset group 或禁止独立 claim。

### 采用原因

- 单 function 是理想最小权限，但硬件不总能提供独立 DMA、P2P 和 reset 隔离。
- 始终按大 parent bus 分配会过度扩大 driver 权限和故障影响面。
- 动态计算最小安全 group 在安全与最小权限之间取得平衡。
- 显式返回扩大原因避免 device manager 在不知情时接收额外硬件控制权。
- group claim incarnation和整体revoke可以保证member capability不会在reset/rebind后继续有效。

### 不采用的方案

不采用始终按单 PCI function/ACPI node 强制 claim。

主要原因：

- 无 ACS 时 peer-to-peer transaction 可能绕过预期 IOMMU隔离。
- 某些 reset 操作会同时重置 sibling function 或整个 downstream bus。
- multifunction/shared requester device 可能无法建立独立 DMA domain。
- 两个不同 owner 会互相影响硬件状态和数据完整性。

不采用始终按整个 parent bus 或最大 IOMMU group 之外更大范围 claim。

主要原因：

- 会把可安全独立的 device 不必要地交给同一 driver domain。
- driver compromise 和 restart 的 blast radius 增大。
- 降低系统并行使用不同 driver/service 的能力。

不采用内核静默扩大 claim 范围。

主要原因：

- requester 无法审计实际获得的硬件 authority。
- driver manifest 可能不支持额外 member。
- 额外 function 可能需要不同协议或存在安全敏感资源。

### 实现不变量

- 同一安全 claim group 同时最多有一个不兼容 owner domain。
- group member set 和扩大原因必须来自内核可信 discovery/isolation data。
- group 大于请求 node 时，必须经过 device manager 显式接受。
- group claim 必须原子完成；失败不能留下部分 claimed members。
- resource bundle和typed member capability必须引用精确parent group claim incarnation。
- group revoke/reset/remove 必须使全部 member resource capabilities 失效。
- group 内任一 member 的 bus-master/IOMMU safety 不能依赖另一个不受控 owner 配合。
- group reset 影响范围不能超出已 claim/协调的 reset group。
- device manager 拒绝扩大 group 后，内核不得退回不安全的单 member claim。
- 无法证明安全隔离且无法整体分配时，claim 必须失败或进入明确 trusted group policy，不能假装已隔离。
- debug capability 不允许拆分或绕过 claim group。

### 专题影响

- `capability.md` 需要支持 group claim parent、resource bundle、typed member authority和整体revocation。
- `services.md` 的driver manager需要展示kernel返回的group members/reasons和bounded claim request结果，并选择能处理整个
  group的driver domain；该展示和选择是userspace policy，不形成kernel proposal object。
- `memory.md`/`device.md` 的 IOMMU 与 DMA object 必须绑定 group/domain，而不是仅绑定单 function。
- `debugging.md` 调试某 driver 不能把同 group device 权限派生给 debugger。
- `testing.md` 需要覆盖 multifunction、无 ACS bridge、shared reset、proposal reject 和 atomic group rollback。
- `phases.md` 在无完整 IOMMU/ACS 支持前可以保守合并 group，但不能错误拆分。

### 未决问题

- atomic claim commit 如何与 inert process/spawn capability installation 组合，同时避免 unknown-commit。
- group member driver protocol 不同的情况下，是启动一个复合 driver process 还是同一受信任 domain 中多个 process。
- trusted no-IOMMU group 如何在 UI、日志和 capability metadata 中明确标记。
- hotplug 导致 group topology 改变时，是否强制 revoke 全 group。
- isolation group 与 reset group 不完全相同时，内部使用一个合并 claim group还是多个关联 group object。

## KARCH-006硬件作用同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- KARCH-006最终确认时，D2中`IOTLB completion -> unmap/unpin -> terminal receipt`只保留为AHCI具体步骤的历史简写；长期撤销还必须
  先证明历史DMA读写完成、旧故障来源/处理路径/记录排空及故障世代交接，再拆除IOVA和解除固定，最后形成资源处置证明并发布
  终态；只有`RELEASED`资源可以重新签发。
- 声明/资源授权只提供安全基线下的精确资源实例；MMIO、PIO、中断和DMA的激活是后续独立作用提交。任何启用或解除屏蔽都是最后
  步骤，此前反向隔离控制、结算根和隔离保留容量已经建立。
- DMA分别结算固定页、IOVA转换和请求者附接。撤销必须证明新请求已关闭、旧请求者/转换不可达、历史读写与旧故障世代已排空，
  此后才能拆除IOVA和解除固定；具体设备命令由KARCH-008有类型作用计划提供。
- MMIO交接同时需要旧处理器本地排序、TLB隔离和总线/设备排序域证明。PIO直接权限提交与调度派遣、恢复和用户返回共同线性化。
- 中断处理函数排空不等于来源静默。向量复用需要来源、路由/重映射、处理器待处理/服务中状态和处理函数联合静默；裸硬件投递
  不假定携带软件实例，证明失败时向量有费用隔离保留。
- KARCH-008决定资源真实性、安全/重置组、具体来源静默和设备命令；设备图移除、驱动死亡或声明终态不能替代KARCH-006隔离与
  `RELEASED/RETAINED/QUARANTINED`资源处置证明。

## KARCH-007驱动验证边界同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- Driver包、manifest、签名域、世代、依赖和profile由首验证器建立的统一用户态验证路径解释；`device_manager`只根据设备事实选择
  候选，并消费绑定精确驱动字节、组件身份和能力计划的已验证启动授权。
- 设备描述、驱动匹配、签名有效或claim成功都不直接授予进程执行权。内核仍独立验证已验证启动授权、目标实例、声明/资源授权、
  权限、配额和KARCH-006硬件作用提交。
- 引导执行闭包不因首个设备或storage consumer需要驱动而扩张到完整driver依赖图；这些组件在首验证器交接后启动。

## KARCH-008声明与驱动同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- 现有Scan/View/Proposal/Receipt/Control/Bundle只作为实验迁移对象；长期声明评估返回不可变记录/验证令牌，声明提交前已有操作身份、
  查询授权和管理器/目标/成员资源及可选监督/接管授权的确定预留槽。它们与共享查询锚在同一事务全有或全无安装；丢失回复时，
  管理器及已选择监督者均可查询精确声明和已安装授权，不产生孤儿声明。
- 声明普通`close`只放弃能力位置。正常release、授权revoke、驱动死亡、管理租约、remove和安全事实变化加入同一关闭主原因与结算根。
  顶层终态内联总体结果并定位每成员资源的`RELEASED/RETAINED/QUARANTINED`明细。
- 每个声明在准入时绑定管理器租约，或预安装故障域外监督/接管授权；无后继控制主体的独立声明不得接纳。KARCH-008最终确认时，
  本候选取代“manager死亡默认清理全部既有claim”的无条件语义。
- 声明成功只建立安全所有权和资源授权，设备保持安全基线；驱动启动、KARCH-006作用、READY和Registry发布是后续独立里程碑。
- 只有重新计算当前安全组且所需旧资源全部`RELEASED`时才可重签发；单成员释放不能绕过共享reset/route/isolation闭包。

## KARCH-011 Device ABI重置同步候选

状态：`CONFIRMED; EFFECTIVE`

- 当前Device纪元是实验主线的破坏性迁移输入，不是稳定基线。新纪元按KARCH-006/008确认模型替换扁平目录、私有绑定和每中断专用形状；
  不保留旧系统调用、对象类型、权限位、类型别名、数值别名或内核转换适配层。
- 破坏性换代审计先绑定兼容承诺索引和编号清单修订并封锁新承诺，再关闭旧`Process`/声明准入和签发者；旧声明及已建立作用按原纪元关闭到
  `RELEASED/RETAINED/QUARANTINED`或安全隔离。KARCH-003业务authority的唯一canonical owner在准入时验证管理器/目标/已选监督者的source
  incarnation、目标操作、允许字段和恢复委托，并把query issuance authorization、操作、序列、槽、query capability安装槽和`PENDING`写入同一事务；类型化query issuer
  只能按该授权在不可逆commit前把凭据写入caller-owned事务槽，capability/authority domain唯一owner按业务授权建立prepared branch并安装衰减后的query capability；业务operation canonical owner作为唯一协调/恢复记录owner，最终commit原子消费两者并发布业务准入和稳定query locator/凭据/能力到独立、期限/费用有界的
  query revoke domain；这不是capability derive/reparent，资源/执行authority或
  签发者撤销不删除已承诺查询路径；无法无扩权
  补装时不接纳换代。凭据、终止结果、成员明细和有界防重放摘要转交只具提交/保管/按凭据披露权的故障域外纪元中立责任主体后，才删除
  旧Device执行面。排空未闭合时不发布新纪元；历史检查点和验证关卡只保留旧提交证据。
- Device稳定分叉必须由独立提案从精确实验修订建立新身份，冻结设备图、声明、资源和中断的外部不变量、公开声明、符合性测试和发布清单；
  不冻结具体实现，实验Device区域继续演进。涉及自治DMA的稳定分叉只能发布到具备跨warm reset硬件fence、固件前可信撤回锚消费级，或能
  证明复位物理停止全部相关DMA的平台；三项可验证机制均不具备的平台从支持矩阵排除，不能用软件取得控制后的早期检查替代。
