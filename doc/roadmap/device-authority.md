# 设备 authority 与派生设备

状态：`PROPOSED`（待维护者确认；未确认前不改公共记录格式与 claim 契约）

本文分三层：**不变量**、**落地前置**（当前机制不具备）、**独立缺陷**（已发现但不属于本专题）。
本文已经过四份分项复审（P2/P3/P4/P6）与一份全局一致性复审；未实现的条目不得当作现状引用。

## 要解决的矛盾

- 不同总线可以相互桥接：PCI 控制器后面可能挂着 USB、SATA、Thunderbolt 设备。如果把每一层设备都当作
  一等公民塞进内核 catalog，内核就要理解每种总线协议、处理热插拔、维护多层 locator。
- "谁能说平台上有这个设备"和"谁有权把设备给某个进程"是两件事。目前两者都由同一组 catalog right 表达，
  等于"能看见就能提议"。
- 通用设备 registry 属于 userspace。Kernel 不消费它，但它仍可能被某个 userspace 服务当成"设备存在"的证明。
- VT-d 的观察单位是 requester，即控制器。下游设备共享控制器的 RID，IOMMU 看不见它们。

## 术语与角色

    firmware provider    固件证据适配器（ACPI、DT、UEFI handoff、hypervisor）。可多；
                         见 `roadmap/device-graph.md`。提供证据，不发布设备。

    discovery authority  把物理设备描述发布进 catalog 的唯一权限。bootstrap 时安装给
                         production process，由它作为最终 holder（拓扑 A）。

    device_manager       受权管理域内的 userspace driver-orchestrator。创建 INERT child、
                         申请 claim、验证 READY 并发布 service；持有不可转授的 manager authority。
                         见 `roadmap/device.md`。

    driver               被 manager 创建并接收 claim 的 INERT child，运行后成为设备服务。

    physical device      平台可直接寻址的设备。locator 只有两类：
                           PCI_FUNCTION  segment/bus/device/function
                           LEGACY_IO     I/O 端口范围（如 COM2 的 0x2f8..0x2ff）
                         只有物理设备进入 Kernel catalog。

    derived device       位于某个物理设备（或其 driver）之下、只能通过该 driver 访问的设备。
                         例：xHCI 控制器下的 USB 键盘。它不是虚拟设备，是真实硬件；
                         不进入 Kernel catalog，只存在于 driver 命名空间，并携带 parent 链。

## 不变量

D1 catalog 只有一个发布 authority、一个 catalog generation。不存在"每个 provider 一个 catalog"。
   另有三个互不覆盖的 generation owner：catalog generation（domain 计数器）、device generation
   （单条描述）、`dmar_generation`（DMAR 拓扑，属 VT-d）。记录可以携带后两者作为快照时间戳；
   catalog 不合并、不重编号它们。`device-graph.md` 的 reconciliation shard revision 与本条无关。

D2 发现 authority 在 bootstrap 时直接安装给 production process，由它作为最终 holder。
   rights 不含 `CAP_RIGHT_DUPLICATE` / `CAP_RIGHT_TRANSFER`，flags 不含 `CAP_ENTRY_DELEGATABLE` /
   `CAP_ENTRY_TRANSFERABLE`，因此不可复制、不可委派、不可转交；任意时刻只有一个 owner。
   当前安装路径已满足（rights ⊆ MASK、flags = 0），不需要改掩码或 move 前置。
   配置空间窗口与 locator/binding 的安装沿用同一形态，不得为它们新增可转授或可复制的 right。
   holder 终止时 dependency 触发吊销，catalog 随之销毁；这是 D10 的 fail closed，不是副作用。

D3 平台基线内的总线，其拓扑应由发现 authority 在不认领任何设备的前提下探明。
   只能由 driver 发现的总线（USB 下游、Thunderbolt 链等）不进入 Kernel catalog，走派生设备路径。
   落地前置见 P2。在 P2 落地前不存在 userspace 发布方（COM2 由 Kernel 在 `main.c` 发布，
   graph 路径只被单测使用），本条的 evidence 尚无生产触发者。
   Kernel 保留两项**非发布用途**的配置空间访问：DMAR requester 解析所需的有界枚举，
   与 locator 复核（单条 BDF）。二者不是 discovery，不得扩展为全平台扫描，也不得作为发布证据来源。
   本条提议取代 `device-graph.md` 的"PCI 发现保留一个 kernel trusted scanner"；确认前该条仍有效。

