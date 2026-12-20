# 设备 authority 与派生设备

状态：`PROPOSED`（D12 退休协议已确认 2026-10-25；其余待确认；未确认前不改公共记录格式与 claim 契约）

方向变更候选：内核只做资源仲裁、设备描述归用户态注册表（`kernel-resource-arbitration.md`，
方向已于 2026-11-15 确认，机制待定）。本文其余内容描述当前实现与已知缺陷，迁移完成前仍是现状事实。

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

    driver-orchestrator  已拆分（2026-11-15）：匹配归驱动自己，创建 INERT child 与派生 grant 归 root，
                         申请 claim、验证 READY 并发布 service；持有不可转授的 manager authority。
                         见 `roadmap/device.md`。

    driver               被 manager 创建并接收 claim 的 INERT child，运行后成为设备服务。

    physical device      平台可直接寻址的设备。locator 有三类：
                           PCI_FUNCTION     segment/bus/device/function
                           FIRMWARE_DEVICE  _HID + _UID（如 COM2 的 PNP0501/2）
                           （LEGACY_IO 已退役：它用端口范围当设备身份）
                         只有物理设备进入 Kernel catalog。

    derived device       位于某个物理设备（或其 driver）之下、只能通过该 driver 访问的设备。
                         例：xHCI 控制器下的 USB 键盘。它不是虚拟设备，是真实硬件；
                         不进入 Kernel catalog，只存在于 driver 命名空间，并携带 parent 链。

## 不变量

D1 catalog 只有一个发布 authority、一个 catalog generation。不存在"每个 provider 一个 catalog"。
   另有三个互不覆盖的 generation owner：catalog generation（domain 计数器与每条记录的
   topology_generation）、device generation（单条记录的 revision，按 locator 单调）、
   `dmar_generation`（DMAR 拓扑，属 VT-d）。`device-graph.md` 的 reconciliation shard revision 与本条无关。
   incarnation 是住户 epoch，不是 generation，见 D9，不属于这三个 owner。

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
   Kernel 保留两项配置空间访问，不属于全平台 discovery：DMAR requester 解析所需的有界枚举，
   与 locator 复核（单条 BDF）。二者不得扩展为全平台扫描；有界枚举不得作为发布证据来源。
   本条提议取代 `device-graph.md` 的"PCI 发现保留一个 kernel trusted scanner"；确认前该条仍有效。

D4 派生设备不进入 Kernel catalog，也不产生新的 Kernel 资源 authority。
   它由拥有其父设备的 driver 维护，携带 parent 链；出现、消失、重新枚举都是 driver 事件。

D5 物理设备的授予由 root 发起（不再经 device_manager），Kernel 验证：
   manager 的不可转授 manager authority、目标进程的 construction/install authority、目标处于 INERT、
   资源与 claim 边界，以及 `PCI_FUNCTION` locator 的 requester 隔离事实（P6）。
   `FIRMWARE_DEVICE` 在 claim 期显式记为 provider-attested，不静默跳过。
   Kernel 没有"driver"这一身份，也不应假装有。
   普通用户进程没有 claim right；它与设备的关系是持有 driver 端点 capability 并调用其协议。

D6 Kernel 不消费通用设备 registry，也不为其定义 ABI。registry 的格式与语义属于 userspace。
   Kernel 的物理设备事实只来自 catalog，因此 registry 不因 Kernel 契约而成为第二 authority；
   但某个 userspace 服务若把它当成存在性证明，仍会在事实上制造第二 authority——那是该服务的设计错误。

