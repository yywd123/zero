# Boot Environment 分层与迁移草案

状态：`PROPOSED`

本文是启动环境重构的临时讨论稿，用于继续评审接口、ownership、初始化顺序和迁移步骤。
本文尚未形成 `CONFIRMED` 架构，不约束后续实现；若讨论结论变化，应直接修订本文，而不是为
草案接口增加兼容层。

## 问题范围

当前启动路径没有一个统一的 firmware/bootstrap 交接 owner。EFI、ACPI 和 PMEM 的职责互相
穿透：

- `src/arch/x86_64/acpi/acpi.c::acpi_init()` 直接读取
  `g_efi_system_table->conf_tables`，扫描 EFI ACPI configuration table，并自行处理 EFI pointer、
  direct map 和 RSDP 物理地址。
- `src/arch/x86_64/acpi/uacpi_binding.c` 维护第二份 `g_rsdp_phys`，通过
  `acpi_save_rsdp()` 接收 ACPI 初始化阶段发布的地址。
- `src/mm/pmem.c::pmem_init()` 同时承担 EFI memory map buffer growth、map-key retry、
  `ExitBootServices()`、`SetVirtualAddressMap()`、descriptor 验证、物理资源保护、page metadata
  建立和 buddy range 发布。
- `include/mm/pmem.h` 直接包含 `<efi/efi.h>`，公开 API 使用
  `efi_memory_descriptor_t`，generic PMEM 因而知道当前 boot provider 的数据格式。
- `src/arch/x86_64/mm/pmem.c` 的架构过滤和 metadata placement 也以 EFI descriptor 为输入，
  provider 类型已经进入 PMEM 内部边界。

这些耦合使 ACPI 和 PMEM 无法只依赖一个已经建立的内核启动环境，也让未来增加其他 boot
provider 时必须修改正常内核模块。

## 目标

本次重构拟建立一个由 `boot_env` 拥有的启动交接事务：

1. provider 的中间过程保持私有，不要求 EFI、Multiboot2 或其他 provider 使用相同步骤或原始
   数据结构。
2. `boot_env` 负责初始化顺序、输入准备、callback 调用、失败传播和最终发布。
3. 各模块通过类型化 callback 初始化自己的私有状态；`boot_env` 不直接实现 PMEM、paging、heap
   或 ACPI 的内部算法。
4. `boot_env` 可以向模块提供只读数据或临时 capability/source callback；模块可以主动读取同一
   数据源，而不要求 `boot_env` 理解模块为何需要一遍或多遍扫描。
5. `boot_env_finalize()` 成为 bootstrap 世界和正常内核运行之间的硬边界。finalize 成功后，内核
   不再使用 EFI boot services，不再访问 provider 临时对象，基础 memory/heap/ACPI table 环境
   已经 ready。
6. ACPI、generic PMEM 和 arch PMEM 最终不包含 EFI 类型，不访问 `g_efi_system_table` 或
   `g_efi_image_handle`。

## 非目标

当前草案暂不决定：

- 同一 kernel image 是否运行时选择多个 boot provider。
- 是否立即增加 provider vtable 或静态 callback registry。
- EFI runtime services 的长期通用 ABI。
- ACPI namespace、PCI、APIC、IOAPIC 和 driver 是否由 `boot_env` 初始化。
- firmware memory map 是否需要持久化为一份归一化数组。
- 对当前原型 callback 名称或字段提供兼容性。

第一版倾向使用构建期唯一 EFI provider，不因尚不存在的第二个 provider 提前引入动态注册。

## 责任分层

```text
EFI entry / early relocation / early page table
        |
        | 进入 higher half 所需的最低机器条件
        v
boot_env_begin()
        |
        +--> provider 私有 firmware departure
        |      configuration table discovery
        |      GetMemoryMap / map-key retry
        |      ExitBootServices
        |      SetVirtualAddressMap
        |
        +--> boot_env_init_memory(... module callback ...)
        +--> boot_env_init_heap(... module callback ...)
        +--> boot_env_init_acpi(... module callback ...)
        |
        v
boot_env_finalize()
        |
        v
正常内核初始化
APIC / IOAPIC / CPU / interrupt / PCI / ACPI namespace / driver / scheduler
```

### Provider

Provider 负责 firmware-specific 过程和原始对象，包括：

- EFI image handle、system table、boot/runtime services。
- EFI configuration table、GUID 和 RSDP 地址发现。
- EFI memory map 的 raw buffer、descriptor stride/version 和 map key。
- `ExitBootServices()` 的 retry 协议。
- EFI runtime descriptor 的 `VirtualStart` 准备。
- `SetVirtualAddressMap()` 所需的原始 descriptor 顺序。
- EFI descriptor 到 boot memory entry view 的语义翻译。

