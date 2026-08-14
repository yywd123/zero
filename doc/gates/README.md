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
- 当前active/focused integration acceptance matrix：`../roadmap/testing.md#current-phase-acceptance-matrix`。
- Phase 6 focused命令：`./scaffold debug qemu-phase6-waitset`与
  `./scaffold debug qemu-phase6-call-completion`；两者均纳入clean milestone aggregate。

Gate 通过不自动代表 ABI promotion 或正式硬件发布。历史阶段 Gate 进入 `../archive/gates/`。
