# Boot Environment历史迁移稿

状态：`ARCHIVED; NON-AUTHORITATIVE`

当前长期契约见`../roadmap/boot-environment.md`，当前机制见`../implementation/boot-environment.md`，当前偏差见`../status/current.md`。
下文所有`CONFIRMED`、`PROPOSED`、“当前”“必须”和流程指令只按归档时历史快照阅读，不建立现行决策、实现或TODO owner；要求回到本文裁决的
旧句已经失效。

KARCH-007同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-008同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

本文记录启动环境的长期职责、确认约束和明确标记的候选契约，不拥有当前实现状态。当前状态机、provider边界和已知限制见
`doc/implementation/boot-environment.md`；当前偏差与验证结果见`doc/status/current.md`，发布证据边界见`doc/gates/boot-firmware.md`。
正文中的request batch、预留arena、mapping generation、完整protected-firmware-range iterator和optional handoff result不能仅因出现在
本文而视为当前API或发布能力。

## Early Page-Table Entry Import候选契约

状态：`PROPOSED; MAINTAINER CONFIRMATION REQUIRED BEFORE IMPLEMENTATION`

当前`paging_entry_phys_addr()`只验证地址部分，不能承担firmware page-table entry的完整安全导入。Pre-Pivot候选限定为四级分页
（`CR4.LA57=0`）、`EFER.NXE=1`、`MAXPHYADDR=32..52`，并按已验证的`PDPE1GB`能力接受1 GiB leaf。Machine probe还必须通过
architecture-specific CPUID/MSR证明page-table memory-encryption C-bit和key-ID语义未启用；无法证明时该boot environment不受支持，不能把
这些attribute位作为普通physical address解引用：

- Walker跳过`P=0` entry，不解释其中software data；任一`P=1` entry超出Zero支持子集时整体失败，不跳过坏entry继续生成部分projection。
- 以level-aware decoder替换`alignment + large_leaf`参数。Decoder按PML4/PUD/PMD/PTE及leaf/non-leaf唯一解释地址、`PS`、PAT位置和
  reserved mask；成功只返回physical base、leaf种类和cache selector，不把firmware metadata导入Zero页表。
- Present entry中的architecture reserved位一律拒绝，包括超`MAXPHYADDR`地址位、large leaf alignment reserved位、PML4 bit 7及未验证
  `PDPE1GB`时的PUD `PS`。Bits 59..62作为当前unsupported protection-key语义统一拒绝。
- Bits 9..11作为firmware software-available位允许但丢弃；当前模式明确ignored的bits 52..58及non-leaf bit 6/8允许但丢弃。允许不表示
  继承其ownership或为Zero内部software位建立身份。
- PTE bit 7是4 KiB PAT，2 MiB/1 GiB leaf bit 12是large PAT。`RW/US/A/D/G`可出现在合法输入中，但projection按Zero policy重建权限；
  ancestor/leaf NX继续累积，non-leaf PWT/PCD不作为最终leaf cache selector传播。
- Canonical helper以`selector = PWT | (PCD << 1) | (PAT << 2)`在4 KiB、2 MiB和1 GiB之间解码/重编码。Early projection和runtime
  split必须共同使用该helper，禁止各自维护PAT mask。
- Runtime `2 MiB -> 4 KiB`及`1 GiB -> 2 MiB -> 4 KiB`split primitive发布时，全部child都必须与原leaf保持连续physical
  mapping及`RW/US/NX/A/D/G`和cache selector等价；新non-leaf entry不得继承原leaf `PWT/PCD/PAT`。只有split完整发布后的明确caller
  mutation才可修改或删除目标child；`paging_direct_map_set_uc()`只将目标改为selector 3。
- 2 MiB PTE页分配失败、1 GiB PMD页第一次分配失败及目标PTE页第二次分配失败都发生在publication前；任一点失败都必须保持原entry
  逐位不变、释放全部私有页且不产生部分TLB effect。两阶段1 GiB split继续在私有页中完整构造后一次发布。
- 多页`paging_direct_map_set_uc()`采用prepare/commit。Plan只保存physical range、逐leaf expected raw value/level/attributes及owned私有页，
  不保存borrowed PTE/PMD/PUD指针；commit在paging串行化域内从canonical root重新walk，逐项精确匹配raw entry、level、physical base、
  permissions和selector后才首次发布。
- Pre-Pivot只允许higher-half direct map及可选bootstrap identity alias仍以cacheable方式到达该physical range；prepare必须从canonical mapping
  facts枚举二者，发现其他cacheable alias时拒绝。Commit支持每个alias path上的完整1 GiB和2 MiB leaf直接重标，只在连续range首尾的
  partial large leaf构造replacement subtree，因此每个实际alias path最多需要4个page-table page，当前固定总预算最多8页。Prepare使用
  overflow-safe计数并拒绝超预算plan；首个/中间/最后allocation或revalidation失败都释放全部owned私有页、保持buddy基线并产生零visible
  effect。
- 第一次page-table publish之后不再执行可失败步骤，按确定顺序完成全部entry和hardware postcondition后才发布`out_vaddr`。Owner先关闭新
  access并建立range quiescence，再让全部started CPU完成pre-change rendezvous：drain先前访问、执行架构要求的旧cache writeback/invalidation
  和serialization并ACK；全部ACK后才同时转换或移除全部已枚举alias。随后对每个alias在全部started CPU完成TLB invalidation及ACK，并在架构
  要求时执行post-change serialization/cache action。无法证明任一CPU、alias、cache或TLB postcondition时只能fail-stop，不能返回可恢复错误
  或留下prefix-committed范围。
- EFI在projection前验证`IA32_PAT == X86_PAT_STANDARD`，切换CR3后kernel只复核、不重写。Selector语义依赖该已验证前置状态。

确认前必须完成Intel/AMD公开架构依据复核及fresh-context审查。最低反例覆盖memory-encryption/key-ID启用或未知、各level
reserved/ignored/software位、`MAXPHYADDR=48/52`、`PDPE1GB`缺失、`P=0`非零entry、selector 0..7全部leaf-size转换、runtime split全部
child等价、每个split allocation failure point、多页UC首/中/末storage失败、预算溢出、raw-entry/level/attribute revalidation失败、alias未闭合、
cache/TLB completion失败、容量512/513及membership coalescing。每个pre-commit失败都检查owned页和buddy基线归零。Host seam只能调用
production decoder/selector/split构造逻辑；checker只验证canonical helper接线，不能把token存在称为位语义证明。

## 本轮已明确的约束

以下23项是设计约束集合；其中mapping generation、ledger overlay、pre-reserved arena和独立reclaim
transaction等已在上文标记为后续工作，不能据此宣称当前实现已闭合：

1. `boot_env` 不提供可由模块任意时刻调用的全局查询入口。只在 `boot_env` 同步调用 consumer
   callback 的动态作用域内，通过 callback 参数传入只读 query ops 和 opaque query context；模块
   不得保存 query ops/context 供 callback 返回后使用。
2. 遍历等查询 API 使用统一规范定义 visitor 返回值、提前停止、错误传播、顺序稳定性、可重复
   调用和 entry view 生命周期，不允许每类数据源自行解释 callback 结果。
3. 普通模块初始化调用链保持：

```text
kernel_main -> xxx_init -> boot_env_with_<fact_domain>(consumer, private)
            -> boot_env 调用 consumer callback，并临时授予该事实领域的 query capability
            -> consumer callback 查询启动事实并初始化模块自身状态
```

4. `boot_env` 的交接入口和 query capability 按 firmware table、memory entry、bootstrap mapping、
   bootstrap storage 等事实领域命名，不按 ACPI、PMEM、paging 等消费者模块命名。`boot_env` 不包含
   消费者模块头文件，也不引用模块公共入口或私有类型。
5. `boot_env` 优先提供通用、接近原始事实的查询，不为某个模块计算 summary、执行 arch filter、
   选择资源布局或生成模块专属派生数据。
6. `boot_env_finalize()` 成功后所有 boot-env 查询失效。每个模块必须在自己的初始化 callback 返回
   成功前，将后续运行所需的数据导入模块自身状态；若 provider backing 不能满足所声明的长期
   生命周期，由 `boot_env` 在查询窗口关闭前完成转储或稳定化。
7. `boot_env`维护通用boot-owned resource ledger。Early paging assignment、memory-map backing、
   firmware-table copy 和其他 bootstrap allocation 必须在产生时登记 ownership、用途和回收条件；
   provider final map与ledger的精确split/overlay是目标约束，当前实现尚未合成两者。
8. Firmware departure 前必须进入 allocation-sealed milestone。seal 后禁止新的 provider/firmware
   allocation 和可能隐式改变 memory map 的操作；允许 `ExitBootServices()` retry 重新取得最终 map
   和 map key，但不得改变 boot-owned ledger。
9. `boot_env_begin()` 必须固定不可降低的 architecture/provider requirements profile。finalize 必须
   检查 profile 中所有 required provider milestone 和 fact-domain handoff，不能以空集合或调用者
   临时少调用某个 consumer 的方式绕过。
10. 不向普通模块暴露 provider-private entry、raw descriptor 或 downcast 旁路。通用 memory entry
    无法表达或无法证明 ownership 的范围必须保守视为不可管理、不可回收，而不是由 PMEM 猜测
    provider 类型。
11. 第一版 boot-owned resource ledger 使用 kernel image 内固定容量 backing，不依赖 EFI dynamic
    allocation、heap 或尚未建立的 PMEM。容量耗尽返回 `-ENOSPC` 并 fail-stop；是否迁移到动态容器
    不属于第一版。
12. Requirements profile 区分 hard-required 与 optional/policy-controlled handoff。Policy skip 必须在
    profile 固化时决定，不能在 handoff 失败后临时降级；memory handoff、firmware departure 等硬要求
    不可跳过。
13. x86 PMEM使用staged publication状态机。PMEM bootstrap只能使用实际present且ownership合法的RAM；
    当前early paging发布低512 GiB bootstrap窗口内的真实identity mapping membership，provider按该membership
    切分并标记memory entry。窗口外RAM的staged publication尚未实现，仍在begin audit中拒绝。
14. Deferred reclaim 由 PMEM 公共初始化路径主动发起独立 scoped epilogue transaction，不由
    `boot_env_finalize()` 保存并回调 PMEM function pointer。Reclaim 失败在 `pmem_init()` 内 fail-stop，
    不延迟到 finalize。
15. Allocation seal 精确定义为 Boot Services allocation seal。Runtime virtual mappings 所需页表资源
    必须在 seal 前取得；`SetVirtualAddressMap()` 是 firmware exit 后允许的 runtime lifecycle transition，
    不重新开放 `AllocatePages()` 或 `AllocatePool()`。
16. 所有需要在 firmware exit 后独立保留或回收的 provider backing 必须页独占，使用
    `AllocatePages()` 或明确移交的 page arena。任意 EFI pool allocation 不能按包含页直接进入 ledger；
    必须在 seal 前复制到页独占 backing，或在 seal 前释放。
17. Reclaim transaction 第一版 single-shot。PMEM 在第一次发布 range 前完成全部可失败验证；第一次
    `buddy_add_region()` 后不再执行可失败步骤。Consumer 非零返回直接进入 `BOOT_ENV_FAILED` 且禁止
    重试；成功返回后 boot-env 只执行 infallible 的批量 released/completion commit。
18. Early paging assignment 在 `build()` 首次访问前必须具有当前 address space 中 present+writable 的
    CPU alias，并且新 root 必须保留其 direct-map alias。仅满足物理地址约束不足以接受 assignment。
19. 新 CR3 提交后必须建立独立 post-CR3 bootstrap-mapping generation。PMEM 的 memory entries 与
    `mapping_contains()` 在 consumer 进入前共同冻结并绑定同一个 scope token。
20. `boot_env_begin()`登记validated loaded-image page extent为初始
    `KERNEL_IMAGE/NEVER_RECLAIM` ledger record；不能用所有 EFI `LoaderCode/LoaderData` 代替精确 image
    ownership。当前provider在调用generic begin前已分配command-line、RSDP和final-map backing，因此
    “image record先于任何dynamic allocation”仍是未来收紧项。
21. Pre-reserved paging arena和analyze/build request batch是后续设计。当前x86/UEFI provider仍在scoped
    page-allocator callback内逐页调用`AllocatePages()`兑现early paging request。
22. 当前 x86/UEFI 支持 profile 将 firmware 活动 CR3 的 root[0] 页表树具有软件可读 identity alias 作为
    entry prerequisite。该条件无法由同一 software walker 无循环自证；不满足的平台属于 unsupported
    boot environment。后续若要取消此前置条件，必须先引入独立可信的 physical mapping facility。
23. 通用 PMEM、initial/full buddy 和 page-table storage 只接收 effective WB RAM。WC/WP/WT/UC/UNKNOWN
    不进入通用 buddy，除非将来设计保持 memory type 的专用 allocator，本草案第一版不包含该能力。

后续方案若需要偏离这些约束，应先回到本文重新讨论，而不是在实现中增加例外路径。

## 重构前问题范围

以下内容记录本轮迁移前的启动路径，用于解释重构动机，不描述当前代码。迁移前没有统一的
firmware/bootstrap交接owner，EFI、ACPI和PMEM职责互相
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
2. `kernel_main()` 保留普通模块初始化的顶层顺序；`xxx_init()` 保留模块公共初始化入口；
   `boot_env` 只负责按启动事实领域建立 scoped handoff transaction、准备输入并传播失败。
3. 普通模块从 `xxx_init()` 内调用 `boot_env_with_<fact_domain>()`，并传入 consumer callback 和
   module-private context。`boot_env` 只认识通用 handoff protocol，不直接调用模块公共
   `xxx_init()`，也不实现 PMEM、paging、heap 或 ACPI 的内部算法。
4. query ops/context 只在 consumer callback 的动态作用域内有效。模块 callback 可以主动、重复
   读取同一稳定数据源，而不要求 `boot_env` 理解模块为何需要一遍或多遍扫描，也不向模块提供
   预计算 summary 或模块专属数据处理。
5. `boot_env_finalize()` 成为 firmware/bootstrap facts 与正常内核运行之间的硬边界。finalize 成功后，
   内核不再使用 EFI boot services，所有 boot-env 查询均不可调用，required memory 和 ACPI table
   handoff 已由对应模块完整持有。Heap readiness 由 `kernel_main()` 正常模块顺序保证，不是 boot-env
   私有状态机读取或证明的事实。
6. ACPI、generic PMEM 和 arch PMEM 最终不包含 EFI 类型，不访问 `g_efi_system_table` 或
   `g_efi_image_handle`。

## 非目标

当前草案暂不决定：

- 同一 kernel image 是否运行时选择多个 boot provider。
- 是否立即增加 provider vtable 或静态 callback registry。
- EFI runtime services 的长期通用 ABI。
- ACPI namespace、PCI、APIC、IOAPIC 和 driver 是否由 `boot_env` 初始化。
- firmware memory map 是否需要持久化为一份归一化数组。
- 为模块提供 summary、filtered topology 或资源布局服务。
- 对当前原型 callback 名称或字段提供兼容性。

第一版不 capture 当前 production path 中不存在的 loader artifacts：initrd/boot modules、boot
framebuffer/GOP、firmware RNG seed、SMBIOS 和 Loaded Image file path。Public enum 中预留 kind 不代表
provider capability 或 successful handoff；没有 producer 时只能是 unsupported/absent。

未来 artifact 的边界：

- Initrd/module：bounded immutable byte extent、exact byte length、ledger ownership；格式由 consumer
  解析。
- Framebuffer：physical extent、geometry/pitch/pixel format/cache preference 和 firmware ownership；
  不传 driver initialized state。
- RNG seed：敏感 single-consumer artifact，导入后清零 temporary backing，不提供可重复 persistent
  query。
- SMBIOS：bounded entry-point view，解析和敏感标识日志策略由 consumer负责。
- Loaded Image file path：bounded validated EFI device-path copy，不能保存 protocol pointer。

### Future Raw Framebuffer 交接