这些对象不进入 ACPI 或 PMEM 公共头文件。

### Boot Environment

`boot_env` 负责：

- `begin -> component init -> finalize` 状态机。
- provider 生命周期和不可逆的 firmware-exited 边界。
- 基础模块 prerequisite 和 single-shot 检查。
- 向模块提供类型化、只读的输入和临时 source capability。
- 调用模块提供的 bootstrap callback。
- 验证模块返回的最小 readiness result。
- 在 finalize 时检查所有必需组件并事务化发布 ready。

`boot_env` 不负责：

- 理解 `page_t`、buddy freelist、SLUB cache 或 uACPI internal state。
- 替 PMEM 执行 arch filter 或选择 `g_pages` 地址。
- 知道 PMEM 是一遍、两遍还是三遍扫描 memory map。
- 在模块 callback 失败后发布半成品 component ready。

### Module

模块负责：

- 提供类型化 bootstrap callback。
- 定义和拥有 module-private bootstrap object。
- 消费 `boot_env` 提供的数据/source callback。
- 在模块内部执行架构策略、资源布局和正式状态发布。
- 返回 `boot_env_finalize()` 所需的最小 readiness proof。

正常运行路径继续使用模块自己的 API，不通过 `boot_env` 访问 PMEM、heap 或 ACPI 的私有对象。

## 双向 Callback 模型

当前倾向允许两个方向的 callback，但要求 ownership 和主控制流保持明确。

### Boot Env 调用 Module

模块向 `boot_env` 提供 bootstrap callback：

```c
typedef int (*boot_env_pmem_init_fn)(
    void *module_private,
    const boot_memory_source_t *memory,
    pmem_boot_result_t *result);
```

`boot_env` 负责调用：

```c
int boot_env_init_pmem(
    boot_env_t *env,
    void *module_private,
    boot_env_pmem_init_fn init);
```

### Module 调用 Boot Env Source

`boot_env` 向模块提供只读数据源 callback：

```c
typedef int (*boot_memory_entry_callback_t)(
    void *callback_private,
    const boot_memory_entry_t *entry);

typedef struct boot_memory_source {
    int (*for_each)(
        void *source_private,
        boot_memory_entry_callback_t callback,
        void *callback_private);
    int (*get_summary)(
        void *source_private,
        boot_memory_summary_t *summary);
    void *source_private;
} boot_memory_source_t;
```

PMEM 在自己的 bootstrap callback 内主动决定遍历次数：

```text
boot_env_init_pmem
    -> pmem_bootstrap
        -> source.for_each(pmem_analyze_entry)
        -> PMEM 计算 filtered summary 和 metadata 大小
        -> source.for_each(pmem_select_metadata_entry)
        -> PMEM 初始化 g_pages
        -> source.for_each(pmem_publish_entry)
        -> PMEM 初始化 buddy zones
    <- pmem_bootstrap result
<- boot_env_init_pmem
```

这个结构允许复用当前 PMEM 的多遍流程，同时不让 `boot_env` 知道 PMEM 的内部阶段。

### Callback 约束

第一版 callback 拟遵守：

1. callback 同步完成，不支持 deferred completion。
2. `boot_env` 拥有 bootstrap 主事务；模块不得递归调用自己的 `boot_env_init_xxx()`。
3. 模块不得从 callback 内调用 `boot_env_finalize()` 或初始化其他组件。
4. source 和 entry view 只在 bootstrap callback 期间有效，模块不得保留其地址。
5. memory source 每次遍历必须生成相同顺序、相同内容的 entry 序列。
6. entry callback 中不得递归调用同一 source 的 `for_each()`。
7. callback 返回成功时模块正式状态必须已经完整发布；失败不得留下正常路径可观察的 ready 状态。
8. firmware exit 后发生基础组件失败时通常 fail-stop，不尝试回到 EFI。

## Memory Entry 边界

不要求持久化一份归一化 memory map。EFI provider 可以保留 raw descriptor buffer，并在
`source.for_each()` 时构造临时通用 view：

```c
typedef struct boot_memory_entry {
    uintptr_t physical_start;
    uint64_t page_count;
    uint32_t properties;
} boot_memory_entry_t;
```

properties 只表达模块需要的最终语义，不复制 EFI type 编码：

