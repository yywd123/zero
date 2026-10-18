# 设备 authority 与派生设备

状态：`PROPOSED`（待维护者确认；未确认前不改公共记录格式与 claim 契约）

本文分两层：**不变量**（确认后约束实现）与**落地前置**（当前机制不具备、必须先补的部分）。
凡是依赖未实现前置的条目，文中显式标注，不能当作现状引用。

## 要解决的矛盾

- 不同总线可以相互桥接：PCI 控制器后面可能挂着 USB、SATA、Thunderbolt 设备。如果把每一层设备都当作
  一等公民塞进内核 catalog，内核就要理解每种总线协议、处理热插拔、维护多层 locator。
- "谁能说平台上有这个设备"和"谁有权把设备给某个进程"是两件事。目前两者都由同一组 catalog right 表达，
  等于"能看见就能提议"。
- 通用设备 registry 属于 userspace。Kernel 不消费它，但它仍可能被某个 userspace 服务当成"设备存在"的证明。
- VT-d 的观察单位是 requester，即控制器。下游设备共享控制器的 RID，IOMMU 看不见它们。

## 术语与角色

四个角色必须分开，仓库里已有的文档分别使用过其中一些词：

    firmware provider    固件证据适配器（ACPI、DT、UEFI handoff、hypervisor）。
                         可以有多个；见 `roadmap/device-graph.md`。它提供证据，不发布设备。

    discovery authority  把物理设备描述发布进 catalog 的唯一权限。本文要求它唯一。
                         见 `roadmap/device-graph.md` 的 kernel trusted scanner 条目（本文提议取代，见 D3）。

    device_manager       受权管理域内的 userspace driver-orchestrator。创建 INERT child、申请 claim、
                         验证 READY 并发布 service。持有不可转授的 manager authority；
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

D1 catalog 只有一个发布 authority、一个 generation。不存在"每个 provider 一个 catalog"的形态。
   这里的 generation 是 catalog 自己的计数器，不等同于 `device-graph.md` 描述的 reconciliation
   shard revision（后者本来就"不是全系统单一 counter"）；两者不互相覆盖。

D2 发现 authority 不可复制：rights 不含 `CAP_RIGHT_DUPLICATE`，flags 不含 `CAP_ENTRY_DELEGATABLE`；
   任意时刻至多一个 owner。转移使用 `capability_move()`，它搬迁同一个 derivation node，source 消失。
   每次 move 必须在 rights 中保留 `CAP_RIGHT_TRANSFER`；一旦衰减掉，该次转移即为终态。
   落地前置见 P1（当前直接打开会销毁 catalog）。

D3 平台基线内的总线，其拓扑应由发现 authority 在不认领任何设备的前提下探明。
   只能由 driver 发现的总线（USB 下游、Thunderbolt 链等）不进入 Kernel catalog，走派生设备路径。
   落地前置见 P2（当前 userspace 没有任何配置空间访问路径）。
   本条提议取代 `device-graph.md` 的"PCI 发现保留一个 kernel trusted scanner"；在确认前，该条仍然有效。

D4 派生设备不进入 Kernel catalog，也不产生新的 Kernel 资源 authority。
   它由拥有其父设备的 driver 维护，携带 parent 链；出现、消失、重新枚举都是 driver 事件。

D5 物理设备的授予由 device_manager 发起，Kernel 验证的是：
   manager 的不可转授 manager authority、目标进程的 construction/install authority、目标处于 INERT，
   以及资源与 claim 边界。Kernel 没有"driver"这一身份，也不应假装有。
   普通用户进程没有 claim right；它与设备的关系是持有 driver 端点 capability 并调用其协议。

D6 Kernel 不消费通用设备 registry，也不为其定义 ABI。registry 的格式与语义属于 userspace。
   Kernel 的物理设备事实只来自 catalog，因此 registry 不因 Kernel 契约而成为第二 authority；
   但某个 userspace 服务若把它当成存在性证明，仍会在事实上制造第二 authority——那是该服务的设计错误。

