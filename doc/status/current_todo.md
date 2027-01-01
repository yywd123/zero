# Zero 当前工作

状态：CURRENT（快照）

快照，不是日志。完成项直接删除，变更写 commit message；
历史、证据和旧顺序见 `doc/archive/2026-10-todo-history.md` 与 git。

## 激活

- `DSN-004` 已收口：uACPI 整体移除，Kernel 只消费 RSDP/RSDT/XSDT/MADT/HPET/MCFG/DMAR。
  平台基线与 VT-d 现状见 `doc/implementation/platforms/` 与
  `doc/implementation/vtd-deny-all-activation.md`。设备 authority 的 P3a（epoch 2 locator、
  双计数器、claim 键）与 P2a（ECAM allocation 逐条登记 protected interval）已落地；P3b 的
  公共 `PUBLISH` request/syscall（`0x7f000118`、Catalog `PUBLISH=bit4`）和首次 LEGACY_IO
  Kernel 路径已落；首次发布、重复 `-EEXIST`、expected_generation update/ESTALE/
  evidence 变化的 `-ENOTSUP` 已有 host 覆盖。Kernel 静态 COM2 发布已删除；
  ones 已跑通 uACPI discovery -> PUBLISH -> claim -> 0x2f8（"G"）。production root
  仍使用显式 bootstrap COM2 candidate；P2b T-WIN-2a/2b 已提供 PCI_WINDOW
  OPEN/DESCRIBE/MAP/UNMAP 4K/2M，但 authority 吊销和 production root 的发现输入
  仍未收口，P7 不激活。
- ones 已用公开 ABI 完成 COM2 动态链路：uACPI discovery -> PUBLISH -> catalog -> claim，
  INERT child 写 0x2f8 并由 QEMU COM2 捕获到字节；缺 `INSTALL_CAPABILITY`、错 resource key
  两个负例分别命中 201/202，stale generation 由 host 单测覆盖。证据归 ones `doc/progress.md`；
  该设备的 IRQ 投递/退休仍未覆盖。
- PS/2 键盘走同一公开 claim ABI 已跑通（ones `ps2-probe`）：locator 是 `FIRMWARE_DEVICE`
  （`PNP0303`、固件没声明 `_UID` 故 uid=0、`evidence=PROVIDER_ATTESTED`），root 发布后从
  catalog 复核，再用 `CLAIM_PROPOSE/COMMIT` 认领 `0x60`/`0x64` + IRQ 1；Kernel `prepare`
  逐段 `pio_lease` 并 route edge/high IRQ，child 只消费安装到它表里的三个 cap。
  IRQ 投递已验证：child 初始化 i8042 后 `IRQ_ARM` → 阻塞 `IRQ_WAIT` → 读投递记录
  （`delivery_sequence` 与 `delivery_identity.high` 一致）→ 之后才读数据端口，把字节喂给
  生产解析器 `drivers/ps2/src/decode.c`，要求同一个键先 press 再 release（中间 `F0` 前缀
  须 `ACK+REARM`）→ 收尾 `ACK(KEEP_MASKED)`。读端口排在 WAIT 返回之后，所以成功即证明
  收到过真实投递。负例阶梯：不注入 → `main_status=0x3c`（60，一次投递都没有），注入 `b`
  → `0x41`（65，有投递但没配出期望键）。一条实测约束：edge IRQ 下中断处理必须一次把
  输出缓冲读干，只读一个字节会让队列常非空、IRQ 线常高、不再产生新边沿（表象正是
  `0x41`）。键盘事件已跨进程：root 建 endpoint、给 driver 派生 SEND、给独立 client 派生
  RECEIVE，client 断言同一键 press+release 后退出（ones `doc/ps2-input-tree.md`）。生命周期：
  端口仍被持有时第二个 claim 的 commit 得 `-EEXIST`，revoke 到 `TERMINAL_RELEASED` 后可重新
  claim；claim 生命周期绑 target process，driver 退出即收回端口/IRQ（`device-authority.md`
  已记）。未覆盖：input dispatcher/布局、鼠标、coalesce 的实际行为、退休/换代。证据归 ones
  `doc/progress.md`。
