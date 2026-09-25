# Zero 当前未完成工作

本文只记录当前可执行工作、阻塞和进入/停止条件。已完成流水由Git追溯；长期设计、阶段细节和Gate契约分别由`doc/roadmap/`、
`doc/implementation/`和`doc/gates/`维护。当前架构偏差由`current.md`编号登记，本文件只跟踪关闭动作。

## 当前顺序

1. Foundation、Device、VT-d与Storage的整体先后仍是候选调度，不建立现行required Gate；各任务只由自身专题契约、真实依赖和确认后的Gate建立blocker authority。
2. VT-d Stage 1B闭合前继续禁止DMA/AHCI authority；其退出后才按`doc/roadmap/storage-runtime-mainline.md`进入DMA/AHCI和Storage后续阶段。

任何架构职责、公共ABI、状态机、ownership或高风险失败语义变化，仍须先形成`PROPOSED`候选并完成适用确认和独立复审。

## Release Milestone Snapshot

- Release live worktree起止检查存在ABA窗口；可信milestone receipt所需immutable source snapshot必须由Release候选闭合，不塞入Prepare取得事务。
- 当前confirmed phase workflow要求下一阶段前已有完整receipt；Release若需要bounded recovery package，必须由Release owner独立提案，不能用clean checkpoint替代receipt。

## Foundation Cleanup

### 生命周期与资源

- 关闭`DEV-003`：冻结并实现process lifetime scope。普通child默认随parent进入异步subtree termination；只有原子转移到明确
  supervisor/service scope后才能存活。必须覆盖cascade预算、wait/reconcile、cleanup debt和owner死亡。
- 修正memory backing ownership accounting，避免共享mapping重复计费；为超过512 KiB的memory object选择chunked backing或分层metadata，
  不通过放宽固定数组绕过有界性。
- 冻结reaper/account预算、IRQ certified reclaim及manager/driver revoke基础Gate。无法证明reclaim时继续永久quarantine，不能猜测复用vector。
- 冻结Storage userspace session模型：block、partition、filesystem和VFS session默认由service session、capability及generation承担，
  不预先增加kernel kobject。

### 契约与观测

- 将receipt、runtime manifest、integration oracle和terminal dump的基础`key=value`词法收敛为统一契约；schema负责类型解释，parser不猜测
  空值、数组或数值进制。
- 关闭`DEV-005`：冻结attenuated kernel-log-read实验ABI及sequence/gap、cursor、blocking、buffer、record framing和reader/service lifecycle；实现
  userspace observability service后删除`SYSCALL_DEBUG_WRITE`及全部授权、dispatcher和integration调用方，不保留wrapper或numeric alias。
- 删除旧`ring.v1` shadow的条件必须由新kernel-log-read和terminal evidence覆盖证明，不能仅因新路径存在就移除。
- 全局微内核边界审计中的相关BLOCKER必须在对应ABI扩展或promotion前关闭；详见`doc/roadmap/microkernel-boundary-audit.md`。
- 迁移low-core到实验命名空间：**系统调用编号部分已完成**。`include/zero/abi.h`不再拥有任何系统调用编号：低端段的15个
  已实现编号按职责迁入`include/zero/experimental/`的五个区域头文件（`capability.h` 0x07、`memory_object.h` 0x08、
  `execution.h` 0x09、`clock.h` 0x0a、`debug.h` 0x0b），宏名保持`SYSCALL_<职责>_<操作>`而不引入聚合前缀，低端编号
  不再分配、不再有占位或墓碑规则（`doc/abi/lifecycle.md`第3.1节、§9与`doc/roadmap/entry-abi.md`已同步）。
  nasm侧的编号副本改为由`tools/dev/gen_nasm_syscall_inc.py`从这些头文件生成
  `output/generated/zero_syscall_numbers.inc`；派生产物进output树，二十余个`.nasm`里的手工`%define`副本和
  `mov rax, 3`裸数值已删除，改用共享宏名。
  仍未做：`CAP_RIGHT_*`、`ZERO_ABI_OBJECT_*`、`MEMORY_PROT_*`、`MEMORY_SEAL_*`的路径归位
  （实测引用面：`ZERO_ABI_OBJECT_*` 3个文件 → `MEMORY_PROT_*` 19个 → `CAP_RIGHT_*` 39个；这些是位掩码与连续枚举，
  没有低端占位语义，属文件归位问题）。以`doc/roadmap/defaults.md`第102行"稳定分叉获得独立编号分配"为前提：
  实验编号不需要为将来稳定留余地。
  本轮验证：`make`、`make run-unittest` 51/51 组、`scaffold debug-matrix host-unittest` 4/4、`scaffold debug qemu-integration`、
  `production-efi-ready-smoke`、`production-vtd-deny-all-smoke` 全部通过。迁移过程中踩到一个汇编侧陷阱并已修复：
  把 `cmp rax, -32`（`EPIPE`）机械拆成两个语义码时，正确写法是 `cmp`/`je` 成对；写成两个连续 `cmp` 再跟两个 `je`
  会覆盖标志位，使第一个 `je` 成为死代码，被拆出的第一个码静默失去容忍，production smoke 因此以
  `production init fail 68` 失败（判据与正确写法见 `tools/dev/gen_nasm_syscall_inc.py` 的"汇编侧注意"）。
  **许可证归属（已确认）**：维护者确认这五个区域头属 uapi（用户态入口`include/zero/runtime.h`引用的编号owner），
  列入 MIT 公共契约头。驱动它的是硬约束：`construction.h`（MIT）include 了`memory_object.h`，
  而 MIT 公共头不得 include 非 MIT 的项目头。四处已同步：`LICENSE`枚举、
  `compliance/license-inventory.toml`的`zero-mit-public`规则paths、`tools/scaffold/checkers.py`的
  `MIT_PUBLIC_HEADER_PATHS`、守卫测试`test_checkers.py::test_mit_domain_is_the_confirmed_exact_allowlist`。
  这些头文件进入git索引时还需更新`license-inventory.toml`的计数与摘要（摘要算法：排序后逐条
  `sha256(path + "\0")`）：`zero-mit-public`用 13 /
  `5a2c3e607ec0e678309c9658a7fbe37e897e77389a94a1cf3b1a453a43afd470`；顶层总路径数与摘要用 610 /
  `956c69930a62c96ff4bfe2271e6cf96efa68b559fb2d6082c531053209bdbe3a`。未入索引前保持现值，
  否则`check-license-inventory`会红（该检查读git索引里的inventory再与工作树对比）。