D7 locator 是标识符，不是验证结论。每条 locator 带 kind，证据强度是 Kernel 计算出的独立字段：

       evidence = KERNEL_VERIFIED      Kernel 按 kind 独立复核通过
       evidence = PROVIDER_ATTESTED    没有可独立复核的对象，由 authority 担保

   `PCI_FUNCTION` 的复核是读该 BDF 的配置空间并比对 vendor/device/revision/class，不匹配即拒绝发布。
   `LEGACY_IO` 没有可读回的对象，只能是 `PROVIDER_ATTESTED`。
   不存在 "NONE" 这种 locator：没有地址的设备不应被发布。
   P3 之前，现有记录只有 resource、没有 locator；本文不把现状描述为"已经有 locator"。
   DMA 相关事实（requester_id、group、singleton）的 owner 是 DMAR/VT-d，不是 catalog；
   这类字段只能由 Kernel 侧产生，provider 不得提交。
   claim backend 对具体设备类型的常量校验（例如 COM2 的 PIO/IRQ 值）是类型判定，与 locator 复核
   不是同一事实；两者不合并，避免同一安全事实出现两个 owner。
   落地前置见 P3（locator/evidence 需要新 epoch，且必须在 `private_binding` 语义上重新划界）。

D8 VT-d 自 `TE` 起、在 deny-all 覆盖下拒绝该 requester 的 DMA。它不覆盖 `TE` 之前，
   也不覆盖 CPU 侧访问；下游设备不获得独立隔离，其可达内存上界等于控制器 requester。
   对下游设备的一切限制是 driver 协议层的策略，不是硬件隔离。
   任何文档不得把 controller 级隔离写成设备级隔离。

D9 同一 locator 在同一 generation 内只允许一个有效描述；冲突的第二次发布必须被拒绝。
   同 identity 且 generation 递增的发布是**更新**，不是冲突。
   落地前置见 P4（当前去重键是 identity，不是 locator）。

   catalog 不做跨记录的资源区间排他；排他由 claim 的 singleton 机制负责。
   如果确认后要求 catalog 层排他，必须单独裁决并新增区间仲裁，不能只在文档里宣称。

D10 发现 authority 不可用时，平台没有描述：catalog 被吊销，所有 claim 失败。
    当前只有吊销路径，没有"冻结"状态；不得把冻结写成已实现。

## 落地前置

| ID | 缺什么 | 证据 | 解锁 |
|---|---|---|---|
| P1 | move 的三处前置：catalog right mask 增加 `CAP_RIGHT_TRANSFER`、安装 flags 改为 `TRANSFERABLE\|REVOCABLE`、root dependency 从 `ALL_DETACHES` 改为 `REVOKE_ONLY` | `discovery_capability.c:68-70` 拒绝 mask 外的 right；`device.h:198-203` mask 不含 TRANSFER；`capability.c:1109-1112` move 以 `-ESTALE` 完成全部 dependency，`ALL_DETACHES` 会触发 `catalog_root_detached` → `domain_kill` | D2 |
| P2 | userspace 配置空间访问路径：只读 ECAM 窗口 cap 或 config-read syscall，二选一 | device syscall 表只有 catalog/scan/claim；`pci.c` 的 ECAM 只在内核 | D3 |
| P3 | locator/evidence 进入发现记录（新 epoch）并划清 `private_binding` 的所有权 | `device_discovery_publication_t` 无 locator；`private_binding` 现有 requester/group 字段 | D7、D9 |
| P4 | 去重键从 identity 改为 locator | `discovery.c:234-238` 只按 identity 找 slot | D9 |
| P5 | 发现 authority 随 root bundle 派生 | 当前由 `production_init.c` 绑定 production process，`catalog_bootstrap.c` 一次性交付 | D2、D10 |
| P6 | requester 审计接入 claim | `vtd_requester_audit()` 已有，但 claim 的 identity 没有 BDF | D5 的可验证部分 |

