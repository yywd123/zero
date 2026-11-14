# Firmware Provider、Device Graph与Interrupt Event

状态：`CONFIRMED`

方向变更候选：Catalog 投影与"内核认设备类别"的部分已被 `kernel-resource-arbitration.md`
（内核只做资源仲裁、设备描述归用户态注册表，2026-11-15 方向确认）取代；本文的
firmware 解释、driver 在 ring 3、interrupt event 边界仍然成立。

本文冻结Zero跨架构设备发现、firmware解释、设备关系、用户态driver、interrupt event和Catalog投影的
长期边界。精确syscall编号、record layout及阶段实现仍须在各ABI/implementation contract中单独冻结。

## 微内核边界

- Kernel只负责boot-critical硬件事实、设备identity reconciliation、资源仲裁、隔离、claim、revoke和
  capability enforcement。
- 普通设备driver全部是独立userspace service；kernel artifact不保留`driver_t`、`bus_t`、linker
  builtin-driver registry或generic probe/bind框架。
- HPET、APIC、IOAPIC、VT-d等仍属kernel foundation的机制使用显式typed初始化入口，不改名为
  foundation driver来延续旧driver模型。
- PCI发现保留一个kernel trusted scanner，用于boot期BME deny-all、requester identity、IOMMU和资源
  真实性。匹配由驱动自己按 graph projection 判断，业务配置属于 userspace driver 与 root 的 policy。

## Firmware Provider

Firmware provider是证据适配边界，不是driver、资源owner或policy manager。系统允许多个provider并存，
例如ACPI、DT、UEFI handoff、hypervisor synthetic description及未来其他架构provider。

Provider向core发布：

```text
provider identity and instance generation
provider-local stable key and attachment incarnation
versioned immutable evidence records
provider-native typed relations
resource candidates with provenance
bounded query/event operations
```

ACPI namespace pointer、DT node offset/phandle、UEFI handle及其他native object只存在于provider-owned
attachment中。通用`device_entity`不得包含这些类型，也不得演化为按架构增长的union或`#ifdef`字段集合。

Provider主要使用push transaction：

```text
enumerate evidence
    -> begin inventory transaction
    -> submit attachments/facets/relations/resources
    -> validate and reconcile
    -> atomically publish one bounded reconciliation-domain commit revision/snapshot anchor
```

这里的commit revision只在声明的provider inventory/reconciliation shard和source identity/incarnation内有意义，不是全系统单一graph
counter，也不使无关entity、provider或Catalog projection失效。跨shard transaction必须具有固定participant/dependency上限。

静态identity、关系和资源必须复制为versioned facts。只有Notify、状态重评、power method等真正动态能力
保留受限provider operation。Provider不能因firmware声明直接铸造MMIO、PIO、IRQ、PCI config或DMA权限。

Contract从第一版起支持generation、replacement和removal；初始ACPI/DT实现可以只发布boot-static事实，
但不得用无法表达动态更新的ABI换取短期简单。

## Operational Device Graph

Kernel维护refcounted、generation-bound的`device_entity`：

```text
operational-graph source identity and owner incarnation
kernel-issued stable identity within that source
entity incarnation
lifecycle state
resource-set generation
relation/topology generation
zero or more firmware attachments
zero or more bus facets
claim/isolation/reset group facts
typed relations
```

生命周期至少可表达`DISCOVERED -> PRESENT -> QUIESCING -> REMOVED`。Provider replacement、hotplug或
resource变化必须先阻止新claim，再revoke受影响authority，最后发布新generation或tombstone。

Device graph不是单一parent/child树。至少预留：

```text
BUS_PARENT
FIRMWARE_CONTAINS
DESCRIBES
INTERRUPT_PARENT
IOMMU_GROUP_MEMBER
POWER_DOMAIN
CLOCK_PROVIDER
RESET_PROVIDER
DMA_PROVIDER
DEPENDS_ON
```

