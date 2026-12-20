# KARCH-015 DMA隔离机制可选性与TRUSTED_UNISOLATED信任边界

状态：`CONFIRMED`

上次语义基线：无（新条目）。本条修订 KARCH-012 Fail Closed 中“设备 DMA 写入者必须由平台隔离机制提交点消除”的启动前置，
并同步修订 KARCH-001、KARCH-006、KARCH-007 与下层“不提供 TRUSTED_UNISOLATED fallback / 无 IOMMU 不发布 root”的条款；
各被修订条目已记录自己的上次语义基线。

本文规定平台 DMA 隔离机制（当前指 Intel VT-d）在启动与 DMA authority 授予两处的地位，以及没有该机制或未启用时的信任模型。

## 问题与范围

KARCH-012 当前把 `GCMD.TE` disabled→enabled 转换列为启动 root 前消除设备 DMA 写入者类别的条件，并据此在平台不支持或未启用
DMA remapping 时拒绝启动 root。真机与平台事实（i5-6500/Q270：具备 VT-d；deny-all `TE=1` 后 iGPU 00:02.0 的 scanout DMA
被拒并产生 VT-d fault；不启用 `TE` 时固件显示正常）表明：

- DMA remapping 保护的是“授予 DMA authority 之后”设备能访问哪些地址，不证明启动链完整性或启动前环境可信；
- 把 DMA remapping 当启动前提，会把没有该机制的机器、以及虽有机制但未选择隔离或尚无 allowing domain 能力的机器一起挡在门外，
  而这些机器可以用受信驱动模型运行。一旦选择进入隔离模式，未授予 allowing domain 的设备 DMA 被拒绝就是预期运行时结果。

本条覆盖：DMA remapping 作为启动前提的取消、设备组的 `TRUSTED_UNISOLATED` 信任归类与身份、DMA 授权点的 fail-closed 边界、
隔离机制激活的提交边界、内核辅助 DMA 地址检查的定位。

非目标：不定义 DMA/IOVA ABI、记录格式、allowing domain 页表格式、驱动信任判定算法、平台模式配置接口或其载体、
辅助检查接口；这些归各自 implementation / ABI / gate owner。

## 裁决

### 1. 启动链与启动 source 不可变的边界

- 启动链完整性（固件、Secure Boot、度量、SMM、启动交付链）由启动链负责；Kernel 的 DMA remapping 不证明启动链、固件或
  启动前环境不可变。
- KARCH-012 的 root source “不可变”仍按逐写入者类别与提交点验证，但只按实际生效的机制与信任归类：
  - 隔离模式下 deny-all 生效（`GCMD.TE` disabled→enabled 等原有前置）仍可作为消除不受信设备 DMA 写入者类别的提交点，
    原 KARCH-012 语义保留。
  - 未隔离（`TRUSTED_UNISOLATED`）模式下，设备 DMA 属于 §2 的 TCB 受信路径，必须显式登记，不得表述为“不可写”，
    也不要求用隔离机制提交点证明 source 对所有写入者不可变。
- `GCMD.TE` 或任何 IOMMU 操作只是上述逐写入者机制之一；不用于证明启动链/启动前环境安全，也不是无条件的启动前置条件。

### 2. Canonical owner、信任类别与身份

- **隔离模式/平台策略选择 owner**：启动链/平台配置（由启动方持有）。选择不得来自 root bundle 自述、名称、bundle 内容
  或运行时 flag；除非其来源和边界由上层契约明确允许。选择绑定本次 boot identity，不跨 boot 继承；接口与载体归 boot/ABI owner。
- **Kernel DMA/IOMMU 状态 owner**：DMA 隔离机制的启停、deny-all / allowing domain 状态与失败结算由 Kernel DMA/IOMMU
  canonical owner（KARCH-006/008）持有；结果（是否隔离、失败、回滚）必须可观察并绑定 boot 与 topology generation。
