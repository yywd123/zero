# 启动流程

本文解释 Zero 从 UEFI 固件接收控制权到 `kernel_main()` 的完整启动路径。

## 启动路径概览

```text
UEFI Firmware
    │
    │  加载镜像并调用入口函数
    v
kernel_entry()                    [src/arch/x86_64/boot/efi_entry.c]
    │  当前仍运行在 UEFI 的物理地址空间（恒等映射）
    │
    ├── relocate_kernel()         对物理地址重定位
    ├── probe_machine_features()  CPUID: 检测 LA57 / PDPE1GB
    ├── pagetable_prepare()       [src/arch/x86_64/boot/early_pagetable.c]
    │     1. 读取 UEFI 当前 CR3 中的页表
    │     2. 遍历各级页表，收集已映射的物理区域
    │     3. 分配新 PGD/PUD/PMD，构造 higher-half 映射
    │     4. PGD[0] → 恒等映射  PGD[256] → higher-half 映射
    │
	├── stage_hook_run(BEFORE_HIGHER_HALF)
	│     运行需要UEFI Boot Services的静态early-BSP capture hook
	│
    └── bootstrap_higher_half()   [src/arch/x86_64/boot/entry.S]
           mov cr3, new_pgd       加载新页表
           长跳转到 higher half   进入 high address space
    │
    v
higher_half_trampoline()          [src/arch/x86_64/boot/efi_entry.c]
    │  现在运行在 higher-half 虚拟地址
    │
    ├── relocate_kernel()         对 higher-half 地址重定位
    ├── init_global_list_heads()  初始化全局链表头
    ├── early_serial_register()   注册早期串口
    ├── load_cmdline()            提取 UEFI 加载选项
    │
    └── kernel_main(load_options) [src/arch/x86_64/main.c]
           │
           ├── paging_cache_type_init() 固定 PAT/cache type policy
           ├── buddy_init()       伙伴分配器的 zone 结构
           ├── pmem_init()         获取 UEFI 内存映射 → ExitBootServices
           ├── paging_direct_map_finalize_nx() 收紧 direct map 执行权限
           ├── slub_init() + kmalloc_init()
           ├── 分配 guarded BSP stack
           ├── arch_switch_stack_and_call() 切到 guarded stack
           ├── acpi_init()         ACPI 表解析
           ├── hpet_early_register() 从 ACPI HPET 表取得 MMIO 地址并注册 clocksource
           ├── apic_init()         LAPIC 初始化
           ├── ioapic_init()       I/O APIC 初始化
           ├── cpu_init_self()     设置 BSP per-CPU 区域
           ├── intr_init()         初始化 IDT
           ├── paging_init_smp()   注册 TLB shootdown 中断向量
           ├── pci_bus_init()      PCI 总线枚举
           ├── platform_bus_init()
           ├── acpi_load_namespace()  uACPI namespace；任一步失败均终止启动
           ├── acpi_discover_devices()
           ├── driver_init_all()   初始化所有内置驱动
           ├── sched_init()        注册调度器中断向量
           ├── syscall_init()      注册 syscall 向量
           ├── sched_init_cpu()    BSP 调度器初始化
           ├── apic_start_timer()  启动调度定时器
           ├── cpu_wakeup_all_ap() 启动所有 AP
           └── while(1) hlt        BSP 进入 idle
```

## 为什么需要两次 relocate_kernel？

1. **第一次**：内核被 UEFI 加载在某个物理地址，ELF 动态重定位修正这个物理地址上的符号引用。
2. **第二次**：进入 higher half 后，同一份代码现在映射在两个虚拟地址范围（从固件映射推导的 `ngb` 物理窗口的恒等映射 + higher-half 映射，当前上限 512 GiB）。第二次重定位修正 higher-half 地址上的符号引用。

## 为什么需要 pagetable_prepare？

UEFI 固件只提供 1:1 恒等映射。内核希望在 0xffff800000000000 以上的 higher-half 地址运行。需要构造一个新页表，同时保留：

- 对低物理地址的恒等映射（PGD[0]），用于跳转过渡。
- 对所有物理地址的 higher-half 映射（PGD[256]），用于正常运行。

当 `bootstrap_higher_half` 加载新 CR3 并长跳到 higher-half 时，CPU 就能在 higher half 继续执行。

## 关键约束

1. **ExitBootServices 之前**：仍在使用 UEFI 的页表和内存分配服务。只能通过 UEFI `AllocatePages` 获取内存。
2. **ExitBootServices 之后**：UEFI 启动服务不可用，物理内存管理完全由 kernel 接管。`pmem_init()` 从这里开始。
3. **LA57 不支持**：当前仅验证 4 级分页。若固件以 LA57 启动，会在 probe 阶段 panic。
4. **bootstrap direct-map 上限为 512 GiB**：当前使用一个 PUD 同时建立低地址和
   higher-half 映射。固件可以在其他 root 中保留高 reserved/MMIO descriptor，但内核不会
   静默导入；usable RAM、EFI runtime range 和 early page-table page 必须完整落在窗口内。
   普通 RAM 地址始终由 `physical_start` 构造，不使用只属于 EFI runtime 的
   `VirtualStart`。
5. **启动时需要 ACPI HPET 表**：AP 启动和内核超时协议依赖 HPET clocksource。
   内核从表中的 GAS 地址访问设备；表缺失、地址空间不支持或 period 非法时会诊断失败。
6. **ACPI namespace 不降级继续**：namespace load、initialize 或切换 IOAPIC interrupt
   model 任一步失败，主启动链都会在设备发现和驱动绑定前 panic。设备发现还会按 `_STA`
   过滤不存在、未启用或不可工作的节点。
7. **外部中断拓扑必须可证明**：MADT parser 支持有界的多 IOAPIC 和 ISA Interrupt Source
   Override，按真实 BSP APIC ID、GSI、polarity 和 trigger 编程；重复/重叠/越界拓扑、空洞
   GSI，以及需要 interrupt remapping 的 APIC ID 会明确拒绝启动。
8. **固件表采用严格策略**：RSDP signature、revision、长度和两个 checksum 在进入 uACPI
   前验证；SDT checksum 与预期 signature 错误也会终止初始化，不在损坏表上继续 discovery。
9. **ACPI runtime event 尚未发布**：当前不 finalize GPE，deferred work 也明确拒绝；已支持的
   是 table/namespace/static discovery 与关机所需同步路径，不包括 GPE/Notify runtime API。

## Early Stage Hook

`STAGE_HOOK_BEFORE_HIGHER_HALF`是静态链接、early-BSP-only的单次registry，用于必须在
`ExitBootServices()`之前完成的窄firmware capture。每个descriptor具有显式name、order和返回status；runner按order
执行，拒绝同stage重复name/order、递归执行和再次执行。callback失败后stage进入terminal failed状态，不自动rollback
或重试；callback必须在返回错误前自行清理未发布资源，调用者决定fail-stop或降级策略。

当前只有可选的Intel VBT capture，失败记录诊断并返回成功，由后续OpRegion/ROM路径降级。该registry不是runtime
plugin系统，也不表达跨阶段事实依赖；当boot步骤开始消费其他步骤输出时，应另行设计显式fact/dependency graph，
不能继续用更多数字order模拟依赖。

## 继续阅读

- EFI 入口：`src/arch/x86_64/boot/efi_entry.c`
- 早期页表：`src/arch/x86_64/boot/early_pagetable.c`
- 汇编跳转：`src/arch/x86_64/boot/entry.S`
- 内核主函数：`src/arch/x86_64/main.c`