Boot framebuffer后续可以作为optional、provider-neutral artifact交接，为无显卡驱动时的fallback输出和
后续设备驱动识别已有scanout保留一条通用途径。这里不预先固定显示管理器、driver binding或正式display
provider的具体对象模型；只要求consumer在`boot_env_finalize()`前把后续需要的信息导入自身或正常运行期
设施，不继续依赖provider临时对象。

`boot_env`只描述启动环境已经建立的linear scanout surface：exact physical byte extent、width/height、
pitch、pixel format/channel mask和cache preference。它不声明PCI identity、BAR index、connector、EDID、
mode-setting authority、运行期owner或driver initialized state，也不保存GOP protocol、mode-info或
device-path裸指针。Provider必须在firmware departure前复制并验证这些值；`PixelBltOnly`或无法证明linear
layout的mode按artifact absent处理，不能伪装成可直接写入的framebuffer。

第一版即使只有一个GOP surface，handoff语义也不应假设系统永久只有一个framebuffer或一个显示设备。
具体userspace consumer可以把它包装成`raw_fb`、bootstrap display surface或其他模块私有对象；
这些名称和生命周期不进入boot-env公共ABI，也不在kernel中建立console抽象。

`raw_fb`的exact byte extent与page-aligned mapping/protection extent必须分开记录。导入至少验证所有乘加
不溢出、pitch足以容纳一行、`pitch * height`不超过backing extent、pixel masks合法且物理范围可表示。
cache字段只表达provider preference；最终有效cache class、direct-map alias处理和映射建立由paging与
physical resource registry共同决定。任何UC/WC等不兼容alias无法排除时，不得启用该surface。

consumer若要在正常运行期继续使用该surface，必须通过正常physical resource与mapping机制保护对应extent、
cache class和active users。这不是普通RAM ownership，不能进入buddy，也不使用boot ledger的reclaim stage
表达。Firmware memory translation仍必须把相关范围保守保留为MMIO/firmware/platform-owned或其他不可管理
类型，不能因为某个模块已接收artifact就发布为RAM。

PCI或其他display driver上线后，可以用已验证device resource containment寻找候选`raw_fb`：某个memory BAR
完整包含framebuffer exact extent只能说明“可能属于该设备”，不能单独证明ownership。接管还必须验证唯一
匹配、当前BAR generation、decode状态、physical registry lease、cache compatibility以及没有其他active
mapping/writer。EFI device path等来源信息未来可以作为匹配hint，但不能替代总线枚举和resource authority。

后续显卡驱动应存在受控途径查询、关联并在需要时接管这个已有surface，而不是直接取走boot-env pointer或
重复注册同一物理范围。具体采用display manager、resource adoption、driver-private import还是其他事务模型
留给显示与设备子系统设计；跨边界最低要求是接管前停止或协调既有writer，证明resource/mapping/cache
ownership无冲突，并在破坏旧scanout之前建立明确的失败与不可回滚边界。驱动可以复用firmware mode，也可以
在取得完整device authority后重新初始化硬件；没有匹配驱动时artifact仍可用于fallback，没有boot
framebuffer时驱动也不受影响。

这条设计是future work，不为当前公共enum预留无producer的kind，也不把framebuffer加入x86/UEFI hard-required
profile。实际引入应由首个fallback consumer和首个可接管display driver共同证明最小ABI，避免只加入无法验证
生命周期的producer-only handoff。

第一版倾向使用构建期唯一 EFI provider，不因尚不存在的第二个 provider 提前引入动态注册。

## 责任分层

```text
EFI entry / early relocation
    -> validate EFI + Loaded Image
    -> probe machine features
    -> boot_env_begin(raw begin input)
         -> register kernel image
         -> capture/decode command line
         -> freeze profile
    -> early paging arena/analyze/build
    -> commit CR3 and enter higher half
    -> prepare persistent firmware/runtime backing
    -> seal allocations / exit firmware

kernel_main
    -> pmem_init() bootstrap import
    -> scoped canonical physical mapping completion
    -> scoped full memory publication completion
    -> heap/slub normal initialization
    -> acpi_init() firmware-table handoff
    -> boot_env_finalize()
    -> normal platform initialization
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

- `begin -> scoped handoff -> finalize` 状态机。
- provider 生命周期和不可逆的 firmware-exited 边界。
- 事实领域 capability、provider prerequisite 和 single-shot/reentrancy 检查。
- 只在 consumer callback 动态作用域内提供类型化、只读的 query ops/context。
- 调用由当前调用方传入的未知 consumer callback，不静态引用具体模块符号。
- 依据 handoff callback 的成功契约记录对应事实已被消费，不解释模块内部派生结果。
- 在 finalize 时检查所有必需 handoff 已成功完成并事务化发布 ready。
- 在 provider backing 不满足查询结果声明的生命周期时，负责在查询窗口关闭前转储或稳定化数据。
- 维护 boot-owned resource ledger，覆盖 provider raw map 中可能被误译为 available 的内核启动资源。
- 在 memory consumer 完成后生成通用 deferred reclaim manifest，将 boot-temporary backing 的物理
  回收与 query view 失效分开处理。

`boot_env` 不负责：

- 理解 `page_t`、buddy freelist、SLUB cache 或 uACPI internal state。
- 替 PMEM 执行 arch filter 或选择 `g_pages` 地址。
- 知道 PMEM 是一遍、两遍还是三遍扫描 memory map。
- 为模块计算 summary、filtered topology、候选资源或布局结果。
- 取代 `kernel_main()` 决定普通模块的顶层初始化顺序。
- 取代 `xxx_init()` 成为模块公共初始化入口。
- 包含 ACPI、PMEM、paging 等消费者模块头文件或保存其私有 context。
- 提供可在 callback 动态作用域之外调用的全局 query service locator。
- 向普通模块暴露 provider-private descriptor、entry ID downcast 或 opaque raw-data escape hatch。
- 在 consumer callback 失败后发布半成品 handoff/component ready。

### Module

模块负责：

- 保留由 `kernel_main()` 调用的普通 `xxx_init()` 入口。
- 在 `xxx_init()` 内建立 module-private context，并调用所需事实领域的
  `boot_env_with_<fact_domain>()`。
- 向 handoff transaction 提供 consumer callback 和 opaque module-private pointer。
- 定义和拥有 module-private bootstrap object。
- 在 consumer callback 内消费 `boot_env` 临时提供的只读 query capability。
- 在模块内部执行架构策略、资源布局和正式状态发布。
- 在 callback 成功前，把 finalize 后仍需使用的值、引用或副本纳入模块自身状态。

正常运行路径继续使用模块自己的 API，不通过 `boot_env` 访问 PMEM、heap 或 ACPI 的私有对象。

以下数据明确留在 architecture/module bootstrap state，不加入 boot-env 普通查询：

- `machine_conf_t`、CPUID/MSR 探测结果、physical-address width 和 cache writeback method。
- Active/new CR3、`g_kernel_pgd_paddr`、`g_direct_map_phys_limit` 和 raw page-table entries。
- PAT/MTRR 寄存器状态；boot-env 只消费已经归一化的 effective cache facts/milestones。
- x86 fatal COM1 primitive的architecture-private状态；它不作为普通serial/console driver
  初始化或注册，也不进入boot-env查询。
- `ap_bootstrap_data_t`、AP CR3/stack/entry/readiness 参数内容。
- PMEM `g_pages` 地址、metadata placement、buddy summary和各模块私有 ready 状态。

这些值可以产生 provider-neutral prerequisite 或 completion，例如 root committed、cache model fixed、
canonical mapping ready，但不公开底层值。

## 模块初始化调用链

普通模块初始化的候选固定调用链为：

```text
kernel_main
    -> xxx_init()
        -> 建立 xxx_boot_context
        -> boot_env_with_<fact_domain>(xxx_consumer, &context)
            -> boot_env 检查 capability、phase、single-shot 和 reentrancy 状态
            -> boot_env 调用 consumer callback(query_ops, query_context, private)
                -> consumer callback 通过 scoped query capability 查询启动事实
                -> consumer callback 初始化并发布模块自身状态
            -> callback 成功后 boot_env 记录该 handoff 已完成
        <- xxx_init() 返回
```

这一调用链确定以下 ownership：

- `kernel_main()` 是普通模块顶层初始化顺序的显式 owner。
- `xxx_init()` 是模块初始化的公共 owner，负责 module-private context 和最终错误处理。
- `boot_env_with_<fact_domain>()` 是通用事实领域交接事务的 owner，不是某个模块的公共入口。
- consumer callback 只实现模块内部导入，不反向拥有 boot environment 状态机。

这里允许受控的同步回入：`boot_env_with_<fact_domain>()` 调用 consumer callback，callback 再通过
参数中的 query ops/context 调用当前 transaction 允许的只读查询。该回入不允许改变 `boot_env`
状态，也不允许递归进入任何 `boot_env_with_<fact_domain>()`。callback 返回后 query ops/context
立即失效，即使底层 `boot_env` 尚未 finalize 也不得继续调用。

`boot_env` 不主动寻找或注册普通模块，也不通过 registry 自动调用 `xxx_init()`。如果将来需要动态
模块初始化图，应单独设计，不能从本草案的 callback 机制隐式推导。

## Scoped Consumer Callback 模型

当前倾向允许 `boot_env -> consumer -> scoped query ops` 的同步调用，但要求 ownership、能力范围和
主控制流保持明确。

### Module 发起事实领域交接

模块公共入口调用按事实领域命名的 handoff API，并传入 consumer callback 和 private context。具体
签名统一见“第一版候选公共接口”，本节只说明控制流。

候选 PMEM 入口：

```c
void pmem_init(void) {
    pmem_boot_context_t context = {0};
    int ret = boot_env_with_memory_entries(pmem_import_memory, &context);
    if(ret != 0) panic("pmem: boot environment handoff failed: %d", ret);
}
```

`boot_env_with_memory_entries()` 只在这次受控调用期间调用传入的未知函数指针，不能自行调用
`pmem_init()`，也不能包含 PMEM 类型或头文件。相同 memory-entry capability 将来可以被其他消费者
复用，不需要新增模块专属 boot-env 入口。

### Boot Env 临时授予 Query Capability

query capability 按事实领域拆分，而不是集中到持续扩张的全局 service locator。例如 memory
consumer 只看到 memory-entry 遍历和 bootstrap mapping membership，不看到 firmware table、EFI
allocator 或其他模块能力。

PMEM 是否在一个 consumer callback 内执行 analyze、select 和 publish 三遍扫描，属于 PMEM 内部实现。
`boot_env` 不定义 PMEM phase 名称和数量。若某个事实领域确实需要多阶段 ownership transfer，例如
early paging 的 request/assignment/build，则由该领域自己的类型化 transaction 表达，不扩展为模块
专属接口。

### Module 查询 Boot Env

`boot_env` 通过 consumer callback 参数提供的 ops 仅查询已经建立且在当前 transaction 可见的环境
事实。接口应优先
采用通用事实查询，例如按 kind 查询 firmware table、遍历 firmware memory entry 或读取启动参数；
不得为 PMEM、ACPI 等特定消费者增加 summary 或预过滤结果。查询不得：

- 修改 provider raw object、memory map 或 boot environment component state。
- 消费全局 cursor，使下一次查询得到不同结果。
- 隐式初始化另一个模块。
- 执行 `boot_env_finalize()` 或改变 firmware lifecycle。
- 把临时 source/entry view 的 ownership 转移给模块。
- 在 consumer callback 返回后继续提供启动查询。
- 在`BOOT_ENV_FINALIZED`或`BOOT_ENV_FAILED`后继续提供启动查询。

模块传给遍历 API 的 visitor callback 可以修改自己的 private context，因为这是查询结果的消费者；
“只查询”约束针对 `boot_env` 和 provider 状态，而不是禁止模块汇总自己的分析结果。

候选只读 memory query 直接属于 memory-entry capability，不额外提供包含模块专属辅助操作的
source。callback 中的实际调用为：

```c
typedef int (*boot_memory_entry_callback_t)(
    void *callback_private,
    const boot_memory_entry_t *entry);

int ret = queries->for_each(
    query_context,
    pmem_analyze_entry,
    callback_private);
```

PMEM 在自己的 consumer callback 内主动决定查询和遍历次数：

```text
kernel_main
    -> pmem_init
        -> boot_env_with_memory_entries(pmem_import_memory, ctx)
            -> pmem_import_memory(queries, query_context, ctx)
                -> queries->for_each(query_context, pmem_analyze_entry, ctx)
                -> queries->for_each(query_context, pmem_select_metadata_entry, ctx)
                -> queries->for_each(query_context, pmem_publish_entry, ctx)
                -> PMEM 发布 metadata 和 initial buddy 后返回 0
        <- boot_env 记录 MEMORY_BOOTSTRAP_READY
```

这个结构允许复用当前 PMEM 的多遍流程，同时不让 `boot_env` 计算 PMEM summary 或知道每次遍历
产生的模块内部结果。

## 查询和遍历规范

所有 `boot_env` 遍历查询应共享一套控制语义，避免每个 source 自行解释 visitor 返回值。

候选规范：

```c
typedef enum boot_env_visit_result {
    BOOT_ENV_VISIT_CONTINUE = 0,
    BOOT_ENV_VISIT_STOP = 1,
} boot_env_visit_result_t;
```

visitor 使用 `int` 返回值，以同时表达控制流和错误。该约定适用于所有 boot-env 遍历查询，模块
不得为某一个 visitor 重新定义正值语义：

- `BOOT_ENV_VISIT_CONTINUE`：继续访问下一项。
- `BOOT_ENV_VISIT_STOP`：成功提前结束遍历，query API 返回 `0`。
- 负 errno：立即中止遍历，并由 query API 原样返回。
- 其他正值：非法 visitor 返回值，query API 返回 `-EINVAL`。

对应 ops 字段的候选类型为：

```c
typedef int (*boot_memory_for_each_fn_t)(
    boot_query_scope_t *scope,
    boot_memory_entry_callback_t callback,
    void *callback_private);
```

遍历查询还应统一保证：

1. 每次调用从第一项开始，不共享可消费 cursor。
2. 相同 boot environment generation 下，重复调用产生相同顺序和相同内容。
3. `STOP` 不改变 source 状态，后续查询仍可完整遍历。
4. entry view 只在当前 visitor 调用期间有效。
5. callback 为 NULL、query phase 不允许该查询或 provider 状态不合法时返回明确错误。
6. query API 不吞掉 visitor 的负错误。
7. 第一版拒绝同一 source 的嵌套查询，返回 `-EBUSY` 或等价错误，避免 provider 实现依赖可重入性。
8. query 过程不得修改 boot-env/provider 状态；visitor 可以修改自己的 `callback_private`。
9. query ops/context 只在对应 `boot_env_with_<fact_domain>()` 的 consumer callback 动态作用域内
   有效；callback 返回或 finalize 开始后统一拒绝调用。实现可以使用 transaction generation/token
   检测过期 context，但该检测不构成允许模块保存 context 的契约。

非遍历查询使用普通的 `0/-errno` 约定，并通过 out parameter 返回数据。所有查询接口应明确结果
的生命周期、当前允许的 boot-env state 和是否可以重复调用。

查询结果的生命周期可以分为：

- value：模块复制标量值后不依赖 provider backing。
- persistent view：底层存储至少在内核运行期间有效，模块可以把引用纳入自身状态。
- callback view：只在当前 visitor 调用期间有效，模块必须复制所需内容。

如果 firmware table 等数据原本位于会被回收或失效的 provider 临时存储，`boot_env` 必须在暴露
为 persistent view 前完成转储。`boot_env_finalize()` 关闭的是查询能力，不要求已经声明为
persistent 的数据物理消失；模块在 finalize 后只使用自己已经保存的值、引用或副本。

query view 的逻辑生命周期与 backing page 的物理 ownership 是两个独立维度。callback 返回后 view
立即失效，不代表 backing page 已经可以加入 buddy；后者必须由 boot-owned resource ledger 和
deferred reclaim 流程显式决定。

### Callback 约束

第一版 callback 拟遵守：

1. callback 同步完成，不支持 deferred completion。
2. `kernel_main()` 拥有模块顶层顺序，`xxx_init()` 拥有模块初始化，`boot_env` 拥有交接子事务。
3. 模块不得从 callback 内递归调用任何 `boot_env_with_<fact_domain>()`。
4. 模块不得从 callback 内调用 `boot_env_finalize()` 或初始化其他组件。
5. query ops/context 只在当前 consumer callback 调用期间有效；callback view 只在当前 visitor 调用
   期间有效，模块不得保留；明确声明为 persistent view 的底层引用除外。
6. memory 查询每次遍历必须生成相同顺序、相同内容的 entry 序列。
7. entry callback 不得绕过统一 visitor 返回值规范。
8. callback 返回成功时模块正式状态必须已经完整发布；失败不得留下正常路径可观察的 ready 状态。
9. firmware exit 后发生基础组件失败时通常 fail-stop，不尝试回到 EFI。

## Historical接口迁移记录与后续扩展草图

状态：`SUPERSEDED AS CURRENT IMPLEMENTATION OWNER`

下列接口清单只记录重构时的迁移输入，不是当前API事实源；当前声明只由`include/boot/environment.h`及其架构overlay拥有：

```c
boot_env_begin(...);
boot_env_command_line(...);
boot_env_with_firmware_tables(...);
boot_env_with_memory_entries(...);
boot_env_with_page_allocator(...);
boot_env_complete_bootstrap_address_space(...);
boot_env_complete_canonical_physical_mapping(...);
boot_env_complete_all_manageable_memory(...);
boot_env_complete_deferred_reclaim(...);
boot_env_seal_allocations();
boot_env_finalize();
```

以下章节混合记录历史接口设计来源和未实现扩展草图。凡是未出现在当前header中的类型或函数，
尤其是`boot_env_with_bootstrap_address_space()`、`boot_env_with_reclaimable_ranges()`和request/assignment
batch，均不是当前API，不得由调用方使用或作为发布Gate。公共边界继续只包含provider-neutral facts、
ownership和scoped transaction，不包含EFI descriptor或模块私有context类型。

### Common Scoped Context

```c
typedef struct boot_query_scope boot_query_scope_t;

