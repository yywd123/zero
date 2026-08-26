# x86_64 CPU 能力基线

本文定义 Zero 支持的最低 CPU 能力和可选扩展策略。目标是覆盖约 2010 年前后的
主流 64 位 PC 平台，同时避免为早期 AMD64、32 位兼容模式或少见扩展增加长期维护
成本。

## 支持边界

- 只支持 x86_64 long mode 内核。
- 只支持 64 位 ring3 程序，不提供 32 位内核、compat mode、VM86 或 32 位 syscall ABI。
- 内核 C/汇编采用通用 **x86-64 标量基线**；不允许编译器仅因构建主机较新就生成
  x86-64-v2、AVX 或其他未在启动阶段 gate 的指令。
- 新增强能力必须运行时探测；缺少可选能力时使用基础路径或明确关闭对应功能。

## 最低能力

最低支持平台要求：

- long mode 与 64 位页表。
- NX（`EFER.NXE`）。
- APIC、TSC。
- PAT，且firmware进入Zero时`IA32_PAT`必须已经是Zero采用的标准cache-type layout。Early direct map保持
  firmware leaf selector；非标准layout无法在不翻译全部现存mapping的情况下安全重写，因此当前明确拒绝启动。
- x87、SSE、FXSAVE/FXRSTOR，以及 `CR4.OSFXSR`。

构建参数显式使用 `-march=x86-64`。NX 在早期启动阶段通过 CPUID 强制验证；APIC、
定时器和 ACPI 平台能力在对应初始化阶段验证。若未来提高到 x86-64-v2，必须同时修改
编译参数、BSP/AP 启动检查和缺失能力的拒绝启动测试，不能只提高其中一侧。

## 可选能力

以下能力不属于最低基线，只能在检测成功后启用：

- XSAVE、OSXSAVE、XSAVEOPT。
- AVX、AVX2、FMA、BMI1/BMI2。
- CMPXCHG16B、LAHF/SAHF、SSE3、SSSE3、SSE4.1、SSE4.2、POPCNT。
- PCID、INVPCID。
- x2APIC。
- 1 GiB page。
- invariant TSC、TSC deadline timer。

AVX 不能只检查 CPUID AVX bit，还必须同时满足 XSAVE、OSXSAVE，并确认 XCR0 已启用
x87、SSE 和 AVX state。AVX-512、AMX 等大状态扩展暂不启用。

## XState 策略

当前稳定路径继续使用 eager FXSAVE/FXRSTOR，保存 x87、SSE 和 MXCSR 状态。它已经
满足 Phase 2 的上下文隔离 Gate。

未来迁移 XSAVE family 时：

- xstate buffer 大小和对齐由 CPUID leaf `0xD` 决定，不能写死为 512 字节。
- XCR0 只启用内核明确支持并测试过的组件。
- 优先支持 x87 + SSE，随后可选 AVX；暂不开放 AVX-512/AMX。
- thread 公共 ABI 不暴露内核 xstate buffer 布局。
- 不支持 XSAVE 的基线 CPU 继续使用 FXSAVE fallback。

## 不属于基线的特性

Zero 不因以下能力缺失而拒绝启动：

- x86-64-v2 的增量指令能力。
- AVX/AVX2。
- x2APIC。
- PCID/INVPCID。
- 1 GiB page。

这些特性只能优化实现，不能改变 capability、调度、内存隔离等公开语义。

LA57不属于当前可选fallback集合。Zero只支持四级分页；如果固件已经设置`CR4.LA57`，boot早期
明确拒绝启动。未来加入LA57必须作为独立paging architecture项目重新设计和验证，不能只增加CPUID
feature bit或恢复旧条件分支。

## 验证要求

修改 CPU 基线时至少需要：

1. 更新本文和构建参数。
2. 更新 BSP/AP 的早期 CPUID 验证。
3. 在缺少可选能力的 QEMU CPU model 上验证 fallback。
4. 在启用对应能力的 CPU model 上增加专门回归。
5. 保证普通构建、单元测试和四核 integration Gate 通过。