D4 派生设备不进入 Kernel catalog，也不产生新的 Kernel 资源 authority。
   它由拥有其父设备的 driver 维护，携带 parent 链；出现、消失、重新枚举都是 driver 事件。

D5 物理设备的授予由 device_manager 发起，Kernel 验证：
   manager 的不可转授 manager authority、目标进程的 construction/install authority、目标处于 INERT、
   资源与 claim 边界，以及 `PCI_FUNCTION` locator 的 requester 隔离事实（P6）。
   `LEGACY_IO` 在 claim 期显式记为 not-applicable，不静默跳过。
   Kernel 没有"driver"这一身份，也不应假装有。
   普通用户进程没有 claim right；它与设备的关系是持有 driver 端点 capability 并调用其协议。

D6 Kernel 不消费通用设备 registry，也不为其定义 ABI。registry 的格式与语义属于 userspace。
   Kernel 的物理设备事实只来自 catalog，因此 registry 不因 Kernel 契约而成为第二 authority；
   但某个 userspace 服务若把它当成存在性证明，仍会在事实上制造第二 authority——那是该服务的设计错误。

D7 locator 是标识符，不是验证结论。每条 locator 带 kind；evidence 由 Kernel 在 publish 时计算：

       evidence = KERNEL_VERIFIED      Kernel 按 kind 独立复核通过
       evidence = PROVIDER_ATTESTED    没有可独立复核的对象，由 authority 担保

   `PCI_FUNCTION` 的复核是 Kernel **内部直读**配置空间（`pci_read_config_segment`，不经 cached fact、
   不经 CF8 fallback），要求该 BDF 落在某个 MCFG allocation 内，比对 vendor/device/revision/class/
   subclass/prog_if；不匹配或不在 allocation 内即拒绝发布。
   evidence 是**发布时刻的观测**，不是持续事实，不因 revalidate 刷新。
   `LEGACY_IO` 只能是 `PROVIDER_ATTESTED`；其区间必须恰好等于该记录中某一个 PIO resource 的
   `[base, base+length)`，否则拒绝（PIO resource 是 authority owner，locator 是 identity owner）。
   不存在 "NONE" 这种 locator；没有地址的设备不应被发布。
   DMA 事实（requester_id、unit_index、explicit_scope、direct_root_endpoint、`dmar_generation`）的 owner
   是 DMAR/VT-d；provider 不得提交，catalog 只保存 Kernel 派生的快照。claim 期只验证该快照与当前
   VT-d 拓扑同 generation，不重新建立该事实。
   `class_identity` 是匹配提示，不是 evidence。
   claim backend 对具体设备类型的常量校验（例如 COM2 的 PIO/IRQ 值）是类型判定，与 locator 复核不是
   同一事实；两者不合并。
   落地前置见 P3。

D8 VT-d 自 `TE` 起、在 deny-all 覆盖下拒绝该 requester 的 DMA。它不覆盖 `TE` 之前，也不覆盖 CPU 侧；
   下游设备不获得独立隔离，其可达内存上界等于控制器 requester；对下游的限制是 driver 协议层策略，
   不是硬件隔离。
   未被任何 DRHD scope 覆盖的 requester 不在 deny-all 覆盖内：其 DMA 不经过 IOMMU，必须拒绝其 claim，
   不得当作已隔离。"平台无 DMAR"与"无唯一 owner"必须用可区分错误码表达。

D9 locator 与 identity 的绑定在同一 catalog generation 内不可原地改变；改变只能先 remove 再重新发布。
   同一 identity、locator 不变、generation 递增的发布是**更新**，不是冲突。
   冲突判定：同 locator、不同 identity → `-EEXIST`；同 identity、locator 变化 → `-EEXIST`。
   `PCI_FUNCTION` 按 segment + BDF 相等；`LEGACY_IO` 按区间重叠，范围是全平台 64K PIO 空间。
   跨 kind 的同一物理设备重复描述（PCI 功能 + ISA 兼容解码）是非目标，不承诺检出。
   落地方式是**保留 identity 作为记录键**，在 publish 追加上述 locator 冲突拒绝；不得把记录键替换为
   locator。catalog 不做跨记录资源区间排他：MMIO 由 physical_resource_registry 租约保证，
   `LEGACY_IO` 的独占由 locator 唯一性保证，PIO 目前没有区间仲裁——不得写成已有。

