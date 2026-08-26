# Boot / Firmware Phase 2历史Gate

状态：`ARCHIVED; NON-AUTHORITATIVE`

当前Gate见`../../gates/boot-firmware.md`，当前机制见`../../implementation/boot-environment.md`，当前限制见`../../status/current.md`。
下文所有“已闭合”“当前”、命令和数值只按归档时证据快照阅读，不建立现行implementation或Gate owner。

本文记录 UEFI entry、early paging、ExitBootServices、ACPI table policy 和 AP
bootstrap 的当前正式发布边界。这里的“通过”要求固件 ABI 与异常输入路径可证明，不能只以
单一 OVMF 正常启动代替。

## 已闭合的代码不变量

- `boot_env`状态机、scoped transaction、normalized memory contract和resource ledger位于
  `include/boot/environment.h`与`src/boot/environment.c`。通用头通过`#include_next`
  加载`include/arch/x86_64/boot/environment.h`中的x86/UEFI requirements profile、provider-private
  milestone aliases和AP resource aliases；通用core不包含x86、UEFI、AP或512 GiB policy。
- EFI system table、boot services、runtime services和loaded-image protocol的关键字段均有
  编译期ABI offset断言。Provider在使用固件服务前校验image handle、table pointer、signature和
  table size，并通过`OpenProtocol`取得Loaded Image；当前没有逐项NULL检查每个必要service entry。
- `_start` 只负责把 UEFI Microsoft x64 ABI 的 `RCX/RDX` 与注入的 `_DYNAMIC/image_base`
  交给 `EFIAPI kernel_entry`；内核 authority 在入口校验后立即固化。当前构建使用 PIC small
  model，避免 large-model GOT 序列绕过项目仅支持的 `R_X86_64_RELATIVE` 重定位模型。
- early page table 明确只导入 firmware `root[0]` 的低 512 GiB identity window。固件可保留
  其他 lower-half root 中的 reserved/MMIO 映射，但它们不会被静默导入。所有新建 page-table
  page 都限制在该窗口，PGD 还额外限制在 4 GiB 以下以满足 AP trampoline 的 32-bit CR3。
- `boot_env_begin()`固定x86/UEFI requirements profile，拒绝空required mask、分类重叠、未知bit、
  capability缺失和architecture prerequisite缺失。当前provider在begin前浅层验证CR3、root[0] present及
  其直接子表地址，并假设整个root[0]页表树可按物理地址identity-read；preliminary memory map只证明
  manageable/runtime range位于512 GiB bootstrap window内，不证明每页实际present-mapped。
- `boot_env_begin()`直接在唯一静态environment backing中分阶段构建，resource登记失败时清零回滚，全部
  成功后才发布`BOOT_ENV_BUILDING`。`boot-env-boundary` Gate禁止把约164 KiB的`boot_environment_t`
  重新作为自动栈对象，避免EFI应用栈上的stack-clash probe在多vCPU OVMF启动中越过可写映射。
- EFI `LoadOptions`按bounded UCS-2处理；所有surrogate code unit（包括合法UTF-16 surrogate pair）均拒绝。
  UTF-8命令行与RSDP在begin前复制到页独占persistent backing，ACPI和正常内核不保存EFI source pointer。
- boot-owned resource ledger使用固定4096条`.bss` backing和稳定`resource_id`，覆盖kernel image、命令行、
  RSDP、final-map buffer、early page-table和两个独立AP固定页。重叠、溢出和容量耗尽均fail-stop。
  allocation seal后memory view按mapping和ledger边界split/overlay；命中boot-owned extent的子段清除
  manageable并标记为kernel-owned，未命中的Loader memory不再整体粗粒度保留。
- Final memory-map buffer在early paging snapshot前以16 MiB固定页独占backing分配并登记。Allocation seal后
  所有Boot Services allocation路径关闭；`EFI_BUFFER_TOO_SMALL`直接失败，不在final map capture期间扩容。
  ExitBootServices仍执行有界`EFI_INVALID_PARAMETER` map-key retry。
- `SetVirtualAddressMap` 使用固件返回的原始 descriptor 顺序。只有带
  `EFI_MEMORY_RUNTIME` 的 descriptor 获得 higher-half `VirtualStart`，其他 descriptor 必须为
  0。usable RAM 与 runtime range 若超出 bootstrap direct map 会明确拒绝；reserved/MMIO 高
  descriptor 可以保留但不能被 allocator 导入。
- EFI provider把descriptor翻译为provider-neutral memory entry；generic和arch PMEM不包含EFI ABI。
  arch pmem 从 `physical_start` 构造 Zero 自己的 direct-map 地址，不再把 UEFI
  `VirtualStart` 错当作普通 RAM 地址。SetVirtualAddressMap 后的 EFI pointer 同时接受 identity
  physical 和已转换的 higher-half runtime 形式；EFI configuration-table discovery只存在于provider
  的pre-higher-half begin-time capture路径。此时Zero尚未安装自己的higher-half页表，configuration
  table的`VendorTable`直接按EFI提供的物理地址消费，不执行内核higher-half pointer normalization。
- RSDP 在交给 uACPI 前验证 `"RSD PTR "` signature、revision、declared length、v1 checksum
  和 extended checksum。uACPI 启用 bad checksum fatal、bad expected-signature fatal 和
  proactive checksum，坏固件表不能降级进入 namespace/device discovery。