- 未定裁决：PS/2 指针推进时发现 `device_claim_profile_select()` 用 `class_identity` 选
  backend（与 `device-publication.md` 的"只作匹配提示"冲突），且扫描视图连 `PROPOSE`
  一起派发使 claim 的 cap 检查不构成约束。维护者给出方向：内核只做资源仲裁，设备描述与
  匹配归用户态注册表，范围授权用 cap 表达。候选与承重问题见
  `doc/roadmap/kernel-resource-arbitration.md`（`PROPOSED`）；鼠标的 Kernel backend 已回退，
  待该裁决确认后再动。
- 资源仲裁方向的两份形状文档已写、未实现：`roadmap/device-registry-record.md`（表项=事实段+绑定段，
  枚举方建、驱动只完善，`DISCOVERED` 是一等状态）与 `roadmap/resource-grant-contract.md`
  （resource grant 记录/派生/撤销后置条件，含公共 ABI 影响）。ones 侧已有参考实现
  `registry/src/entry.{h,c}` 与 host 状态机测试，尚未接入 guest。
- Scaffold production runner 增加可选 QMP `send-key` 注入（`ZERO_QEMU_SEND_KEYS` /
  `ZERO_QEMU_SEND_KEY_INTERVAL` / `ZERO_QEMU_SEND_KEY_LIMIT`，默认关闭）：注入借用 runner
  自己那一条 QMP session，且在 screendump/quit 之前必须断开。guest 侧没有可观测的就绪
  通道，因此用周期性注入 + child 有界轮询覆盖启动抖动，不建立 host 侧 readiness marker。
- root 组成已登记（`device-authority.md`“Root 组成”，PROPOSED）：firmware discovery（uACPI）与
  resource grant 分发都在 root 内，root 自己 publish；独立 firmware_service 延后。
- S2/P3b 实现基线保留在 `doc/roadmap/device-publication.md`。Kernel 的 ACPI snapshot
  builder、2 MiB snapshot object 和 FWTB key/payload 已删除（T-FW-5a/T-FW-5b）；
  production root 的实际输入是 `FIRMWARE_WINDOW` + `FWMW`（construction epoch 4）；ones root 已完成 T-FW-4a/T-FW-4b，uACPI
  `initialize/namespace_load` 在 QEMU 返回 0 并找到 `\_SB`。PUBLISH 的公共 request/syscall
  已实现首次 LEGACY_IO 路径和 update；Kernel 静态 COM2 发布已删除，ones 已跑通动态
  discovery -> publish -> claim。production root 的 COM2 candidate 仍是显式 bootstrap 数据。
- `DSN-001` 执行许可与不可变性：设计见 `doc/roadmap/dsn-001-execution-permit.md`；
  等维护者裁决，不激活实现。
- 下一个 gate：P3a 已用 COM2 与 host 单测验证；P2a 的 protect 由 guest isolation lane 验证
  （host 无 MCFG fixture，未做直连单测）；P3b 的 LEGACY_IO 发布由 firmware window 解锁，
  PCI_FUNCTION locator publish 已接入并复核；Kernel 已生成 BAR MMIO resource，
  PCI MMIO claim backend 的 prepare 已实现、ones VGA claim 未接线，P7 仍未激活。
- G4 的 production 消费者已归零（`doc/roadmap/com2-cutover.md`，CONFIRMED）：production init 的
  唯一 claim 使用在 `#if ZERO_PRODUCTION_DEVICE_ACCEPTANCE` 内，只有死的 device-acceptance
  lane 会编——该 lane 已整条删除（init 2334→906 行、com2/vga 成员、3 build + 3 debug profile、
  release/matrix 条目）。内核只留 `emergency_serial`，用户态 COM2 归 ones。
  G4 纯删除已完成（2026-12-20）：旧 claim/catalog/PUBLISH 内核实现、公共记录/包装、
  ones 旧 device_probe/publish_probe 与 physical_resource_registry 的设备身份字段已移除；
  PIO/IRQ 兼容 syscall 号保留并继续由 resource grant 引擎实现。
  `tools/scaffold` 里 lane 的字符串分支已清完
  （`8b7afd9` 清 build 面、`8f08a75` 清校验器分支与 EFI 转换的同秒陈旧问题）。