D10 发现 authority 不可用时，平台没有描述：catalog 被吊销，配置空间窗口一并拆除，所有 claim 失败。
    不得留下"能读配置空间但无发布权"的状态。当前只有吊销路径，没有"冻结"状态。

D11 配置空间窗口是独立对象，不由 catalog 持有；生命周期与 discovery authority 绑定：
    authority 吊销或 holder 终止时一并拆除，close 立即拆除映射。
    Kernel 从每个 MCFG allocation 派生一个只读窗口（identity = segment/start_bus/end_bus，
    不是 device locator；index 只是 bootstrap 选择器），bootstrap 时安装给 production process。
    DESCRIBE 返回 segment/start_bus/end_bus 与长度，不返回物理基址；MAP 使用调用者提供的 VA。
    映射必须 UC、只读、NX，范围严格等于该 allocation；256MB 级 allocation 必须分块安装，
    不得在关中断临界区内一次装完。
    窗口不提供写路径，但"只读"只由窗口 PTE 保证；MCFG allocation 还必须登记为 protected interval，
    否则经 claim MMIO 仍可能取得同一物理区间的 RW 映射（当前未登记）。
    窗口把配置读故障面移到 ring 3：#MC 是 panic 而非进程终止，因此窗口不是 containment。
    窗口只覆盖 MCFG allocation；未覆盖的 segment 0 总线仍可由 Kernel 内部 CF8 路径读到，该路径仅供
    Kernel 使用，不是 evidence 来源。
    BAR 编程与 bus master 所需的配置写不在窗口内，另立裁决。

## 落地前置

| ID | 缺什么 | 证据 | 解锁 |
|---|---|---|---|
| P1 | 已消解：拓扑 A，production process 即最终 holder，现有安装已满足 D2 | — | — |
| P2a | 导出 MCFG allocation 事实；把每个 allocation 登记为 protected interval | ecam_allocations 为 static；MCFG 从未 `physical_resource_registry_protect` | D11 |
| P2b | 窗口对象与 OPEN/DESCRIBE/MAP；分块安装；close/吊销即拆 | 无对象、无 syscall；新 kobject 类型须避开内部编号 29 | D11 |
| P3+P4 | locator 记录（新 epoch）+ identity 保留为记录键 + publish 追加 locator 冲突拒绝 | `discovery.c` 无 locator 字段；`find_slot` 按 identity | D7、D9 |
| P5 | authority 绑定 bundle 的 main process，不是 bundle policy 选择 | `production_init.c` → `catalog_bootstrap.c` | 记录性，不阻塞 |
| P6-0 | arch adapter + host stub（core 不直接依赖 vtd） | `vtd_requester_audit()` 无调用者且被 host 构建排除 | P6 |
| P6-1 | commit 期审计：PCI_FUNCTION 必须通过、LEGACY_IO 显式 N/A、transient/permanent 分开 | claim 无地址入参；审计入口不查 runtime ACTIVE | D5 |
| P6-2 | 记录 binding 与审计结果交叉校验；singleton 改用内核组键 | 组键当前取自 provider 字段 | D7、D8 |
| P6-3 | proposal 流新增 REQUESTER_EVIDENCE 记录（需 P3 epoch） | proposal 在 propose 期封存 | 可观测性 |

P3 与 P4 必须合成一个变更：单独落 P3 则 D9 不成立，单独落 P4 则要造影子 locator。
P2a 与 P6-0 可以并行且零行为变化；P2b 不阻塞 P3 的代码，但阻塞其生产证明（没有窗口就没有发布方）。
P6-1/P6-2 依赖 locator kind 与 Kernel 派生 binding；P6-3 依赖 epoch。

## 独立缺陷（不属于本专题，不得并入）

- `g_pci_topology_generation` 恒为 1、`pci_function_fact.incarnation` 恒为 1
  （`pci.c` 只在初始化时置值）。所有基于 generation/incarnation 的 STALE 检测目前是空转。
- `vtd_requester_audit()` 在 IRQ-off 自旋锁内做全量快照捕获，目标缺失时还会整机 MCFG 枚举。
- `device_discovery_remove()` 没有调用者；16 个 slot 用尽后 publish 永久 `-ENOSPC`。
- `dmar_ahci_d2_binding()` 没有生产调用者，硬编码 QEMU AHCI。

## 为什么拓扑 A

