# CPU、中断与 fatal diagnostics 发布 Gate

状态：`REQUIRED CONTRACT`

本文定义Phase 2及后续SMP路径的异常frame、APIC fallback和全核终止验证契约。当前实现、限制和最新result identity分别由
`doc/status/current.md`与Scaffold result/receipt拥有；普通integration PASS不能替代本Gate的专门证据，本文件也不声明当前PASS。

## Required不变量

### Exception error-code frame

x86-64的`#CP`（vector `0x15`）、AMD `#VC`（`0x1d`）和`#SX`（`0x1e`）由CPU压入error code。汇编入口必须与
`#TS/#NP/#SS/#GP/#PF/#AC`使用同一种WITHERR frame，不得额外伪造零error code。`intr_regs_frame`对vector、error code、RIP、CS
的offset以及汇编使用的CS相对offset必须有编译期断言。

`#DF/NMI/#MC`必须使用每CPU独立guarded IST；fatal IST入口不得依赖GS、FPU、普通锁或scheduler。CPL0普通异常的二次嵌套必须进入
有界emergency record和全核终止路径，不得静默只停本CPU。

### Local APIC mode 与 CPU baseline

- BSP和每个AP必须通过`cpu_validate_required_features()`；要求清单与缺失后果见
  `doc/implementation/platforms/x86_64/baseline.md`的CPU节。
  可选x2APIC不属于基线。
- disabled local APIC 先进入 xAPIC，随后才允许进入 x2APIC；x2APIC fallback
  使用 `x2APIC -> disabled -> xAPIC` 的合法 transition。
- xAPIC mode 将 MSR APIC base 与 MADT 地址统一，并拒绝不可表示的物理地址和
  大于 255 的 CPU APIC ID。
- xAPIC ICR delivery-status 有界等待；fatal NMI只向`CPU_DIAG_READY` snapshot中的目标CPU
  逐个定向发送，并在每次写ICR前有界等待，避免命中尚无有效IDT/IST的partial-start CPU。

### Stable-SMP fatal stop

Fatal state必须在任何COM1输出前选出唯一owner。Owner先为`CPU_DIAG_READY` snapshot中的每个远端CPU发布per-CPU target bit，再定向
发送NMI；只有已标记CPU可以通过一次性ACK并停止，非目标NMI不得污染ACK计数。Owner完成有界stop等待后重新初始化COM1，再输出独立
versioned panic/exception/IST、bounded stack、stop及ring section。

在开始逐个启动AP前，BSP必须发布NMI stop availability；这只表示fatal NMI handler/IDT/APIC
路径可用，不表示所有 AP 已启动。第一个 panic、CPL0 fatal 或 nested fatal 通过原子 CAS
成为 owner，向其他 CPU 定向发送 NMI；等待目标只统计已经发布 `CPU_DIAG_READY` 的 AP，
远端在NMI/IST入口通过per-CPU CAS至多发布一次ACK，随后只执行`cli; hlt`。owner仅作固定
上界等待，不取普通锁、不依赖clocksource，也不会因缺失ACK永久挂起；完成stop并重新初始化
COM1后，缺失ACK输出`terminal-stop incomplete`，否则输出唯一`terminal-stop complete`。

每个CPU必须在ACK/election前保存one-shot crash slot，`cpus.v1`按APIC ID导出最多256个CPU的完整committed
context并保留missing/active降级证据。panic与普通kernel exception输出image-relative bounded stack trace，
terminal reader以commit generation检查并将当前bounded ring尽可能完整地按hex编码输出（容量上限32 KiB）。
COM1失败不得阻止halt。

Scaffold中具有稳定result identity的fatal-stop Gate必须验证：

- guest 到达明确的 fatal-stop probe，而不是启动期偶然 panic；
- QEMU `isa-debug-exit` status 为 panic 对应的 7；
- owner在退出前收到本次started target snapshot中的全部远端ACK；
- serial 中不存在 `terminal-stop incomplete`。

Release aggregate必须包含fatal-stop、双模式partial-AP fatal-stop和xAPIC fallback的typed result；精确profile ID和结果只由当前
ReleaseSpec及其receipt拥有。

## Required Evidence

- GCC/Clang与Debug/Release构建、host tests及repository checks必须通过。
- x2APIC与xAPIC fallback topology都必须验证BSP/AP mode transition、timer、IPI、TLB shootdown和普通integration矩阵。
- Fatal-stop必须到达受控probe、返回精确terminal status、收到全部started remote CPU ACK，且没有`terminal-stop incomplete`。
- Partial-start Gate在x2APIC与xAPIC两种模式都必须覆盖AP已启动/未启动边界。精确轮数、数量和结果只由本次Scaffold result/receipt拥有。

## 正式发布前仍需完成

1. 在至少一台 xAPIC 和一台 x2APIC 真机验证 BSP/AP 启动、timer、IPI、TLB
   shootdown、NMI IST 和 panic stop；QEMU 不能证明 chipset/firmware delivery 行为。
2. 在多 IOAPIC、非零 BSP APIC ID 和 ISO/SCI 真机拓扑验证 destination 与 GSI routing。
3. 当前 stop 协议终止 CPU，不等价于 IOMMU/DMA containment。Phase 2 发布清单必须
   证明所有 bus-master device 在进入服务前有明确 ownership/quiesce，或引入可验证的
   IOMMU/设备 emergency-stop；不能把 CPU ACK 当作 DMA 已停止的证据。