- errno迁移：`doc/abi/lifecycle.md`第10节的语义审计与迁移方案（10.8，`PROPOSED`，已过一轮独立复审，
  findings处置见10.8.8）已就位，数值分配原则（10.7）已由维护者确认：errno数值不对任何外部ABI避让，
  按Zero自己的语义分区组织，数值与用点都不在文档里重复记录。复审推翻了原方案的三处论断——
  `EPIPE`并非单一语义（对象/入口不可用、对端死亡、内部哨兵三类）、`ESRCH`在userspace有多个消费者、
  统计口径漏掉`-SYSCALL_E*`拼写。**两批均已实施并验证**：第一批分配并迁移`EABIEPOCH`/`EBADKIND`/`EDEPTH`，
  第二批把`EPIPE`拆成`EOBJCLOSED`（目标对象/入口已关闭）与`EPEERDEAD`（对端或持有者已死亡）；
  `EPIPE`/`EPROTOTYPE`/`EPROTONOSUPPORT`/`ESRCH`连同别名一起从`abi.h`/`errno.h`删除（现为33个码），
  其数值记为可复用；`syscall.c`的内部不可达状态改为`panic()`（不用`assert()`，它在非DEBUG构建被展开为空）。
  实施要点：**产生点**按语义择一，**判别点**（读该值做分类的地方，如`sched.c`的panic条件、
  `endpoint_capability.c`的wait-result映射、userspace的terminal错误集合）同时接受两个码以保持行为等价。
  验证：`make`、host-unittest（gcc/clang × debug/release 4/4，51个测试组）、`make all QEMU_INTEGRATION_TEST=1`
  均通过；`check repository`除`check-license-inventory`外全过，后者因工作树有未提交改动而拒绝快照校验
  （`post-cutover index has unstaged changes`），与改动内容无关。
  已补`EBADKIND`/`EDEPTH`两处定向测试（都做过反向验证，排除了"跑绿只因没测到"）；
  `ELOOP`需要PCI拓扑fixture，见10.8.7。
  `EINVAL`的用点形态反映的内核内部错误域与ABI错误域共用`int`命名空间的问题另行立项，不属本次迁移。
- 关闭`DEV-007`前不得扩大embedded bootstrap closure。先冻结首验证器fixed launch、sealed candidate、verified launch authorization和后继
  loader/manager handoff contract；按KARCH-012，production/test统一Root Bundle envelope/transport，`init`、manager、driver、provider和
  test dispatcher全部作为首验证器后userspace member迁移，embedded closure不得成为fallback。

### 未接线实现清理

- 生产代码中存在一批"已实现、有公共头声明、但生产代码从不调用"的函数。它们必须逐个分类处置，不能一律当死代码删除，
  也不能继续无登记地存在。分类规则：
  - 真死代码（无变体取代、无既定计划、连测试也不调用）：删除函数体与头声明。
  - 被变体取代的legacy：给出一条真实消费路径，或按"不为被替换的实验API保留旧名称"删除。两者必须选一个。
  - 计划中未接线：保留，但必须有对应登记说明它等哪个前置。
- 已确认的legacy取代关系：`registry_enroll`、`registry_publish_prepare`、`registry_connect_prepare`分别有
  `registry_enroll_with_contract`、`registry_publish_prepare_properties`、`registry_connect_prepare_properties`变体，
  且生产调用的是变体。`registry.c`的`legacy_contract`分支说明无契约路径仍被支持，因此这三个的处置取决于
  "是否保留无契约provider"这个决定，不能单独删除。
- 已确认的计划中未接线：`zero_experimental_registry_wire_v1_parse_watch_descriptor`与
  `zero_experimental_registry_wire_v1_parse_rescan_descriptor`，对应`current.md`已登记的
  "production ready smoke尚未实际发送`WATCH_CREATE`/`RESCAN`"。
