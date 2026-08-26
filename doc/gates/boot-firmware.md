# Boot / Firmware发布Gate

状态：`REQUIRED CONTRACT`

本文只定义UEFI entry、early paging、firmware departure、firmware-table handoff和AP bootstrap必须验证的声明、证据边界及不能外推的范围。
当前状态机与限制见`doc/implementation/boot-environment.md`和`doc/status/current.md`；精确结果只由Scaffold result/receipt拥有。

## Required声明

### Entry与Firmware ABI

- UEFI entry必须验证image handle、system table、service table signature/size和required service entry，再固化kernel authority。
- Firmware ABI struct offset、calling convention、relocation type和image-base calculation必须由compile-time assertion及mutation test证明。
- Provider-private pointer、protocol handle和firmware descriptor不得越过Boot Environment typed boundary进入generic PMEM、ACPI或normal kernel module。

### Boot Environment事务

- `boot_env_begin()`必须single-shot、fail closed并在同一publication point提交完整requirements profile、provider state和initial ledger；partial failure
  不发布`BUILDING`。
- Query只在scoped synchronous callback中有效；nested、stale、repeat或post-finalize access必须拒绝。
- Allocation seal后不得新增firmware/provider allocation或参与final-map overlay的ledger record；firmware departure和finalize不可回退。
- Resource ledger必须有界并验证range overflow、overlap、owner/purpose/reclaim stage和capacity exhaustion；boot-owned extent不得进入buddy。

### Paging与Memory

- Firmware page-table import必须拒绝当前实现无法证明安全的address、alignment和attribute；不得把未确认的level-aware decoder候选视为现有Gate。
- Early mapping membership必须来自实际present projection，不能从firmware descriptor范围猜测。Memory view按mapping和ledger boundary split/overlay。
- Final memory-map capture和`ExitBootServices()` retry必须有界；seal后buffer不足不得隐式allocation或改变ledger。
- Runtime descriptor virtual mapping、cache type、physical-width和overflow必须独立验证；firmware `VirtualStart`不得被generic RAM path当作ordinary address。

### Firmware Table与Provider

- RSDP/table graph必须验证signature、revision、length、checksum、range、overlap和backing lifetime；bad table不得静默降级。
- Kernel只保留boot-critical typed facts和immutable snapshots；完整ACPI/AML provider、GPE/Notify policy和device graph interpretation属于认证userspace
  `firmware_service`。
- Firmware table mapping与AML SystemMemory OpRegion是不同authority；后者必须经过physical-resource ownership、cache policy和generation验证。

### AP Bootstrap

- Trampoline code/data range、CR3/address width、parameter offset、page permission和alias必须有compile-time/runtime bounds proof。
- AP readiness使用release/acquire publication；BSP只能在全部started AP不再需要writable bootstrap alias后收紧permission并完成required TLB ACK。
- Partial-start和fatal-stop target集合只包含达到对应published readiness的CPU；未启动CPU不得被错误计数。

## Conditional Paging/PAT Gate

状态：`PROPOSED; ACTIVATES ONLY AFTER MAINTAINER CONFIRMATION`

维护者确认`doc/roadmap/boot-environment.md`中的Early Page-Table Entry Import候选后，才将level-aware reserved/software-bit decoder、PAT selector
0..7、large-leaf runtime split、multi-page UC prepare/commit及其allocation/revalidation/alias/cache/TLB反例提升为Required Evidence。

## Required Evidence

- Host反例覆盖bad EFI table/service、RSDP mutation、descriptor stride/address/page overflow、requirements mask、scope expiry、single-shot transaction、
  ledger overlap/capacity、seal failure和withheld publication；paging decoder/split扩展只在上述候选确认后required。
- GCC/Clang及Debug/Release的相关host、repository和artifact conditions必须通过；tool failure或evidence缺失按typed contract形成ERROR/FAIL。
- QEMU firmware Gate必须绑定exact OVMF、kernel/artifact set、repository identity、topology、backend、seed、started CPU set和terminal result。
- Production result必须证明strict table policy、firmware departure、runtime-map commit、memory publication及AP readiness；serial text不能替代typed
  completion和receipt。

## 证据边界

- OVMF/QEMU结果不证明非OVMF firmware、真实chipset、真实APIC delivery、真实IOMMU或hardware compatibility。
- 512 GiB以上manageable/runtime RAM、LA57、完整protected firmware graph及optional handoff result只有在当前implementation/status明确闭合后才能
  纳入支持声明。
- Boot/Firmware PASS不证明完整uACPI runtime、Device authority、DMA containment、Storage或正式硬件发布。
