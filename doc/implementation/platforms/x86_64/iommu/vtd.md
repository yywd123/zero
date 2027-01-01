# x86_64 / IOMMU / Intel VT-d

状态：`PROPOSED`（现行实现的要求登记）

## 判据

本条目适用于满足以下条件的机器：

- DMAR 表存在，并通过 `dmar_parse()`（DRHD、scope、RMRR 的解析与校验）
- 至少一个 DRHD unit 的寄存器窗口可建立 UC alias

不满足时，本条目不适用于该机器；若也无其他条目匹配，按平台基线与 KARCH-015 转入 `TRUSTED_UNISOLATED`
（隔离模式不启用，不阻止启动）。

## 要求

要求清单来自 activation 的进入条件（`doc/implementation/vtd-deny-all-activation.md` 的`## 进入条件`）
与 VT-d 绑定范围；机制与失败语义归该文档：

- legacy translation 模式；39-bit 或 48-bit AGAW 可用（优先 39-bit，以 `CAP.SAGAW` 为准；MGAW/HAW 不限制表深）
- RMRR 允许存在：不 identity-map；RMRR 覆盖的 requester 在认领期拒绝（`dmar_resolve_requester` 返回 `-EPERM`）
- 进入时全部 unit `GSTS.TES=0`、`QIES=0`、`IRES=0`
- BSP APIC ID ≤ 255（超过需要 interrupt remapping，当前 `-ENOTSUP`）
- 全部 requester 有唯一 DRHD 归属

## 明确不启用

interrupt remapping、scalable mode、PASID、ATS、queued invalidation。
这些是"可选能力"而不是"已支持"——不得据此声称对应的设备隔离。

## 备注

- 以上是隔离模式激活的要求；不满足或未选择隔离时不激活，转入 `TRUSTED_UNISOLATED`（KARCH-015）。激活事务在
  任何硬件状态改写前（pre-commit）的资格/plan 拒绝可按 KARCH-015 回退到未隔离并继续启动；fault/root/TE commit
  后的失败仍按 `doc/implementation/vtd-deny-all-activation.md` fatal-stop，不得记为“未启用/无隔离”。
- 隔离模式激活后，未授予 allowing domain 的设备 DMA 被 deny-all 拒绝是隔离模式的运行时结果，不是启动失败条件。
- allowing-domain runtime 候选契约见 `doc/implementation/vtd-allowing-domain.md`（PROPOSED）；在
  production 接线和 QEMU xHCI guest lane 验证前不创建真实 allowing domain。
- 固件已开启 `GSTS.TES` 时当前选择拒绝激活，而不是接管；备选（关→重建→重开）登记在 TODO，未定。
- Linux 的对照（rootfs_initcall 时机、接管策略）见 `doc/implementation/vtd-deny-all-activation.md` 的"与 Linux 对照"。