- **已退役（74fe586）**：`src/kernel/wait/wait.c`的`wait_registration_*`系列整条路径**已删除**，处置是退役而非接线。
  判定依据是**语义位置被`wait_operation`覆盖**（详见本节后文的`已处置（74fe586）`一条）。
  这里保留的教训是：本条目上一版给出的理由是**错的** —— 上一版写"生产路径经同文件`wait_token_propagate`等调用它们"，
  那是**静态调用点，不是运行时可达**：进入这条状态机需要`wait_registration_prepare`/`arm`，两者在生产
  代码中零调用；`token->registration`只由`wait_token_link_registration`写入，而它唯一的
  非测试调用者是`wait_token_object_link_registration`，那个函数自身也没有消费者。
  教训：**静态被调用 ≠ 运行时可达**，可达性要追到"设置关联字段的那一步是谁调的"。
- **已定案**：`memory_capability_{duplicate,derive,move,close,revoke}`（5个）属**真死代码**，已删除。
  它们是`capability_{duplicate,derive,move,close,revoke}`的薄转发（仅加`process`非空与
  `accepts_install`检查），生产与测试均零调用；真实的通用capability操作走`capability`层
  （`syscall.c:62/155/157/347/355`直接调用），因为duplicate/move/revoke不需要memory语义。
  留着它们会让人以为memory capability有自己的一套duplicate/move语义。
  同文件的`memory_capability_{create,map,map_process,unmap,protect,seal}`有生产消费者（经`syscall.c`），保留。
- **调研结论：MMIO安全授权链未接线，保留并合并登记**（`paging_direct_map_quarantine_mmio`
  与先前登记的`physical_resource_registry_publish`）。
  证据链：(a)`paging_direct_map_quarantine_mmio`（`paging.c:883`）零引用，而它的**查询侧**
  `paging_direct_map_range_quarantined`（`:866`）**被`physical_resource_registry.c:136`使用** ——
  即registry的publish路径在检查quarantine状态；(b)`physical_resource_registry_publish`（零引用）正是
  带`PHYSICAL_RESOURCE_FLAG_DIRECT_MAP_QUARANTINED`的登记入口，它在`:136`要求"若声明已quarantine则必须
  查询为真"；所以**执行侧与登记侧的消费者是同一个缺失的流程**——"发布一个已移除direct-map alias的
  MMIO authority"；(c)phase5 checkpoint描述过这条流程（"永久移除direct-map alias，再发布单页UC MMIO
  authority"），但那是`SUPERSEDED`的设计。
  结论：这不是"职责被接管的退役项"，而是**一条完整但未接线的安全链**（执行+登记两侧齐全、只缺召唤者），
  且牵动direct-map alias与VT-d quarantine语义 → 按准则第二句不成立，保留并挂到DEV-004一并重审。
- **待维护者判断（不属删除桶，但不能继续无登记地挂着）**：
  - `physical_resource_registry_publish`：owner之外零生产调用者，测试13处覆盖它的`-EPERM`语义。
    它是带flags（`DIRECT_MAP_QUARANTINED`、`TEST_ONLY|NON_DEREFERENCEABLE`）与publication校验的
    物理范围登记入口。当前生产的登记走`physical_resource_registry_protect`（`mm/pmem.c`两处）与
    `claim_mmio_*`（`device/claim_authority.c:383`），两者都不经它。
    它的语义只在`doc/abi/checkpoints/phase5-device-v1-superseded.md`（`SUPERSEDED`）里描述过，
    现行文档没有写它等哪个前置。注意`physical_resource_publication_t`**类型**仍是活的
    （`claim_authority.c:176`在生产使用），死的是这个函数入口。
    因它牵动VT-d quarantine与direct-map alias语义（安全面），接入还是删除需维护者判断。
  - `device_claim_spawn_{init,prepare,abort,owner_dead_cleanup}`：生产与userspace均零调用，
    测试4~10处。`doc/abi/lifecycle.md:198`已给它身份（精确运行时/服务软件包内部的C组合辅助面，
    不是独立进程协议、不能独立分发），但没写它等哪个接入点。同属待判。
- **候选池已固化为可重跑的工具**：`python3 tools/audit/unwired_candidates.py`。
  基线（2026-09-25）：零引用（有`.c/.S`定义，src/user/integration/unittests全都不调）**19 个**；
  无生产调用者（只有测试/integration调用）**86 个**；
  无`.c/.S`定义（头内联/类型名，误报）56 个；有非测试调用者 867 个。
  工具头部记录了三类判据与三个局限，重跑前先读它：owner文件内的调用要单独看、静态调用≠运行时可达、
  汇编定义的函数与表驱动/函数指针引用抓不到。
  **这个基线的前两版都是错的**，错因值得留档 —— 三次都是靠"数字反常"才发现过滤条件有洞：
  (a) 把owner文件的整行都当调用者排除，使"被同文件生产函数调用"与"真没人调"混为一类；
  (b) 没先剔除定义行自身，于是"只有定义行"被算成"有调用者"，零引用组恒为0；
  (c) 没把`unittests/`与`hosttests/`纳入扫描，使"只在host测试里被调用"被误报成零引用。
  教训：批量审计的每个过滤条件都要用一个"这组数字合理吗"的自检来验；反常的0或过大的数都是bug信号。
  建议处置顺序：先做语义已查明的（wait族、registry族），再做牵动安全面的（device claim、vtd）。
  本节关闭条件不变：每个候选有明确桶归属和理由。