第一实现只需闭合当前consumer需要的relation，但record framing和unknown optional relation规则必须允许
扩展。诊断输出可以选择display parent；display tree不承担authority或lifetime语义。

## Bus Facet与Reconciliation

PCI、platform MMIO及未来架构总线通过facet表达，不能扩张common entity字段。ACPI或DT provider发布
PCI host bridge、bus range、config mechanism、address window和interrupt mapping证据；kernel PCI scanner
发布function facet与安全事实。

Reconciliation transaction把ACPI `_ADR`、DT PCI `reg`或其他provider证据关联到PCI function。未匹配的
firmware PCI evidence保持`UNRESOLVED`并阻止claim，不能静默降级为platform device。

### 实现依赖与适配所有权

Operational graph core只拥有entity、relation、generation、lifecycle、capacity和通用结构不变量，不得直接
解释PCI header/BDF/bridge routing、ACPI namespace、provider-native key或Catalog schema。各事实源通过graph
侧独立adapter转换为typed facet、attachment和relation；adapter可以调用graph私有builder，但只能消费事实源的
公共typed contract。

依赖方向固定为：

```text
PCI trusted snapshot ---------> device graph PCI adapter ----+
firmware provider evidence ---> device graph firmware adapter +--> operational graph core
operational graph snapshot ---> Catalog projection adapter ---+
```

胶水代码归拥有转换策略和输出不变量的高层消费者。PCI scanner不认识device graph，firmware provider不直接修改
graph内部数组，Catalog不成为graph事实的第二owner。同一模块对只能存在一个适配方向和一个实现owner，不建立双方
各自转换、共享internal结构或循环依赖。

Graph整体仍可按值拥有typed facts，但common entity不得直接扩张为PCI/ACPI字段集合。实现可以使用
`entity kind + typed fact index/handle`或等价有界结构，把typed fact storage留给对应graph adapter；不得改为
borrowed snapshot指针、`void *` payload或运行时plugin registry。完整snapshot validator由顶层编排组合core、
PCI、firmware和projection validator，core validator自身不反向调用具体adapter。

## Resource Descriptor

Resource descriptor不是authority，且不得过早压平provider语义。至少保留：

```text
resource identity and generation
producer or consumer role
source address domain and translated CPU address
range/window semantics
cache policy and mapping granularity
sharing/exclusivity policy
operation rights
provider provenance and native extension record
controller/dependency relation
```

Interrupt资源使用`interrupt-domain entity + native specifier + normalized attributes`，不以单个GSI或IRQ
整数作为canonical identity。ACPI GSI、DT interrupt cells、IOAPIC、MSI/MSI-X和interrupt remapping均通过
domain-specific resolution进入同一机制。

所有实际访问必须经过统一MMIO、PIO、IRQ、PCI config、DMA/IOMMU及可变clock/reset arbiter。Exclusivity
绑定entity、claim group或具体resource，不依赖PCI singleton特例。

## Catalog ABI Reset

当前Experimental Device ABI epoch 1的扁平Catalog、固定property allowlist、PCI-specific private binding和
独立`irq_wait/read/ack`形状确认重置。项目不保留compatibility alias、旧syscall forwarding或旧record解释。

替代Catalog是device graph的受权投影，而不是第二份canonical数据库。投影按rights暴露：

```text
entity summary and generations
typed relations
bus facets
normalized resource descriptors
claim/isolation group facts
optional privileged provider detail
```

用于后续claim/revalidation的投影必须绑定精确operational-graph source identity/incarnation、snapshot/reconciliation anchor及有固定
上限的entity/resource/relation dependency集合，或使用owner-issued purpose-bound validation token。Aggregate/redacted view可以少披露
identity，但不能因此成为authority。