- **设备组信任分类 owner**：Kernel 设备隔离/authority 层；`TRUSTED_UNISOLATED` 归类绑定 topology generation 与
  requester/group identity，不跨拓扑 generation 继承。
  该归类是 Kernel 按平台/硬件事实（隔离组的 requester 覆盖与隔离机制是否生效）计算并随 device publication
  发布的事实，不是 root 授予的 capability，也不是用户态可自报/覆盖的策略；用户态只消费该事实并决定把 claim
  授权给哪个受信 driver。
- **信任类别**（解释 KARCH-001 的 TCB 分类）：`TRUSTED_UNISOLATED` 设备组的 driver 在硬件 DMA 隔离维度进入
  Kernel 等价 TCB（其缺陷可任意读写物理内存）；它仍不是 Kernel 代码，软件 authority 仍受 Kernel capability / mapping /
  entry 等机制约束，不能修改 Kernel canonical 安全事实或铸造 capability。
- 无可用隔离机制时，KARCH-006 的 translation/containment 型 DMA effect 无法成立（无法证明越界 DMA 被拦或已外发访问被撤销）：
  只保留 typed DMA 授权记录、范围/方向检查（safety）与 owner/generation 撤销记录，不得声称隔离或 containment；
  依赖 translation 隔离的 KARCH-006 条款仅适用于隔离模式。
- 受信 driver 的判定与授权属于 root/userspace 策略（例如本地证书/签名、白名单）；Kernel 不解释签名、不验证驱动善意，
  也不接受 driver 自述的“受信”字段：它只校验并执行由该策略经 authority/capability 授予的 claim 权限。
- 无隔离模式下 Kernel 无法把“设备执行/MMIO/PCI config 授权”与“DMA 能力”分开：任何获得该设备寄存器或配置空间控制的代码
  都能直接发起任意 DMA。因此 `TRUSTED_UNISOLATED` 设备组只能整体授予显式归入该受信类别的 driver/服务（device claim 及其
  蕴含的 DMA 能力一并授权）；Kernel 对非受信 driver 的拒绝发生在设备 claim / 设备资源授权点（不授予设备访问与 bus-master
  authority），这是软件 authority 发行层的门，不是硬件 DMA 拦截，也不能表述为“拒绝其 DMA claim 就安全”。已经获得设备控制权的
  代码在无隔离机制下没有 Kernel 可强制的 DMA 边界。

### 3. 设备 DMA 的可写性与 authority 分类

- 隔离模式且 deny-all 已生效（或硬件 bus master 已证明关闭）时，未授予 DMA authority 的 requester 被硬件拒绝（不可写）。
- 没有隔离机制或未启用隔离时，软件“未授予 DMA authority”不等于硬件不能写：固件可能已开启某些 requester 的 bus master。
  这些 requester 的 DMA 属于平台/TCB 路径，必须显式登记，不得表述为不可写或已隔离；Kernel 可记录可控设备在取得
  DMA authority 前的状态，但不得推定其他 requester 不可写。
- 同 §2：`TRUSTED_UNISOLATED` driver 的 DMA 是 TCB 路径，不属于必须被隔离机制消除的“不受信写入者类别”。

### 4. 隔离机制可选与激活提交边界

- **隔离模式启用条件**：平台有可用机制、启动配置选择隔离、且该模式所需的 allowing domain 能力可用。不满足任一项时
  不激活隔离：不拒绝启动 root，转入 `TRUSTED_UNISOLATED` 模式，结果可观察。
- **激活事务提交边界**：在任何硬件状态改写（root/fault/TE commit）之前，资格判定或 plan 拒绝可回退到未隔离状态并继续启动；
  一旦发生 root、fault 或 TE commit（进入既有 activation 契约的 commit 之后阶段），失败按既有 fatal-stop 契约处理，
  不得返回调用者、不得继续启动、不得记为“未启用/无隔离”。