D7 locator 是标识符，不是验证结论。每条 locator 带 kind；evidence 由 Kernel 在 publish 时计算：

       evidence = KERNEL_VERIFIED      Kernel 按 kind 独立复核通过
       evidence = PROVIDER_ATTESTED    没有可独立复核的对象，由 authority 担保

   `PCI_FUNCTION` 的复核是 Kernel **内部直读**配置空间（`pci_read_config_segment`，不经 cached fact、
   不经 CF8 fallback）：要求该 BDF 落在某个 MCFG allocation 内且应答有效；读到的 vendor/device/
   revision/class/subclass/prog_if 由 Kernel 记入 evidence。发布方不提供这些字段，所以没有"与声明比对"
   这一步；与已有记录比较只用于分类 update/replacement（不同即换代）。
   evidence 是**发布时刻的观测**，不是持续事实，不因 revalidate 刷新。
   `FIRMWARE_DEVICE` 只能是 `PROVIDER_ATTESTED`：Kernel 没有 AML 解释器，读不了 `_HID`/`_UID`/`_CRS`，
   只能校验 HID 是 8 字节可打印 ASCII、UID 与"是否声明过 `_UID`"自洽、PCI 字段为空。
   该设备在固件里是否真的拥有这些资源由发布方的 uACPI 结果担保，Kernel 不作此声明。
   端口、MMIO、IRQ 全部只出现在 resources 里；identity 由 Kernel 从 locator 派生（`low` = HID，
   `high` = kind<<32 | UID），发布方不提供。
   不存在 "NONE" 这种 locator；没有地址的设备不应被发布。
   DMA 事实（requester_id、unit_index、explicit_scope、direct_root_endpoint、`dmar_generation`）的 owner
   是 DMAR/VT-d；provider 不得提交，catalog 只保存 Kernel 派生的快照。claim 期只验证该快照与当前
   VT-d 拓扑同 generation，不重新建立该事实。无 DMAR 或未启用隔离时，该快照不是隔离前提，设备组按 KARCH-015
   归类为 `TRUSTED_UNISOLATED`，claim 不因此被拒。
   `class_identity` 是匹配提示，不是 evidence。
   claim backend 对具体设备类型的常量校验（例如 COM2 的 PIO/IRQ 值）是类型判定，与 locator 复核不是
   同一事实；两者不合并。
   落地前置见 P3。

D8 隔离模式下，VT-d 自 `TE` 起在 deny-all 覆盖下拒绝该 requester 的 DMA；它不覆盖 `TE` 之前，也不覆盖 CPU 侧；
   下游设备不获得独立隔离，其可达内存上界等于控制器 requester；对下游的限制是 driver 协议层策略，不是硬件隔离。
   未被任何 DRHD scope 覆盖的 requester 不在 deny-all 覆盖内：隔离模式下必须拒绝其 claim，不得当作已隔离；
   未隔离模式（KARCH-015 `TRUSTED_UNISOLATED`）下该 requester 属受信 TCB 路径、设备组按 KARCH-015 归类并显式登记
   authority 归属，只能授予 root/userspace 策略显式授权的受信 driver，不声称隔离。"平台无 DMAR"与"无唯一 owner"必须用可区分错误码表达。

D9 locator 表示位置，是槽位键；identity 由 Kernel 从 locator 派生，发布方不提供。
   generation 与 incarnation 都由 Kernel 分配，均 per-locator 单调、永不回退/重置：
   - generation  记录 revision：任何被接受的 publish 递增；用于 view 快照与
                 remove/replacement（P7）的乐观并发。
   - incarnation 住户 epoch：每个 locator 首次进入 LIVE 时为 1；P7 落地后每次从无 LIVE 变为 LIVE
     （含从 RETIRED 装入新住户）递增，永不复用。本 epoch 不实现 remove/replacement，每个 locator
     只发生一次占用，因此恒为 1；claim 绑定它。
   记录读取用 `(locator, generation)`；claim 绑定 `(locator, incarnation)`，提交时再校验 state、
   locator、generation、incarnation、topology_generation 与 private_binding。generation/
   topology_generation 只用于拒绝跨 update 的在途 claim，不参与排他，也不用于已成立 claim 的有效性；
   claim 成立前（提交与 manifest 解析）会校验它们，成立后不再校验。
   claim 的归属与撤销都以 `(locator, incarnation)` 为键；singleton 去重使用 locator + incarnation +
   `private_binding.group_generation`，不再用 generation。
   更新 = 无 replacement 声明、evidence 不变、resources 不变，只改描述属性；generation 与
   topology_generation 递增，incarnation 不变，不撤销 claim。resources 变化必须换代，不得借"更新"
   换资源。
   换代 = 发布方显式声明 replacement（任何 kind），或 Kernel 发现 evidence 与当前记录不同；
   incarnation、generation 与 topology_generation 都递增，旧记录进入 RETIRING，按 D12 撤销旧
   incarnation 的全部 claim 后，新记录才 LIVE。publish 进 RETIRED/空槽同样建立新住户，incarnation
   递增。
   evidence 相等不证明同一住户（同型号换卡不可检出）；Kernel 只保证"声明换代就撤旧 effect"，
   不保证"没声明就没换"。固件身份只能靠显式声明。
   换代与 remove 本 epoch 不实现，一律 `-ENOTSUP`；协议见 D12 与 P7。P3 系列只做首次 publish 与
   update，不实现 remove——当前没有 publish syscall（P3b 加），`device_discovery_remove` 返回
   `-ENOTSUP` 且不撤销任何 effect。
   唯一性：同一 locator 只允许一个 LIVE/RETIRING/QUARANTINED 记录；PCI 按 segment+BDF 相等，
   FIRMWARE_DEVICE 按 (HID, UID) 相等。跨 kind 的同一物理设备（PCI + ISA 兼容解码）是非目标。
   实现：槽位键改 locator（P3a 已完成）；墓碑保留 generation/incarnation floor，P7 落地后下一次
   publish 的 generation 与下一次占用的 incarnation 各取 floor+1，永不回退/重置，scan 只返回 LIVE；
   任何被接受的 publish 递增 `publication_ticket`
   （scan 可见性）与 topology_generation（快照/在途 claim 失效）；replacement 额外递增 incarnation。
   catalog 不做跨记录资源区间排他：MMIO 由 physical_resource_registry 租约保证，PIO 由
   `pio_lease` 独占租约保证（T-LIO-1 已实现），固件设备的身份唯一性由 locator 相等保证。