Graph entity、relation index和resource fact必须解析到typed routing shard。Shard具有owner incarnation、capacity、local revision和
fail-closed终态；split/merge/migration创建新routing incarnation并fence旧route，守恒capacity credit，且relation/reconciliation
transaction保持固定participant closure。精确shard key和storage algorithm留给implementation contract。

Record使用versioned schema identity、critical/optional flag和bounded length。未知optional provider record可
跳过；未知critical authority record必须fail closed。Catalog manager domain死亡不销毁device graph事实；它只结束该manager的
scan/propose authority，既有claim按准入时固定的manager lease或故障域外监督/接管binding结算。

## Generic Interrupt Event

不允许用户态直接执行hard IRQ callback。所有设备IRQ、SCI及未来MSI delivery建立在通用、稳定、owner-bound
的`INTERRUPT_EVENT` authority上：

```text
hardware interrupt
    -> bounded kernel handler masks/snapshots
    -> persistent event state
    -> waitset readiness
    -> userspace reads delivery
    -> exact ACK with KEEP_MASKED or REARM
```

对象绑定provider、entity、claim、resource和exact route identity/incarnation。状态至少包含：

```text
MASKED_IDLE -> ARMING -> ARMED -> DELIVERED_MASKED -> REARMING
                                                \-> REVOKING/FAULTED/DEAD
```

Delivery维护non-wrapping sequence、pending/coalesced count、sticky overflow、first/last timestamp和exact
identity。Level interrupt表示必须service/drain；edge interrupt尽可能计数，无法可靠计数时必须显式标记
coalesced/overflow，不能静默覆盖。ACK必须exactly-once竞争；mask、arm、rearm返回成功时必须已建立可验证的
hardware postcondition。

Sequence exhaustion必须在分配或发布重复值前发生，并原子轮换stream epoch/event incarnation，或进入保持source masked的
terminal fail-closed状态。Outstanding ACK继续绑定旧segment；新segment不得接收旧ACK，且旧delivery/ACK保留必须预留有界容量。

`INTERRUPT_EVENT`是waitset source，使driver同一event loop可等待endpoint、IRQ、process death和deadline。
现有每IRQ专用blocking syscall只作为待迁移实现，不进入替代ABI。

Route provider提供kernel-only的resolve、lease、install-masked、mask/unmask verify、uninstall-drain和release
操作。Revocation先拒绝新操作并同步mask，再在同一稳定点证明source静默、route/remapping关闭、控制器和处理器旧pending/in-service
投递排空及最终handler无在途执行；此后才能释放route/vector、失效route/event incarnation并发布claim terminal。

## uACPI与ACPI Service

完整uACPI、AML interpreter、namespace、GPE worker、Notify和firmware policy最终运行在独立userspace
`firmware_service`，不放入驱动或 root 的业务层。Kernel保留：

- validated immutable ACPI table snapshots及boot-critical typed facts；
- APIC/IOAPIC、PCI requester、IOMMU及early timer启动所需的窄parser；
- SCI route、PM/GPE register和最终reset/sleep transition的受限authority；
- scoped OpRegion broker与generic interrupt-event mechanism。

`firmware_service`负责uACPI lifecycle、`_STA/_INI/_CRS/_PRT/_PRW/_REG`、GPE、Notify及语义事件。它不能
获得任意physical、PIO或PCI config ambient authority。OpRegion按资源类型委托：SystemMemory/SystemIO/
PCIConfig走kernel capability broker；EC、GPIO、SMBus、I2C、SPI、UART等走对应controller service。

ACPI table以immutable WB snapshot交付；SystemMemory OpRegion使用独立、可撤销、cache-correct mapping。
不得继续让table mapping与device MMIO共享“全部改成UC且unmap为空”的OSL路径。

SCI使用通用interrupt-event机制，但其delivery payload由ACPI provider adapter生成typed source snapshot：

```text
event sequence and firmware generation
FIXED | GPE | SCI_ERROR
fixed-event kind or GPE block/index
trigger and status/enable snapshot
overflow and service-required flags
```