P1 是一个提交内的三处改动，缺一处就会在第一次 move 时销毁 catalog；不得只改其中一项。

## 为什么禁止多个发现 authority

多个 authority 会立刻引入：generation 协调、同一设备被两家重复描述、资源域重叠、仲裁者。
这些成本全部落在 Kernel 上，而收益只是把一个服务拆成两个。

注意区分：**多个 firmware provider 是允许的**（`device-graph.md` 已确认），它们只是证据来源；
"唯一"的是发布 authority。两者不冲突，本文之前把它们混用是错的。

解除条件：出现第二个真实发布方、能划出互不重叠的资源域、且 generation 协调有明确 owner 时才讨论。
届时 D2 需要重新裁决，不是改个 rights 掩码。

## 与其它文档的关系

- `roadmap/device.md`：device_manager 的不可转授 manager authority 与 INERT child 模型；D5 服从它。
- `roadmap/device-graph.md`：firmware provider 可多；D1/D3 只针对发布 authority，并提议取代其中
  "kernel trusted scanner" 一条；确认前以 device-graph 为准。
- `architecture/kernel-architecture.md:31-32` 禁止 Kernel 保存"设备目录"。本文的 catalog 只有
  固定上限的有界 claim 事实（identity/locator/资源摘要/generation），无策略、无匹配、无 driver 选择；
  它服务于 claim 验证，不构成该条禁止的目录。若将来扩展字段，必须重新对照该条。
- `implementation/vtd-deny-all-activation.md`：VT-d 覆盖范围以该文为准；D8 只是转述。
- `implementation/platforms/x86_64/baseline.md`：哪些总线在基线内。

本文裁决职责与不变量；凡需改记录格式或 syscall 的条目，只有在实现层与 ABI epoch 变更落地后才生效，
不能凭本文直接宣称已经生效。

## 失败语义

- 发布被拒：locator 无法复核、同 locator 冲突、authority 不匹配 → 拒绝该条，不静默降级。
- 授予被拒：manager authority 不足、目标不是 INERT、资源不匹配、requester 审计失败 → 拒绝 claim。
- authority 失效：见 D10（吊销，不冻结）。

## 对用户态的期望（guideline，非契约）

以下不构成 Kernel ABI，也不由 Kernel 强制；它们只是 registry 实现方值得遵循的约定：

- 条目描述"谁提供什么、怎么找到它"，不描述"平台上有什么硬件"。
- 条目携带 provider 身份与 generation；查询者必须能判断条目是否过期。
- 查询返回端点或服务标识，不返回资源权利；资源权利只能来自 claim。
- 派生设备的条目必须带 parent 链，且不得声称独立于父设备存在。
- registry 不做访问策略：能不能使用某个设备由 driver 在端点协议里判定。
- 条目消失不等于设备消失；设备消失由 driver 或发现 authority 表达。

registry 的具体形态由 userspace 自行决定。

## 未定项

- 派生设备的对外标识与匹配属性格式；它不进入 Kernel ABI。
- P2 的两条路径（只读 ECAM 窗口 vs config-read syscall）尚未裁决；
  前者等于把"总线资源"纳入发现 authority，后者让 Kernel 成为配置空间 broker。
- catalog 是否需要资源区间排他（D9 已明确当前不做）。
- P5 的派生链落地后，D2 的初始 holder 是首验证器还是 system_manager。
- authority move 之后，旧 holder 已打开的 scan/view 是否随之失效。当前 view 不持有 root dependency，
  在 catalog 被吊销前仍可 `view_describe`；`propose` 因需要 live catalog handle 而失效。
  这是"至多一个 owner"成立、但"至多一个观察者"不成立的情形，需要在 P1 里一并裁决。
- move 之后由谁吊销：`REVOKE_ONLY` 只是终止观测，不是吊销权。若吊销只能由新 holder 自愿发起，
  D10 就没有可执行的触发者；可能需要 Kernel-owned authority_ref 入口，尚未裁决。
