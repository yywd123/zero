# CPU、中断与 fatal diagnostics 发布 Gate

当前状态：**SOFTWARE GATE PASS；真机边界仍保留**。fatal-stop availability 现在在 AP
启动前发布；目标集合仍只统计已经 `CPU_STARTED` 的 CPU。Release partial-start 注入在 AP1
启动后、AP2 启动前触发受控 panic，证明已启动 AP 会 ACK，而尚未启动 AP 不会被错误计数。

本文记录 Phase 2 发布前对 `cpu.c`、`apic.c`、`intr.S`、`intr.c`、IOAPIC
及其公共头文件的定向审查结论。普通 integration PASS 不能替代异常 frame、APIC
fallback 和全核终止协议的专门证据。

## 已关闭的代码问题

### Exception error-code frame

x86-64 的 `#CP`（vector `0x15`）、AMD `#VC`（`0x1d`）和 `#SX`
（`0x1e`）由 CPU 压入 error code。汇编入口现在与 `#TS/#NP/#SS/#GP/#PF/#AC`
使用同一种 WITHERR frame，不再额外伪造零 error code。`intr_regs_frame` 对
vector、error code、RIP、CS 的 offset 以及汇编使用的 CS 相对 offset 均有编译期断言。

`#DF/NMI/#MC` 继续使用每 CPU 独立 guarded IST；fatal IST 入口不依赖 GS、FPU、
普通锁或 scheduler。CPL0 普通异常的二次嵌套不再静默只停本 CPU，而是进入有界
emergency record 和全核终止路径。

### Local APIC mode 与 CPU baseline

- BSP 和每个 AP 都检查 TSC、APIC、PAT、FXSAVE/FXRSTOR、SSE、NX；可选 x2APIC
  不属于最低基线。
- disabled local APIC 先进入 xAPIC，随后才允许进入 x2APIC；x2APIC fallback
  使用 `x2APIC -> disabled -> xAPIC` 的合法 transition。
- xAPIC mode 将 MSR APIC base 与 MADT 地址统一，并拒绝不可表示的物理地址和
  大于 255 的 CPU APIC ID。
- xAPIC ICR delivery-status 有界等待；fatal NMI只向`CPU_DIAG_READY` snapshot中的目标CPU
  逐个定向发送，并在每次写ICR前有界等待，避免命中尚无有效IDT/IST的partial-start CPU。

### Stable-SMP fatal stop

当前实现已经完成terminal stop基础迁移：fatal state在任何COM1输出前选出唯一owner，
owner先为`CPU_DIAG_READY` snapshot中的每个远端CPU发布per-CPU target bit，再定向发送NMI；只有
已被标记的CPU可以通过一次性ACK并停止，非目标NMI不能污染ACK计数。owner完成有界stop等待后
重新初始化COM1，再输出独立versioned panic/exception/IST、bounded stack、stop及ring section。

在开始逐个启动 AP 前，BSP 发布 NMI stop availability；这只表示 fatal NMI handler/IDT/APIC
路径可用，不表示所有 AP 已启动。第一个 panic、CPL0 fatal 或 nested fatal 通过原子 CAS
成为 owner，向其他 CPU 定向发送 NMI；等待目标只统计已经发布 `CPU_DIAG_READY` 的 AP，
远端在NMI/IST入口通过per-CPU CAS至多发布一次ACK，随后只执行`cli; hlt`。owner仅作固定
上界等待，不取普通锁、不依赖clocksource，也不会因缺失ACK永久挂起；完成stop并重新初始化
COM1后，缺失ACK输出`fatal-stop incomplete`，否则输出唯一`fatal-stop complete`。

当前每CPU在ACK/election前保存one-shot crash slot，`cpus.v1`按APIC ID导出最多256个CPU的完整committed
context并保留missing/active降级证据。panic与普通kernel exception输出image-relative bounded stack trace，
terminal reader以commit generation检查并将当前bounded ring尽可能完整地按hex编码输出（容量上限32 KiB）。
COM1失败不得阻止halt。

独立 `make run-qemu-fatal-stop` 以四核受控 panic 验证：

- guest 到达明确的 fatal-stop probe，而不是启动期偶然 panic；
- QEMU `isa-debug-exit` status 为 panic 对应的 7；
- owner 在退出前收到所有三个远端 ACK；
- serial 中不存在 `fatal-stop incomplete`。

发布aggregate使用`debug.qemu-release-fatal-stop`、双模式partial-AP fatal-stop和
`debug.qemu-release-xapic`。三者均由`./scaffold release milestone`的有序ReleaseSpec强制执行。

## 当前验证证据

- Debug 与 Release 强制全量构建通过。
- 当前 host unit tests 12/12 通过。
- 四核 QEMU `-cpu max`（x2APIC）、2 轮、27 项测试通过，页数 `131/131`。
- Scaffold integration runner的Python语法与相关diff whitespace检查通过。
- xAPIC fallback matrix（`max,-x2apic`、4 CPU、2 iterations）已通过：27 项共执行 54 次，
  0 skip、0 failure，页数 `132/132`；证明 BSP/AP mode transition、timer、IPI 和普通矩阵
  在无 x2APIC 路径成立。
- 四核 `make run-qemu-fatal-stop` 已通过：probe 到达，panic debug-exit status 正确，owner
  收到三个远端 ACK，且无 `fatal-stop incomplete`。
- Release partial-start Gate 在 `max`（x2APIC）和 `max,-x2apic`（xAPIC）均通过：AP1 启动
  后、AP2 启动前注入 panic，两组均出现 positive ACK marker 且无 incomplete marker。

## 正式发布前仍需完成

1. 在至少一台 xAPIC 和一台 x2APIC 真机验证 BSP/AP 启动、timer、IPI、TLB
   shootdown、NMI IST 和 panic stop；QEMU 不能证明 chipset/firmware delivery 行为。
2. 在多 IOAPIC、非零 BSP APIC ID 和 ISO/SCI 真机拓扑验证 destination 与 GSI routing。
3. 当前 stop 协议终止 CPU，不等价于 IOMMU/DMA containment。Phase 2 发布清单必须
   证明所有 bus-master device 在进入服务前有明确 ownership/quiesce，或引入可验证的
   IOMMU/设备 emergency-stop；不能把 CPU ACK 当作 DMA 已停止的证据。