- **G4 前置（复审 2026-11-28 新增；2026-12-06 状态更新见每条）**：
  1. ones 用 grant 在 root 内跑通 COM2（PIO+IRQ）与 owner-death 回收并归档 run id——这是删除
     device-acceptance lane 的能力净损失的补偿，必须先于"删 claim"存在；
  2. ~~`device.c` 的 suite 挡住删 claim~~ **已完成（2026-12-06）**：两条 claim/publication 用例随
     lane 退役，`lifetime_debt_finalizer` 搬到新 `lifetime` suite，`active-device-only` profile
     从 catalog/manifest/scaffold 三处清单删除；文件随后整份删除成功（见 `DEV-009` 关闭记录）。
  3. ~~`resource_grant` 的 MMIO 派生不检查 protected 区间~~ **已落地（2026-11-28 `10be1bd`，
     2026-12-06 `6a8a3ab` 修正判据）**：派生时拒绝与 RAM/BUDDY/KERNEL/FIRMWARE 重叠；
     刻意不查 DIRECT_MAP_ALIAS（那条区间覆盖 PCI MMIO hole，会挡住所有设备 BAR，
     实测把 fb-panel 拦住一周）。红证人 `mmio_protected_range_test` + `mmio_direct_map_alias_test`。
     以下为当时的原始描述，保留作背景：
     `src/arch/x86_64/drv/bus/pci.c` 把 ECAM 登记为 Kernel 独占，但 root 仍可
     `CREATE(MMIO, ECAM)+MAP` 造成第二个可写持有者（契约 `resource-grant-contract.md` 声称已拒绝，
     实际未实现）。必须先补 `-EPERM` 检查与 host 用例，再考虑任何"用户态自己映射 ECAM"的方案。
- `REPO-001`（过程目标）：以依赖树形式重新审视仓库目前内容。入口是
  `doc/engineering/requirement-index.md`；已有 CONFIRMED/owner 正文只链接，不搬家。
  唯一执行顺序见 `doc/roadmap/integration-roadmap.md`；`current_todo` 只保留当前
  激活快照，不复制路线图正文。每个已登记 G 要么有树，要么明确 `tree 未建立` + owner；
  每个 R 必须有验收，不能为没有消费者的机制预建树。首个 mainline 是 `RM-001`
  （LEGACY_IO/COM2 发布闭环，树：`doc/roadmap/device-publication-tree.md`）；
  `doc/roadmap/observability-tree.md` 保持独立 side lane，不与 device 主路径并行。
  验收：全局索引没有第二份正文；每个新树能指出上游、下游、验收入口和明确非目标。

## 待裁决

- Memory object extent metadata/容量边界（`doc/roadmap/memory.md` 的 `PROPOSED` 段）与
  resource account 动态配额（`doc/roadmap/resource-account.md`）仍是候选：
  create 不再按逻辑 size 预分配元数据、commit 按 extent 分配、charge 移到 commit、
  domain 配额受权 resize、2 MiB 映射。确认后再改实现。
  页表层 2 MiB leaf 的 map/unmap/protect/split 已落地（`52ceb76`，集成用例
  `2m_leaf_map_unmap` 通过）；memory_object 的完整对齐 2 MiB extent 已接入 PMD leaf，
  其余回退 4K。Firmware window 已交付 root 并可读 ACPI 表；设备发布仍待 P3b。
- `device-authority.md` 末尾 10 项取值（窗口生命周期、`private_binding`、identity、
  `class_identity`、claim 回读、`LEGACY_IO`、`REQUESTER_EVIDENCE`、错误码等）。
- P7（退休协议）实现排期：协议已裁决（`device-authority.md` D12），落地前 remove/replacement 一律
  `-ENOTSUP`。