- ACPI只通过scoped boot-env firmware-table callback取得persistent RSDP view；该handoff completion表示
  RSDP已导入ACPI模块，不表示`uacpi_initialize()`已在callback内完成。ACPI目录不再包含EFI头、访问
  `g_efi_system_table`、扫描configuration table或维护第二份`g_rsdp_phys`状态。
- Firmware-table、memory、canonical mapping、full publication和deferred reclaim均为single-shot callback
  transaction。Page allocator是同步brokerage transaction，core拒绝嵌套并在seal后关闭，但allocator ops
  本身当前没有scope token强制撤销，调用方不得保存callback参数。
- PMEM withheld index执行`ITERABLE -> INTERNAL_ONLY -> RELEASED`。early paging发布实际identity mapping
  membership，boot-env按范围切分后才设置`BOOT_MEMORY_BOOTSTRAP_MAPPED`；当前production仍要求manageable
  memory位于512 GiB bootstrap window，窗口外staged publication尚未闭合。
- ACPI runtime event 仍冻结：项目没有调用 `uacpi_finalize_gpe_initialization()`，deferred work
  接口稳定返回 `UNIMPLEMENTED`，因此 GPE/Notify 不属于 Phase 2 能力。namespace 初始化所需
  mutex/event 只提供当前同步语义；实现可 drain worker 前不得发布 runtime event API。
- 当前kernel-resident uACPI是过渡实现，不是长期微内核边界。`uacpi_namespace_load()`实际上已经安装并
  unmask SCI，global-lock fixed event也可能启用；因此“runtime event冻结”不能表述为SCI不存在。
  在userspace firmware service和通用`INTERRUPT_EVENT`接管前，不得新增GPE/fixed/Notify consumer。
- AP bootstrap image 必须不超过一个 4 KiB executable page；参数 offset 与两页保留窗口有
  编译期断言。AP readiness 使用 release/acquire 发布；code copy完成后显式保持共享identity/direct-map
  leaf为RWX，避免临时GDT/IDT或descriptor accessed-bit硬件写入在AP启动阶段触发只读页故障。所有
  可用AP逐个发布ready后，BSP才将该leaf收紧为RX，并对所有已启动CPU的低地址和高半alias执行TLB shootdown。
- Early machine probe只负责校验和填充`g_machine_conf`，不输出独立`machine_features`段。正常启动在
  AP readiness完成后调用`boot_dump_print()`，以人类可读分组标题配合版本化`boot_dump.v1 key=value`
  records统一输出CPU、paging、memory/cache、ACPI、IOMMU和PCI事实；runner/build/test metadata使用同一
  schema family，但不再伪装成纯机器证据。

## 异常输入证据

host 合成测试覆盖：

- RSDP 坏 signature、v1 checksum、extended checksum、revision、declared length 和短映射；
- EFI runtime map 保持 descriptor 顺序、非 runtime VirtualStart 清零、runtime 地址转换；
- usable/runtime range 超 direct-map window 明确返回 `-ERANGE`；
- descriptor stride、地址、页数和物理地址宽度溢出继续由 pmem validator 覆盖。
- strict UCS-2 surrogate拒绝、boot-env requirements、scoped capability过期、single-shot completion、
  ledger overlap/容量耗尽、allocation seal和resource release stage。
- withheld memory iterator关闭、未建立direct map时拒绝发布和空索引exactly-once完成。

GCC和Clang host matrix都必须覆盖上述异常输入。QEMU firmware Gate必须记录精确OVMF identity、topology、seed、executed/skipped/failure、
AP启动集合和资源基线，并证明strict ACPI policy加载本profile要求的表、namespace初始化及静态device discovery；结果只由本次Scaffold
result/receipt拥有，不在本文固定数量。

## 尚未关闭的发布证据

- 需要至少一台非 OVMF 固件验证 ExitBootServices map-key retry、runtime descriptor 和 ACPI
  strict checksum policy。严格 policy 可能暴露真实机器的坏表；正式支持矩阵不能以放宽校验
  替代固件缺陷记录。
- Phase 2 明确不支持 usable RAM 或 EFI runtime range 位于 512 GiB 以上。高 reserved/MMIO
  descriptor 本身允许存在，但只有经过各设备资源窗口校验的范围才能访问。
- mapping-membership snapshot和ledger overlay/splitting已实现；尚未关闭的相关限制是512 GiB窗口外manageable
  RAM的二阶段direct-map与publication，以及更深层firmware页表树读取仍依赖provider prerequisite。
- 当前handoff bookkeeping适合现有少量hard-required领域，但optional/absent/policy-skipped尚无完整结果API，
  page allocator callback参数也没有scope token强制撤销。这两项是增加optional artifact或第二个allocator
  consumer前的扩展约束，不阻断当前已验证的x86/UEFI production路径；详细边界见
  `doc/implementation/boot-environment.md`。
- `uacpi_kernel_map()`当前失败值、table/SystemMemory mapping混用、永久UC direct-map mutation、空unmap、
  boot期busy-wait OSL及`cli`后执行S5准备AML均需在扩展ACPI能力前修复。完整uACPI最终迁入userspace
  `firmware_service`，kernel只保留boot-critical typed facts、SCI/PM mechanism和scoped resource broker。

## 验证命令

```sh
make -j4 all
make run-unittest
./scaffold debug qemu-integration --iterations 2 --seed 3 \
  --inject "" --smp 4 --qemu-timeout 30
```