```c
#define BOOT_MEMORY_AVAILABLE        BIT(0)
#define BOOT_MEMORY_KERNEL           BIT(1)
#define BOOT_MEMORY_FIRMWARE         BIT(2)
#define BOOT_MEMORY_RUNTIME          BIT(3)
#define BOOT_MEMORY_MMIO             BIT(4)
#define BOOT_MEMORY_IO_PORT          BIT(5)
#define BOOT_MEMORY_ACPI_RECLAIMABLE BIT(6)
#define BOOT_MEMORY_ACPI_NVS         BIT(7)
#define BOOT_MEMORY_PERSISTENT       BIT(8)
```

具体 properties 集合仍待确认。provider 在推送 entry 前至少需要证明：

- 地址和页数无溢出。
- 范围落在当前机器物理地址宽度内。
- entry 已按物理地址稳定排序。
- 非空 entry 互不重叠。
- property 组合合法。
- `SetVirtualAddressMap()` 已经完成，后续遍历不会修改 firmware runtime map 所需的原始顺序。

provider summary 只能描述 provider 已验证的拓扑事实，不能替代 PMEM 内部的 arch-filtered
summary。PMEM 仍需通过自己的 arch filter 决定 managed range 和 `g_pages` placement。

## PMEM 目标边界

### Boot Env / EFI Provider 托管

现有 `pmem_init()` 中以下内容拟迁出 PMEM：

- `GetMemoryMap()` 和 bounded buffer growth。
- descriptor stride/version 和 map key。
- `ExitBootServices()` retry。
- EFI runtime `VirtualStart` 准备。
- `SetVirtualAddressMap()`。
- EFI descriptor type 到通用 properties 的翻译。
- provider-level 地址、长度、排序和重叠验证。

### PMEM 保留

PMEM bootstrap 保留：

- 调用 `pmem_arch_filter_entry()` 决定实际 managed range。
- 计算最大 managed PFN 和 `g_pages_nr_entries`。
- 计算 page metadata 页数。
- 根据 arch-filtered range 选择 `g_pages` 地址。
- 初始化 `g_pages`。
- 按 entry 发布 physical resource protection。
- 从 usable range 中扣除 metadata range。
- 调用 `buddy_add_region()`。
- 调用 `buddy_zone_init()`。

`g_pages` placement 不由 `boot_env` 分配。该选择依赖 PMEM 内部 arch filter，属于 PMEM 策略和
实现边界。

### PMEM Source 使用

为保持当前 first-fit metadata placement 语义，初始迁移可以使用三遍遍历：

1. analyze：arch filter 后计算最大 managed end。
2. select：已知 metadata 大小时选择第一个足够的 filtered range。
3. publish：保护资源，扣除 metadata，并把剩余范围加入 buddy。

后续若 PMEM 内部重构为更少遍历，不应要求修改 `boot_env` API。

### PMEM Result

`boot_env` 只需要最小完成证明，例如：

```c
typedef struct pmem_boot_result {
    uintptr_t metadata_start;
    uint64_t metadata_pages;
    uint64_t managed_pages;
    bool zones_ready;
} pmem_boot_result_t;
```

字段是否全部需要仍待确认。`boot_env` 不获取 `g_pages`、buddy list 或 arch-filtered range 的
ownership。

## ACPI 目标边界

EFI provider 负责发现 RSDP 物理地址，`boot_env` 负责在 ACPI bootstrap callback 期间提供该
地址。ACPI 模块保留：

- RSDP signature、revision、declared length 和 checksum 验证。
- uACPI strict table policy。
- uACPI table manager 初始化。
- DMAR 等静态 table capture。

`acpi.c` 最终不再：

- 包含 `<efi/efi.h>`。
- 访问 `g_efi_system_table`。
- 扫描 EFI configuration table。
- 调用 `efi_pointer_to_physical()`。

`uacpi_kernel_get_rsdp()` 不再维护第二份 `g_rsdp_phys`，而是查询已经建立或正在建立的
`boot_env` firmware table view。

ACPI namespace load、namespace initialize、PCI/平台设备发现暂不纳入 boot environment
bootstrap，保留在 `boot_env_finalize()` 之后的正常平台初始化阶段。

## 生命周期和状态机

候选状态：

```c
typedef enum boot_env_state {
    BOOT_ENV_EMPTY,
    BOOT_ENV_BUILDING,
    BOOT_ENV_FIRMWARE_EXITED,
    BOOT_ENV_FINALIZING,
    BOOT_ENV_READY,
    BOOT_ENV_FAILED,
} boot_env_state_t;
```

候选组件位：