- P2b T-WIN-0/T-WIN-1/T-WIN-2a 已完成：内部 window 范围模型、公共
  PCI_WINDOW OPEN/DESCRIBE/MAP/UNMAP（4K、UC/RO/NX、close 拆 PTE）、catalog
  authority 和 ones ECAM probe 已通过；T-WIN-2c 覆盖 close/catalog 吊销，
  T-WIN-2d 覆盖 256 MiB 全窗口和部分 2M 回滚；T-WIN-3 已在 guest 枚举
  bus0 并核对 Bochs VGA `1234:1111/0x030000`；PCI_FUNCTION 已由 Kernel
  config 复核后 PUBLISH，错误 vendor 被拒绝且记录可 scan；Kernel 用
  `pci_function_query_bar_info` 生成 BAR 的 MMIO resource，sizing 失败按 0。
  P2a 已完成；PCI MMIO claim backend 的 prepare 已实现。MMIO 方向已改为 resource grant
  （`MMIO_MAP 0x0e05` / `MMIO_UNMAP 0x0e06`，映射按 lease 记账，有活映射时撤根 -EBUSY），
  ones 侧的 VGA framebuffer 正在接这条新路径；claim 的 MMIO backend 随 G4 退役。
- catalog 是否需要跨记录资源区间排他（当前不做）。

## 暂停 / 未激活候选

- `RT-003`：旧 runtime 交付链退役暂停；恢复前先确认观察引用、真实 root 启动时序和
  活 init 页基线。细节见 archive。
- `DEV-001/002/004`：firmware 用户态迁移、device graph 剩余职责、catalog/IRQ 事件边界；
  见 `doc/roadmap/device-graph.md` 与 `doc/roadmap/device.md`。
- `DEV-003`：process lifetime scope 未激活；动之前先审契约。
- `DEV-005/006/007/008`：kernel-log-read、Scaffold 生命周期、root/transport 迁移、
  guest catalog；见 `doc/engineering/` 与 `doc/roadmap/boot-environment.md`。
- ~~`DEV-009`：integration kernel 的启动依赖 `src/integration/tests/device.c` 的存在~~
  **已关闭（2026-12-06）**。根因不是布局：device.c 退役后
  `integration_test_device_init` / `integration_test_device_interrupt_eoi` 变成未定义符号，
  内核以 `-shared` 链接，链接器为它们生成 PLT + `R_X86_64_JUMP_SLOT`；而自重定位
  （`src/arch/x86_64/boot/relocation.c`）只处理 `DT_RELA`，从不读 `DT_JMPREL`，
  GOT 槽停在链接期占位值 `PLT+6`，第一次调用就跳到低地址 NX 页
  （`rip == cr2 == 0x8f7d6`，与实测 dump 一致）。保留文件时符号有定义，压根没有 PLT，
  所以"看起来依赖"。修法：删掉两处死调用点 + 内核链接加 `-z,defs`
  （未定义符号在链接期报错，不再变成运行期跳低地址）。
- ~~`DEV-010`：2 MiB 及以上的段装进 guest 后 `THREAD_CREATE` 返回 `-EFAULT`（运行期加载 M1c）~~
  **已关闭（2026-12-06）**。不是资源上限，是访问判据只认得 4 KiB 叶子：
  `memory_object_map_range_fixed()` 对 order≥9 且 2 MiB 对齐连续的区间走
  `paging_map_2m_noreplace_unlocked()` 装 PMD 叶子，而 `paging_lookup_pte()`
  （给"要改这一页"的人用的）遇到 `PAGE_PS` 直接返回 NULL；
  `thread_start_context_validate()` 经 `paging_user_is_accessible()` 用它判 entry，
  于是合法的大页映射被判成不存在。修法：新增只读、叶感知的
  `paging_user_effective_flags()`，`paging_user_is_accessible()` 与
  `paging_user_stack_check_range()` 改用它。证人：integration 的 2 MiB 叶子用例加一条
  "访问判据要认出叶子"（换回旧路径即 panic）；真 guest 里 2 MiB / 4 MiB 成员装载并跑通。
