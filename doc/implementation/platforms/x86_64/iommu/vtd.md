# x86_64 / IOMMU / Intel VT-d

状态：`PROPOSED`（现行实现的要求登记）

## 判据

本条目适用于满足以下条件的机器：

- DMAR 表存在，并通过 `dmar_parse()`（DRHD、scope、RMRR 的解析与校验）
- 至少一个 DRHD unit 的寄存器窗口可建立 UC alias

不满足时，本条目不适用于该机器；是否由 `iommu/` 下其他条目接管，由平台基线的"存在受支持实现"规则决定。

## 要求

要求清单来自 activation 的进入条件（`doc/implementation/vtd-deny-all-activation.md` 的`## 进入条件`）
与 VT-d 绑定范围；机制与失败语义归该文档：

- legacy translation 模式；39-bit AGAW 可用
- 无 RMRR
- 进入时全部 unit `GSTS.TES=0`、`QIES=0`、`IRES=0`
- BSP APIC ID ≤ 255（超过需要 interrupt remapping，当前 `-ENOTSUP`）
- 全部 requester 有唯一 DRHD 归属

## 明确不启用

interrupt remapping、scalable mode、PASID、ATS、queued invalidation。
这些是"可选能力"而不是"已支持"——不得据此声称对应的设备隔离。

## 备注

- 固件已开启 `GSTS.TES` 时当前选择拒绝激活，而不是接管；备选（关→重建→重开）登记在 TODO，未定。
- Linux 的对照（rootfs_initcall 时机、接管策略）见 `doc/implementation/vtd-deny-all-activation.md` 的"与 Linux 对照"。
