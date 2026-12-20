# 平台基线

本目录拥有"平台要求"这一层事实：**Zero 在什么平台上可以发布 root**。

## 结构

```text
platforms/
  <arch>/
    baseline.md          主干：该架构的平台要求
    <capability>/        能力生态：一种能力有多个实现候选时用目录
      <impl>.md
```

- 目录名只与架构有关；不把固件、IOMMU 等特性组合写进路径。
- `baseline.md` 对必需能力类别提要求，不点名具体实现；可选能力（如 IOMMU）同时登记缺失后果：有匹配实现时启用隔离，无匹配时标记 `TRUSTED_UNISOLATED` 并继续启动（KARCH-015）。
- 能力目录下的文件对具体实现提要求（如 `vtd.md`、`amdvi.md`）。
- 机制仍归 `doc/implementation/` 中对应 owner，条目只引用，不复制。

## 判定规则

- 先按架构匹配目录：机器运行的架构决定读哪个 `baseline.md`。
- `baseline.md` 的必需要求都必须成立；可选能力要求：该能力目录下存在判据成立且要求全部满足的条目时启用该能力，否则按该能力的缺失后果处理。
- 不匹配任何架构，或某条必需能力要求没有匹配条目 → 不发布 root；可选能力没有匹配条目按缺失后果处理（IOMMU 为标记 `TRUSTED_UNISOLATED` 并继续启动）；不得按"最接近的"推断。
- 判据必须能从运行时事实判定，不使用型号、厂商名或市场名称。

## 索引

| 架构 | 主干 | 状态 |
|---|---|---|
| x86_64 | `x86_64/baseline.md` | `PROPOSED`（现行实现的要求登记，尚不构成新增承诺） |

x86_64 的 IOMMU 实现：`x86_64/iommu/vtd.md`（现行）；`x86_64/iommu/amdvi.md`（已登记，暂缓实现）。

## 怎么判断一台机器能不能起

先找架构目录的 `baseline.md`，逐条核要求；能力类要求再进入对应子目录选条目。可用 `boot_dump`：

```text
tables=… apic/fadt/mcfg/dmar/ivrs
topology … apic_mode=…
iommu implementation=absent|…
```

通用失败签名：

- CPU 缺项 → `panic: cpu: … is required`
- 无受支持 IOMMU 实现 → 无 activation plan，标记 `TRUSTED_UNISOLATED` 并继续启动（隔离模式不启用；要求隔离的 claim 仍拒绝）
- 无 UEFI root 来源 → `panic: production init: stage=source-isolation errno=-95`

## 变异规则

- 新增架构：新增 `<arch>/baseline.md` + 索引加一行，不改已有架构。
- 新增能力实现：在对应能力目录新增文件 + 该目录索引加一行（若有），不改 `baseline.md`。
- 新增要求：改进对应文件；检测点与缺失后果必须同时写出。
- 删除或放宽要求：必须说明哪条声明随之失效，并检查是否仍有文档依赖它。
- 只写"当前检测得到、缺失会拒绝"的项，不写"我们希望支持"。