- `DEV-011`：`SYSCALL_DEBUG_WRITE` 退役（**已关闭 2026-12-13**）。替代消费者不是内核内日志通道，
  而是用户态自有资源：ones 在 `runtime/src/serial.c` 里用现有 `ROOT_OPEN(PIO)` + `CREATE_GRANT`
  自己取得 COM2 `0x2f8` 的写授权，模块没有 capability 时把日志写进共享控制页由 root 泵出；
  Kernel 不需要任何日志策略。随入口一并回收：area `0x0b` 整段编号
  （`0x7f000b00` 记回“未分配、可复用”，复用须显式登记）、`DEBUG_WRITE_MAX`、
  `process->bootstrap_debug_write_authorized`（含 `QEMU_INTEGRATION_TEST` 下的 smoke 旁路）、
  `include/zero/experimental/debug.h` 及其在 `LICENSE`/`compliance/license-inventory.toml`
  的 MIT 公开头清单条目、ring-3 证人 `ring3_debug_write`（其 `common.c` 的
  `debug_write_reclaim` 归还用例一并删；同类页基线覆盖仍在 `thread_control_reclaim`、
  `ownership_reclaim`、`fault_reclaim` 等 6 个用例里）、交付成员 `debug_child`
  （它在 `ZERO_PRODUCTION_DEVICE_ACCEPTANCE` 变体里只是字节，没有任何启动器引用，
  从未执行过）。`ring3_thread_exit` 保留，只删其中 DEBUG_WRITE 那段（该文件的主体是
  FXSAVE/FXRSTOR 隔离）。判据：`check repository` 18/18、`debug-matrix host-unittest`
  4/4、`qemu-integration` 全绿，ones 四个 probe 的总结改走 COM2 且
  `grep SYSCALL_DEBUG_WRITE` 在 ones 侧零命中。
- `DEV-012`：root 终止自述槽位落地（**最小片已实现 2026-12-13**）。按 `observability.md`
  的 `## Termination Report`：Kernel 在 bootstrap 建 4 页 RW/NX `memory_object`，映射进 root 且不装
  capability；`RPRT` attachment 交付 `address`/`capacity`；布局为 `u64 size` 在前、其后的 `size` 字节
  为自由文本，写方最后以 release 写 `size`，Kernel 在 root main thread 终止时 acquire 读一次，只校验
  `0 < size <= capacity - 8`，原文以 `zero.dump.root-report.experimental` section 带出。
  root 侧当前写"最后到达的阶段"（`stage=state` / `stage=lifecycle-verified` / `ready`），
  失败时因此能看到最后到达点而不只是一个十六进制退出码。未覆盖：跨 CPU 冻结协议仍是候选
  （只靠 main thread 终止线性化点保证"之后不再变"）；report 内容的 schema/verdict 仍归 producer
  与 host parser，本片只交付 transport、前缀、容量与 section 名。
  第一个非 production 消费者是模板 root（`user/root_template/`）：它证明“另一个 occupant 也能吃同一份
  启动描述并把话写进槽位”，由 `production-root-template-smoke` 断言。