typedef enum boot_view_lifetime {
    BOOT_VIEW_CALLBACK,
    BOOT_VIEW_PERSISTENT,
} boot_view_lifetime_t;
```

`boot_query_scope_t` 是 opaque context，只在当前 consumer callback 动态作用域内有效。实现可以在
其中保存 transaction generation 和 capability token，用于 debug/host test 检测过期调用。

### Begin-Time Authority Input

下方结构是早期设计草图；当前真实`boot_env_begin_input_t`还直接携带persistent command line、一个
typed firmware-table view的backing、final-map extent、provider ops/private storage、page allocator ops、
requirements以及architecture prerequisite mask。字段以`include/boot/environment.h`为准。

`boot_env_begin()` 不从 EFI 全局或 linker symbol 暗中取得初始 ownership。EFI entry 必须先构造经过
验证的 provider-neutral begin input：

```c
typedef struct boot_physical_extent {
    uintptr_t physical_start;
    uint64_t page_count;
} boot_physical_extent_t;

typedef struct boot_argument_view {
    const char *bytes;
    size_t byte_length;
} boot_argument_view_t;

typedef struct boot_env_requirements {
    uint64_t required_provider_milestones;
    uint64_t hard_required_handoffs;
    uint64_t optional_handoffs;
    uint64_t optional_absent_allowed;
    uint64_t policy_skipped_handoffs;
} boot_env_requirements_t;

typedef struct boot_env_begin_input {
    boot_physical_extent_t kernel_image_pages;
    uintptr_t kernel_image_byte_start;
    size_t kernel_image_byte_length;
    const uint16_t *raw_ucs2_load_options;
    size_t raw_load_options_byte_size;
    boot_env_requirements_t requirements;
    uint64_t provider_capabilities;
    uint64_t architecture_prerequisites;
} boot_env_begin_input_t;

int boot_env_begin(const boot_env_begin_input_t *input);
```

`kernel_image_pages` 来自 validated EFI loaded-image extent，完整覆盖 linker byte extent；page rounding、
base+size、page count 和物理地址宽度全部使用 checked arithmetic。Loader padding 不自动获得独立可
回收语义；第一版保守包含在 `KERNEL_IMAGE/NEVER_RECLAIM` page extent 内。Page extent 精确等于
page-rounded `[LoadedImage.ImageBase, ImageBase + ImageSize)`；byte extent 表示 linker image bytes，begin
验证前者完整包含后者。

`provider_capabilities` 和 `architecture_prerequisites` 只表达 begin 前已经验证的能力，例如 x86/UEFI
software walker 所需的 root[0] tree identity-readable prerequisite；不公开 CR3、页表指针或
`machine_conf_t`。Begin 按值复制 input 中的 profile 和 capability bits，不保存 entry 栈对象。

### Boot Arguments

EFI `LoadOptions` 在协议字段上是带长度的 opaque buffer。Zero 第一版 x86/UEFI provider 将其内容约定
为 bounded UCS-2 命令行。EFI entry 在 `boot_env_begin()` 前只验证 raw pointer/size 的 bounded ABI
形状，并通过 begin input 传入 raw UCS-2 view；不能预先动态分配 decoded backing。
`boot_env_begin()` 内部固定顺序为：

```text
validate machine probe / begin input
    -> 登记 validated kernel-image initial ledger record
    -> 验证 raw UCS-2 最小 shape
    -> 分配 page-exclusive command-line backing并立即登记 ledger
    -> decode/copy immutable UTF-8 view
    -> 验证并冻结最小 boot-enforcement metadata
    -> 发布 begin success
```

这样 loaded image 始终在任何动态 allocation 前进入 ledger。Decoded command line 不是 scoped
fact-domain query，也不需要单独 handoff completion：early policy parser 和正常 command-line 模块共享
同一 immutable bytes，finalize 只关闭查询能力，不使该 persistent view 失效。

Capture 规范：

1. 每个输入单元是 16-bit UCS-2 code unit；`0xD800..0xDFFF` surrogate 范围全部非法，不接受 UTF-16
   surrogate pair。
2. `load_options_size == 0` 表示空命令行；size 非零时，NULL pointer、奇数字节数、任何 surrogate
   code unit、
   raw/decoded 长度超上限或任何 arithmetic overflow 都是 begin 前 fatal capture failure。
3. 先确认 raw byte size 为偶数，再检测并剥离至多一个末尾 U+0000。剥离后的 UCS-2 payload 和
   decoded UTF-8 payload分别以 64 KiB 为上限；因此带末尾 UCS-2 NUL 的 raw object 最大为
   `64 KiB + 2`，destination 额外保留一个 UTF-8 NUL byte。
4. 允许至多一个末尾 UCS-2 U+0000，并在 decode 前剥离；有效内容中的 U+0000 一律拒绝。
5. 输出 `byte_length` 不包含 NUL，backing 在 `bytes[byte_length]` 恰好追加一个 NUL。
6. Destination 使用页独占 backing，在首次写入前通过当前 mapping generation 的完整
   present+writable gate；立即登记 `COMMAND_LINE/NEVER_RECLAIM` ledger record。
7. 不保存 `loaded_image_protocol->load_options`、Loaded Image protocol 或原始 UCS-2 pointer。

目标 `g_load_option` 可以继续作为兼容的 NUL-terminated alias，但必须指向该 persistent immutable
view；新的解析和审计 API 同时保存 `bytes + byte_length`，不能依赖无界 `strlen()`。第一版命令行在
kernel lifetime 内保留，不进入 deferred reclaim。

空命令行不分配页，使用位于 kernel image 中的静态单 NUL backing，`byte_length == 0`，不增加独立
ledger record。

Boot-enforcement metadata必须显式枚举字段、类型、默认值、生命周期和duplicate policy。当前production没有
实际kernel policy consumer，因此第一版schema固定为空：所有现有参数只作为普通字符串保留，不能影响requirements、
early paging、provider lifecycle或seal。未来增加kernel-consumed字段时必须证明它是不可由userspace执行的
enforcement input，并经过独立TCB review；普通profile、service composition、driver/package选择、restart和
compatibility参数必须留给userspace。未来字段仍必须遵守：

- 在 begin success publication 前完成完整 token parse，value 必须消费到 token 末尾。
- Unknown early-policy namespace key、duplicate key、非法类型/枚举/范围、缺失 mandatory value 均
  fatal；duplicate 即使值相同也拒绝。
- 非 early-policy namespace 的普通 unknown 参数留给正常阶段，不由 early parser 解释。
- Parse failure 使 begin transaction 失败且不发布 provider/profile ready，不能事后改记为
  `SKIPPED_BY_POLICY`。
- Begin 后任何正常参数都不能反向修改enforcement metadata、provider lifecycle、seal allocation或handoff result。

第一版不 capture Loaded Image `file_path`。未来若需要 boot image path，必须作为 bounded、结构化、
验证 end-node 的独立 artifact，不能保存 EFI device-path 裸指针。

### 阶段 1：Firmware Table

阶段 1 最小闭环只需要按 kind 查找 table，不提供 table registry、provider-private GUID 或任意 raw
configuration-table iterator：

```c
typedef enum boot_firmware_table_kind {
    BOOT_FIRMWARE_TABLE_ACPI_RSDP,
    BOOT_FIRMWARE_TABLE_SMBIOS,
    BOOT_FIRMWARE_TABLE_DTB,
} boot_firmware_table_kind_t;

typedef struct boot_firmware_table_view {
    const void *bytes;
    size_t byte_length;
    boot_view_lifetime_t lifetime;
} boot_firmware_table_view_t;

typedef struct boot_firmware_table_query_ops {
    int (*find)(
        boot_query_scope_t *scope,
        boot_firmware_table_kind_t kind,
        boot_firmware_table_view_t *out_view);
} boot_firmware_table_query_ops_t;

typedef int (*boot_firmware_table_consumer_t)(
    void *consumer_private,
    const boot_firmware_table_query_ops_t *queries,
    boot_query_scope_t *scope);

int boot_env_with_firmware_tables(
    boot_firmware_table_consumer_t consume,
    void *consumer_private);
```

当前ACPI consumer调用`find(ACPI_RSDP)`，导入并验证persistent RSDP view后返回；boot-env随后提交
`FIRMWARE_TABLES_CONSUMED`。`uacpi_initialize()`在callback返回后由`acpi_init()`继续执行，因此该bit
当前不表示table manager已经ready。
`-ENOENT` 表示 fact 不存在；该结果对 finalize 是 fatal、optional 或 policy-skipped，由 requirements
profile 决定，而不是由 `find()` 临时决定。

成功 view 必须是当前 CPU 可直接读取的完整 bounded byte view。RSDP 使用明确的分级读取 gate：

```text
gate 固定 20-byte RSDP v1 range
    -> read signature/revision，验证 v1 checksum
    -> revision >= 2 时 gate 固定 RSDP v2 header，至少覆盖 Length 字段
    -> read 并 bound declared Length
    -> gate complete declared range
    -> 验证 extended checksum
    -> gate page-exclusive destination present+writable
    -> copy
```

任何字段都只能在覆盖该字段完整字节范围的 gate 成功后读取，跨页 header 也不例外。Provider 最后
建立页独占 persistent copy并返回 `bytes/byte_length`。Consumer 不得读取
`byte_length` 之外的数据。第一版 RSDP view 必须覆盖按 revision 判定所需的完整 checksum 范围，不能
只返回最小 header 后让 ACPI 自行扩展 physical read。

Copy 前必须分别证明 source 和 destination addressability：source 的完整 bounded declared range 在
当前 post-CR3 snapshot 中 present+readable；destination 的完整 page-exclusive range 在当前 snapshot
中 present+writable。EFI provider 使用受限 `AllocateMaxAddress` 或已移交 arena，并在首次写入前验证
目标 alias。分配成功但 mapping gate 失败时，范围保持 ledger-owned并 fail-stop，不能直接解引用。
Provider 也可以在 CR3 commit 前完成 copy，但必须使用旧 address space 中已验证的 source/destination
alias；两种路径不能混用未注明 generation 的裸 physical pointer。

### 阶段 1.5：Bootstrap Address Space（未实现扩展草图）

```c
typedef struct boot_mapping_query_ops {
    int (*for_each)(
        boot_query_scope_t *scope,
        boot_mapping_entry_callback_t callback,
        void *callback_private);
} boot_mapping_query_ops_t;

typedef struct boot_page_request_batch {
    const boot_page_request_t *requests;
    size_t request_count;
} boot_page_request_batch_t;

typedef struct boot_page_assignment_batch {
    const boot_page_assignment_t *assignments;
    size_t assignment_count;
} boot_page_assignment_batch_t;

typedef struct boot_early_paging_ops {
    int (*analyze)(
        void *consumer_private,
        const boot_mapping_query_ops_t *queries,
        boot_query_scope_t *scope,
        boot_page_request_batch_t *out_requests);
    int (*build)(
        void *consumer_private,
        const boot_page_assignment_batch_t *assignments,
        uintptr_t *out_root_physical,
        uintptr_t *out_direct_map_limit);
} boot_early_paging_ops_t;

int boot_env_with_bootstrap_address_space(
    const boot_early_paging_ops_t *ops,
    void *consumer_private);
```

`analyze()` 返回后 mapping scope 失效；`boot_env` 再兑现 batch request、逐项登记 ledger，并调用
`build()`。`build()` 不获得 firmware allocator callback。第一版 batch backing 由 paging-private fixed
array 提供，且必须嵌入 transaction-long consumer context，生命周期持续到 `build()` 返回；不得返回
analyze callback 栈上的数组。Request 与 assignment 按索引一一对应，数量或容量不匹配返回
`-EINVAL/-ENOSPC`，不得截断。具体最大 request 数需结合当前 PGD/PUD/PMD/PTE 和 AP fixed assignment
上界确认。

每个 assignment 的 `writable_alias` 只在当前 transaction 到 `build()` 返回期间有效，不允许保存。
Assignment 还必须满足：

- 当前 analyze generation 对应 address space 中存在 present+writable CPU alias。
- `build()` 使用 `writable_alias` 清零和写入 page-table image，不假设任意 physical address 可直接
  解引用。
- 新 root 的 sparse direct map 覆盖 assignment physical range，保证 CR3 commit 后 paging walker 可访问。
- Provider dynamic allocation 若返回 analyze snapshot 外的未映射页，必须拒绝该 assignment；第一版不
  引入临时映射副通道。x86/UEFI provider 可以将验证通过的 identity alias 填为
  `(void *)physical_start`，但该等式不是跨 provider ABI 假设。

第一版 x86/UEFI provider 在 analyze snapshot 前，按已证明的 worst-case request 上界一次性取得
page-exclusive bootstrap arena 和独立 AP fixed assignment，并立即登记 ledger。Snapshot 验证 arena
每页具有 writable identity alias且 translation 回到对应 physical page。Analyze 只从该 arena 产生
request assignment；snapshot 发布后到 `build()` 返回不再调用 firmware，也不修改旧 root，因此 alias
证明不会被中间 allocation 失效。Arena 不足返回 `-ENOSPC`，不回退到 snapshot 后动态 allocation。

当前software walker依赖活动CR3的root[0] page-table tree具有软件可读identity alias。Provider只浅层
检查CR3、root[0] present及直接子表地址；更深层non-leaf table可读性依赖firmware启动契约，尚未由
独立walker完整证明。若要把该假设升级为可验证prerequisite，需要独立可信的physical mapping facility
或完整addressability validation。

### 阶段 2：Provider Lifecycle

```c
int boot_env_seal_allocations(void);
```

`boot_env_seal_allocations()`前provider必须完成所有Boot Services allocation。Firmware departure没有
通用`boot_env_exit_firmware()`入口；当前由provider的`prepare_memory()`私有过程执行final map capture、
`ExitBootServices()`和runtime map commit，再用provider milestones向core提交结果。

Seal前provider必须完成：

- 固定16 MiB final map buffer的分配和登记。
- runtime virtual mappings 所需 page-table storage。
- load options、persistent firmware tables 和其他 seal 后仍需 backing 的复制。

当前final map buffer不执行动态growth或descriptor slack计算；provider在begin前一次性分配固定16 MiB
页独占backing。Seal后若`GetMemoryMap()`返回`EFI_BUFFER_TOO_SMALL`，直接返回`-E2BIG`并fail-stop，
不能调用allocation API扩容。未来若调整容量，必须以production map规模和硬件证据重新评审。

Seal后EFI provider private departure只执行不需要新内核allocation的final `GetMemoryMap()`、bounded
`ExitBootServices()` retry和`SetVirtualAddressMap()`。若map超过sealed capacity，当前返回`-E2BIG`并
fail-stop，不调用allocation API扩容。

### 阶段 3：Memory Import 与 Reclaim Epilogue

`boot_env_with_memory_entries()`已实现；本节后续的独立`boot_env_with_reclaimable_ranges()`和reclaim
query ops仍是未实现草图。当前deferred completion由调用方通过typed completion callback提交，resource
release/promote在finalize后按stage执行。

```c
typedef struct boot_memory_query_ops {
    int (*for_each)(
        boot_query_scope_t *scope,
        boot_memory_entry_callback_t callback,
        void *callback_private);
    int (*mapping_contains)(
        boot_query_scope_t *scope,
        uintptr_t physical_start,
        uint64_t page_count,
        uint32_t required_attributes,
        boot_memory_cache_class_t required_cache_class);
} boot_memory_query_ops_t;