Kernel在hard IRQ中只做有界mask、snapshot、必要的安全W1C、persistent publication和EOI。ACPI service在
process context运行AML并以exact generation/sequence ACK决定rearm。Service死亡、overflow或generation变化时
source保持masked。

Power button、sleep button、lid、battery、thermal及OEM Notify由ACPI service转换为typed semantic event，
交给power manager或已claim attachment的OEM driver。OEM driver只能通过attachment session请求policy允许的
method，不能遍历全namespace或执行任意AML path。

## Power与Shutdown

当前收口范围见`../status/current_todo.md`的`DSN-004`：Kernel不再执行ACPI电源管理或初始化AML。
下述长期受限transition机制不构成本轮实现授权。

`init`/power policy service先请求service和driver quiesce，kernel随后完成device claim revoke、DMA/
BME stop和interrupt-event drain。`firmware_service`在中断及OpRegion依赖仍可用时执行`_PTS/_SST`等AML；只有
最终PM1/sleep-control write和CPU terminal stop进入kernel narrow transition。超时或firmware failure进入明确的
forced reset/poweroff fallback及evidence，不在`cli`后busy-wait AML。

## 迁移顺序

### Kernel table-only中间切片

状态：`PROPOSED; MAINTAINER CONFIRMATION REQUIRED BEFORE IMPLEMENTATION`

矛盾是静态表消费者尚依赖uACPI table manager，而PCI扫描入口和firmware attachment仍由AML namespace驱动。
删除解释器不等于删除MADT/HPET/MCFG/DMAR事实；但MCFG的config可访问bus范围也不自动证明PCI root、parent关系或完整requester覆盖。

候选先复用本地uACPI的`UACPI_BAREBONES_MODE`，以`uacpi_setup_early_table_access()`建立有界表目录，保留当前table reference
存活规则；不调用`uacpi_initialize()`或namespace入口。其思想是复用第三方已有的纯表模式，先移出解释器和OSL硬件callback，
而不是同时重写ACPI parser、迁snapshot ABI及修PCI发现。代价是暂留第三方表库、固件物理backing和MCFG借用；不关闭完整`DEV-001`。
另一条路是立即自写窄表目录并抽取全部typed事实，可更早去掉table manager，但同时改变输入范围、checksum、表选择及存活，
扩大首切片的验证面。本轮建议前者，不把中间切片包装成最终snapshot交付。

实际依赖分岔：

```text
RSDP -> table-only目录 -> APIC/IOAPIC(MADT)、HPET、PCI config(MCFG)、DMAR、boot_dump
                      -> MCFG借用必须持续存活，不在初始化结束时reset目录
AML namespace -> _SEG/_BBN -> pci_enumerate_segment -> PCI snapshot -> graph -> VT-d
              -> _STA/_ADR -> firmware attachment（移出Kernel，不伪造替代ACPI事实）
```

隔离编译已验证库本身的裁剪可行性：以`gcc -std=c11 -ffreestanding -DUACPI_BAREBONES_MODE`编译本地source目录，
`ld -r`合并后，`nm -u`只有`memcmp`、`memcpy`及get_rsdp/log/map/unmap四个OSL callback；无allocator、IO、PCI、IRQ或worker依赖。
产物在`/tmp/zero-uacpi-barebones-probe/combined.o`，这不是Kernel构建或guest执行。

实施前仍须确认PCI root事实来源及firmware attachment缺席语义：优先寻找已有typed root事实；若没有，MCFG范围扫描只能作为
显式受限新方案，必须处理多root、同segment分离范围和bridge parent，不能把每个range起始bus猜成root或静默恢复segment0/bus0。
保留trusted scanner的BME与requester验证，不以删AML为理由扩大claim或降低VT-d覆盖要求。