- **已处置（零引用批第一批）**：删除了`beep`/`beep_short`/`beep_ok`/`beep_error`/`beep_trace`/
  `beep_trace_reset`/`beep_trace_set`及整个`src/arch/x86_64/drv/pc_speaker.c`与`include/arch/x86_64/drv/pc_speaker.h`、
  `buddy_dump_zone`、`sched_dump`（连带其唯一调用者`sched_dump_thread`）、`pci_print_function`。
  判据：全仓引用数=2（定义+头声明）、取地址=0、字符串=0、文档零记载。删除后零引用组从38降到28。
  删`pc_speaker`是摘掉一个未接线的内核侧调试驱动：按项目方向，PC speaker 这类设备若要有用，
  应由 userspace device service 驱动，而不是留在 kernel drv 层。
  注意级联：删除会让"只被被删者调用"的函数变成新的零引用（`sched_dump_thread`就是这样），
  删完要重跑审计脚本再决定下一批。
- **已处置（零引用批第二批）**：删除了`address_space_user_stack_range_ok`、`apic_read64`、
  `apic_mask_lvt`、`boot_cmdline_consume_prefix`、`boot_cmdline_peek`、`ranked_spinlock_try_acquire`、
  `pci_read_config`、`pci_write_config`。零引用组从28降到21。
  这一批的共同形态是**便捷包装**：完整版在用、便捷版没人用。对照证据——`apic_read32`/`apic_write32`
  有8/10个调用点而`apic_read64`零调用；`pci_read_config_segment`被`uacpi_binding.c`与`vtd.c`调用
  而`pci_read_config`（不带segment的版本）零调用；`address_space_user_stack_range_ok_under_active_ref`
  被`sched.c:261`调用而同族的`..._range_ok`零调用。按"不为假想消费者预建立"删除。
  **误报修正**：`__pmem_validate_pfn`不是零引用——它在`include/mm/pmem.h`里经`#ifndef NDEBUG`
  的宏分支`pmem_validate_pfn`在Debug构建中可达，Release下才被`(pfn)`取代。脚本看不到宏展开，
  已把这条局限写进工具头部（第4条）。
- **已处置（零引用批第三批）**：删除`apic_read_lvt`（与已删的`apic_mask_lvt`成对）、
  `paging_protect`（同族的`paging_map`/`paging_unmap`仍在用）。零引用组从21降到19。
  **误报修正（本批又两类）**：`vtd_production_register_{read,write}{32,64}`4个**不是**零引用——
  它们经`.read32 = vtd_production_register_read32`赋值进backend函数指针表（`vtd.c:1589/1860`）；
  `integration_hook_emit`/`integration_hook_query`也不是——它们经`INTEGRATION_HOOK_*`宏在
  生产代码`intr.c`/`sched.c`/`early_serial.c`被使用。
  由此确立一条操作纪律：**零引用结论必须再过一遍引用数反查**（引用数>2即"定义+声明"之外还有引用形式），
  已写进工具头部。
- **"仅测试驱动"那一组（86个）不是待清理项**：项目的测试策略是直接驱动 production 状态机
  （AGENTS.md：test adapter 只替换 host 无法执行的最小底层设施，必须复用 production 状态机），
  所以"有测试消费者、无生产调用者"是**正常形态**。它们与零引用组的区别是**有没有消费者**：
  零引用组没有消费者才可能是死代码；这一组有。只有当一个函数与某个**在用**流程成对
  （另一半在生产用）时，才可能是断口 —— 而这类配对项多数落在零引用组（如
  `process_waiter_attach`/`detach` 两侧都零调用）。
  引用数反查显示 86 个里只有 11 个是"单点测试调用"（引用数=3），其余 75 个被测试多处覆盖。
  结论：这一组不需要逐个处置，工具里的组名已改为"仅测试驱动"并注明它不是候选池。
- **已处置（74fe586）**：`wait_registration` 后端整体退役。
  判定依据不是"没有消费者"，而是**语义位置被 operation 覆盖**：`wait.h` 原注释写明
  `CONDITION here means operation commit, not a condition-only registration wake`；
  而 token 的 operation 后端被 5 个模块真实使用（claim / claim_irq / endpoint /
  process_wait / waitset_capability 经 `wait_token_link_operation`）。
  删除范围：`wait.c` 的 registration 状态机与专属 helper、`wait.h` 的
  `wait_registration_t` + 两个枚举 + 13 个公开面、`wait_token_t` 的
  `registration`/`registration_generation` 字段、`wait_token.c` 的两个对象层包装、
  以及 4 个测试文件里的驱动（共 -1347 行）。
  **遗留项已解决**：`unittests/deadline_test.c` 原以 registration 作 fixture，随退役一并删除；
  现已按 deadline 自己的契约重写（reserve → accept → try_activate 三段 + 到期处理 +
  detach 边界 + budget 语义），不再依赖任何 registration 面。
- **调研结论：属DEV-004范围，保留而非删除**（`device_discovery_remove`）。
  证据链：(a)零引用——这一族里只有它没有使用者，`device_discovery_publish`/`scan_open`/`domain_*`
  都经`discovery_object.c`使用；(b)它不是"被取代的旧变体"：`publish`允许re-publish
  （`discovery.c:235` 只要generation更大就更新slot），所以"设备更新"有路径，而`remove`
  （`:326` `slot->present = false` + 发新ticket）是**设备下线的唯一入口**，
  当前没有设备消失的场景（无热插拔）；(c)它属于discovery（Scan/View）面，而`DEV-004`明写
  "Experimental Device仍公开Catalog/Scan/View、Proposal/Receipt等旧workflow object，
  替代graph projection/claim ABI尚未冻结和迁移"。
  结论：设计位置是"待迁移的discovery面"，不是"职责被接管"→ 按准则第二句不成立，保留并挂DEV-004。