typedef int (*boot_memory_consumer_t)(
    void *consumer_private,
    const boot_memory_query_ops_t *queries,
    boot_query_scope_t *scope);

int boot_env_with_memory_entries(
    boot_memory_consumer_t consume,
    void *consumer_private);

typedef struct boot_reclaimable_range {
    uintptr_t physical_start;
    uint64_t page_count;
    boot_resource_purpose_t purpose;
    boot_reclaim_policy_t reclaim_policy;
} boot_reclaimable_range_t;

typedef int (*boot_reclaim_range_callback_t)(
    void *callback_private,
    const boot_reclaimable_range_t *range);

typedef struct boot_reclaim_query_ops {
    int (*for_each)(
        boot_query_scope_t *scope,
        boot_reclaim_policy_t ready_policy,
        boot_reclaim_range_callback_t callback,
        void *callback_private);
} boot_reclaim_query_ops_t;

typedef int (*boot_reclaim_consumer_t)(
    void *consumer_private,
    const boot_reclaim_query_ops_t *queries,
    boot_query_scope_t *scope);

int boot_env_with_reclaimable_ranges(
    boot_reclaim_policy_t ready_policy,
    boot_reclaim_consumer_t consume,
    void *consumer_private);
```

`mapping_contains()` 查询的是 bootstrap address space 中实际 present mapping，不以
`g_direct_map_phys_limit` 替代。Memory consumer 用它约束 metadata placement 和 initial buddy。
比较的是 PAT 已固定后的有效 cache class，不是孤立 PCD/PWT bit。完整 range 必须属性一致并与
normalized entry 的 `cache_class` 相容；无法归一化或存在冲突时返回不匹配，该 range 不进入 initial
buddy。
`boot_env_with_memory_entries()` 进入 consumer 前同时冻结 final normalized-entry generation 和
post-CR3 bootstrap-mapping generation，并绑定到同一个 `boot_query_scope_t`。Callback 内所有
`for_each()` 与 `mapping_contains()` 只能读取该组合快照；任一 backing 无法冻结时 transaction 不开始。

第一版 post-CR3 generation 固定实现为 immutable mapping snapshot，不使用 live root + mutation epoch：

```text
CR3 commit
    -> paging_cache_type_init()/PAT 固定
    -> seal 前 runtime mapping preparation 完成
    -> arch walker 对当前 root 生成固定容量 sparse mapping snapshot
    -> 发布 snapshot generation/token
    -> memory transaction 绑定 snapshot
    -> consumer 返回并关闭 scope
    -> 才允许 final direct-map mutation
```

Snapshot 只描述 canonical bootstrap direct-map domain：对物理地址 `paddr`，必须检查
`vmem_higher_half(paddr)` 的 translation、权限和 cache class，并验证 translation 恰好返回同一
`paddr`。Identity/runtime/user alias 只能用于 cache-conflict 检测，不能满足 `mapping_contains()`。

Snapshot entry 表达 physical range、present/readable/writable 和 x86 effective cache class。Effective
class 是 leaf PAT type 与 fixed/variable MTRR/default type 按架构规则合成的结果，不仅是 PCD/PWT/PAT
index。Snapshot 在 MTRR/effective-type 边界处分段；无法无歧义归一化、跨越不同 effective type 或
遇到保留组合时标记 `UNKNOWN` 并拒绝进入 manageable RAM。生成过程
容量耗尽在进入 consumer 前返回 `-ENOSPC`；snapshot 发布后不得再修改其 backing。Memory callback
结束后 snapshot 可以保留供审计或回收，但旧 token 失效。第一版不要求给所有 paging mutation API
增加全局 epoch。
独立reclaim consumer是后续设计，当前没有`boot_env_with_reclaimable_ranges()`。当前实现由PMEM
completion callback完成模块内publication检查，再通过`boot_env_complete_deferred_reclaim()`提交
single-shot handoff；finalize后的具体ledger record使用`boot_resource_release()`或
`boot_resource_promote_never_reclaim()`按stage处理。

### Provider-Neutral Completion Transactions

Final direct map和full memory publication是kernel bootstrap facts，不是provider query。当前没有也不应
引入`boot_env_mark_paging_ready()`这类模块专属无条件setter；completion API统一为typed callback
transaction。下列canonical/full签名已实现，另有bootstrap address-space和deferred reclaim completion：

第一版采用 scoped callback transaction，避免 composition root 可以对未发生的模块事实直接置位：

```c
typedef int (*boot_completion_consumer_t)(void *consumer_private);

int boot_env_complete_canonical_physical_mapping(
    boot_completion_consumer_t complete,
    void *consumer_private);

int boot_env_complete_all_manageable_memory(
    boot_completion_consumer_t complete,
    void *consumer_private);
```

语义：

- Canonical transaction single-shot，只允许在`MEMORY_BOOTSTRAP_READY`后进入。当前x86 callback要求
  withheld count为0，执行已有direct map的NX收紧并把PMEM withheld iterator从`ITERABLE`关闭到
  `INTERNAL_ONLY`；窗口外RAM的mapping build尚未实现。Callback返回`0`后发布
  `FINAL_DIRECT_MAP_READY`。
- Full-memory transaction single-shot，只允许在`FINAL_DIRECT_MAP_READY`后进入。Callback调用PMEM
  exactly-once publication；当前production index为空，但host tests覆盖非空index在缺少mapping时的拒绝。
  Callback返回`0`后发布`MEMORY_FULLY_PUBLISHED`。Boot-env不读取buddy summary。
- 非法提前调用、重复调用或前置 transaction failure 返回明确错误并进入 fail-stop路径；completion
  commit 本身不分配且不能失败于 bookkeeping。
- `kernel_main()` 仍拥有显式顺序，但模块操作在对应 scoped completion callback 内执行，不能先跳过操作
  再调用无参数 assertion。

Bootstrap root image built、CR3 committed、cache model fixed 和 post-CR3 mapping snapshot ready 是 arch
bootstrap milestones。Memory handoff 开放前必须全部满足，但 root physical address、CR3、PAT/MTRR
状态和 `g_direct_map_phys_limit` 不进入公共 query。第一版由 architecture/provider private state machine
记录：

```text
BOOTSTRAP_ROOT_BUILT
    -> BOOTSTRAP_ROOT_COMMITTED
    -> CACHE_MODEL_FIXED
    -> POST_CR3_MAPPING_SNAPSHOT_READY
    -> memory-entry handoff allowed
```

## Boot-Owned Resource Ledger

`boot_env` 必须维护一份 provider-neutral 的启动资源账本，至少覆盖：

- Validated loaded-image page extent，作为 `KERNEL_IMAGE/NEVER_RECLAIM` 初始记录。
- Early page-table root、table arena 和 AP bootstrap assignment。
- EFI memory-map buffer、只读索引和 provider translation scratch backing。
- 为 persistent firmware-table view 建立的内核副本。
- Provider 移交的 pre-reserved arena 及其已使用和未使用范围。
- 其他在 PMEM ready 前取得、但不能被最终 raw memory map 单独正确表达的 kernel-owned range。

第一版 ledger backing 固定放在 kernel image 的 `.bss` 或等价 bootstrap data 中：

```c
#define BOOT_ENV_MAX_OWNED_RANGES 64

static boot_owned_range_t g_boot_owned_ranges[
    BOOT_ENV_MAX_OWNED_RANGES
];
```

具体容量由当前 x86/UEFI 最坏路径和测试证据确认，不要求固定为 64。关键约束是 ledger storage 已由
kernel image ownership 覆盖，不需要先登记自己，也不调用 firmware allocator。容量耗尽是明确的
启动失败，不允许静默丢记录或退化为“相信 EFI type”。

候选记录只表达 ownership transaction，不公开 provider 原始类型：

```c
typedef struct boot_owned_range {
    uint64_t resource_id;
    uintptr_t physical_start;
    uint64_t page_count;
    boot_resource_owner_t owner;
    boot_resource_purpose_t purpose;
    boot_reclaim_policy_t reclaim_policy;
} boot_owned_range_t;
```

`resource_id`是boot-env内部生成的稳定record identifier，不暴露provider raw pointer。当前实现公开
按ID/kind查询及release/promote入口；它不是不可伪造capability token，也没有holder/owner authorization。

Finalize 后允许使用非查询 ownership transaction：

```c
int boot_resource_release(
    uint64_t resource_id,
    boot_resource_release_stage_t stage);

int boot_resource_promote_never_reclaim(
    uint64_t resource_id,
    boot_resource_release_stage_t stage);
```

这些API当前检查finalized state、resource ID、stage、policy、released state和single-shot；不检查调用者
owner，也不返回provider data或重新开放boot-env query。Release的调用顺序固定为：模块先完成
全部可失败 preflight，再通过 PMEM正常 API exactly-once发布 physical range，最后执行 infallible ledger
release commit。Promote 只改变 reclaim policy且不可逆。

账本必须满足：

1. 资源取得或 ownership 转移成功时立即登记，不能等到 final memory query 时反推。
2. `boot_env_begin()`登记page-aligned loaded-image extent并验证其覆盖linker image bounds；当前EFI
   provider在generic begin前已经完成command-line、RSDP和final-map allocation。不能把所有EFI
   LoaderData当作精确kernel image。
3. 范围整页对齐、无溢出、互不非法重叠，并落在机器物理地址宽度内。
4. `ALLOCATION_SEALED` 后账本不可再增加由 firmware/provider allocation 产生的记录。
5. Provider final map与账本的split/overlay仍是后续工作。当前ledger独立审计，normalized translation
   按EFI descriptor type粗粒度确定owner。
6. PMEM 只能把同时满足 RAM、ownership 已转给内核、当前可回收的范围加入 buddy。
7. 第一版账本 backing 位于 kernel image 中，不进入 deferred reclaim manifest。

需要在 firmware exit 后独立回收的 backing 必须页独占。EFI `AllocatePool()` 返回的任意字节 buffer
不能通过向外页对齐直接登记，因为同一 pool page 可能承载其他对象。Final map buffer、persistent table
copy 和 translation scratch 必须使用 `AllocatePages()`/page arena，或在 seal 前从 pool copy 到页独占
backing 并释放原 pool object。

### Deferred Reclaim

Memory-map backing 等 boot-temporary range 不能在 memory consumer 正在遍历时回收，也不能永久
泄漏。第一版闭环为：

```text
boot_env_with_memory_entries(pmem consumer)
    -> boot_env 预构造并验证 ledger filtered reclaim view
    -> PMEM 建立并发布 bootstrap page metadata/initial buddy
    -> consumer 返回，memory query view 失效
    -> boot_env infallible 发布预构造 reclaim view 和 MEMORY_BOOTSTRAP_READY
pmem_init()
    -> boot_env_with_reclaimable_ranges(pmem reclaim consumer)
        -> PMEM 通过模块内部函数发布当前已可访问的 reclaim range
        -> 尚未 addressable 的 range 保留到 final-direct-map 后续 transaction
    -> boot_env 记录对应 reclaim handoff completion
```

reclaim manifest 只包含物理范围、通用 purpose 和 release policy，不包含 EFI buffer pointer 或其他
provider-private 类型。`boot_env` 不直接操作 buddy、不保存 PMEM callback/context，PMEM 也不需要
知道被回收范围曾经承载 EFI descriptor。Reclaim transaction 由 `pmem_init()` 主动同步调用并传播
错误；finalize 只检查 completion，不在其中执行模块回调。Manifest 固定实现为 ledger 的预验证
filtered view，不复制第二份动态数组。

Exactly-once commit 固定为：transaction 进入 consumer 前生成本次 range index set 并完成全部验证；
consumer 成功后对 index set 批量设置 released bit，该 commit 不分配、不访问 provider backing 且不能
失败。Consumer 一旦开始调用 `buddy_add_region()`，后续步骤必须 infallible；任何违反都直接 panic，
不允许通过负 errno 返回并重试。

## Memory Entry 边界

不要求持久化一份归一化 memory map。EFI provider 可以保留 raw descriptor buffer，并在通用
memory 遍历查询时，将 final provider map 与 boot-owned resource ledger 合成临时 view：

```c
typedef struct boot_memory_entry {
    uintptr_t physical_start;
    uint64_t page_count;
    boot_memory_kind_t kind;
    boot_memory_owner_t owner;
    boot_memory_cache_class_t cache_class;
    uint32_t attributes;
    boot_memory_reclaim_policy_t reclaim_policy;
} boot_memory_entry_t;
```

这些维度分别表达资源类别、当前 ownership、附加属性和回收条件，不复制 EFI type 编码，也不把
可分配性、用途和生命周期混在同一平面 bitmask 中。候选语义包括：

```c
typedef enum boot_memory_kind {
    BOOT_MEMORY_KIND_RAM,
    BOOT_MEMORY_KIND_MMIO,
    BOOT_MEMORY_KIND_IO_PORT,
    BOOT_MEMORY_KIND_PERSISTENT,
    BOOT_MEMORY_KIND_UNKNOWN,
} boot_memory_kind_t;

typedef enum boot_memory_owner {
    BOOT_MEMORY_OWNER_NONE,
    BOOT_MEMORY_OWNER_FIRMWARE,
    BOOT_MEMORY_OWNER_PROVIDER,
    BOOT_MEMORY_OWNER_KERNEL,
    BOOT_MEMORY_OWNER_PLATFORM,
} boot_memory_owner_t;

typedef enum boot_memory_cache_class {
    BOOT_MEMORY_CACHE_WRITE_BACK,
    BOOT_MEMORY_CACHE_WRITE_THROUGH,
    BOOT_MEMORY_CACHE_UNCACHED,
    BOOT_MEMORY_CACHE_WRITE_COMBINING,
    BOOT_MEMORY_CACHE_WRITE_PROTECTED,
    BOOT_MEMORY_CACHE_UNKNOWN,
} boot_memory_cache_class_t;