```c
#define BOOT_ENV_COMPONENT_PROVIDER_READY  BIT(0)
#define BOOT_ENV_COMPONENT_FIRMWARE_EXITED BIT(1)
#define BOOT_ENV_COMPONENT_MEMORY          BIT(2)
#define BOOT_ENV_COMPONENT_HEAP            BIT(3)
#define BOOT_ENV_COMPONENT_ACPI_TABLES     BIT(4)
```

具体拆分仍待确认。状态转换至少需要满足：

- `boot_env_begin()` single-shot。
- `ExitBootServices()` 成功后不能回到 `BUILDING` 的 firmware-active 子状态。
- 每个 `boot_env_init_xxx()` single-shot，并检查 prerequisite。
- callback 失败不设置 component ready。
- `boot_env_finalize()` 只允许执行一次。
- `BOOT_ENV_READY` 后 provider 临时 source 不可再访问。
- `BOOT_ENV_FAILED` 是终态。

## Finalize 边界

当前倾向把 finalize 成功条件定义为：

- EFI boot services 已退出。
- EFI runtime virtual map 已成功提交。
- provider 临时 memory source 已关闭。
- PMEM page metadata 和 buddy zones ready。
- direct map 最终权限已经完成。
- SLUB/KMALLOC ready。
- RSDP 已捕获并验证。
- uACPI table manager ready。
- 没有基础模块保留未声明为 persistent 的 provider 指针。

finalize 后再初始化：

- APIC、IOAPIC、CPU 和 interrupt runtime。
- PCI/platform bus。
- ACPI namespace 和 device discovery。
- drivers、scheduler、syscall 和 userspace。

这一边界仍需结合 HPET/APIC 当前对 uACPI table manager 的依赖继续检查。

## 候选文件布局

```text
include/arch/x86_64/boot/environment.h
src/arch/x86_64/boot/environment.c
src/arch/x86_64/boot/environment_memory.c
src/arch/x86_64/boot/environment_acpi.c
src/arch/x86_64/boot/efi_environment.c
src/arch/x86_64/boot/efi_entry.c
```

候选职责：

- `environment.h`：状态、类型化 module callback 和最终只读查询。
- `environment.c`：begin/finalize、状态机和 component publication。
- `environment_memory.c`：memory/PMEM/heap 交接编排。
- `environment_acpi.c`：RSDP/uACPI table bootstrap 交接。
- `efi_environment.c`：EFI provider 私有过程和 memory source。
- `efi_entry.c`：EFI ABI entry、重定位、early machine probe 和进入 higher half。

是否需要拆成多个 `environment_*.c` 应按第一批接口规模决定，避免第一版为了目录整齐增加无复用的
薄包装文件。

## 分阶段迁移

### 阶段 1：建立空壳和 ACPI table 交接

- 新增 `boot_env` 状态机和 EFI provider private object。
- 把 RSDP configuration table 扫描移入 EFI provider。
- 增加 ACPI bootstrap callback。
- 删除 `acpi_save_rsdp()` 和 `uacpi_binding.c` 的第二份 RSDP 状态。
- `acpi.c` 和 `uacpi_binding.c` 删除 EFI include/全局依赖。
- 暂不移动 PMEM firmware departure 流程。

### 阶段 2：迁移 Firmware Departure

- 把 GetMemoryMap、buffer growth、ExitBootServices 和 SetVirtualAddressMap 移入 EFI provider。
- provider 完成 raw map 验证、排序和稳定 memory source 建立。
- `kernel_main()` 不再由 PMEM 驱动 firmware exit。
- 保持现有 runtime descriptor 顺序、map-key retry 和 direct-map Gate。

### 阶段 3：PMEM Callback 化

- 定义 `boot_memory_source_t` 和通用 entry view。
- 把 `pmem_init()` 收缩为模块提供的 `pmem_bootstrap()`。
- 把现有多遍流程改为 PMEM 内部主动调用 source。
- `pmem_arch_filter_entry()` 只接收通用 entry。
- 从 generic/arch PMEM header 和 source 删除 EFI 类型。

### 阶段 4：Heap、Direct Map 和 Finalize

- 明确 paging early/finalize 与 PMEM 的顺序。
- 由 `boot_env` 编排 direct-map NX finalize、SLUB 和 KMALLOC bootstrap callback。
- 实现完整 `boot_env_finalize()` 不变量检查。
- 将 `kernel_main()` 拆成 bootstrap 和 ready 后正常初始化两段。

### 阶段 5：边界 Gate

