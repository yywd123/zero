# Boot Environment当前实现契约

本文记录当前Boot Environment实现边界。长期目标和明确标记的`PROPOSED`候选见`../roadmap/boot-environment.md`；当前偏差和验证结果见
`../status/current.md`。

- 通用ABI和core位于`include/boot/environment.h`与`src/boot/environment.c`；通用头通过
  `#include_next <boot/environment.h>`加载架构overlay。
- x86/UEFI requirements profile、architecture prerequisite、provider-private milestone alias和AP resource alias位于
  `include/arch/x86_64/boot/environment.h`。
- EFI provider位于`src/arch/x86_64/boot/efi/environment.c`，EFI入口编排位于`src/arch/x86_64/boot/efi/entry.c`。
- Core状态为`EMPTY -> BUILDING -> FINALIZED`。Firmware-table、memory、completion和ledger registration的不可恢复错误进入
  `FAILED`；page-allocator callback错误只向调用方返回，不自动毒化core state。Allocation seal和firmware departure由milestone表达，
  不是独立公开state。
- 当前实现提供scoped firmware-table/memory query、同步page-allocator brokerage和typed completion transaction，固定4096条resource
  ledger、allocation seal、requirements/finalize audit及finalize后的resource release/promote。Page allocator参数的动态生命周期是调用
  契约，不由scope token强制撤销。
- EFI context先在`efi_boot_env_begin()`栈上构造，再按值复制进boot-env固定provider storage；没有`g_efi_system_table`、
  `g_efi_image_handle`或跨旧栈保存的protocol pointer。
- Early paging仍通过scoped EFI page allocator逐页取得page-table storage；snapshot前worst-case预留arena和analyze/build request batch
  尚未实现。
- x86/UEFI provider在begin audit中拒绝512 GiB bootstrap window之外的manageable/runtime range。Early paging成功构造后发布实际
  identity mapping membership，boot-env按mapping边界切分memory entry；`BOOT_MEMORY_BOOTSTRAP_MAPPED`不由EFI descriptor范围直接
  推导。窗口外RAM的staged publication尚未实现。
- Final-map backing是seal前固定分配的16 MiB页独占buffer；seal后`EFI_BUFFER_TOO_SMALL`返回`-E2BIG`，不得扩容。
- Query scope使用generation和active状态拒绝nested、重复消费及callback返回后的stale access。Page allocator callback参数尚无scope token
  强制撤销，因此新增第二个allocator consumer或跨callback保存前必须先建立可验证失效机制。
- 当前x86/UEFI profile只使用hard-required handoff；optional/absent/policy-skipped尚无完整typed result API。新增optional artifact前必须先
  冻结终态，callback failure不得降级为absent或policy skip。
- Firmware-table和memory handoff为single-shot；query view失效、physical backing保护和最终page reclaim是三个独立生命周期。