#define BOOT_MEMORY_ATTR_RUNTIME            BIT(0)
#define BOOT_MEMORY_ATTR_WRITABLE           BIT(1)
#define BOOT_MEMORY_ATTR_DIRECT_MAP_ALLOWED BIT(2)
```

具体 enum、attributes 和 reclaim policy 集合仍待确认。公共契约必须遵守保守规则：provider 无法
无歧义归一化的类型使用 `UNKNOWN` 或等价不可管理语义；无法证明 ownership 已转移的范围不能进入
buddy；不提供 `get_provider_private_data(entry_id)` 等向下转型接口。provider 在推送 entry 前至少
需要证明：

- 地址和页数无溢出。
- 范围落在当前机器物理地址宽度内。
- entry 已按物理地址稳定排序。
- 非空 entry 互不重叠。
- kind、owner、attributes 和 reclaim policy 组合合法。
- `cache_class` 明确且没有冲突 alias；`UNKNOWN` 不进入 withheld manageable RAM。
- x86 PAT/MTRR 合成得到的 WC/WP 使用对应公共 enum；任何其他有效但公共 enum 不可表达的 type 一律
  归一为 `UNKNOWN`，不得折叠成 UC/WT/WB。
- 第一版只有 effective `WRITE_BACK` RAM 可以设置 `DIRECT_MAP_ALLOWED` 并进入 initial/full buddy；
  WT/UC/WC/WP/UNKNOWN 保持不可管理。Page-table request/assignment storage 也必须是 effective WB。
- `RUNTIME` range 不作为普通 withheld RAM 发布，runtime virtual mapping 在 seal 前单独准备。
- `DIRECT_MAP_ALLOWED` 只授予普通可管理 RAM；MMIO、IO port、UNKNOWN 和冲突 range 不授予。
- `SetVirtualAddressMap()` 已经完成，后续遍历不会修改 firmware runtime map 所需的原始顺序。
- entry 已覆盖 boot-owned ledger 的重叠切分，kernel-owned range 不会因 EFI `LoaderData` 等原始类型
  被错误发布为可用 RAM。

`boot_env` 不提供 memory summary。PMEM 通过通用 entry 遍历和自己的 arch filter 计算
managed range、内部 summary 和 `g_pages` placement。PMEM 不得通过 provider-private downcast 补充
决策；若公共 entry 不足以做出安全决策，应扩展通用语义或保守拒绝该范围。

Final direct map 默认使用 writable+NX 的 kernel RAM mapping，并按 `cache_class` 选择 cache policy；
执行权限只由 paging 根据 kernel text、AP trampoline 等自身已知范围收紧或开放，不从 firmware raw
execute bit 推导。Stable sorted entry 序列中的 gap 保持 not-present，不能补成默认 RAM。

## Early Paging 目标边界

Early paging 是普通模块初始化调用链的明确例外。内核必须先建立能够进入 higher half 的过渡页表，
才能进入 `kernel_main()` 并执行普通的：

```text
kernel_main -> xxx_init -> boot_env_with_<fact_domain>
```

因此候选调用链为：

```text
EFI kernel_entry
    -> boot_env_begin()
    -> paging_early_init()
        -> boot_env_with_bootstrap_address_space(paging consumer, private)
            -> paging analyze callback 查询 bootstrap mappings
            -> paging 返回通用 page-allocation request
            -> boot_env/provider 兑现请求并转移 page ownership
            -> paging build callback 构造 x86 page tables
            -> paging 返回 root physical address 和 direct-map limit
    -> 加载新 CR3 并进入 higher half
    -> 完成其他 firmware-active bootstrap allocation
    -> boot_env_seal_allocations()
    -> provider 捕获 final memory map 并退出 boot services
```

### Paging 保留的职责

Early paging 模块负责：

- 理解 x86 四级页表、leaf size、entry flags 和 canonical address。
- 根据查询到的 bootstrap present mappings 计算页表层级和所需 page 数量。
- 决定 2 MiB leaf 或 4 KiB PTE 的拆分。
- 保留 firmware mapping 的 cache 和 execute 属性约束。
- 构造 PGD/PUD/PMD/PTE image。
- 计算并发布 bootstrap direct-map limit。
- 验证 root 满足 AP trampoline 等架构约束。

`boot_env` 不解析页表 entry，也不替 paging 生成 page table image。

### Boot Env 保留的职责

`boot_env` 负责：

- 在 pre-higher-half 阶段提供只读 bootstrap mapping 查询。
- 保证重复遍历的 mapping 顺序和内容稳定。
- 接收 paging callback 返回的通用物理页请求。
- 通过 provider 动态分配能力或已经移交的 bootstrap storage 兑现请求。
- 将每个 assignment 立即登记到 boot-owned resource ledger。
- 把已分配物理页的 ownership 转移给 paging build callback。
- 在 paging callback 成功后记录 bootstrap-address-space handoff ready。

`boot_env` 向 paging consumer 临时传入的 query ops 仍然只查询。EFI `AllocatePages()` 等有副作用
操作由 `boot_env/provider` 内部执行；paging 不获得 firmware service callback。已分配 page 通过
transaction 的 assignment/build callback 参数进行 ownership transfer，不伪装成查询 API。

候选请求只表达通用约束，不包含 x86 page-table 结构：

```c
typedef struct boot_page_request {
    uint64_t page_count;
    uintptr_t maximum_address;
    uintptr_t fixed_address;
    uint32_t flags;
} boot_page_request_t;
```

第一版采用 analyze/build 两阶段固定容量 batch。每个 request 可以表达 maximum-address 或独立 fixed
assignment；不支持在普通单调 arena 中打洞，也不在 transaction 中动态增长 request 数组。

### Bootstrap Storage 能力

Boot provider 不一定能提供动态内存分配服务。统一契约不要求所有 provider 实现类似 EFI
`AllocatePages()` 的 operation，而要求 provider 在 early paging 前交付至少一种可证明 ownership 的
bootstrap storage 能力：

1. Dynamic provider allocation：provider 能按 `boot_page_request_t` 动态兑现物理页请求，例如
   EFI `AllocatePages()`。
2. Pre-reserved arena：loader 在 handoff 前保留一段或多段物理页，向 `boot_env` 移交 ownership；
   `boot_env` 在 arena 上使用自己的单调分配器兑现 paging request。
3. Prebuilt assignment：更原始的 provider 直接提供已经按用途分组的 page assignment，例如 root、
   table arena 和 AP bootstrap fixed pages；`boot_env` 只验证约束并转交给 paging。

Paging 模块不应知道当前使用哪一种来源。它只提交 request，并在 build callback 中接收满足请求的
assignment：

```c
typedef struct boot_page_assignment {
    uintptr_t physical_start;
    void *writable_alias;
    uint64_t page_count;
    uint32_t flags;
} boot_page_assignment_t;
```

assignment 的物理范围必须在交给 paging build callback 前登记为 kernel-owned。若 callback 失败，
provider allocation 通常不能安全回滚为 firmware-owned；该范围继续保留在 ledger 中，启动路径进入
fail-stop，不能在后续 memory translation 中误报为 available。

如果使用 pre-reserved arena，`boot_env` 只允许单调分配，不在启动期间实现通用 free、合并或回收。
arena 必须满足：

- 在当前 bootstrap mapping 中可访问，或 provider 同时提供可建立访问的明确事实。
- 整页对齐，范围无溢出，并落在机器物理地址宽度内。
- 不与 kernel image、provider data、firmware runtime、MMIO 或其他 assignment 重叠。
- ownership 已明确转移给内核，provider 后续不再使用。
- 支持 request 的 `maximum_address`、fixed address 和用途约束。
- 明确声明 unused range 的 release policy：允许内核延迟回收，或要求整体保留。

第一版普通 arena 只允许顺序分配，因此可回收部分最多是一个 unused suffix。Fixed-address request
不从普通 arena 中打洞，应由独立 prebuilt/fixed assignment 满足。若 policy 允许释放 unused suffix，
`boot_env` 将其登记为 boot-reclaimable 并通过 deferred reclaim manifest 交给 PMEM；若只允许整体
保留，则未使用部分继续保持 reserved，不得为了减少浪费而猜测可回收。

如果 provider 既不能动态分配，也没有移交足够的 bootstrap storage，early-paging handoff transaction
必须返回 `-ENOSPC`、`-ENOTSUP` 或等价的明确错误，并 fail-stop。内核不能从未经 ownership 证明的
“看起来空闲”物理地址自行取页，也不能在 PMEM 建立前猜测可用 RAM。

这使统一边界变为“provider 提供 storage ownership”，而不是“provider 必须提供 allocator API”。

### AP Fixed Storage Lifetime

AP bootstrap fixed pages 属于 storage ownership handoff，但 trampoline 格式和参数内容不属于 boot-env
fact：

- Provider/boot-env 负责在 required fixed physical address 取得两个独立页级 assignment、验证 writable
  alias、分别登记 ledger并把两个独立 `resource_id` 转移给 CPU 模块：trampoline page 和 parameter
  page 不合并成一个两页 record。
- x86 CPU/SMP 模块接管 assignment 后，拥有 trampoline bytes、`AP_PARAM` layout、CR3、stack、entry 和
  readiness protocol；这些值不通过 boot-env query 暴露。
- 两个 assignment 初始 reclaim policy 均为 `AFTER_AP_STARTUP`，不能在 memory bootstrap 或
  final-direct-map reclaim 中释放。
- `boot_env_finalize()` 不要求 AP 已启动，因此该 range 允许以已声明的 CPU-owned persistent bootstrap
  reference 跨越 finalize。
- `cpu_wakeup_all_ap()`确认最后一个required AP完成readiness publication后，当前实现将parameter和
  trampoline两个独立record都提升为`NEVER_RECLAIM`。原因是CPU policy保留后续SIPI/offline能力，且低
  1 MiB不属于buddy管理范围。
- 将来若取消后续SIPI能力并建立低内存实际回收路径，可以分别release两个record；不能由boot-env猜测，
  也不能通过释放两页range的一部分绕过ledger。

`AFTER_AP_STARTUP` 不属于 `boot_env_finalize()` 的 required reclaim completion，因为实际 AP startup 在
finalize 后。它属于 normal kernel bootstrap deferred ownership，由 CPU 模块和 PMEM 负责 exactly-once
  release，并纳入boot dump/资源泄漏Gate。

### Bootstrap Mapping 查询

Early page table 不能只根据单个 `max_addr` 构造 dense direct map。`max_addr` 只能决定需要多少
PUD/PMD 层级，不能证明中间每个物理页都可映射，也不能决定 cache type 和 execute 属性。

候选查询应提供当前 bootstrap address space 中实际 present 的映射 view：

```c
typedef struct boot_mapping_entry {
    uintptr_t physical_start;
    uint64_t page_count;
    uint32_t properties;
} boot_mapping_entry_t;

typedef int (*boot_mapping_for_each_fn_t)(
    boot_query_scope_t *scope,
    boot_mapping_entry_callback_t callback,
    void *callback_private);
```

Paging callback 自己从这些 entry 计算 `max_mapped_end`，并只为实际 present range 建立 sparse
direct map。候选 properties 至少需要表达 present、writable、cache-disable、write-through 和 executable
等 paging 所需事实，具体编码仍待确认。

稳定性只要求同一 analyze transaction generation 内顺序和内容一致，不要求 provider 每次都重新
live-walk 页表。Provider 可以直接遍历、建立 snapshot、只读索引或内部缓存。Early-paging transaction
进入 assignment/build 阶段后，analyze generation 结束，旧 mapping query context 立即失效；新 root
提交后不得继续使用旧 bootstrap mapping view。

第一版 EFI/x86 provider 可以通过当前 CR3 的低 identity window 构造该查询，保持现有
`early_pagetable.c` 的安全边界。未来 provider 可以使用不同方式提供等价的 bootstrap mapping
事实；统一的是查询语义，不是 provider 获取过程。

### 为什么不直接使用最终 Firmware Memory Map

Early page-table page 分配本身会调用 EFI `AllocatePages()`，从而改变 EFI memory map。最终用于
`ExitBootServices()` 的 map 必须在所有这类分配完成后重新取得。因此 pre-higher-half paging 不能把
一份提前获取的 EFI memory map 当作最终 handoff snapshot。

同时 EFI memory descriptor 说明 firmware 对物理范围的分类，不等价于当前 CPU address space 中
已经安全可达的 mapping。仅按 descriptor 最大地址建立 dense mapping 可能：

- 把未映射物理洞错误变成 present。
- 给 MMIO 或 reserved range 使用错误的 cache 属性。
- 丢失 firmware 当前 mapping 的 execute/cache 约束。
- 让 higher-half 跳转后访问当前本来可达的 firmware 对象失败。

所以 early paging 的首要输入应是 bootstrap mapping query；最终 firmware memory query 在
`SetVirtualAddressMap()` 完成后交给 PMEM 等普通模块。

### Allocation Seal 与 Final Map

Early paging 使用 `AllocatePages()` 改变 EFI memory map 是合法的，但它不能与 final memory handoff
共享同一稳定 snapshot。Firmware-active 阶段允许 allocation，并把每次结果登记到 boot-owned
resource ledger；所有必要分配完成后，启动路径必须显式调用 allocation seal：

```text
ALLOCATION_OPEN
    -> early paging/provider allocations
    -> boot_env_seal_allocations()
ALLOCATION_SEALED
    -> 禁止 AllocatePages/AllocatePool 和可能隐式分配的 Boot Services
    -> GetMemoryMap()
    -> ExitBootServices(map_key)
    -> EFI_INVALID_PARAMETER 时重新 GetMemoryMap() 并 retry
FIRMWARE_EXITED
    -> SetVirtualAddressMap()
    -> 开放 final memory-entry handoff
```

这里的 seal 冻结的是内核/provider 的 allocation 行为和 boot-owned ledger，不声称 firmware memory
map 本身具有 EFI 标准未提供的 freeze operation。Retry 可以替换 final raw map snapshot 和 map key，
但不能新增 allocation 或改变 ledger。最终 memory translation 必须使用成功退出 boot services 的
final snapshot，并以 ledger ownership 覆盖 raw descriptor 的可用性解释；不要求比较 early 和 final
两份 memory map 完全一致。

### Early Paging 与 Final Paging

当前迁移保留两段 paging 语义，并与 staged PMEM 形成明确闭环：

1. `paging_early_init()` 在 EFI entry 阶段建立进入 higher half 所需的 sparse bootstrap direct map。
2. PMEM bootstrap 只发布 bootstrap mapping 与 final RAM entry 的交集，建立 initial buddy。
3. 普通 paging 模块使用 initial buddy 扩展 final sparse direct map，覆盖其余合法 RAM entry，并完成
   PAT/cache policy、direct-map NX 收紧和 runtime mapping 验证。
4. PMEM 在 final direct map ready 后发布剩余 RAM。
5. SMP/TLB runtime 初始化仍在后续正常平台阶段完成。

第一版可以扩展当前 kernel root，而不要求完全替换 CR3；但必须证明 final sparse direct map 对每个
即将加入 buddy 的 RAM range 都实际 present。`g_direct_map_phys_limit` 只表达地址窗口上界，不证明
窗口内每个物理页存在 mapping。

## PMEM 目标边界

### Boot Env / EFI Provider 托管

现有 `pmem_init()` 中以下内容拟迁出 PMEM：

- `GetMemoryMap()` 和 bounded buffer growth。
- descriptor stride/version 和 map key。
- `ExitBootServices()` retry。
- EFI runtime `VirtualStart` 准备。
- `SetVirtualAddressMap()`。
- EFI descriptor type 到通用 kind/owner/attributes/reclaim policy 的翻译。
- boot-owned resource ledger 与 final descriptor map 的范围切分和 ownership 覆盖。
- memory-map backing 的 deferred reclaim manifest。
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

三遍扫描是当前 PMEM first-fit 算法的内部策略，不是 boot-env 公共协议。稳定 raw/snapshot entry
序列不等于 PMEM summary；provider 不计算 `max_managed_pfn`、metadata size 或 placement。对 EFI
descriptor 数组的三遍线性扫描应先以正确性为准，只有实际 benchmark 证明成为启动瓶颈时才考虑由
PMEM 自己缓存 entry 或改变算法。

### Staged PMEM 与 Addressability

当前生产代码存在一个必须在迁移中消除的隐含假设：

```text
physical range end <= g_direct_map_phys_limit
    被当作
physical range 在当前 direct map 中实际 present
```

`early_pagetable.c` 实际只复制 firmware root[0] 中 present 的 mapping，窗口内部允许物理洞；而当前
`pmem_do_arch_init()` 直接通过 `vmem_higher_half(entry->physical_start)` 写 `g_pages` 并把所有 usable
entry 加入 buddy。因此只检查窗口上界不足以证明 PMEM 初始化可安全访问该范围。

候选 staged 流程固定为：

```text
final memory entries ready
    -> PMEM analyze 所有合法 RAM，计算全局 PFN metadata 大小
    -> PMEM select metadata
         候选范围必须同时满足：
             final memory entry 可管理
             ownership 已转给 kernel
             bootstrap mapping 实际 present 且 writable
    -> PMEM 初始化 g_pages
    -> PMEM 只把 bootstrap-addressable RAM 发布到 initial buddy
    -> BOOT_ENV_HANDOFF_MEMORY_BOOTSTRAP_READY
    -> paging 使用 initial buddy 扩展 final sparse direct map
         通过 PMEM 正常只读接口遍历 withheld normalized RAM facts
         只映射可管理 RAM；runtime mapping 已在 seal 前单独准备
         跳过洞、MMIO 和非法/unknown range
    -> BOOT_ENV_HANDOFF_FINAL_DIRECT_MAP_READY
    -> PMEM 发布之前 withheld 的剩余 RAM
    -> 回收 AFTER_FINAL_DIRECT_MAP 的 boot-temporary range
    -> BOOT_ENV_HANDOFF_MEMORY_FULLY_PUBLISHED