- `DEV-013`：`audit_cookie` 全链退役（**已关闭 2026-12-13**）。它是 2026-10-11 把“内核嵌入 root 布局事实”
  拆掉之后留下的唯一关联值，定义处自己写明“只用于对账，不建立 authority”；实测它三个性质都不成立：
  值在两处硬编码（`root_image_binding.h` 与 `production_init.c` 各一份 `PHINIT01`）、不区分启动实例、
  exit record 里已有内核生成的 `process_identity` 承担同一件事（且创建者无法指定）。唯一按 cookie 值
  判断授权的地方是 `process_integration_smoke_child_debug_authorized()`——上一轮删 DEBUG_WRITE 时的残留，
  除单测外零调用者，本轮一并删除。
  随之删除：`include/kernel/root_image_binding.h`、`process_t->audit_cookie`、`quota_domain_t->audit_cookie`
  与其创建参数、`boot_attachment` 的 BASE 字段（payload 112→104B）、`PROCESS_INSPECT` 的描述符字段、
  各 `PROCESS_CREATE`/`QUOTA_DOMAIN_CREATE` 描述符槽位（改为 reserved，尺寸不变）、`spawn_request`/
  `supervisor_runtime`/`supervisor_exit_record` 的字段。退出记录 80B 布局不变，`audit_cookie` 槽位改为
  `reserved[2]`。
  *归因判据迁移*：root_bundle 的 9 个用例改用 `process_identity`（内核生成、不可伪造，判据变强），
  `process-inspect-cookie-bad` 变异构型改名为 `process-inspect-identity-bad`，翻转 identity 期望证明该判据仍然有效。
  *对账需求*：若将来要“把一份 dump 归属到某次启动”，内核已有 `boot_nonce`（`src/arch/x86_64/kernel/boot_nonce.c`，
  只进 dump、零 authority，fatal boot 时用户态还没跑，故这一半只能留在内核）；而“某个进程/某条记录我叫它什么”
  属于用户态自己的编号，不进内核。
  判据：`check repository` 19/19、`host-unittest` 4/4、`qemu-integration` 全绿、
  五个 production smoke 与 13 个 root-bundle 正/反例 profile 全 PASS。
- `DEV-014`：参考 root 的命名与瘦身（**已关闭 2026-12-13**）。`user/init/production_init.c` 是 root 槽
  的参考 occupant，不是产品 init；名字与内容都按这个事实重写：
  文件/nasm/ld 改为 `reference_root.*`，入口 `init_main` → `reference_root_main`，映像段
  `.text.production_init_start` → `.text.root_start`，内核布尔 `process->production_init_root` →
  `root_occupant`，诊断事件 `DIAGNOSTIC_EVENT_PRODUCTION_INIT_BEGIN` → `ROOT_IMAGE_BEGIN`，
  构建变量前缀 `PRODUCTION_INIT_*` → `ROOT_IMAGE_*`，artifact gate
  `check-production-init.py` → `check-root-image.py`（同时删掉恒为 `generic` 的 `PROFILE` 形参与
  `ADAPTER_INJECT_MASK` 形参，后者是 device-acceptance lane 的最后一个构建面）。
  *删掉的非必要内容*：COM2 槽位三个常量与 `supervisor_spawn`/`service_waitset_block` 里两处空分支、
  `provider_spawned`（只写不读）、`service_waitset_bind_result` 的假幂等 out-param（唯一调用者传入的
  两个 bool 恒为 false）、ld 脚本里 `debug_child`/`com2_child`/`vga_child` 三个已删成员的 `KEEP`。
  *未覆盖*：所有 gate 的构建都带 `ROOT_FIXTURE_EXIT_AFTER_READY=1`，所以 ready 之后的
  provider/client/重启编排在任何 gate 里都不执行——它既不能算“已验证”，也不该继续扩充；
  下一步只有两条路：加一条真跑该编排的 gate，或等 ones 接管服务编排后整段删除。
  判据：`check repository` 19/19、`host-unittest` 4/4、`qemu-integration` PASS、五个 production smoke
  全 PASS；`pytest tools/scaffold/tests` 584 passed（同时修掉两个把 helper 命名成 `test_dump` 导致的
  collection error）。
- `DEV-015`：integration 启动统一走 Root Bundle（**已定方向，待做，2026-12-20**）。目标：消除
  `QEMU_INTEGRATION_TEST` 的固定路径交付（`TEST.MF`/`RING3.BIN`，`environment.c`/`main.c`/`production_init.c`
  的 integration 分叉），integration lane 也经 LoadFile2 交付同一 Root Bundle envelope；test dispatcher/fixtures
  作为 integration-mode userspace 成员经同一首验证器/verified launch 路径启动（Kernel 不解析 test role、无
  test-only launch 入口），退役 kernel 侧 `integration_test_run`/runner 与固定路径捕获；QEMU 侧只换 bundle/initrd
  与结果 oracle，KARCH-010 的 result/diagnostic/transport 分离不变。前置：先完成 production 未隔离启动（EXTERNAL_ROOT
  从 VTD_DENY_ALL_ACTIVATION 解耦 + TRUSTED_UNISOLATED 路径）并取得真机结果。边界：不能只把固定路径文件塞进 bundle
  而保留 kernel test runner；迁移时同步 `integration_runner.py`、QEMU profiles、dump/completion 协议与相关 gate。
