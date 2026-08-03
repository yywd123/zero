# VT-d只读Capability Discovery Gate

本Gate位于DMAR topology proof之后、任何VT-d activation之前。目标是对每个已解析DRHD建立有界、只读、可审计的
hardware capability snapshot，不建立DMA containment。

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
- Capability interpretation和activation plan属于只读纯逻辑：首版选择legacy 39/48-bit AGAW，要求`ECAP.C=1`、无RMRR并
  证明全部枚举PCI requester唯一归属。每unit计划1张root、256张context和1张全零second-level root，覆盖全部RID；plan中
  不保存物理页地址，也不代表table已分配。
- `ECAP.C=0`时必须发布`state=rejected reason=noncoherent-table-walk`。普通CPU fence不构成VT-d table cache writeback；
  在专用cache maintenance实现前不得进入table allocation或activation。

## 自动化证据

- Host unit test使用注入式只读reader验证32/64-bit offset与宽度、多DRHD、部分失败不发布和`TES=1`拒绝；固定capability
  向量另行验证39/48-bit选择、coherency、register span、多unit配对、requester ownership、RMRR/generation拒绝和事务输出。
- `check-vtd-capability-source.py`禁止VT-d写路径，并锁定AHCI production prepare仍为`-ENOTSUP`、test publication仍在
  `ZERO_HOST_TEST`下、production main不发布AHCI。
- `run-production-vtd-capability-smoke`在QEMU q35 `intel-iommu`、39-bit HAW、interrupt remapping关闭配置下要求恰好一个
  capability-only summary、一个格式完整且`translation_enabled=0`的unit record，以及当前QEMU `ECAP.C=0`对应的
  `noncoherent-table-walk` plan rejection，同时继续完成generic production ready。

## 明确非目标

本Gate不分配root/context/second-level table，不创建blocked domain，不attach requester，不执行context-cache/IOTLB
invalidation，不处理fault，不开放DMA/pin/IOVA ABI，不开启PCI bus master，也不发布AHCI。Capability bit存在不代表对应机制
已实现、已启用或可安全使用；本Gate不能作为D2 DMA isolation或containment证据。
