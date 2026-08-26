# 验证 Gate 入口

本目录按验证对象组织当前 Gate：

- `build-and-artifact.md`：工具链矩阵、artifact isolation、可复现性和 milestone。
- `boot-firmware.md`：UEFI、early paging、ExitBootServices 和 AP bootstrap。
- `cpu-interrupt.md`：APIC、interrupt frame、fatal stop 和 SMP interrupt。
- `acpi-ioapic.md`：ACPI namespace、MADT 与 IOAPIC。
- `ahci-boot-diagnostic.md`：AHCI 启动期诊断和 DMA quiescence。
- `d2-ahci-dma-isolation.md`：VT-d/DMA isolation 的D2阶段边界和验收条件。
- `vtd-capability-discovery.md`：VT-d capability-only discovery、表像和fault readiness边界。
- `logging-diagnostics.md`：ring-only logging、用户态发布和terminal COM1 dump迁移Gate。
- 验收证据职责见`../roadmap/testing.md#evidence-owner`；`scaffold.toml`拥有Scaffold transaction profile声明，guest profile/suite membership
  必须收敛到单一typed target catalog。当前镜像偏差见`../status/current.md`。
- Phase 6快速定向命令：`./scaffold debug qemu-phase6-waitset`与`./scaffold debug qemu-phase6-call-completion`，各自只运行focused调试预算。
  Milestone lane使用`./scaffold debug qemu-release-phase6-waitset`与`./scaffold debug qemu-release-phase6-call-completion`。

Gate 通过不自动代表 ABI promotion 或正式硬件发布。历史阶段 Gate 进入 `../archive/gates/`。
