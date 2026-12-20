# x86_64 平台基线

状态：`PROPOSED`（现行实现的要求登记，尚不构成新增承诺）

## 适用判据

运行在 x86_64 long mode。这是本目录的身份条件；固件、表、总线是必需要求，IOMMU 是可选能力要求（见 KARCH-015）。

## 要求

| 能力 | 要求 | 检测点 | 缺失时 |
|---|---|---|---|
| CPU | 见下节 | `cpu_validate_required_features()`（`src/arch/x86_64/kernel/cpu.c:66-85`） | `panic: cpu: <项> is required` |
| 固件 | UEFI 2.x；EFI 阶段能取到 PCI Root Bridge I/O Protocol 且 `Configuration()` 成功 | EFI 阶段 `locate_handle_buffer` + `open_protocol` + `Configuration()` | 取不到 root 来源，不发布 root |
| ACPI 表 | MADT、MCFG、HPET 存在且通过各自校验；IOMMU 描述表（DMAR/IVRS）由对应实现条目负责 | 表管理器 + 各消费者解析 | 对应消费者拒绝 |
| 总线 | MCFG 描述的 ECAM 可访问 | `pci_topology_init()` + 枚举 | 无法枚举 requester，不发布 root |
| IOMMU | 可选能力：存在 `iommu/` 下某个条目且其判据在本机成立、要求全部满足时启用隔离 | 各实现条目自己的判据 | 无匹配实现时标记 `TRUSTED_UNISOLATED` 并继续启动（隔离模式不启用） |

本文件只说"需要什么能力"，不说"由哪家实现、以什么条件提供"。后者见 `iommu/`。

## CPU

最低要求（缺一项即拒绝启动）：

- long mode 与 64 位页表
- NX（`EFER.NXE`）
- TSC、APIC
- PAT，且进入 Zero 时 `IA32_PAT` 已经是既定的标准 cache-type layout
- x87、SSE、FXSAVE/FXRSTOR 与 `CR4.OSFXSR`
- 扩展 CPUID 叶可用

可选能力（检测成功后才启用，不属于基线，任何代码路径不得默认存在）：

XSAVE/OSXSAVE/XSAVEOPT、AVX/AVX2/FMA/BMI1/BMI2、CMPXCHG16B/LAHF-SAHF/SSE3/SSSE3/SSE4.x/POPCNT、
PCID/INVPCID、x2APIC、1 GiB page、invariant TSC/TSC deadline timer、SMEP/SMAP。

CPU 的 PAT layout 处理、xstate 策略、AVX 检测规则和构建参数归
`doc/implementation/x86-64-cpu-baseline.md`；本文件只拥有要求清单。

## 失败签名

- CPU 缺项 → `panic: cpu: … is required`
- 无受支持 IOMMU 实现 → 无 activation plan，标记 `TRUSTED_UNISOLATED` 并继续启动（隔离模式不启用；要求隔离的 claim 仍拒绝）
- 无 UEFI root 来源 → `panic: production init: stage=source-isolation errno=-95`

## 与其它文档

- CPU 机制与策略：`doc/implementation/x86-64-cpu-baseline.md`
- IOMMU 实现要求：`iommu/`
- VT-d activation、覆盖范围与失败分类：`doc/implementation/vtd-deny-all-activation.md`
- root 来源（UEFI handoff 与候选）：`doc/roadmap/device-graph.md`
- "不可变 source"的含义：`doc/architecture/root-bundle-and-kernel-closure.md` 的 Fail Closed

冲突时：机制以对应 owner 为准，要求以本文件（及 `iommu/` 对应条目）为准。