D10 发现 authority 不可用时，平台没有描述：catalog 被吊销，配置空间窗口一并拆除，所有 claim 失败。
    不得留下"能读配置空间但无发布权"的状态。当前只有 catalog 整体吊销，没有"冻结"状态。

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

D12 退休/换代协议（已确认 2026-10-25；本 epoch 不实现，remove/replacement 一律 `-ENOTSUP`）：
    1. 前置：remove 与 replacement publish 必须携带期望的 generation；在 domain->lock 内与当前记录
       比较，缺失或不匹配返回 `-ESTALE`。不得先置 RETIRING 再比较，否则并发 update 会让 remove 退掉
       它没观察到的 revision。
    2. 退休开始后该 locator 不再接受新 claim；已在途的 claim（含已注册未发布）必须被 gate 住，
       不能出现"effect 已撤、cap 后装"。
    3. 撤 effect 顺序：DMA block（若已引入 per-requester 授权）→ IRQ mask/retire → quiesce →
       拆 MMIO → 停 PIO → 释放 lease；同一 locator 只做一次设备级 teardown。
    4. 旧 effect 全部撤完前不得安装新住户；新记录 LIVE 前 incarnation 必须递增。
    5. 永久失败进入 QUARANTINED，该 locator 拒绝新 publish/claim；只有 catalog kill 能清除。
    线性化点：
    - (a) 在 domain->lock 内比较期望 generation、置 RETIRING、递增 topology_generation 与
      publication_ticket；在同一 domain->lock 持有期内取 claim_lock，按 `(locator, incarnation)`
      快照 claim 清单并对每项 kobject_try_get；已注册未发布 claim 的 publication_gate 由 1 置 2。
      清单与引用存放在 locator 的 RETIRING 状态里，跨 syscall 重试保持，不得放在 syscall 栈上。
    - (b) 只对已发布（gate=3）的 claim 调用 revoke；gate=1 的已在 (a) 置 2，留给 commit 路径在发布
      后自行撤销；gate=0（已 abort）与 gate=2 的不再调用 revoke，等待其变为 RELEASED。不得对
      STAGED claim 直接 revoke——STAGED 被置 REVOKING 后，其 commit 的 STAGED->ACTIVE 会失败并
      panic。全部捕获 claim 变为 RELEASED 前不得进入 (c)。
    - claim 注册/发布点按 domain->lock → claim_lock 持锁，复查 state==LIVE、incarnation 与
      publication_gate；只取 claim_lock 不够，因为状态由 domain->lock 保护。
    - transient（`-EBUSY`/`-EINPROGRESS`）保持 RETIRING；remove 用同一期望 generation 重试，
      replacement 用同一 locator + 期望 generation 的 publish 续跑。locator 处于 RETIRING 时其他
      publish 返回 `-EBUSY`。
    当前能力：IRQ mask/retire、MMIO unmap、lease release、单 claim control revoke、publication_gate
    （catalog kill 用）已有；quiesce 只有 COM2 backend；per-RID VT-d block 没有；没有按 locator 索引
    的自动 revoke；claim 注册点没有状态检查，且只取 claim_lock（未取 domain->lock）；退休路径尚未
    复用 publication_gate。
    cap 语义：resource cap 不吊销，操作返回 `-EKEYREVOKED`；manager 的 control/receipt cap 必须保留到
    terminal state 被读走。不得把"cap 被吊销"写成现状。
    revalidate 分两类：(i) view 快照：present（当前即 LIVE）、locator、generation、incarnation；
    (ii) claim 建立/提交：state==LIVE、locator、generation、incarnation、topology_generation 与
    private_binding。generation/topology_generation 只约束 claim 成立；claim 成立后不再校验，update
    不撤销已成立 claim。当前 view 谓词有 present/generation/incarnation，snapshot 谓词有
    present/generation/incarnation/topology_generation/private_binding；P7 必须补 state==LIVE。
    锁序：domain->lock → claim_lock；注册点必须按这个顺序持锁后复查。
    当前实现事实（2026-11-14 实测，不是新裁决）：claim 的 authority 生命周期绑在
    **target process** 上（`claim_authority.c` 的 `lifetime_anchor_bind(&target->lifetime_anchor…)`）。
    target 终止即触发 revoke（fault 6），端口租约与 IRQ 随回收；因此"设备端口仍被占据"的
    负例必须在 target 存活时观察，driver 退出后端口已经可用。重试用同一 `request_identity`
    再 propose 会得 `-EEXIST`（失败提案的身份不复用）。