- **已处置（第四份完整调研结论）**：`process_begin_exit_deferred`已删除。
  证据链：(a)零引用（只有定义+声明）；(b)它是`process_begin_exit_info_deferred`的薄包装，
  固定传入`REASON_TERMINATED`+`FLAG_SECONDARY_TERMINATE`；(c)这四个组合（info × deferred）里
  `process_begin_exit_info`与`process_begin_exit_info_deferred`都在生产用，`process_begin_exit`
  有integration测试用，**只有"deferred但不带info"这一格没有召唤者**；
  而且那个预设语义本身在生产是有使用者的（`syscall.c:185-186`自己构造同样的info），
  所以删掉的只是"预设值的便捷包装"，不是语义。
- **调研结论：属于DEV-004范围，保留而非删除**（`device_claim_authority_prepare_mmio`、
  `physical_resource_registry_claim_mmio_subscribe`、`physical_resource_registry_claim_mmio_range_subscribe`）。
  这一组和前面三项**性质相反**，正好落在AGENTS.md反向准则的第二句上：
  - 实现意义确实缩小了：`prepare_mmio`零引用；`claim_mmio_subscribe`零引用（连测试都不调）；
    registry侧真正在用/被测的是`claim_mmio`（测试）与`claim_mmio_range_subscribe_pinned`（经`prepare_mmio`）。
  - 但**设计意义没有缩小**：它们是MMIO资源授权的kernel侧支撑，而`DEV-004`明写
    "替代graph projection/claim ABI尚未冻结和迁移"。当前唯一有backend的profile是COM2
    （`claim_profile_backend.c`检查`COM2_PIO_BASE`/`COM2_ISA_IRQ`，即用PIO+IRQ、不用MMIO），
    所以MMIO侧没有消费者是**"还没有用MMIO的claim流程"**，不是"职责被接管"。
  - 因此按准则"两句话同时成立才移除"，这里不成立 → 保留，并挂到DEV-004：
    冻结claim ABI时连同这批kernel侧支撑一起重审，而不是现在单独删掉其中一个变体。
- **已处置（第三份完整调研结论）**：`physical_resource_registry_lease_pin`已删除。
  证据链：(a)零引用（引用数=2）；(b)`pins`不是"引用计数"而是**防更新的保护**——
  `physical_resource_registry.c:187`在publication更新时检查任何subscriber的`pins != 0`并返回`-EBUSY`，
  `:472`在release时对pinned lease直接panic；`release`/`unpin`在生产用
  （`claim_authority.c:195/513`、`claim.c:1379`）；(c)`pins`的**初值来自`subscribe_pinned`**
  （`:432` `.pins = pinned ? 1 : 0`），所以删掉"主动增加pins"的`pin`不改变任何现有保护，
  unpin仍有配对来源。
  结论：它是"没有消费者的额外能力"（没有任何流程需要跨步骤持有lease），按反向准则移除；
  与它对称的`unpin`保留，因为它在配对`subscribe_pinned`的初始pin。
- **已处置（第二份完整调研结论）**：`memory_object_unmap_in_quiescent`已删除，并修正
  `include/mm/memory_object.h`两处声称"quiescent 入口仅供 finalizer"的注释。
  证据链：(a)零引用（引用数=2）；(b)finalizer **是活的** —— `process_finalize_if_quiescent`
  （`process.c:601`）存在且被调用，但它走的是`address_space_unmap_first_quiescent`（`process.c:624`），
  即**按地址空间逐个拆 mapping** 的视角，而不是 memory object 视角；(c)所以该函数的"仅供 finalizer"
  设计位置已由地址空间侧接管 —— 接上它反而要改 finalizer 的循环逻辑，不是接线问题。
  结论：实现意义与设计意义同时缩小，且注释在描述一个不成立的消费者关系，按 AGENTS.md 反向准则移除。
- **已处置（第一份完整调研结论）**：`process_waiter_attach`/`process_waiter_detach`已删除，
  连带`process_wait_wake_t`类型、`process_waiter_t`的`wake`/`wake_context`字段，
  以及`process_waiters_collect`/`process_waiters_wake`两处不可达的`else`分支。
  证据链：(a)两个函数零引用（引用数=2，反查排除宏/指针）；(b)它们的语义是**上一代回调式等待**
  （参数`wake`/`wake_context`），而生产用的是operation式的`process_waiter_attach_operation`/
  `try_detach_operation`（`process_wait.c:138`、`waitset_private.c:158`，两个生产创建点都走它）；
  (c)`waiter->wake`的唯一写入点是`process_waiter_attach`，所以两处`else`分支运行时不可达。
  结论：实现意义（零消费者）与设计意义（职责已被operation式完整接管，它不提供operation版没有的能力）
  同时成立，按AGENTS.md新增的反向准则移除。