```

必须保持以下不变量：

1. `g_pages` backing 整体在写入前可通过当前 bootstrap mapping 访问，不能把 metadata 放到只存在于
   final memory map、但当前 not-present 的高端 RAM。
2. Initial buddy 中每个 page 的 direct-map alias 已经 present、writable 且 cache policy 合法。
3. 尚未建立 final direct map 的 RAM 只能保留为 withheld memory，不能被 allocator 返回。
4. Final paging 构造页表所需 page 只能来自 initial buddy 或 seal 前已登记的 bootstrap storage。
5. Final direct map 覆盖范围来自 normalized entry 序列，不允许退化为 `[0, max_addr)` dense mapping。
6. PMEM full publication 只能发生在 paging 明确发布 final-direct-map-ready 后。
7. Deferred reclaim policy 至少区分 `AFTER_MEMORY_BOOTSTRAP`、`AFTER_FINAL_DIRECT_MAP` 和 `NEVER`。

Memory-import callback 在任何 buddy publication 前，把尚未 addressable 的 normalized RAM facts 写入
已经直接保留并验证的 PMEM-owned withheld-index backing；随后才发布 initial buddy。Callback 返回后，
final paging 通过 PMEM 正常只读 API 遍历这些 withheld ranges。这样不需要为 paging 再次开放同一个
boot-env memory handoff，也不要求 `boot_env` 认识 paging 模块。

PMEM-owned normal API 候选为：

```c
typedef struct pmem_withheld_range {
    uintptr_t physical_start;
    uint64_t page_count;
    boot_memory_cache_class_t cache_class;
    uint32_t attributes;
} pmem_withheld_range_t;

typedef int (*pmem_withheld_range_callback_t)(
    void *callback_private,
    const pmem_withheld_range_t *range);

int pmem_for_each_withheld_range(
    pmem_withheld_range_callback_t callback,
    void *callback_private);

typedef struct pmem_protected_firmware_range {
    uintptr_t physical_start;
    uint64_t page_count;
    boot_memory_cache_class_t cache_class;
    uint32_t attributes;
} pmem_protected_firmware_range_t;

typedef int (*pmem_protected_firmware_range_callback_t)(
    void *callback_private,
    const pmem_protected_firmware_range_t *range);

int pmem_for_each_protected_firmware_range(
    pmem_protected_firmware_range_callback_t callback,
    void *callback_private);
```

该 API 不依赖 boot-env/provider backing。Entry 只包含已经冻结并通过 PMEM arch filter 的 manageable
RAM facts，不包含 MMIO、runtime、unknown 或 ownership 未转移 range。遍历顺序在
`MEMORY_BOOTSTRAP_READY` 到 `FINAL_DIRECT_MAP_READY` 之间稳定；遍历期间不得修改或释放索引。
Paging callback 可以从 initial buddy 分配页表页，但不得触发 PMEM full publication。Withheld index
状态固定为：

```text
ITERABLE
    -> FINAL_DIRECT_MAP_READY 时关闭外部 iterator
INTERNAL_ONLY
    -> PMEM 使用同一 immutable index 发布 withheld RAM
RELEASED
    -> MEMORY_FULLY_PUBLISHED 后range已发布，静态index backing仍保留
```

Iterator是同步调用；进入`INTERNAL_ONLY`前必须确认没有进行中的遍历。外部iterator不可用返回
`-EPERM`，非法close/publication state返回`-EINVAL`。关闭外部iterator不清空index，PMEM full
publication仍可内部读取；当前固定数组不会动态释放。

Protected-firmware iterator 同样不依赖 provider backing，至少包含 ACPI Reclaim/NVS 和 runtime/platform
reserved ranges。它只用于 canonical paging建立永久 firmware mappings和资源保护，不进入 buddy；在
canonical transaction完成前稳定，之后由正常 resource registry 维持 ownership。

PMEM analyze 必须同时计算并证明 bootstrap-present RAM 足以容纳：

- 完整 `g_pages` metadata。
- Withheld-range 索引最坏容量。
- 至少一个满足 final paging 最坏页表请求上界的 non-empty initial buddy pool。

第一版 withheld 索引不从已经发布的 initial buddy 动态分配。PMEM analyze 先计算固定最大字节数，
metadata placement 时从 bootstrap-present writable RAM 同时保留 `g_pages`、withheld-index backing 和
initial-buddy remainder，并在任何 `buddy_add_region()` 前完成地址、容量、对齐和 ownership 验证。
索引 backing 从 initial buddy ranges 中扣除，在索引关闭前保持 PMEM reserved ownership，不进入 boot
ledger；full publication 后再通过普通 PMEM 路径释放。索引容量由 normalized entry + ledger split 的
固定上界推导，超限 `-ENOSPC`，不得截断。

如果 bootstrap-addressable RAM 无法同时容纳完整 `g_pages` metadata 和 initial buddy，第一版明确
返回 `-ENOSPC` 并 fail-stop。Temporary mapping window 或 pre-PMEM full direct-map build 可以作为后续
替代设计，但不在第一版同时实现，避免多个 bootstrap addressability 模型并存。

### PMEM 完成语义

Memory-import consumer callback 返回 `0` 只表示 page metadata 和 initial buddy 已由 PMEM 完整持有并
发布，即 `MEMORY_BOOTSTRAP_READY`。Final direct map 建立后，PMEM 通过第二个 publication/reclaim
transaction 发布 withheld RAM；该 transaction 返回 `0` 才表示 `MEMORY_FULLY_PUBLISHED`。
`boot_env` 不要求 PMEM 返回 metadata 地址、managed pages 或内部 summary；这些信息若需要 machine
evidence，应通过 PMEM 自己的正常查询接口取得。

## ACPI 目标边界

EFI provider负责发现RSDP，`boot_env`只通过scoped firmware-table callback交付经过验证的persistent view。
长期边界以`../roadmap/device-graph.md`为准：完整uACPI、AML namespace和runtime event迁入userspace
`firmware_service`；kernel不保留完整ACPI interpreter作为普通平台初始化依赖。

Kernel在启动用户态前只完成：

- RSDP和table graph的范围、signature、checksum及overlap验证；
- 将ACPI table复制/固定为immutable、cache-correct snapshots；
- 解析MADT、FADT、HPET、MCFG、DMAR等CPU、interrupt、timer、PCI requester和IOMMU启动所需typed facts；
- 保护ACPI NVS及尚未复制的firmware backing；
- 建立SCI route但保持runtime source处于可证明的masked/owned状态；
- 将table snapshots、provider identity/generation和受限SCI/OpRegion authority交给认证的firmware service。

Firmware table mapping与AML SystemMemory OpRegion必须是两类authority。Table使用immutable WB snapshot；
OpRegion只能通过physical-resource/MMIO ownership、cache policy和generation验证取得可撤销mapping。不得继续
使用“所有uACPI mapping改成UC且unmap为空”的共享路径。

第一迁移阶段允许kernel中现有uACPI继续完成namespace以维持启动，但它明确是待删除过渡实现：不得启用新的
GPE/Notify、EC/GPIO/serial-bus handler或OEM policy，也不得把raw namespace pointer扩散到新device graph。
`uacpi_kernel_map()`失败必须返回uACPI定义的failure sentinel；OSL mutex/event/deferred work在真实blocking、
interrupt drain和teardown实现前不构成runtime能力。

未来回收ACPI Reclaim前，必须证明userspace firmware service取得的完整table graph已复制并由immutable
memory object持有，包括FADT引用的DSDT/FACS和全部SSDT。ACPI NVS不按普通Reclaim策略释放。

## Historical x86/UEFI迁移记录

状态：`SUPERSEDED AS CURRENT IMPLEMENTATION OWNER`

本节至“KARCH-007启动环境同步候选”之前只保留重构时的阶段表、实现快照和迁移路线，用于解释设计来源；它不拥有当前接口、状态机、
文件布局、容量、完成度或TODO。当前机制见`doc/implementation/boot-environment.md`，偏差见`doc/status/current.md`。

| 阶段 | 可用 allocator/storage | 当前可访问物理范围 | 允许的 boot-env 操作 | Ledger | 已发布状态 |
| --- | --- | --- | --- | --- | --- |
| EFI entry capture | EFI Boot Services；kernel image static backing | Firmware 当前 identity mapping | validate EFI/Loaded Image；probe machine features；构造 raw begin input；`boot_env_begin()` 内登记 image并capture/decode command line | 登记 kernel image/command line/provider reserved range | provider ready |
| Early paging arena preparation | EFI allocation open；固定 ledger | Firmware 当前 identity mapping | 按 worst-case 上界一次性分配 page-exclusive arena/AP fixed pages | arena/assignment 立即登记 | storage ready |
| Early paging analyze | allocation 已停止用于本 transaction；固定 ledger | Firmware root[0] 中实际 present range | bootstrap mapping query，并验证 arena writable identity alias | 不再追加 paging allocation | 无 paging ready |
| Early paging assign/build | 只使用已验证 arena/fixed assignment | 旧 mapping；assignment alias 已由 snapshot 冻结 | page request/assignment/build；禁止 firmware call | 不变 | bootstrap address space ready |
| Higher-half firmware-active | EFI allocation open；新 sparse direct map | Early paging 导入的 present ranges | firmware-table capture、runtime-map page-table preparation | 可追加 | higher half entered |
| Boot-service allocation sealed | 禁止新的 EFI page/pool allocation | 同上 | final map buffer 必须已预分配；只允许 bounded final-map capture/exit retry | firmware-allocation ledger 冻结 | allocation sealed |
| Firmware exited | 无 Boot Services allocator | Sparse direct map + 已准备 runtime mappings | `SetVirtualAddressMap()` | 不新增 firmware allocation | firmware exited/runtime map committed |
| PMEM bootstrap import | 尚无通用 allocator；随后形成 initial buddy | 仅 bootstrap-present ranges | final memory query、bootstrap mapping membership query | 只读；形成 reclaim views | metadata + initial buddy ready |
| Final direct-map build | Initial buddy | 已映射 RAM + 新增 mapping 逐步可访问 | PMEM 正常只读 API 提供 withheld normalized RAM facts | 页表页由正常 PMEM allocation/`PG_PAGETABLE` accounting 持有，不写 boot ledger | final sparse direct map ready |
| PMEM full publication | Initial buddy/full buddy | 所有将发布 RAM 均已 direct-mapped | reclaim/publication epilogue transaction | 可回收记录标记 released | all managed RAM published |
| Boot-env finalize | required module prerequisites 已由 `kernel_main()` 建立 | Final kernel address space | 关闭 query，检查 profile/milestones/handoffs | frozen/audited | boot environment ready |

记录时实现与目标差距：

- EFI LoadOptions已经在`efi_boot_env_begin()`中按strict UCS-2验证并复制为persistent immutable UTF-8；
  `g_load_option`仅是进入正常内核后的兼容alias。
- Early paging已经不直接包含EFI ABI，而是通过`boot_env_with_page_allocator()`取得scoped allocator并登记
  每个page-table/AP fixed resource；但仍逐页调用provider allocator，尚未实现正文设想的snapshot前
  pre-reserved arena和analyze/build request batch。
- Final map buffer已经改为seal前固定分配的16 MiB页独占`AllocatePages()` backing；seal后
  `EFI_BUFFER_TOO_SMALL`返回`-E2BIG`，不会扩容。
- `pmem_init()`不再持有EFI map/exit逻辑，而是通过memory handoff触发provider private firmware
  departure，并消费normalized entries。
- Initial/full buddy staged publication和withheld index已经实现；当前x86 begin audit要求全部manageable
  RAM处于512 GiB bootstrap window，因此production withheld index为空。
- `paging_direct_map_finalize_nx()`当前只收紧已有mapping。真正为窗口外withheld RAM创建新canonical
  mapping仍未实现，这也是移除512 GiB prerequisite前的主要缺口。
- Firmware-table source/target的通用mapping-generation addressability API和完整protected firmware graph
  iterator仍未实现；当前RSDP在pre-higher-half阶段复制，ACPI Reclaim/NVS不进入buddy。

## Historical生命周期和状态机快照

记录时状态：

```c
typedef enum boot_env_state {
    BOOT_ENV_EMPTY,
    BOOT_ENV_BUILDING,
    BOOT_ENV_FINALIZED,
    BOOT_ENV_FAILED,
} boot_env_state_t;
```

记录时通用core定义provider-private milestone slots，x86 overlay为EFI lifecycle赋予可读alias：

```c
#define BOOT_ENV_MILESTONE_PROVIDER_READY          BIT(0)
#define BOOT_ENV_MILESTONE_ALLOCATION_SEALED       BIT(1)
#define BOOT_ENV_MILESTONE_PROVIDER_PRIVATE0       BIT(2)
#define BOOT_ENV_MILESTONE_PROVIDER_PRIVATE1       BIT(3)
#define BOOT_ENV_MILESTONE_PROVIDER_PRIVATE2       BIT(4)

/* include/arch/x86_64/boot/environment.h */
#define BOOT_ENV_MILESTONE_FINAL_MAP_CAPTURED \
    BOOT_ENV_MILESTONE_PROVIDER_PRIVATE0
#define BOOT_ENV_MILESTONE_FIRMWARE_EXITED \
    BOOT_ENV_MILESTONE_PROVIDER_PRIVATE1
#define BOOT_ENV_MILESTONE_RUNTIME_MAP_COMMITTED \
    BOOT_ENV_MILESTONE_PROVIDER_PRIVATE2

#define X86_UEFI_MANDATORY_PROVIDER_MILESTONES \
    (BOOT_ENV_MILESTONE_PROVIDER_READY | \
     BOOT_ENV_MILESTONE_ALLOCATION_SEALED | \
     BOOT_ENV_MILESTONE_FINAL_MAP_CAPTURED | \
     BOOT_ENV_MILESTONE_FIRMWARE_EXITED | \
     BOOT_ENV_MILESTONE_RUNTIME_MAP_COMMITTED)

#define X86_UEFI_MANDATORY_HANDOFFS \
    (BOOT_ENV_HANDOFF_BOOTSTRAP_ADDRESS_SPACE | \
     BOOT_ENV_HANDOFF_MEMORY_BOOTSTRAP_READY | \
     BOOT_ENV_HANDOFF_FINAL_DIRECT_MAP_READY | \
     BOOT_ENV_HANDOFF_MEMORY_FULLY_PUBLISHED | \
     BOOT_ENV_HANDOFF_FIRMWARE_TABLES_CONSUMED | \
     BOOT_ENV_HANDOFF_DEFERRED_RECLAIM_COMPLETE)