## 落地前置

| ID | 缺什么 | 证据 | 解锁 |
|---|---|---|---|
| P1 | 已消解：拓扑 A，production process 即最终 holder，现有安装已满足 D2 | — | — |
| P2a | 把每个 MCFG allocation 登记为 protected interval（allocation 事实导出留给 P2b 的消费者） | 已完成（2026-10-24）：`pci_init_ecam` 在 UC direct-map 后逐条 protect，失败即 panic；host 无 MCFG fixture，guest isolation lane 证明启动不受影响 | D11 |
| P2b | 窗口对象与 OPEN/DESCRIBE/MAP；分块安装；close/吊销即拆 | OPEN/DESCRIBE/MAP/UNMAP 4K/2M 已实现，close/catalog dependency 拆 PTE；全窗口与部分 2M 回滚已联调 | D11 |
| P3a | locator 记录（epoch 2）+ 槽位键改 locator + identity 内核派生 + generation/incarnation + view/snapshot/manifest 带 locator+incarnation + claim 键改 `(locator, incarnation)` | 已完成（2026-10-24）；PCI 发布仍 `-ENOTSUP`，`private_binding` 仍为输入 | D7、D9 |
| P3b | publish syscall + update 分类（evidence/resources 相等校验，变化即 `-ENOTSUP`）+ PCI 配置空间复核 + `private_binding` 改为内核派生 | publish syscall、FIRMWARE_DEVICE/PCI_FUNCTION locator 复核、Kernel BAR sizing/resource、PCI MMIO claim backend 的 prepare 已实现；ones VGA claim 和 P7 未完成 | D7、P6 |
| P7 | 退休/换代协议实现：publication_gate + STAGED claim 线性化点 + 锁序 + 期望 generation 检查 + 重试入口（协议已裁决，见 D12） | 本 epoch 未实现；remove/replacement 返回 `-ENOTSUP`；无 rescan 消费者 | D12 实现前置，不是排期项 |
| P5 | authority 绑定 bundle 的 main process，不是 bundle policy 选择 | `production_init.c` → `catalog_bootstrap.c` | 记录性，不阻塞 |
| P6-0 | arch adapter + host stub（core 不直接依赖 vtd） | `vtd_requester_audit()` 无调用者且被 host 构建排除 | P6 |
| P6-1 | commit 期审计：PCI_FUNCTION 必须通过、固件身份显式 provider-attested、transient/permanent 分开 | claim 无地址入参；审计入口不查 runtime ACTIVE | D5 |
| P6-2 | 记录 binding 与审计结果交叉校验；singleton 改用内核组键 | 组键当前取自 provider 字段 | D7、D8 |
| P6-3 | proposal 流新增 REQUESTER_EVIDENCE 记录（需 P3 epoch） | proposal 在 propose 期封存 | 可观测性 |