PCI入口核查结果与待裁矛盾：当前`src/drv/bus/pci.c:pci_topology_init()`只建立registry及config访问，不扫描function；
唯一production扫描调用是`src/arch/x86_64/acpi/acpi.c:discover_cb_descending()`在识别ACPI root后调用
`pci_enumerate_segment(NULL, segment, bus)`。`include/boot/environment.h`只交付RSDP等已有领域，没有PCI root记录；
`include/efi/protocols.h`和EFI provider也未接PCI root bridge协议。不能把“已有PCI scanner”误当作“已有独立root来源”。

具体反例：MCFG描述同一segment的bus 0..255，其中有两个独立root bus 0和128；只扫描range起始bus会遗漏第二个root。
反过来逐bus调用现有递归扫描器，会把bridge子bus重复登记并在已有function处返回`-EEXIST`；跳过该错误又可能把子bus当root，
破坏DMAR逐step解析使用的parent事实。MCFG存在本身既不解决漏扫，也不解决parent归属。

范围裁定（维护者，2026-10-17）：绑定范围是x86_64 + UEFI + Intel VT-d（当前实现只用legacy模式：39-bit AGAW，不启用interrupt remapping、
scalable/PASID/ATS与queued invalidation），即该平台的root来源允许直接依赖UEFI root bridge协议。其他架构、非UEFI固件、
AMD-Vi(IVRS)与其他IOMMU实现，以及上述VT-d能力均不在绑定内；平台中立性与provider对称性推迟，不阻塞本切片，也不据此声称该方案跨平台成立。
三种不满足的失败点不同：无UEFI在EFI阶段取不到root来源；有UEFI但无DMAR（如AMD-Vi）使activation plan不可用；二者都不等于“已支持其他平台”。
在该绑定范围内采用UEFI阶段捕获root bridge证据、复制为bounded boot facts并由Kernel scanner独立验证config与bridge关系。
思想是让固件在尚可查询时交付显式入口，而非Kernel执行AML求入口；代价是新增boot领域、EFI协议适配和失败契约，
必须先核UEFI规范及OVMF实际输出，不能用协议名代替完成证据。已读取本地`UEFI_Spec_Final_2.11.pdf`：
UEFI 2.11 §14.2.1（印刷页591–593）提供每个root bridge的`SegmentNumber`，§14.2.18（613–614）提供
`Configuration()`返回的QWORD Address Space Descriptor与End Tag，Resource Type 2表示bus number range；
§14.2.19（615起）要求每个root bridge对应协议handle与device path。这验证了候选的标准输入来源，不证明OVMF实际输出或Kernel接线。
`Configuration()`允许`EFI_UNSUPPORTED`；返回buffer只读、由provider持有，caller不得free，必须在EFI阶段有界复制。
该API没有返回buffer长度，parser需限制descriptor数与读取范围；损坏、缺失或歧义不能降级为猜root。规范此节提供root关联的bus range，
并未独立定义`_BBN`等价字段；把range minimum直接作为scanner入口的条件仍须核实际producer与相应PCI/ACPI规则，不能提前冻结。
OVMF实测（默认debug构建，QEMU q35，`OVMF_CODE_4M.fd`）：`locate_handle_buffer`得到1个handle，`SegmentNumber=0`，
`Configuration()`返回3条descriptor——IO `0x6000-0x6fff`、MMIO32 `0x80000000-0x810fffff`、BUS `min=0 max=0 range_len=1`；
descriptor `len=43`与ACPI QWORD布局一致，min/max/len三组互相自洽。
关键限制：bus descriptor报告的是固件**已分配**范围（edk2侧由`PciHostBridge`的`SetBusNumbers`写入），不是能力上界，
也不等于MCFG的`bus 0-255`访问口径。本机只有总线0故长度为1；把它读成"总线数量"会漏掉桥后设备，
scanner仍须自行递归bridge。协议布局陷阱：`Mem`/`Io`/`Pci`各是`{Read,Write}`两个函数指针，`Configuration`位于offset 136、
`SegmentNumber`位于144；按单指针理解会读到指针碎片（首版探针实测`segment=113762454`）。
备选（推迟，不在本切片）：对允许的MCFG范围做有界两阶段hardware扫描，先收集bridge边再确定扫描拓扑；思想是尽量不依赖固件root描述、
在非UEFI或跨平台时仍可用，代价是更多config读、独立root识别/冲突校验和新的扫描事务，不能直接循环旧递归API实现。
既然x86已绑定UEFI，本条不作为主路径，但仍保留登记，避免以后重推。
绑定UEFI意味着必须显式声明前提：无UEFI root bridge协议或`Configuration()`返回`EFI_UNSUPPORTED`时fail closed拒绝进入扫描，
不得回退到猜segment/bus；本机QEMU无IOMMU时（`implementation=absent`）当前`src/kernel/production_init.c:41–46`已是该形状。
Firmware attachment在AML退出后不伪造`_STA/_ADR`或provider identity；只发布PCI bus事实是否足以支持当前消费者、缺少attachment时
claim与诊断如何表现须检查graph/claim实际路径后确认。不得把表库裁剪当成取消所有firmware evidence职责的授权。
现有实现另有独立失败语义欠账：`acpi.c:314–321`对`_SEG/_BBN`的任意非OK结果都保留零值，不只对方法不存在采用默认；
这不是经审计已完整可靠的root来源，迁移时应区分缺省与求值失败，不机械延续错误fallback。

