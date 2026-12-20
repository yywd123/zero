# x86_64 / IOMMU / AMD-Vi

状态：**已登记，暂缓实现**。作为受支持实现保留，不划到界外；当前不投入——手头没有 AMD 设备，先把 VT-d 做好。

## 判据

本条目将适用于：IVRS 表存在并通过解析，且 AMD IOMMU 的寄存器窗口可访问。
当前没有解析与激活代码，因此该判据尚未被判定过。

## 现状

- `boot_dump` 只报告 IVRS 表存在性（`src/arch/x86_64/kernel/boot_dump.c:27,212-222`）。
- `src/` 中不存在 IVRS 解析或 AMD IOMMU 激活路径。
- 结果：无受支持的 IOMMU 条目匹配 → 隔离模式不启用，设备组标记 `TRUSTED_UNISOLATED` 并继续启动（要求隔离的 claim 仍拒绝；KARCH-015）。

## 启动这一条目时需要补什么

- IVRS 解析：unit 基址、device scope、requester 覆盖
- device table / page table，以及命令缓冲与 completion wait
- deny-all 的等价物；同时把与 VT-d 共用的语义（requester 覆盖、deny-all、提交点）抽成共同契约——
  否则只是各写各的，谈不上"同一道门禁的两个实现"

## 实现之前的现行行为

IVRS 机器不满足 `vtd.md` 的判据（无 DMAR），也不满足本条目（尚无实现）：按平台基线与 KARCH-015 转入 `TRUSTED_UNISOLATED`
并继续启动（隔离模式不启用，要求隔离的 claim 仍拒绝）；不按"最接近的条目"推断。