P3a 已完成；P3b 才加 publish syscall 与 PCI 复核。P3a 与 P3b 合起来才构成完整的 publish 契约。
P2a 与 P6-0 可以并行且零行为变化；P2b 不阻塞 P3a 的代码，但阻塞其生产证明（没有窗口就没有发布方）。
P6-1/P6-2 依赖 locator kind 与 Kernel 派生 binding；P6-3 依赖 epoch。
P3a 只实现首次 publish 与 update；remove/replacement 返回 `-ENOTSUP`，退休协议见 P7。
P3b 迁移 producer：publication 由发布方给 locator，evidence 是 Kernel 输出；
COM2 常量、graph 路径、claim manifest 按 locator+generation+incarnation 改；
claim registry 的唯一键是 `(locator, incarnation)`，generation 不进入键。

## 独立缺陷（不属于本专题，不得并入）

- `g_pci_topology_generation` 只在 `pci.c:821` 初始化置 1；`pci_function_fact` 的 generation/
  incarnation 在枚举时逐设备赋常量（`pci.c:684-685`）。PCI fact 的 STALE 检测因此空转；
  DMAR 的 `proof_generation` 是递增计数器，不在这一条里。
- `vtd_requester_audit()` 在 IRQ-off 自旋锁内做全量快照捕获，目标缺失时还会整机 MCFG 枚举。
- `device_discovery_remove()` 没有调用者；16 个 slot 用尽后 publish 永久 `-ENOSPC`。
- `dmar_ahci_d2_binding()` 没有生产调用者，硬编码 QEMU AHCI。

## 为什么拓扑 A

唯一性靠结构而不是靠规则：authority 在 bootstrap 只安装一次，没有第二个持有者，也没有转交路径。
代价是单点：该系统进程退出即平台失去描述与授予能力，与 D10 的 fail closed 一致；描述与授予同在
一个失败域，没有互相制衡。但 Kernel 本来就无法验证描述完整性，制衡只存在于 userspace 进程之间。
解除条件：出现第二个真实 policy domain 时重新裁决 D2 与 holder 拓扑。

## Root 组成（拓扑 A）

状态：`PROPOSED`（维护者 2026-10-24 确认方向；落成独立条目后再 supersede `services.md`
的独立 firmware_service 描述）

- root 是一个进程、一个失败域：firmware discovery（uACPI）与 grant 分发都在 root 内。
  前者消费 boot environment 交付的 immutable ACPI 表快照，产出设备记录草案；后者创建 INERT
  driver、代 claim、装 caps 并启动。
- discovery authority 与 manager authority 都归 root，且都不可复制、委派或转交。firmware discovery
  不经过独立进程或 proposal IPC：root 自己就是发布者，这是 D2 的直接推论，不是新增例外。
- 独立 firmware_service 是后续形态：只有出现第二个 policy domain，或需要独立重启、故障隔离时才拆。
  在此之前不引入第二个发布者，也不定义候选提交协议。
- common userspace 的 driver/service 仍是独立进程，只通过 claim 后的 cap/endpoint 使用资源；
  它们不持有 discovery 或 manager authority。
- 代价：root 变大，uACPI 或 discovery 的缺陷会拖垮整个 root；收益是没有跨进程 authority 协调，
  描述、发布与授予在同一处，责任边界清晰。这与 D2 的单点代价是同一笔账。

## 为什么禁止多个发现 authority

多个 authority 会引入 generation 协调、重复描述、资源域重叠与仲裁者，成本全落在 Kernel 上。
注意区分：**多个 firmware provider 是允许的**（`device-graph.md` 已确认），它们只是证据来源；
"唯一"的是发布 authority。
解除条件：出现第二个真实发布方、能划出互不重叠的资源域、且 generation 协调有明确 owner。

## 与其它文档的关系

- `roadmap/device.md`：manager authority 的不可转授与 INERT child 模型；D5 服从它。
- `roadmap/device-graph.md`：firmware provider 可多；D1/D3 只针对发布 authority，并提议取代其中
  "kernel trusted scanner" 一条；确认前以 device-graph 为准。
- `architecture/kernel-architecture.md:31-32` 禁止 Kernel 保存"设备目录"。本文的 catalog 只有
  固定上限的有界 claim 事实（identity/locator/资源摘要/generation），无策略、无匹配、无 driver 选择；
  它服务于 claim 验证，不构成该条禁止的目录。