- `DSN-002` 可控执行环境、`DSN-003` 慢/坏设备 IO 边界：暂停，细节见 archive。
- ones `ONS-007-A1`：真实 ACPI 输入已由 `FWMW` window 交付；userspace table directory、
  private copy 和动态表身份仍未完成；
  顺序归 ones `PLAN.md`。
- Storage / partition、VFS、完整 Native Runtime：未激活，顺序见
  `doc/roadmap/storage-runtime-mainline.md`；本文件不复制远期阶段。
- 维护者已确认当前方向调整为：VT-d Stage 1B → xHCI USB HID 键鼠输入 → 单目标 NIC 最小收发包路径；
  Storage/partition、VFS 与 USB mass storage 暂不激活。`storage-runtime-mainline.md` 的长期 `CONFIRMED` 方向保留，不据此宣称存储阶段已完成。

### Device Graph 与 firmware provider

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


### VT-d Stage 1B

当前Stage 1A只证明无fault deny-all activation及失败矩阵。Stage 1B必须完成：

- `FSTS/FRI/PPF/PFO` 稳定drain与persist-before-ack实现已落并有host单测；QEMU 9.2.1 `qemu-integration-vtd-fault` 已覆盖真实次级AHCI DMA fault下的注入前 `PxCMD.ST/PxCI/PxSACT` 预检、Bus Master 开关与 readback、触发后 `PxCMD.ST=0` / `GHC.HR` bounded reset / idle readback / UC status readback、handler排空、EOI generation、mask/readback、APIC静默、final drain、unmask wait_quiet，以及同一 vector 的双 epoch delivery（每 epoch 至少一条匹配 RID/access/IOVA 的 fault、全部额外 record 同 requester 可解释、最终 50 ms bounded quiet window 无 late record 且 PPF/PFO=0）。
- fault epoch identity 由 fault runtime 的 `log.current_epoch` 拥有，生产 `unmask` 仅在 `FECTL.MASKED=1/PENDING=0` 的静默状态推进 epoch（handoff 线性化点），每条 fault record 记录所属 epoch，readiness/activation receipt 记录每 unit 的 `fault_epoch`；QEMU 双 epoch 验证两批 record 分别归属 epoch 1/2，且 handoff 前由 masked quiet/final drain 确认旧 epoch 无 pending record；该结果不等于真机VT-d/IRQ验证。
- overflow、drain failure和commit后hardware uncertainty已绑定现有activation authority/receipt及sticky fatal/quarantine终态；host 单测已覆盖 `first_error`/`quarantine_required`/`FATAL_STOP` 不可重开；`vtd-fault-fatal-only` 独立 fatal-stop lane 已验收production fault-handler的noreturn panic路径（QEMU 9.2.1 controlled-fatal-pass，panic symbol `vtd_fault_handler`），所有等待保留明确timeout和commit后fail-stop策略。

