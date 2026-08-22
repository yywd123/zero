# VT-d只读Capability Discovery Gate

本Gate位于DMAR topology proof之后、任何VT-d activation之前。目标是对每个已解析DRHD建立有界、只读、可审计的
hardware capability snapshot，不建立DMA containment。

本文中的“production不写寄存器/不activation”只约束generic capability-only lane。独立的deny-all production profile及其backend由
`doc/implementation/vtd-deny-all-activation.md`冻结，不改变本Gate的只读证据语义。

## 冻结契约

- 遍历DMAR中全部DRHD，不只读取首个D2 AHCI requester所属unit。
- 每个unit只读`VER@0x00/32-bit`、`CAP@0x08/64-bit`、`ECAP@0x10/64-bit`和`GSTS@0x1c/32-bit`。
- DRHD register page通过kernel-private direct-map永久设置为UC，不建立用户映射，不调用userspace MMIO quarantine。
- 所有unit读取成功且`GSTS.TES=0`后，才一次性发布与DMAR proof generation绑定的snapshot。
- 任一读取失败或`GSTS.TES=1`时发布`capability-rejected/translation=unknown`状态，不发布半完成snapshot，也不尝试关闭或
  接管translation。
- Discovery路径不得调用`mmio_write*`，不得写`GCMD`、`RTADDR`、`CCMD`、IOTLB、fault或queued-invalidation寄存器。
- Machine evidence逐unit记录segment、register base和raw `VER/CAP/ECAP`，summary必须保持
  `implementation=capability-only translation=disabled`。
- Capability interpretation和activation plan属于只读纯逻辑：首版选择legacy 39/48-bit AGAW，要求coherent table walk或
  可用的显式cache maintenance、无RMRR，并证明全部枚举PCI requester唯一归属。每unit计划1张root、256张context和1张
  全零second-level root，覆盖全部RID；plan中不保存物理页地址，也不代表table已分配。
- Activation plan之后已有host-only、可注入allocator的table-backing transaction，验证DMA32/alignment/physical uniqueness、
  全零初始化和中途失败逆序回滚。Production仍不调用该transaction，runtime plan仍不保存物理页地址；因此本Gate继续
  保持只读capability-only，不提升为activation或containment证据。
- Host-only storage还可构造覆盖全部RID的legacy deny-all image：root指向256张context table，所有context entry指向
  全零blocked second-level root。该image未writeback、未安装到`RTADDR`且未执行invalidation，不能作为硬件已阻断DMA的证据。
- Host-only publication transaction对noncoherent unit按blocked root、context tables、root table顺序执行可注入writeback，
  并只在全部unit成功后发布结果；它不包含IOMMU write-buffer flush、invalidation或任何MMIO write。
- Host-only activation transaction已冻结fault readiness、root install、`CAP.RWBF` write-buffer flush、context invalidation、
  IOTLB invalidation、enable/readback的
  跨unit顺序和失败receipt；root install后的失败必须标记quarantine。当前没有production backend，因此仍无VT-d寄存器写入。
- VT-d已有host-tested固定容量raw fault log，按sequence保存topology/unit/segment/register/timestamp和原始128-bit record，溢出
  sticky fail-stop且不覆盖旧证据；尚无fault interrupt或硬件record drain，因此activation的fault-ready backend仍未实现。
- Host-only fault drain transaction强制先persist raw record再ack硬件槽，并在read/log/ack失败时发布fail-stop receipt；真实valid-bit、
  `FSTS`和record ack backend仍未实现。
- Legacy FRCD host adapter按`FRO + n*16`先读high/F、再按需读low，并在持久化后仅写high bit63执行W1C；production仍无
  register-write backend，`FSTS/FECTL`和fault MSI lifecycle尚未实现。
- Host-only fault MSI readiness transaction冻结masked、vector allocation、handler registration、MSI programming、initial drain和
  最终unmask顺序，并区分cancel/retire/quarantine失败语义；production尚未接真实vector和fault-event寄存器。
- Fault-event host adapter将写面限制为`FECTL/FEUADDR/FEADDR/FEDATA`，在masked状态编程xAPIC MSI并最后只清`FECTL.IM`；
  production没有register I/O backend，read-only capability Gate不变。
- FRCD raw value已有host-tested纯解码视图，提供valid、方向、reason、requester、PASID和page-aligned fault information；该视图
  不替代generation绑定、requester block、IOTLB invalidation或fault interrupt readiness。
- Runtime capability reader现先事务性建立per-DRHD 4 KiB UC window，plan ready后按`required_register_bytes`扩展为长期window
  snapshot；多unit映射失败不发布部分snapshot，production路径仍只读。
- Host-tested fault runtime object按unit绑定plan/window/log，handler只做persist-first drain并sticky fail-stop；不执行EOI、FECTL
  clear、vector管理或requester quarantine，且production尚未注册IDT handler。
- `ECAP.C=0`要求架构提供显式table cache maintenance。x86按synthetic CPUID policy选择`CLWB > CLFLUSHOPT > CLFLUSH`，
  range helper执行overflow-safe cache-line遍历和前后`SFENCE`；BSP发布选择，所有AP必须证明兼容。若method不可用则发布
  `state=rejected reason=cache-maintenance-unavailable`。

## 自动化证据

- Host unit test使用注入式只读reader验证32/64-bit offset与宽度、多DRHD、部分失败不发布和`TES=1`拒绝；固定capability
  向量另行验证39/48-bit选择、coherency、register span、多unit配对、requester ownership、RMRR/generation拒绝和事务输出。
- `check-vtd-capability-source.py`禁止VT-d写路径，并锁定AHCI production prepare仍为`-ENOTSUP`、test publication仍在
  `ZERO_HOST_TEST`下、production main不发布AHCI。
- `run-production-vtd-capability-smoke`在QEMU q35 `intel-iommu`、39-bit HAW、interrupt remapping关闭配置下要求恰好一个
  capability-only summary、一个格式完整且`translation_enabled=0`的unit record、可用cache writeback boot dump，以及
  immutable legacy plan ready，同时继续完成generic production ready。

## 明确非目标

本Gate的production路径不分配root/context/second-level table，不创建blocked domain，不attach requester，不执行context-cache/IOTLB
invalidation，不处理fault，不开放DMA/pin/IOVA ABI，不开启PCI bus master，也不发布AHCI。Capability bit存在不代表对应机制
已实现、已启用或可安全使用；本Gate不能作为D2 DMA isolation或containment证据。

Cache writeback只让noncoherent IOMMU从内存观察CPU table stores，不能替代IOMMU内部context-cache/IOTLB invalidation，也不
证明硬件表已分配或发布。