- `implementation/vtd-deny-all-activation.md`：VT-d 覆盖范围以该文为准；D8 只是转述。
- `implementation/platforms/x86_64/baseline.md`：哪些总线在基线内。

本文裁决职责与不变量；凡需改记录格式或 syscall 的条目，只有在实现层与 ABI epoch 变更落地后才生效。

## 失败语义

- 发布被拒：locator 无法复核、BDF 不在 MCFG allocation 内、固件身份字段非法（HID 非可打印 ASCII、
  UID 与 `_UID` 声明位不自洽、混入 PCI 字段）、
  发布方自带 identity/generation、update 中 resources 变化、remove/replacement（本 epoch 未实现，
  `-ENOTSUP`）、authority 不匹配 → 拒绝该条，不静默降级。本 epoch 不存在 RETIRING/QUARANTINED；
  它们只在退休协议落地后出现；落地后 locator 处于 RETIRING 时只有携带匹配期望 generation 的同一
  pending remove/replacement 可以续跑，其他 publish 返回 `-EBUSY`。
- 发布成功返回 Kernel 分配的 `(generation, incarnation)`；退休协议落地后，remove 与 replacement
  publish 必须携带期望的 generation，不匹配返回 `-ESTALE`。
- 授予被拒：manager authority 不足、目标不是 INERT、记录不是 LIVE 或 incarnation 不匹配（`-ESTALE`）、
  快照 generation/topology_generation 已过期（`-ESTALE`，仅成立期）、singleton 的
  `(locator, incarnation)` 已被 claim（`-EBUSY`）、资源不匹配、隔离模式下 requester 未被任何 DRHD 覆盖（永久
  拒绝；未隔离模式按 KARCH-015 的 `TRUSTED_UNISOLATED` 分组路径处理）、VT-d 拓扑 generation 与记录不符（拒绝，不重试）→ claim 失败。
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
   unit、scope、singleton）；provider 不再提交 DMA 事实。随 P3b/P6 落地。
3. PCI 身份 property 随 P3b 删除，统一由 locator payload 承载，避免同一事实两个来源。
4. `class_identity` 本 epoch 不作内核派生，只作匹配提示；`KERNEL_VERIFIED` 只覆盖配置空间读回比对，
   不覆盖"这台是 UART"这类语义。
5. claim 期不做当前硬件回读，接受"发布时刻观测 + generation/topology_generation 等值"；该等值只约束
   claim 成立，不再用于已成立 claim 的有效性；update 不撤销已成立 claim；TOCTOU 限制在 D7 写明。
6. `FIRMWARE_DEVICE` 的资源条数不受限：端口、MMIO、IRQ 各自独立记录，多段端口因此可表达
   （PS/2 键盘的 0x60 与 0x64 就是两个单字节 PIO resource）。
7. `REQUESTER_EVIDENCE` 记录暂不进入 proposal 流，列为 P6-3 / 下个 epoch 的候选。
8. "requester 未被覆盖"在隔离模式下本阶段用 `-ENOTSUP`，与"平台无 DMAR"的 `-ENODEV` 区分；此取值是临时的；
   未隔离模式按 KARCH-015 的 `TRUSTED_UNISOLATED` 分组路径处理。
9. locator 是位置与槽位键；identity 由内核从 locator 派生；generation/incarnation 均由内核分配，
   分别是记录 revision 与住户 epoch（本 epoch 每个 locator 恒为 1，P7 落地后每次占用递增）；
   claim 绑定 `(locator, incarnation)`。
10. 换代/remove 本 epoch 一律 `-ENOTSUP`；P3 系列只做首次 publish 与 update；退休协议见 D12/P7。

## 未定项

- 派生设备的对外标识与匹配属性格式；它不进入 Kernel ABI。
- 窗口在第二个 policy domain 出现时如何按域切分（当前等于全平台只读）。
- catalog 是否需要资源区间排他（D9 已明确当前不做）。
- P7（退休协议）实现排期：协议已裁决（D12），落地前 remove/replacement 一律 `-ENOTSUP`。
- rescan/hotplug 的触发源与 generation 构建者：没有它，D9 的换代与 D12 的撤销只有契约、没有生产路径。
- 若将来按解除条件引入 move：旧 holder 的 scan/view 与窗口是否失效、吊销权归谁，
  都需要随 move 一起重新裁决。