```

这些位只记录 provider lifecycle 和事实领域 handoff，不表示 PMEM、heap 或 ACPI 的内部状态。
`boot_env_begin()` 必须接收或选择一个构建期/架构期固定的 requirements profile：

Profile 由 architecture/provider policy 定义，begin 后不可减少。`kernel_main()` 负责按 profile 执行
handoff，但不能通过少调用、传空 mask 或运行时清位降低 finalize 条件。Provider capability 若从一
开始就无法满足 profile，`boot_env_begin()` 应尽早失败。

Handoff completion 应区分：

```c
typedef enum boot_handoff_result {
    BOOT_HANDOFF_SUCCESS,
    BOOT_HANDOFF_SKIPPED_BY_POLICY,
    BOOT_HANDOFF_ABSENT,
    BOOT_HANDOFF_UNSUPPORTED,
    BOOT_HANDOFF_FAILED,
} boot_handoff_result_t;
```

- Hard-required handoff 只有 `SUCCESS` 才满足 finalize。
- Optional handoff 可以按 profile 接受 `SUCCESS`、`SKIPPED_BY_POLICY` 或明确允许的 `ABSENT`。
- `SKIPPED_BY_POLICY` 必须在 begin 前由 early boot policy 决定，不能在 callback 失败后补记。
- `FAILED` 不能被降级为 skip。
- Begin 必须拒绝任意重叠分类 mask；hard、optional 和 skipped 两两互斥，
  `optional_absent_allowed` 必须是 `optional_handoffs` 的子集。
- `policy_skipped_handoffs` 必须是 architecture policy 允许跳过集合的子集，固定 hard bits 不能进入
  skipped；x86/UEFI memory/bootstrap/firmware lifecycle profile 不能使用空 hard mask。
- x86/UEFI `boot_env_begin()` 必须验证 mandatory milestone/handoff 常量全部包含在 required/hard mask
  中，且 mandatory handoff 与 `policy_skipped_handoffs` 无交集。
- 所有 profile mask 必须是已知 milestone/handoff universe 的子集，未知 bit 返回 `-EINVAL`。
- 第一版 early-policy schema 为空，因此 begin transaction只执行严格 capture/decode，不解释任何
  policy key；所有参数在正常阶段解析，且不得反向修改 profile/provider lifecycle。未来 schema 增加
  key 后，必须在 begin success publication 前按前述完整 token 规则解析。

记录时状态转换满足：

- `boot_env_begin()` single-shot。
- `BOOT_ENV_BUILDING` 中 allocation 初始为 open；
  `boot_env_seal_allocations()` single-shot且不可逆。
- allocation seal 后禁止新增 firmware/provider allocation 和对应 ledger entry。
- Seal 只冻结参与 final-map overlay 的 firmware/provider-origin boot ledger。PMEM ready 后从 buddy 分配
  的 final page-table page 使用正常 `page_t` ownership 和 `PG_PAGETABLE` 标记，不追加 boot ledger。
- Final map 只能在 allocation seal 后捕获；memory-entry handoff 只能在 successful firmware exit 和
  runtime-map commit 后开放。
- `ExitBootServices()` 成功后不能回到 `BUILDING` 的 firmware-active 子状态。
- 每个 required handoff transaction 的 single-shot/repeat policy 明确，并检查 prerequisite。
- callback 失败不设置对应 handoff ready。
- `boot_env_finalize()` 只允许执行一次。
- `BOOT_ENV_FINALIZED`后所有普通boot-env查询不可再调用；查询API统一明确拒绝。
- `BOOT_ENV_FINALIZED`后provider临时source不可再访问，但已声明persistent的数据backing必须
  继续满足其生命周期。
- `BOOT_ENV_FAILED` 是终态。

记录时`boot_env_seal_allocations()`由EFI provider在final memory capture前调用；provider必须在调用前
完成以下private prerequisites，core负责不可逆关闭后续registration/allocation transaction：

- Boot arguments 已 capture/decode，persistent backing 已登记。
- Required firmware-table root copy 已完成，其他 seal 前 persistent capture 已登记。
- Final-map page-exclusive buffer capacity 已固定。
- Runtime virtual mapping 所需所有 page-table storage 已取得并登记。
- Early paging arena/AP fixed assignment 已完整登记。
- Ledger audit 通过，没有 provider allocation 缺少 purpose/owner/reclaim policy。

任一 prerequisite 缺失时 seal 失败且不设置 `ALLOCATION_SEALED`。这些是 provider lifecycle private
completion，不是公共 query。

## Historical Finalize边界

迁移记录曾将finalize成功条件定义为：

- EFI boot services 已退出。
- EFI runtime virtual map 已成功提交。
- requirements profile 中的所有 required provider milestone 均已满足。
- provider 临时查询 backing 已不再被任何启动查询访问。
- 当前启动路径声明为 hard-required 的 scoped handoff transaction 均已成功；optional handoff 具有
  profile 允许的终态。
- `MEMORY_BOOTSTRAP_READY`、`FINAL_DIRECT_MAP_READY` 和 `MEMORY_FULLY_PUBLISHED` 按顺序完成。
- x86/UEFI `FIRMWARE_TABLES_CONSUMED`成功当前表示ACPI模块已导入persistent RSDP view；不表示
  `uacpi_initialize()`或完整lazy-map backing protection已经在callback内完成。
- 所有 required deferred reclaim range 已通过 PMEM 正常 API 发布，或 profile 明确允许其永久保留。
- 没有基础模块保留未声明为 persistent 的 provider 指针。
- required handoff 的成功契约保证对应 consumer 已完整发布自身状态，finalize 后不再查询
  boot-env；运行时只能使用模块已经保存的值、persistent 引用或模块自己的副本。`boot_env` 不通过
  检查 PMEM page metadata、buddy、heap、direct-map、RSDP 或 uACPI 私有对象反向证明这一点。

`boot_env_finalize()` 不承诺或检查 heap 私有 ready 状态。`kernel_main()` 必须在调用 ACPI consumer 前
通过正常模块顺序建立 SLUB/KMALLOC；ACPI consumer 成功契约可以依赖该前置条件。这样避免为 heap
增加 boot-env query或模块专属 completion，同时不再声称 finalize 自己证明 heap ready。

finalize 后再初始化：

- APIC、IOAPIC、CPU 和 interrupt runtime。
- PCI/platform bus。
- ACPI namespace 和 device discovery。
- drivers、scheduler、syscall 和 userspace。

这一边界仍需结合 HPET/APIC 当前对 uACPI table manager 的依赖继续检查。

## Historical文件布局

```text
include/boot/environment.h
src/boot/environment.c
include/arch/x86_64/boot/environment.h
include/arch/x86_64/boot/efi_environment.h
src/arch/x86_64/boot/efi/environment.c
src/arch/x86_64/boot/efi/entry.c
```

记录时职责：

- `include/boot/environment.h`：通用状态、facts、consumer callback、scoped capability、ledger和finalize API，
  末尾通过`#include_next`加载架构overlay。
- `src/boot/environment.c`：begin/finalize、状态机、全部scoped transaction和固定resource ledger。
- `include/arch/x86_64/boot/environment.h`：x86/UEFI profile、architecture prerequisites、private milestone和
  AP resource aliases。
- `src/arch/x86_64/boot/efi/environment.c`：EFI provider私有capture、allocator、firmware departure和
  normalized memory translation。
- `src/arch/x86_64/boot/efi/entry.c`：EFI ABI entry和启动编排；relocation位于独立的
  `src/arch/x86_64/boot/relocation.c`，machine probe位于`kernel/machine_conf.c`。

是否需要拆成多个 `environment_*.c` 应按第一批接口规模决定，避免第一版为了目录整齐增加无复用的
薄包装文件。

## Historical分阶段迁移

### 阶段 1：建立空壳和 ACPI table 交接

- 新增 `boot_env` 状态机和 EFI provider private object。
- 同时定义不可降低的 x86/UEFI requirements profile；不允许第一版使用默认空 required mask。
- 定义 `boot_env_begin_input_t`，在任何动态 allocation 前验证并登记 loaded-image extent；begin input
  只携带 bounded raw UCS-2 view，decode/copy 在 image ledger record建立后由 begin transaction完成。
- 把 RSDP configuration table 扫描移入 EFI provider。
- 增加 scoped firmware-table consumer callback；不增加 `boot_env_init_acpi()`。
- 第一版将 ACPI Reclaim/NVS backing 永久保护，ACPI callback 验证 uACPI lazy-map table范围；不尝试
  提前复制完整 ACPI graph。
- 删除 `acpi_save_rsdp()` 和 `uacpi_binding.c` 的第二份 RSDP 状态。
- `acpi.c` 和 `uacpi_binding.c` 删除 EFI include/全局依赖。
- 暂不移动 PMEM firmware departure 流程。

### 阶段 1.5：Early Paging 交接

- 把 `boot_env_begin()` 前移到 EFI entry 的 early authority 固化之后。
- 定义通用 bootstrap mapping 遍历查询。
- 把当前 CR3/root[0] 遍历封装为 EFI/x86 provider 查询 backing。
- 把逐页 `AllocatePages()` 从 `early_pagetable.c` 移入 provider 私有 arena preparation。
- 在 analyze snapshot 前按 worst-case 上界一次性取得 page-exclusive bootstrap arena 和 AP fixed
  assignment，并立即登记 boot-owned resource ledger。
- 公共 assignment 语义仍允许 future provider 使用 pre-reserved arena 或 prebuilt assignment；第一版
  EFI provider 固定实现 snapshot 前 dynamic arena preparation，不支持 snapshot 后动态 allocation。
- Paging analyze callback 计算 table-page request，`boot_env` 从当前 storage 能力兑现后由 paging
  build callback 构造页表。
- Analyze mapping query 使用 transaction generation；进入 assignment/build 后旧 query context 失效。
- 保持 sparse mapping、低 512 GiB window、PGD below 4 GiB 和 AP bootstrap reservation Gate。

### 阶段 2：迁移 Firmware Departure

- 把 GetMemoryMap、buffer growth、ExitBootServices 和 SetVirtualAddressMap 移入 EFI provider。
- 在 final GetMemoryMap 前增加不可逆 allocation seal；seal 后禁止任何新的 Boot Services allocation。
- provider 完成 raw map 验证、排序和稳定 memory 查询 backing 建立。
- Final memory translation 合并 boot-owned resource ledger，ledger ownership 覆盖 raw available 类型。
- `kernel_main()` 不再由 PMEM 驱动 firmware exit。
- 保持现有 runtime descriptor 顺序、map-key retry 和 direct-map Gate。

### 阶段 3：PMEM Callback 化

- 定义统一 memory 遍历查询和通用 entry view，不提供 memory summary。
- 保留 `pmem_init()` 作为由 `kernel_main()` 调用的模块公共入口。
- `pmem_init()` 建立 private context，并调用 `boot_env_with_memory_entries()` 完成交接。
- `boot_env_with_memory_entries()` 只调用传入的 PMEM consumer 函数指针，并临时传入 memory query
  ops/context；boot-env core 不引用 PMEM 类型或符号。
- 把 analyze、metadata select 和 bootstrap publish 迁入同一个 PMEM consumer callback；metadata 和
  initial buddy 只使用 bootstrap-present RAM。
- Initial buddy 建立后，PMEM 把 withheld normalized RAM facts 复制到模块自身状态，再返回 consumer。
- 进入 PMEM consumer 前完成 ledger filtered reclaim view 的构造、排序、去重和容量验证；consumer
  返回后只关闭 raw map query view并 infallible 发布预构造 view。
- `pmem_init()` 主动调用 `boot_env_with_reclaimable_ranges(AFTER_MEMORY_BOOTSTRAP, ...)`，回收当前已
  addressable 的 boot-temporary range；不由 finalize 保存 PMEM callback。
- `pmem_arch_filter_entry()` 只接收通用 entry。
- 从 generic/arch PMEM header 和 source 删除 EFI 类型。

### 阶段 4：Final Direct Map、Full PMEM、Heap 和 Finalize

- Paging 通过 PMEM 正常只读 API 遍历 withheld RAM，使用 initial buddy 建立 final sparse direct map。
- Paging 发布 `FINAL_DIRECT_MAP_READY` 后，PMEM 发布 withheld RAM，并执行
  `AFTER_FINAL_DIRECT_MAP` reclaim transaction。
- 使用 provider-neutral completion transaction 发布 canonical mapping 和 all-manageable-memory facts，
  不增加 paging/PMEM module-specific setter。
- PMEM 完成 full publication 后再初始化 SLUB/KMALLOC 和 guarded BSP stack。
- 保留 paging/heap 模块公共 `xxx_init()` 入口；只有确实消费启动事实的模块才调用对应事实领域的
  scoped handoff，已经只依赖正常模块 API 的 heap 不强制经过 `boot_env`。
- 由事实领域 transaction 检查 capability 和 prerequisite，不在 `boot_env` 中编码模块初始化图。
- 实现完整 `boot_env_finalize()` 不变量检查。
- finalize 开始后关闭所有 boot-env 查询。模块是否已完成数据导入由 required handoff transaction
  的成功契约保证，不通过读取模块私有状态反向推断。
- finalize 检查固定 requirements profile 和 required deferred reclaim completion，不能以空 required
  集合成功。
- 将 `kernel_main()` 拆成 bootstrap 和 ready 后正常初始化两段。

### 阶段 5：边界 Gate

- 静态禁止 `acpi/`、`mm/`、normal `kernel/` 引用 `<efi/efi.h>`、`g_efi_system_table` 和
  `g_efi_image_handle`。
- 把 EFI 全局 declaration 收紧到 boot provider 私有 header。
- 更新`doc/gates/boot-firmware.md`和boot dump。
- 保持双编译器 build、host ACPI/PMEM test、production QEMU smoke 和 SMP integration Gate。

## 必须保持的现有行为

迁移期间不得回退：

1. EFI system/boot/runtime table 和 loaded-image ABI 校验。
2. bounded memory-map growth 和 `EFI_INVALID_PARAMETER` map-key retry。
3. 最后一次 `GetMemoryMap()` 到 `ExitBootServices()` 之间不再分配。
4. `SetVirtualAddressMap()` 使用 firmware 返回的原始 descriptor 顺序。
5. 非 runtime descriptor 的 `VirtualStart` 为零；只有 runtime range 获得 higher-half 地址。
6. Runtime range 必须在 seal 前准备可访问 mapping；usable RAM 在加入 buddy 前必须实际存在 direct-map
   mapping，不能只检查 `g_direct_map_phys_limit` 上界。
7. RSDP signature、revision、declared length 和两级 checksum 验证。
8. memory descriptor 地址、页数、结束地址、物理地址宽度和重叠验证。
9. direct-map alias、RAM、firmware、kernel 和 MMIO 的 physical resource protection。
10. PMEM metadata range 不进入 buddy。
11. `g_pages` placement 继续使用 PMEM 内部 arch filter。
12. provider/query/consumer callback 的失败不得发布 handoff/component ready。
13. Early page table 继续只导入 bootstrap address space 中实际 present 的 mapping，不能退化为按
    `max_addr` 建立 dense direct map。
14. Early page-table allocation 不再由 paging 直接调用 EFI service，但 allocation constraint 和
    最终 page-table image 仍由 paging 模块决定。
15. 所有 firmware-active bootstrap allocation 在产生时进入 boot-owned resource ledger；final memory
    translation 不能把这些范围发布为 available。
16. Final `GetMemoryMap()` 前必须完成 allocation seal；seal 后任何新的显式或隐式 firmware
    allocation 都是 Gate failure。
17. Memory-map backing 等 boot-temporary range 在 query view 关闭前不得回收，在 PMEM ready 后也
    不得无故永久泄漏。
18. Unknown 或无法证明 ownership 的 memory entry 保守保持不可管理，不允许 generic PMEM 通过
    provider-private downcast 猜测。
19. Requirements profile 在 begin 后不可降低，finalize 不能在缺少 required milestone/handoff 时
    成功。
20. `g_pages` 和 initial buddy 只来自 bootstrap-present writable RAM；withheld RAM 在
    `FINAL_DIRECT_MAP_READY` 前不得进入 buddy。
21. Final sparse direct map 只覆盖 normalized manageable RAM facts，不映射物理洞、MMIO 或 unknown
    range。
22. `boot_env_finalize()` 不保存或执行 PMEM callback；所有 reclaim transaction 在 `pmem_init()` 的
    显式控制流内完成并传播失败。
23. Final map、persistent table copy 和其他独立 reclaim backing 必须页独占；EFI pool object 必须在
    seal 前复制并释放，不能按包含页加入 ledger。
24. Validated loaded-image extent 在 `boot_env_begin()` 时作为 `KERNEL_IMAGE/NEVER_RECLAIM` 初始 ledger
    record，不能以全部 EFI LoaderData 代替。
25. Reclaim transaction single-shot；第一次 buddy publication 后不得返回可恢复错误或重试。
26. Memory-import transaction 使用冻结的 post-CR3 mapping generation，`for_each()` 与
    `mapping_contains()` 必须属于同一 scope token。
27. Post-CR3 mapping snapshot 在 PAT 固定和 runtime mapping preparation 后生成，使用固定容量 immutable
    backing；final direct-map mutation 只能在 memory consumer 返回后开始。