Table-only目录容量、超限拒绝、checksum策略和只读使用阶段也须核源码后明确；barebones内部锁为空，不承诺并发运行期安装/卸载。
现有map failure必须返回`UACPI_MAP_FAILED`，不能继承`NULL`；移除AML后table mapping不再需要为OpRegion统一改UC，
但cache属性与来源准入仍需独立确认，不在本候选里假称已经解决。

完成门禁：真实production与integration闭包不含AML初始化/执行和电源管理消费者；保留静态事实与PCI安全路径有target证据；
容量、输入损坏与越界各有对应拒绝，重新引入AML消费者产生编译/link负证。实验不修改第三方源码，也不提前接ones公共ABI。

### 长期迁移顺序

1. 修复当前uACPI map failure sentinel、mapping类型混用和SCI半启用等正确性缺陷。
2. 删除空`stage_hook`、不可用AHCI D2 backend及其他无consumer负资产。
3. 分类并迁出HPET、Bochs VGA、AHCI、Gen9等builtin probe，删除`driver_t`/`bus_t`框架。
4. 从MADT、MCFG、HPET、DMAR、FADT提取kernel-owned typed boot facts，停止subsystem直接持有uACPI table。
5. 建立provider attachment、device entity、typed relation/resource和reconciliation transaction。
6. 重置Catalog ABI并让Catalog完全由device graph投影生成。
7. 建立通用`INTERRUPT_EVENT`、waitset adapter、route lease和exact ACK/rearm。
8. 以SCI adapter验证shared/global interrupt source delivery。
9. 启动独立userspace `firmware_service`并在其中运行uACPI与drainable worker。
10. 接入EC/controller OpRegion delegation、fixed event、Notify和power policy。
11. 仅在worker、drain、ACK和controller dependency闭合后调用`uacpi_finalize_gpe_initialization()`。
12. 实现DT及其他架构provider，删除临时ACPI/PCI diagnostic tree。

## 实现不变量

- Firmware evidence、device description和resource authority始终分离。
- Provider native pointer/handle不跨provider attachment泄漏。
- Catalog ABI重置不保留旧epoch兼容层。
- Kernel不恢复普通builtin driver或通用probe callback。
- Userspace不能自报raw physical address、port、GSI、BDF或IOVA取得authority。
- SCI和普通设备IRQ共享通用event lifecycle，但保留各自typed payload与provider route policy。
- uACPI移出kernel后仍通过kernel验证的table、resource和interrupt authority运行，不成为第二个硬件信任根。
- 第一实现可boot-static，但identity、generation、removal和record framing不得阻止后续动态provider。

