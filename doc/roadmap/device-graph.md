# Firmware Provider、Device Graph与Interrupt Event

状态：`CONFIRMED`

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
  真实性。完整匹配、driver选择和业务配置属于userspace `device_manager`及driver。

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
    -> atomically publish graph generation
```

静态identity、关系和资源必须复制为versioned facts。只有Notify、状态重评、power method等真正动态能力
保留受限provider operation。Provider不能因firmware声明直接铸造MMIO、PIO、IRQ、PCI config或DMA权限。

Contract从第一版起支持generation、replacement和removal；初始ACPI/DT实现可以只发布boot-static事实，
但不得用无法表达动态更新的ABI换取短期简单。

## Operational Device Graph

Kernel维护refcounted、generation-bound的`device_entity`：

```text
kernel-issued stable identity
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

Record使用versioned schema identity、critical/optional flag和bounded length。未知optional provider record可
跳过；未知critical authority record必须fail closed。Catalog manager domain死亡不销毁device graph事实；它只
结束该manager的scan/propose authority并触发其claim cleanup。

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

对象绑定provider、entity、claim、resource和route generation。状态至少包含：

```text
MASKED_IDLE -> ARMING -> ARMED -> DELIVERED_MASKED -> REARMING
                                                \-> REVOKING/FAULTED/DEAD
```

Delivery维护non-wrapping sequence、pending/coalesced count、sticky overflow、first/last timestamp和exact
identity。Level interrupt表示必须service/drain；edge interrupt尽可能计数，无法可靠计数时必须显式标记
coalesced/overflow，不能静默覆盖。ACK必须exactly-once竞争；mask、arm、rearm返回成功时必须已建立可验证的
hardware postcondition。

`INTERRUPT_EVENT`是waitset source，使driver同一event loop可等待endpoint、IRQ、process death和deadline。
现有每IRQ专用blocking syscall只作为待迁移实现，不进入替代ABI。

Route provider提供kernel-only的resolve、lease、install-masked、mask/unmask verify、uninstall-drain和release
操作。Revocation顺序固定为拒绝新操作、发布terminal readiness、同步mask、source quiesce、handler drain、
route/vector release、generation invalidation和claim terminal publication。

## uACPI与ACPI Service

完整uACPI、AML interpreter、namespace、GPE worker、Notify和firmware policy最终运行在独立userspace
`firmware_service`，不放入`device_manager`或普通OEM driver。Kernel保留：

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

`system_manager`/power policy service先请求service和driver quiesce，kernel随后完成device claim revoke、DMA/
BME stop和interrupt-event drain。`firmware_service`在中断及OpRegion依赖仍可用时执行`_PTS/_SST`等AML；只有
最终PM1/sleep-control write和CPU terminal stop进入kernel narrow transition。超时或firmware failure进入明确的
forced reset/poweroff fallback及evidence，不在`cli`后busy-wait AML。

## 迁移顺序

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