28. Early assignment ABI 必须携带 transaction-scoped writable CPU alias；新 root 保留 assignment 的
    direct-map alias。
29. Withheld index backing 在任何 buddy publication 前从 bootstrap-present RAM 直接保留并验证，不从
    已发布的 initial buddy 动态分配。
30. `mapping_contains()` 比较 post-PAT 有效 cache class；cache 不匹配或未知的 range 不进入 initial
    buddy。
31. Command line raw UCS-2 view进入 begin transaction；begin先登记 image，再完成严格 capture/decode，
    发布 kernel-lifetime immutable `bytes + byte_length + NUL` view；原 EFI source 不得跨越 begin。
32. 第一版 x86/UEFI hard-require ACPI firmware-table handoff，且 ACPI Reclaim/NVS backing 在所有
    finalize 后 lazy-map consumer 存续期间不可进入 buddy。
33. AP fixed pages 在 `AFTER_AP_STARTUP` 前不得回收；AP parameter/trampoline protocol由 CPU 模块拥有，
    不进入 boot-env query。
34. Final direct-map ready 和 all-manageable-memory-published 通过 provider-neutral、带 prerequisite 的
    single-shot completion transaction发布，不能无条件置 bit。

## 验证计划

每个迁移阶段至少运行：

```sh
make -j4
make -j4 CC=clang CXX=clang++
make run-unittest
make CC=clang CXX=clang++ run-unittest
./scaffold check repository
./scaffold debug production-efi-ready-smoke
./scaffold debug qemu-integration --iterations 1
```

PMEM firmware departure 迁移阶段还需要重点验证：

- map buffer growth 和 map-key retry fault path。
- `SetVirtualAddressMap()` descriptor 顺序未改变。
- memory 查询重复遍历得到相同 entry 序列。
- boot-owned ledger 覆盖 EFI `LoaderData` 等 raw type，early page-table、map buffer 和 firmware-table
  copy 不进入 buddy。
- allocation seal 后注入任何 provider allocation 均明确失败；`ExitBootServices()` map-key retry 不
  改变 ledger。
- Pool-backed final map/persistent copy 不能进入页粒度 reclaim；页独占 backing 才能登记和释放。
- Loaded-image ledger page record 精确覆盖 page-rounded EFI LoadedImage extent，并完整包含 linker byte
  extent；只有该 extent 外的 EFI LoaderData 才可按自身 purpose 独立回收或保留。
- callback 失败时 PMEM、buddy 和 handoff bits 未半发布。
- raw memory-map buffer 在 consumer 返回后不再被查询接口访问，并只在该时点之后进入 deferred
  reclaim manifest。
- deferred reclaim range 恰好发布一次，不与已有 buddy range 重叠；required reclaim 未完成时
  finalize 明确失败。
- Reclaim consumer 在 publication 前注入验证失败时不修改 buddy；第一次 publication 后的故障注入
  必须 fail-stop 且不得重试 transaction。
- 空 required profile、缺失 required handoff 和运行时降低 requirements 的路径均明确拒绝。
- unknown kind、ownership 未证明和非法 reclaim-policy 组合不进入 buddy。
- `g_direct_map_phys_limit` 内故意制造的 not-present hole 不进入 initial buddy；metadata placement 不得
  选择该 hole。
- Post-CR3 mapping snapshot 与 final memory snapshot 在同一 scope 内冻结；任一 generation 变化使
  transaction 在进入 consumer 前失败。
- Firmware table copy 对 source readable 和 destination writable mapping 分别做完整范围 fault test。
- Command line 测试覆盖 NULL/奇数 size、任意 surrogate code unit、surrogate pair拒绝、raw/decoded
  上限、embedded NUL、末尾 NUL、
  duplicate/unknown early-policy key和 finalize 后内容稳定。
- ACPI 测试覆盖 uACPI table manager lazy physical map 在 finalize 后仍能读取 HPET/MADT/FADT/DSDT，
  且这些 backing 从未进入 buddy。
- AP storage 测试证明 final-direct-map reclaim 不释放 fixed pages，最后一个 AP ready 后才 exactly-once
  release eligible range。
- Completion transaction 测试覆盖提前、重复、缺 prerequisite 和成功 commit，不读取模块私有状态。
- Early assignment 的 physical range、writable alias 和新-root direct-map alias 三者一致；缺少任一项
  明确拒绝。
- Withheld index 在 first buddy publication 前已完成 backing reservation，故障注入不能在 publication
  后触发索引 allocation failure。
- PAT 固定后 snapshot 报告的有效 cache class 与 normalized entry 不一致时，range 保持 withheld/
  unavailable，不进入 buddy。
- Final direct map ready 前 withheld high RAM 不可分配，ready 后恰好发布一次并可由 buddy 分配。
- `AFTER_MEMORY_BOOTSTRAP` 与 `AFTER_FINAL_DIRECT_MAP` reclaim 分别只在对应 addressability milestone
  后发生。
- finalize 后所有 boot-env query 明确拒绝，模块正常 API 仍可使用已导入状态。
- boot 完成后的 page 计数与迁移前一致。

## 待独立定向审查

本节与正文设计结论分开。它不引入新的架构约束，只定义下一次外部审查应使用的冻结输入、问题和
通过标准。完成候选 API 对应的更精确伪代码或第一批实现 diff 前，不再进行开放式“继续寻找若干
问题”的泛化审查。

### 审查输入

独立审查应只基于以下材料：

1. 本文“第一版候选公共接口”中的实际 C 类型和函数签名。
2. 本文“x86/UEFI 精确阶段表”和 staged PMEM/direct-map 时序。
3. 当前实现中的以下生产路径：
   `efi_entry.c::kernel_entry()`、`higher_half_trampoline()`、
   `early_pagetable.c::pagetable_prepare()`、`main.c::kernel_main()`、
   `pmem.c::pmem_init()`、arch `pmem_do_arch_init()`、
   `paging.c::paging_direct_map_finalize_nx()`。
4. 第一版固定容量 ledger、sealed final-map buffer 和 requirements profile 的具体容量/常量。
5. 对应实现 diff 或逐函数伪代码；没有这些材料时审查结论只能记录为假设，不能推动新增抽象。

### 定向问题

独立审查只回答：

1. 是否存在任何物理范围在 CPU 第一次读取、写入或作为页表访问之前尚未 present-mapped？
2. 是否存在任何 range 同时被 ledger 标记为 kernel/provider-owned，又被 PMEM 加入 buddy？
3. `boot_env_seal_allocations()`返回后，是否仍有任何显式或隐式路径调用
   `AllocatePages()`、`AllocatePool()`、`FreePool()` 或其他会改变 map key 的服务？
4. Runtime virtual mapping 所需的每一个 page-table page 是否都在 seal 前取得并进入 ledger？
5. 每个 query ops/context 在哪一条调用边界后失效，是否存在保存后使用或跨 generation 使用？
6. 每个 temporary backing 在何时关闭逻辑 view、何时进入 reclaim view、由哪个 PMEM transaction
   回收，以及失败时哪个 completion bit 保持 unset？
7. PMEM metadata placement 是否严格位于 normalized manageable RAM 与 bootstrap-present writable
   mapping 的交集？
8. Initial buddy 是否可能返回尚未 direct-mapped、MMIO、unknown、firmware-owned 或 withheld page？
9. Final sparse direct-map build 是否只映射 normalized entries，且明确跳过物理洞和非法 cache
   attribute 组合？
10. 任一 callback 在不可逆 firmware exit、buddy publication 或 ledger release 前后失败时，哪些状态
    已发布，启动是否一致地 fail-stop，是否可能误报 handoff completion？
11. Hard-required、optional、absent 和 policy-skipped handoff 的每条 finalize 路径是否与 profile
    一致，是否存在失败后降级或空 profile 绕过？
12. Ledger、request batch、map buffer 和 reclaim view 的固定容量是否具有生产上界证据；溢出路径
    是否明确失败而不截断事实？

### 通过标准

审查通过需要同时满足：

- 对每个被访问、映射、发布或回收的 physical range 给出唯一 ownership 和 addressability 证明。
- 对 seal 后路径做静态调用链检查，证明没有 Boot Services allocation/free。
- 对 ledger overlay、entry splitting、initial/full buddy publication 和 reclaim exactly-once 提供 host
  tests，覆盖边界相等、部分重叠、包含、多段切分、容量耗尽和 callback failure。
- 对 optional/policy skip 提供状态机测试，证明 `FAILED` 不能转成 `SKIPPED_BY_POLICY`。
- 对 query generation 提供过期 context、嵌套 transaction 和 build 后旧 mapping query 的拒绝测试。
- 对 x86/UEFI production path 至少提供 QEMU smoke，证明 final direct map 建立前不会访问 withheld
  high RAM，建立后能够安全发布并分配该范围。
- 所有审查 finding 必须引用具体 API、状态转换、函数或代码行；不接受仅以“可能过度设计”或
  “某些固件也许会”作为阻断结论。

### 暂不采用的替代方案

独立审查除非给出当前方案无法闭合的具体反例，否则不重新引入：

- `get_provider_private_data(entry_id)` 或 generic PMEM 的 EFI downcast。
- 由 `boot_env_finalize()` 保存并调用 PMEM 私有 callback/context。
- 包含 metadata placement、buddy policy 或 PFN 回收计划的 `boot_pmem_plan_t`。
- 按 `[0, max_addr)` 构造 dense direct map。
- 同时实现 staged PMEM、temporary mapping window 和 pre-PMEM full direct-map build 三套模型。

若第一版 staged PMEM 因 bootstrap-addressable RAM 无法容纳 `g_pages` 而在真实目标机器上失败，再以
测量证据单独评审 temporary mapping window 或 seal 前预留更大 bootstrap storage，不提前并行设计。

## Historical实施决策与剩余路线

记录时已经作出的实现决策：

- 公共函数统一使用`boot_env_*`。
- EFI provider在`efi_boot_env_begin()`栈上构造private context，`boot_env_begin()`按值复制到固定128字节
  provider storage；不保存旧栈地址。
- EFI final memory map保持firmware descriptor stride，runtime commit后排序并转换为normalized entry。
- Memory kind/owner/attributes、固定resource ledger、4096条容量、stable resource ID和release/promote stage
  已落地并由host tests覆盖。
- `g_efi_system_table`、`g_efi_image_handle`和Loaded Image全局状态已删除。
- Query scope使用64位generation和active flag；nested、重复消费和callback返回后的stale scope均拒绝。
- Final-map backing固定为16 MiB页独占buffer；seal后`EFI_BUFFER_TOO_SMALL`直接失败，不扩容。
- AP trampoline和parameter page是独立record；当前CPU/SIPI policy在AP启动完成后把两者提升为
  `NEVER_RECLAIM`，不伪装为已归还buddy。

### 记录时交接机制的扩展约束

当前机制适合少量、启动关键且需要明确生命周期的事实领域，但不能把每一种未来artifact都机械复制成新的
全局流程状态。后续扩展应保留以下判断：

- Handoff bit当前同时表达事实已消费、模块内部里程碑和全局启动完成条件。只有真正影响requirements或
  `boot_env_finalize()`的事项才应新增bit；普通optional artifact不应仅为“曾被查询”扩大全局位图。
- 新增一个scoped fact-domain目前需要独立scope、active/consumed bookkeeping、query ops、consumer入口和测试。
  对memory、firmware table等关键领域，这种显式性有价值；若多个optional artifact重复出现同一机械结构，
  再提取内部transaction helper，不提前引入动态registry或通用service locator。
- Requirements已经预留optional、absent和policy-skipped分类，但当前x86/UEFI profile全部hard-required，core
  尚未发布统一的`SUCCESS/ABSENT/SKIPPED_BY_POLICY/FAILED`结果API。首个真实optional consumer落地前必须先
  明确这些终态，失败后不得降级成absent或policy skip。
- `boot_env_command_line()`是受`BUILDING`阶段限制的直接getter例外。未来initrd、framebuffer、SMBIOS等
  artifact不应照此增加一组长期全局getter；需要临时authority或provider backing的数据继续优先使用scoped
  handoff。
- Query scope当前只有generation和active flag，domain identity仍由对应全局transaction flag间接约束。当前
  同步、禁止嵌套模型下足够；扩展到更多query domain或允许更复杂组合前，应加入domain/transaction identity，
  防止一种scope被错误传给另一种query ops。
- Page allocator brokerage没有scope token强制撤销，allocator ops/private参数不可保存主要依靠调用契约和
  seal后的provider拒绝。当前early paging调用链可接受；若出现第二个allocator consumer或跨callback保存需求，
  必须先补齐可验证的capability失效机制，而不是扩大现有例外。
- Firmware-table和memory handoff当前都是single-shot。是否允许同一fact domain被多个独立consumer消费，应由
  真实需求决定；不能通过保存第一次consumer的临时query context实现旁路共享。
- Query view失效、物理backing保护和页面最终回收是三个不同生命周期。新增artifact必须分别说明，不得仅以
  callback返回、`boot_env_finalize()`或某个driver上线推导另外两个生命周期已经结束。

上述内容只解释当时的扩展判断，不声明当前production blocker或完成度；现行限制见`doc/status/current.md`及
`doc/implementation/boot-environment.md`。

仍需后续设计或实现：

1. 扩展x86 page-table builder以支持512 GiB bootstrap window之外的manageable RAM，并使
   withheld index在production path中真正承担高端RAM二阶段发布。
2. 如果改用analyze/build request batch和pre-reserved paging arena，需给出固定最大assignment数及
   writable alias证明；当前实现仍通过scoped provider allocator逐页分配。
3. 为完整ACPI lazy table graph建立provider-neutral protected-firmware-range iterator和越界host fake；
   当前基线永久排除ACPI Reclaim/NVS进入buddy，但未实现正文设想的完整graph registry。
4. 是否实现optional/absent/policy-skipped handoff的显式结果API；当前x86/UEFI profile全部使用hard-required
   handoff，core只冻结并检查现有mask。
5. 是否允许同一fact-domain capability被多个具名consumer独立消费；当前firmware-table和memory handoff
   都是single-shot。

## 文档使用规则

- 标为`SUPERSEDED AS CURRENT IMPLEMENTATION OWNER`的章节只用于迁移追溯，不得解释当前代码、API、容量或进度。
- 标有“候选”“草图”“目标”或列入“仍需后续设计或实现”的内容不是公共API或production Gate；只有显式状态及对应权威owner可以提升它。
- 当前接口、实现、偏差和发布证据分别由公共header、`doc/implementation/boot-environment.md`、`doc/status/current.md`和
  `doc/gates/boot-firmware.md`拥有。

## KARCH-007启动环境同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- Boot environment只规范化有类型范围、所有者、可寻址性、缓存类别、固件生命周期、资源账本和不可逆交接；它不是根策略、构件
  目录、服务定位器或丰富配置语言。Production内核早期策略默认保持空白。
- 外部来源认证一个不可变根策略描述元组。内核一次性构造器在同一线性化点选出唯一元组和启动实例；来源冲突或无法规范化时，
  不发布根策略域。
- 首验证器使用已认证外层绑定的固定预链接ABI或完整启动描述，不能从待验证包读取入口、重定位或布局。外置bundle仅交接为有界、
  只读、不可执行、封印候选。
- `boot_env_finalize()`后固件退出、最终内存图、所有权和查询关闭不可回退。固件退出后的引导失败只能安全停止、等待预认证外部恢复
  或进入系统终态，不能返回固件或降低验证要求。
- 普通命令行只允许非秘密、非安全白名单选择项；不得完整打印原始值，安全相关模式必须由认证根描述绑定。

## KARCH-008固件提供者交接同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- Boot environment只交付不可变固件表快照、启动关键有类型事实、范围所有权和固件生命周期；它不是运行ACPI/DT提供者、设备图或
  driver owner。
- 运行`firmware_service`以新provider source/incarnation解释完整namespace、方法、Notify/GPE和动态关系。Native pointer/handle
  只存在于provider私有attachment，不能由启动期裸指针重建权限。
- 已复制并由内核接纳的immutable facts可以在provider死亡后保留；依赖在线方法的操作立即陈旧。Provider进程替换本身不等于
  物理remove，只有存在/资源/安全事实变化或在线依赖是claim前提时才撤销受影响声明。