- **剩余11个的真候选（已做引用数反查，引用数=2）**：`arch_fatal_ist_entry`、
  `device_claim_authority_prepare_mmio`（断口，见下）、`device_discovery_remove`、`dmar_runtime_pci`、
  `memory_object_unmap_in_quiescent`、`paging_direct_map_quarantine_mmio`、
  `physical_resource_registry_claim_mmio_subscribe`、`physical_resource_registry_claim_mmio_range_subscribe`、
  `physical_resource_registry_lease_pin`、`process_begin_exit_deferred`、`process_waiter_attach`、
  `process_waiter_detach`。
  这些的形态和"便捷包装"不同：它们看起来是**某个在用流程里的一个步骤**（如`process_waiter_attach/detach`
  一对待用、`memory_object_unmap_in_quiescent`与在用的`memory_object_unmap`配对、
  `physical_resource_registry_lease_pin`与在用的`lease_release/unpin`配对）。
  删掉不会报错，但"该接线还是该退役"属设计意图，逐项登记在此，等维护者判断。
- **登记：`wait_token_object_consume` 是对象层唯一没有消费者的操作**（2026-09-25 用跨模块引用查询发现，
  此前未登记）。证据：`wait_token.h` 的 9 个公开入口里，`finish`/`put`/`cancel`/`bind`/`create`/`revoke`/
  `get_state`/`close` 分别出现在 2~13 个文件（含测试），只有它只出现在「声明 + 实现」两个文件里，**连测试都不碰**；
  它唯一支撑的 `wait_token_consume`（`wait.c:129`）也只被它调用 —— 即整条链没有入口。
  语义不是退役残留：`wait_token_finish` 提交终结（8 个生产消费者），`wait_token_consume` 是在终结后
  用 CAS 把状态置为 `WAIT_TOKEN_CONSUMED`（要求所有 link/operation 引用计数归零），两者是配对的
  两步；缺的是"谁来确认已消费"这一步。按反向准则"实现与设计两方面意义都变小"不成立 → 保留待判断，
  与 `process_waiter_attach/detach` 同属断口形态。
- **基线更新（2026-09-25）**：`tools/audit/unwired_candidates.py` 三次运行结果一致 ——
  零引用从本节早先记录的 19 个降到 **13 个**（本会话已删除 `memory_object_unmap_in_quiescent`、
  `physical_resource_registry_lease_pin`、`process_begin_exit_deferred`、`process_waiter_attach`、
  `process_waiter_detach`，另有 `dmar_runtime_pci` 的 getter 已删、`arch_fatal_ist_entry` 属汇编误报）。
  13 个里 7 个是脚本头部已登记的误报（`__pmem_validate_pfn` 宏、`integration_hook_*` 宏、
  `vtd_production_register_*` 函数指针表），**真候选 6 个**：本节已登记的 5 个（`prepare_mmio`、
  `device_discovery_remove`、`paging_direct_map_quarantine_mmio`、`claim_mmio_subscribe` 及其
  `_range_` 变体）加上本节新增的 `wait_token_object_consume`。
- **交叉验证结论：两个工具的候选池不该合并**。`tools/audit/unwired_candidates.py` 要求
  「有 `.c/.S` 定义」并显式剔除宏展开与函数指针表，是权威口径；`tools/viewer/query.py unused`
  按「对外头里声明、但除声明文件外无人提及」判定，会把 `static inline`（`paging_pte_index`、
  `list_first` 等，真正在用它们的内联也在同一个头里）和 userspace syscall wrapper
  （`zero_experimental_*` 那一族，缺的是 userspace 调用方而非实现）一并报出来。
  后者适合看「模块的对外界面比实际宽多少」，不适合判死；前者才用于清理决策。

- **已定位的断口候选**：`device_claim_authority_prepare_mmio`（`claim_authority.c:372`）零调用者，
  而它的同族`device_claim_authority_prepare_isa_irq`被`claim_profile_backend.c:106`调用。
  IRQ侧已接入、MMIO侧没有：要么claim流程本就该经两条`prepare_*`而MMIO那条漏接，
  要么MMIO走的是另一条路径（`claim_mmio_*`）。属设计判断，需维护者确认哪一种是意图。
- 已知的测试/integration设施不算候选：`*_test_backend`/`*_test_reset`、`integration_test_case_*`、
  `integration_test_platform_*`等由host测试或`src/integration/manifest.c`的表驱动调用，
  它们在"非测试代码里零调用者"是**预期**的。
- **登记：BAR 探测路径属 DEV-004 迁移范围，保留而非删除**（`pci_function_query_bar_info`、
  `pci_function_bar_is_high_half`）。零引用反查显示它们的唯一消费者是`unittests/pci_test.c`，
  生产代码无调用者。但它们是**唯一会写 PCI 配置空间**的路径，而 BAR 信息是 device claim / AHCI
  attach 的前置 —— 那两条路都被 VT-d Stage 1B 挡着。等 DEV-004 冻结 claim ABI 时一起接线。
- **登记：`src/drv/bus/pci.c` 零同步原语，等 rescan 设计一起做**。
  `grep -cE 'spinlock|atomic|mutex' src/drv/bus/pci.c` = 0；`g_pci_functions`链、
  `runtime->bar_probed_mask`/`cached_bar_info`、BAR探测期间对 command/BAR 的配置空间写全部无保护。
  当前只有 boot 单次枚举，没有第二个竞争者需要保护，因此**不预先加锁**；但 rescan / hotplug /
  generation发布锁落地时必须成组设计，不能留到那时才发现链本身不可并发访问。
- **登记：`registry_worker.c` 不在 production/integration 链接行**。`Makefile:94` 的
  `USERSPACE_SERVICE_OBJS` 没有它，因此它只经 `SERVICE_SRCS → HOST_TEST_C_SRCS` 进 host 测试库。
  它不是死代码：它是 connect/rescan 落地路径的实现，而 watch/rescan 恰好是 production 尚未实发的部分。
  等 `DEV-004` 冻结 claim ABI、userspace 服务实际接线时一起看。