Stage 1B 已闭合；xHCI USB HID 最小 DMA/IRQ profile 已冻结（2027-01-01），allowing-domain
runtime 候选契约（`doc/implementation/vtd-allowing-domain.md`）、host-only 生命周期状态机、
runtime backend 适配层及 `vtd.c` production ops 已形成；QEMU xHCI probe lane 已实际完成
allowing domain 下的 controller reset、command/event ring、No-Op Command、真实 MSI-X 向量
中断（event type=33 code=1，irq=1）和 Bus Master/route 撤销顺序。该 lane 仍是 Zero test-only
probe，由 10 个虚拟 DMA 页验证通用机制；xHCI controller reset、rings/DCBAA/ERST、slot/EP 和
HID 解析已作为 ones userspace driver host core 实现（尚未接真实 BAR/DMA/IRQ）；typed DMA
mapping token 已有 host-only 候选（domains/requester/object/IOVA binding、stale token 与
direction 校验），但尚未与 production claim/requester generation 接线。host-unittest 74/74。
lease 的进程 finalizer 异常退出回收已补上；`DEVICE_LEASE WAIT_IRQ` 已提供单 lease
单调 MSI-X/MSI 序号等待（驱动 xHCI wait_event 已实际阻塞在此，QEMU 路径通过；真机
`8086:a2af` 无 MSI-X capability，已通过单 vector MSI route 实测鼠标中断与滚轮）；
`MSIX_ROUTE` 在 MSI-X 缺失时回退到单 vector MSI。USB HID report 已跨 endpoint
进入独立 client 进程并接入通用 input broker；真机验证使用临时 iGPU pass-through /
RMRR-bypass 诊断内核；生产 fail-closed 真机启动现已由 boot RMRR-preserve 与 device_lease
RMRR 映射验证通过 activation/root 启动（见 `doc/roadmap/boot-rmrr-preserve.md`），
igfx 驱动已在 `igfx_gen9_display_open()` 内通过 device_lease 接管自己的
VT-d domain；boot preserve domain context 替换后的 retire/表页回收已接入
allow 成功路径（失败保留 entry），xHCI 与 igfx 真机路径均已验证。
尚无通用 waitset IRQ source、多向量队列或多等待者广播。

### Scaffold 与供应链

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


## 不做清单

- **不做：签名 / keyring / generation 的完整 anti-rollback。** 理由：`doc/roadmap/storage-manifest-bootstrap.md`
  已写它"等待 Secure Boot/TPM 或等价外部不可回滚状态"；现在落地是给尚未存在的 key 分发故事建机制。
  进入条件：出现真实的 key 分发与 rollback 需求。
- **不做：强制首验证器、外层authenticated root policy与后续verified launch签发链。**
  理由：KARCH-007/012不要求这些机制，不是"暂时没实现"；root是否验证成员由其自行决定。
  重新进入条件：出现真实需求并明确修订职责，不以"完整实现"为由恢复旧前置。
- **Kernel不做：Root Bundle的member policy、依赖解析、service选择。** 理由：KARCH-012将其交给root自行处理，不要求首验证器。
- **本轮Root迁移不做：device / storage / VFS / driver bundle。** 这是当时切片的范围排除，不是项目永久不做；
  长期阶段由各专题roadmap拥有，当前不将其复制成执行队列。
- **不做：`include/service/**` 的搬迁。** 理由：已登记为 service public contract
  （`doc/abi/lifecycle.md:199-204`），有既定的"迁入 component-owned SDK"计划且要求许可证审计先行；
  抢跑会让两侧都失去 owner。
- **Kernel不做：ELF成员装载器。** Kernel不规定binfmt，成员由root处理；R5同时将首个映像的格式判据移到描述生产者。
- **已收敛：root 映像的第二 occupant 不再是绕过 gate 的 playground。** 它已更名为模板 root
  （`user/root_template/`），只做“吃同一份启动描述 → 往终止自述槽位写一句话 → 干净退出”，
  由 `production-root-template-smoke` 断言（启动、`main_status=0`、report record 恰好一次）。
  这条 lane 不借用 production init 的 gate 结论，但也不再无判据地存在。

任何一条要动“不做清单”里的项，先写明真实需求与职责变更理由。

## ID 索引

| ID | 状态 | owner |
|---|---|---|
| DSN-001 | PROPOSED | `doc/roadmap/dsn-001-execution-permit.md` |
| DSN-002/003 | 暂停 | `doc/archive/2026-10-todo-history.md` |
| DSN-004 | 收口 | `doc/roadmap/device-authority.md` |
| RT-003 | 暂停 | archive |
| R1..R5 | 历史 | archive |
| DEV-001..008 | 候选 | 各自 owner 或 archive |
| DEV-015 | 已定方向，待做 | `doc/status/current_todo.md`（本条） |
| P7（退休协议） | 协议已裁决，未实现 | `doc/roadmap/device-authority.md` |