- 静态禁止 `acpi/`、`mm/`、normal `kernel/` 引用 `<efi/efi.h>`、`g_efi_system_table` 和
  `g_efi_image_handle`。
- 把 EFI 全局 declaration 收紧到 boot provider 私有 header。
- 更新 `doc/gates/boot-firmware.md` 和 machine evidence。
- 保持双编译器 build、host ACPI/PMEM test、production QEMU smoke 和 SMP integration Gate。

## 必须保持的现有行为

迁移期间不得回退：

1. EFI system/boot/runtime table 和 loaded-image ABI 校验。
2. bounded memory-map growth 和 `EFI_INVALID_PARAMETER` map-key retry。
3. 最后一次 `GetMemoryMap()` 到 `ExitBootServices()` 之间不再分配。
4. `SetVirtualAddressMap()` 使用 firmware 返回的原始 descriptor 顺序。
5. 非 runtime descriptor 的 `VirtualStart` 为零；只有 runtime range 获得 higher-half 地址。
6. usable/runtime range 超 direct-map window 时明确拒绝。
7. RSDP signature、revision、declared length 和两级 checksum 验证。
8. memory descriptor 地址、页数、结束地址、物理地址宽度和重叠验证。
9. direct-map alias、RAM、firmware、kernel 和 MMIO 的 physical resource protection。
10. PMEM metadata range 不进入 buddy。
11. `g_pages` placement 继续使用 PMEM 内部 arch filter。
12. provider/source/module callback 的失败不得发布 component ready。

## 验证计划

每个迁移阶段至少运行：

```sh
make -j4
make -j4 CC=clang CXX=clang++
make run-unittest
make CC=clang CXX=clang++ run-unittest
make check-repository-static
make run-production-vtd-capability-smoke
ZERO_TEST_ITERATIONS=1 make run-qemu-integration
```

PMEM firmware departure 迁移阶段还需要重点验证：

- map buffer growth 和 map-key retry fault path。
- `SetVirtualAddressMap()` descriptor 顺序未改变。
- source 重复遍历得到相同 entry 序列。
- callback 失败时 PMEM、buddy 和 component bits 未半发布。
- raw memory-map buffer 在 PMEM bootstrap 返回后不再被 source 访问。
- boot 完成后的 page 计数与迁移前一致。

## 未决问题

以下问题在实现前仍需确认：

1. 第一版公共名称使用 `boot_env_*` 还是 `boot_environment_*`。
2. `boot_env_begin()` 的 provider private object 是否由 EFI entry 构造，还是由
   `efi_environment.c` 内部持有。
3. `boot_memory_source_t` 是否需要 `get_summary()`；第一版是否仅提供稳定 `for_each()`。
4. provider memory source 是否排序 raw descriptor，还是建立只读索引以保持原始数组不变。
5. entry properties 的最小集合和非法组合。
6. physical resource protection 属于 PMEM entry callback，还是独立的 boot resource module。
7. paging cache type init、direct-map NX finalize 和 heap 是否合并为一个 memory environment
   callback，还是保留多个有 prerequisite 的接口。
8. `boot_env_finalize()` 是否要求 uACPI table manager ready，还是只要求 RSDP ready。
9. PMEM bootstrap result 中哪些字段值得由 `boot_env` 验证，哪些仅用于 machine evidence。
10. provider raw memory-map buffer 在 PMEM 完成后如何回收，以及由谁证明 source 已关闭。
11. 是否在第一批实现中移动 `g_efi_system_table`/`g_efi_image_handle` 的 declaration。
12. 是否需要 host fake provider，以测试 begin/init/finalize、重复遍历和失败不发布。

## 当前倾向

截至本草案，讨论中的当前倾向是：

- `boot_env` 是启动交接 transaction owner 和 composition root，不是薄数据快照。
- provider 的过程不标准化，只标准化最终数据语义和模块交接接口。
- 模块与 `boot_env` 可以双向使用 callback：`boot_env` 调用模块 bootstrap，模块主动使用
  `boot_env` 提供的 source capability。
- callback 应类型化、同步、临时且 single-shot，不采用无类型动态 registry。
- PMEM 主动多遍读取 memory source，以保留 `pmem_arch_filter()`、`g_pages` placement 和当前
  first-fit 策略。
- `boot_env` 不为 PMEM 分配 `g_pages`。
- ACPI bootstrap 只建立 table 环境，不包含 namespace/device discovery。
- `boot_env_finalize()` 是 firmware/bootstrap 与正常内核运行的明确分界。

这些内容仍为 `PROPOSED`，需要后续逐项确认后再进入公共头文件和实现。