- **登记：`call_syscall.h` 的 userspace 入口零消费者**。kernel 侧实现完整（5 个编号只被分派器的
  `case` 引用），缺的是 userspace 调用方 —— 与 endpoint 面（3 个真实消费者）的落差是明确事实，
  应当保留并写清，不能静默挂着。
- **登记：`firmware` 的 4 态枚举只有 2 态有生产者**。`FIRMWARE_FACT_{VALID,UNRESOLVED,REJECTED,STALE}`
  里 `src/` 只产出 `VALID`；relation 侧同理只产 `RESOLVED`/`UNRESOLVED`，`REJECTED`/`STALE`
  只出现在 `validate` 的上界比较和头文件里。这两个是 fail-closed 语义的预留位 ——
  删掉要重审 validate 的上界比较，而 `DEV-001`/`DEV-002` 迁移时大概率还要用。保留，待迁移时确认。
- **登记：`_CRS`/`_PRT`/`_SUN`/`_DSM` 未解析**，因此 PCI function 的 ACPI IRQ 路由与物理插槽身份
  没有建模（`acpi_pci_observation_t` 只存 `irq_line`/`irq_pin`，唯一消费者是 `boot_dump.c` 的打印）。
  `src/drv/bus/pci.md:59` 已指出 `_SUN` 应作为另一类实体建模。归属为 `DEV-001`/`DEV-004` 范围，
  不单独立项。
- **登记：MMIO 资源授权的"已移除 alias"没有发布流程，属 DEV-004 范围**。执行侧与登记侧都已齐备
  （`paging_direct_map_quarantine_mmio` 与 `physical_resource_registry_publish`），但没有任何流程
  发布过"已移除 alias 的 MMIO authority"。当前唯一 profile 是 COM2（PIO + IRQ），没有 MMIO 需求，
  因此不单独接线。
- **登记：`device_discovery_remove` 零引用，属 DEV-004 范围**。discovery 一族里只有它没有使用者；
  `device_discovery_publish` 允许 generation 递增的 re-publish，所以"更新"另有路径。
  它是**设备下线的唯一入口**，缺的是热插拔场景 —— 等 `DEV-004` 冻结 claim ABI 时一起看。
- **已闭合：`resource`/`time` 的架构层归属已由 KARCH-013/014 补齐**。
  原登记指出 `kernel-architecture.md` 的 11 个领域没有覆盖"逻辑配额/记账"或"时钟与 deadline"，
  是架构空缺而非实现偏差（因此不进 DEV 表）。现已补第 12/13 节并转 CONFIRMED：
  KARCH-013（资源配额与授权边界，owner 为 `resource_account` 记账与 `resource_domain` 授权，
  含层级守恒、子域只收紧、净零迁移不被祖先否决、用量不回绕四条硬不变量）、
  KARCH-014（时间基 owner 为 `clocksource`，任何模块不得直接读硬件计数器或自建时间线；
  当前单源、无升级驱动，per-CPU 与运行时校准属接口换代而非新增源）。
  见提交 `6128587`/`1d2026b`/`3d48df6`。
- 关闭条件：每个候选函数都有明确桶归属和理由；删除项通过`make`、`./scaffold check repository`和
  `./scaffold debug-matrix host-unittest`。

### 生成与测试边界

- 将C/NASM/Make/runner共享的syscall、rights、object type、wire/profile和artifact常量收敛到Scaffold单一登记与受控generator；派生产物只进入
  object/output tree并纳入identity、清理和exact-value交叉检查。
- 清除production编译图中的legacy weak hook、兼容wrapper、测试旁路和无consumer seam；测试适配只替换host无法执行的最小底层设施。
- 建立Kernel Closure Manifest、typed Kernel build/action record、Component Build/Provenance Record、Root Bundle Manifest/bundle、System ArtifactSet、
  Platform Applicability Descriptor、Platform Launch Observation及Distribution Release Manifest的唯一owner和typed派生边；外部component/member mutation反例必须证明Kernel
  source/include/generated/config/tool/environment/link closure及Kernel-owned artifact语义不变。
- 按KARCH-012，将userspace Kernel ABI typed completion与Kernel internal dump拆为独立schema owner、semantic-result owner、parser
  condition和verdict；共享transport仍复用KARCH-010唯一terminal owner。物理transport或基础词法复用不得允许dump/log fallback成为ABI oracle；
  同一ABI identity的预期不得按Debug/Release或compiler分叉，构建差异也不得扩大认证diagnostic profile的披露authority。
- 为Registry `WATCH_CREATE`/`RESCAN`补齐production端到端Gate，并将Supervisor剩余nonblocking process poll迁入已确认的Waitset lifecycle；
  在此之前不得把watch/rescan或完整supervision event loop写成production闭环。
- 关闭`DEV-008`：冻结唯一typed guest profile/catalog owner，以受控generator或严格派生adapter替换C/Python手写镜像，并增加闭集、顺序、
  suite membership和identity mutation repository反例；`scaffold.toml`继续只拥有Scaffold transaction profile。
- 关闭`DEV-006`：统一Scaffold transaction private root、cleanup和atomic result publication，并继续删除重复shell runner生命周期实现。