唯一性靠结构而不是靠规则：authority 在 bootstrap 只安装一次，没有第二个持有者，也没有转交路径。
代价是单点：该系统进程退出即平台失去描述与授予能力，与 D10 的 fail closed 一致；描述与授予同在
一个失败域，没有互相制衡。但 Kernel 本来就无法验证描述完整性，制衡只存在于 userspace 进程之间。
解除条件：出现第二个真实 policy domain 时重新裁决 D2 与 holder 拓扑。

## 为什么禁止多个发现 authority

多个 authority 会引入 generation 协调、重复描述、资源域重叠与仲裁者，成本全落在 Kernel 上。
注意区分：**多个 firmware provider 是允许的**（`device-graph.md` 已确认），它们只是证据来源；
"唯一"的是发布 authority。
解除条件：出现第二个真实发布方、能划出互不重叠的资源域、且 generation 协调有明确 owner。

## 与其它文档的关系

- `roadmap/device.md`：device_manager 的不可转授 manager authority 与 INERT child 模型；D5 服从它。
- `roadmap/device-graph.md`：firmware provider 可多；D1/D3 只针对发布 authority，并提议取代其中
  "kernel trusted scanner" 一条；确认前以 device-graph 为准。
- `architecture/kernel-architecture.md:31-32` 禁止 Kernel 保存"设备目录"。本文的 catalog 只有
  固定上限的有界 claim 事实（identity/locator/资源摘要/generation），无策略、无匹配、无 driver 选择；
  它服务于 claim 验证，不构成该条禁止的目录。
- `implementation/vtd-deny-all-activation.md`：VT-d 覆盖范围以该文为准；D8 只是转述。
- `implementation/platforms/x86_64/baseline.md`：哪些总线在基线内。

本文裁决职责与不变量；凡需改记录格式或 syscall 的条目，只有在实现层与 ABI epoch 变更落地后才生效。

## 失败语义

- 发布被拒：locator 无法复核、BDF 不在 MCFG allocation 内、`LEGACY_IO` 与 PIO resource 区间不等、
  同 locator 冲突、locator↔identity 绑定被改变、authority 不匹配 → 拒绝该条，不静默降级。
- 授予被拒：manager authority 不足、目标不是 INERT、资源不匹配、requester 未被任何 DRHD 覆盖
  （永久拒绝）、VT-d 拓扑 generation 与记录不符（拒绝，不重试）→ claim 失败。
- authority 失效：见 D10（吊销，不冻结）。

## 对用户态的期望（guideline，非契约）

- 条目描述"谁提供什么、怎么找到它"，不描述"平台上有什么硬件"。
- 条目携带 provider 身份与 generation；查询者必须能判断条目是否过期。
- 查询返回端点或服务标识，不返回资源权利；资源权利只能来自 claim。
- 派生设备的条目必须带 parent 链，且不得声称独立于父设备存在。
- registry 不做访问策略；条目消失不等于设备消失。
- registry 的具体形态由 userspace 自行决定。

## 本版采用的取值（待确认；改了要同时改下层）

1. 窗口生命周期绑 authority：close 或 holder 终止即拆除，不留下"能读配置但无发布权"的状态。
2. `private_binding` 退出 publication 输入，改为 Kernel 派生 binding（`dmar_generation`、requester、
   unit、scope、singleton）；provider 不再提交 DMA 事实。
3. PCI 身份 property 在新 epoch 删除，统一由 locator payload 承载，避免同一事实两个来源。
4. `class_identity` 本 epoch 不作内核派生，只作匹配提示；`KERNEL_VERIFIED` 只覆盖配置空间读回比对，
   不覆盖"这台是 UART"这类语义。
5. claim 期不做当前硬件回读，接受"发布时刻观测 + generation 等值"；TOCTOU 限制在 D7 写明。
6. `LEGACY_IO` 本 epoch 只允许恰好一个 PIO resource，且与 locator 区间相等；多窗口设备不表达。
7. `REQUESTER_EVIDENCE` 记录暂不进入 proposal 流，列为 P6-3 / 下个 epoch 的候选。
8. "requester 未被覆盖"本阶段用 `-ENOTSUP`，与"平台无 DMAR"的 `-ENODEV` 区分；此取值是临时的。

## 未定项

- 派生设备的对外标识与匹配属性格式；它不进入 Kernel ABI。
- 窗口在第二个 policy domain 出现时如何按域切分（当前等于全平台只读）。
- catalog 是否需要资源区间排他（D9 已明确当前不做）。
- 若将来按解除条件引入 move：旧 holder 的 scan/view 与窗口是否失效、吊销权归谁，
  都需要随 move 一起重新裁决。