## 延后项

- 替代Device ABI的精确epoch编号、syscall和值布局。
- Provider record schema registry的具体numeric allocation。
- MSI/MSI-X、interrupt remapping和共享IRQ的首个实现阶段。
- ACPI service crash recovery是否重建namespace还是触发system degraded/reboot。
- suspend/resume S1-S4及wake vector完整协议。

## 资源授权与作用接口

- 路由/向量释放前必须在同一稳定点证明来源静默、路由/重映射关闭、控制器和处理器旧待处理/服务中投递排空，以及最终处理函数
  无在途执行。
- Firmware evidence、设备描述和Catalog投影不是硬件作用授权。资源/声明授权必须绑定精确实体、资源和世代，作用接口只消费该授权
  建立映射、PIO、中断或DMA作用。
- 设备图负责给出最小安全组、请求者/重置/路由依赖和可用设备特定屏障；这些声明必须由内核验证，不能把用户态“已静默”陈述
  直接当作复用证明。
- 作用接口返回作用身份、提交状态、隔离范围和资源处置终态。设备图、声明和驱动生命周期只能消费该终态，不能自行提前释放
  物理区间、端口、IOVA、固定页、路由或向量。
- 资源描述、查询游标、操作身份和中断序号都不是持有者授权；需要再次建立作用时必须重新验证当前规范资源实例。

## 设备图、声明与中断

- 仅在线attachment替换可保留已接纳静态事实；provider replacement不自动等同hotplug revoke。Claim按管理器租约撤销或由预安装的
  监督/接管授权继续控制。
- Provider inventory明确为完整替换或增量变更；完整替换缺失项等价撤回，增量必须显式列出撤回。修订缺口冻结新声明并要求完整
  重建，不能继续把旧记录当作`PRESENT`。
- 运行设备图按分片拥有实体、关系和资源事实；跨分片关系有唯一关系所有者和端点关联完整性所有者，反向缓存只是投影。安全组
  指纹覆盖provider inventory、关联切面及IOMMU、
  requester、ACS、reset、共享控制器、保留内存和hotplug事实所有者实例/修订。
- Catalog只作受权投影；资源可请求权限由内核资源仲裁器派生。安全组扩大需要覆盖全部成员的组审查授权，隐藏成员不能用不透明
  布尔接受绕过。
- `INTERRUPT_EVENT`确认/重启与撤销硬件步骤正式串行化；共享线使用单一整线事件或内核父状态，不可观测且不可重扫的边沿不接纳
  长期用户确认模式。
- 存在性墓碑、声明生命周期结果和KARCH-006资源处置终态是不同不可变事实；`REMOVED`不能解释为资源已释放。

## Projection与Claim实验ABI换代

- Device graph projection、snapshot/rescan、typed claim和`INTERRUPT_EVENT`分别绑定精确实验contract identity。
- Cursor、snapshot、operation、claim和event固定创建时的source、issuer及incarnation，不能透明解释为新ABI对象。
- 破坏性换代同步迁移仓库内全部producer、consumer、测试和工具，不保留旧record互译、alias或双版本分派。
- 换代关闭旧projection、snapshot、operation和claim的新准入；既有操作与claim按原binding到达terminal或安全隔离。
- 只有旧操作和claim完成结算或隔离后，才删除旧projection、parser、claim入口和对应执行面。
- Projection只投影operational graph事实，不因ABI换代成为第二份authority database或接管旧claim authority。
- ABI编号、墓碑和稳定身份建立统一遵循`doc/abi/lifecycle.md`，本专题不复制通用ABI治理。
- 真实独立升级consumer或跨升级持久读取需求出现前，projection wire/schema保持experimental且不建立稳定分叉。