## Device Graph与Firmware Provider

进入条件：不得扩展遗留`device_t`、`driver_t`、`bus_t`或新增kernel builtin driver；每批保持当前boot-static行为和公共契约不变。

- 关闭`DEV-002`：`src/kernel/device_graph/`的core/pci/firmware/catalog/validate拆分已完成，core与provider已在**编译期**分离：
  `device_graph_facet_t`取代了内嵌的`pci_function_fact_t`，投影的PCI字段迁至`device_graph_pci_projection_t`，
  provider入口迁至`device_graph_pci.h`/`device_graph_firmware.h`（`device_graph.h`不再include任何provider头），
  私有头拆成core侧`internal.h`与provider侧`pci_internal.h`，core的通用登记入口`device_graph_add_entity`接手entity创建，
  `device_graph_add_pci`降为"构造facet + 调用通用入口"的adapter。
  判据可机检：`core.c`的`.d`依赖零provider头；`device_graph.h`的函数签名零provider类型。
  剩余：relation侧的provider-neutral化（`reconcile_pci`仍直接写`DEVICE_GRAPH_REL_BUS_PARENT`），以及owned typed fact
  storage的完整形态（含`firmware_attachment_t`的typed attachment化，与DEV-001相关）。
- 关闭`DEV-001`：修复uACPI过渡实现的mapping、OpRegion、SCI/GPE/Notify和S5失败边界，随后将完整uACPI迁入userspace
  `firmware_service`；kernel只保留boot-critical typed facts、SCI/PM机制和scoped OpRegion broker。
- 实现provider identity、provider-local key、immutable evidence和typed attachment；ACPI pointer、DT offset/phandle和UEFI handle不得进入
  通用entity或形成跨provider union。
- 建立bus facet和显式reconciliation transaction；未匹配PCI evidence保持unresolved，不能静默降级为platform device。
- 关闭`DEV-004`：从operational graph生成受权Catalog projection并冻结replacement claim ABI，不维护第二份authority database；
  property/record namespace必须可扩展而不修改core固定allowlist；同步迁移全部consumer并删除旧workflow对象。
- 冻结并实现通用`INTERRUPT_EVENT`：non-wrapping sequence、persistent delivery、coalesced/overflow、Waitset source、exact ACK、
  verified mask/rearm和owner-death revoke。
- 在graph identity、generation、resource ownership和requester reconciliation闭合前，不开放userspace DMA authority或driver bootstrap。

## VT-d Stage 1B

当前Stage 1A只证明无fault deny-all activation及失败矩阵。Stage 1B必须完成：

- 稳定读取并drain `FSTS/FRI/PPF/PFO`，保持fault record persist-before-ack。
- 证明`FECTL.IP`、APIC pending/in-service和final drain达到quiet，所有等待均有明确timeout和commit后fail-stop策略。
- 冻结独立fault epoch identity和handoff线性化点，并用QEMU 9.2.1双epochfault-delivery acceptance验证late record不会误归属，
  新fault不会在unmask、drain或terminal窗口丢失；该结果不等于真机VT-d/IRQ验证。
- 将overflow、drain failure和commit后hardware uncertainty绑定现有activation authority、receipt及sticky fatal/quarantine终态。

停止条件：Stage 1B闭合前继续禁止AHCI requester attach、DMA/pin/IOVA、allowing domain和userspace DMA claim。

## Scaffold与供应链

- Archive transform、Python/toolenv、Clang toolchain和Git materialization的Prepare integration仍未授权；任何真实consumer必须分别重新提案。
- uACPI、musl、nanoprintf或其他第三方consumer在新增/升级并准备作出`source-derived`、reproducibility或正式KARCH-012 release claim前，才分别建立与其artifact、
  源码取得、许可证和验证owner匹配的typed receipt/checker；不得直接套用OVMF schema。许可证lane只要求exact来源、license/NOTICE、patch、分发限制和逐path inventory，
  不要求先建立逐组件receipt framework或通用receipt schema。
- 完整绑定BuildResult、RunSpec、ArtifactSet、oracle和receipt identity；同一profile的compiler/mode结果不得通过latest convenience文件错误复用。
- 先确认统一transaction result schema，再迁移BuildResult的`conditions/evidence/identity`和typed `ERROR/TIMEOUT`；确认前保持
  `scaffold.build-result.v1`事实描述，不让文档提前宣称已实现。
- 继续将QEMU stdout/stderr、serial、QMP和events拆成typed channels；QEMU/Make子进程和剩余runner owner迁入Scaffold `DebugSession`。
- 结构化argv取代Build路径中的`sh -c`；所有运行默认值只来自TOML ProfileCatalog，ambient environment不得静默补值。
- 真实ATA target出现前不重建AHCI injection Gate；届时使用named injection和DebugSpec，不恢复旧数字mask。

## 后续阶段

- DMA/IOVA、AHCI claim、Ring 3 block service、GPT、FAT32、signed manifest、storage-backed Spawn、VFS、Native Runtime和virtio-blk的长期顺序、
  进入/退出Gate及停止条件由`doc/roadmap/storage-runtime-mainline.md`维护。
- 当前只在前置条件满足时，由本TODO登记一个已激活阶段及其关闭动作；未激活的长期阶段不是当前执行清单。Service topology和bootstrap
  bundle职责分别见`doc/roadmap/services.md`与`doc/roadmap/storage-manifest-bootstrap.md`。