- 隔离模式激活后，未授予 allowing domain 的设备 DMA 被 deny-all 拒绝，是隔离模式的运行时结果，不是启动失败条件。

### 5. 缺少隔离机制在 DMA 授权点 fail closed

- 要求隔离（非 TCB）的 driver/服务的 DMA claim、allowing domain 建立或 requester attach，在缺少可用隔离机制或无法证明
  隔离约束时必须拒绝，不授予 DMA / bus-master authority；该拒绝只作用于对应 claim / effect，不阻止启动或无关路径。
  拒绝发生在设备/DMA authority 发行点（软件 authority 门）；它不能约束已经拿到设备控制权的代码，所以无隔离模式下
  必须按 §2 先把设备控制权限定给受信 driver。
- 授权点必须按 §2 校验设备组的信任归类与受信类别。
- 任何“已隔离”声明必须来自实际生效的隔离机制；无法证明时不得声明。

### 6. 内核辅助 DMA 地址检查的定位

Kernel 可以提供 DMA 地址/权限预检查供正规驱动调试与防错；它是 safety/debug 探针，不是隔离机制，不授予 authority，
也不作为隔离成立的证据。其接口与记录归 implementation / ABI owner。

## 下层 owner 边界

本条不复制下层精确文本。各 owner 按本条承接：

- `doc/architecture/kernel-architecture.md`：KARCH-001（TCB分类中的`TRUSTED_UNISOLATED` driver）、KARCH-006（translation/
  containment型DMA effect仅隔离模式成立；未隔离模式仅授权记录、范围/方向检查与撤销记录）、KARCH-007（配置来源边界、
  隔离模式可选性、Failure的isolation prerequisite不含DMA remapping）。
- `doc/architecture/root-bundle-and-kernel-closure.md`（KARCH-012 Fail Closed）：隔离模式保留deny-all逐写入者提交点；
  未隔离模式按§2显式登记受信TCB DMA路径，不要求证明source对全部写入者不可变。
- 平台要求：`doc/implementation/platforms/x86_64/baseline.md`、`doc/implementation/platforms/README.md`、
  `doc/implementation/platforms/x86_64/iommu/vtd.md`、`amdvi.md`：IOMMU为可选能力；无匹配实现标记`TRUSTED_UNISOLATED`
  并继续启动。
- 实现：`doc/implementation/vtd-deny-all-activation.md`、`doc/implementation/platforms/x86_64/iommu/vtd.md`
  （pre-commit可回退；commit后fatal-stop；激活后未授allowing domain设备DMA被拒是运行时结果）、
  `doc/implementation/root-bundle-index.md`（隔离/未隔离模式source保护分支）。
- 专题roadmap：`doc/roadmap/firmware-delivery.md`（C-FW-1隔离模式条件）、`doc/roadmap/storage-runtime-mainline.md`、
  `doc/roadmap/device.md`（D2隔离consumer不降级；无IOMMU受信AHCI另立契约）、`doc/roadmap/device-authority.md`
  （隔离模式/`TRUSTED_UNISOLATED`分组路径分支）、`doc/roadmap/phases.md`、`doc/roadmap/services.md`、`doc/roadmap/defaults.md`。
- 现状类owner（`doc/roadmap/device-graph.md`、`doc/gates/d2-ahci-dma-isolation.md`、`doc/status/current.md`）
  在本条对应实现落地后按实际事实更新。
- `doc/creed/device-authority.md`为非规范方针，不参与裁决。

## 重评条件

出现以下可观察事实之一时才重评本条：

- 存在必须运行不可信 driver 的真实平台或消费者，使 `TRUSTED_UNISOLATED` 受信模型不能满足目标；
- 出现必须由 Kernel 建立新跨专题承诺的新平台隔离机制；
- 隔离机制成为全部目标平台普遍可用且启动链/平台要求随之改变。

修订由 architecture authority（KARCH 条目流程）判定与提交。
