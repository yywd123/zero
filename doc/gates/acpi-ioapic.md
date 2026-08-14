# ACPI / IOAPIC Phase 2 发布 Gate

本文记录 ACPI namespace、设备状态和外部中断拓扑的当前发布边界。

## 已闭合的不变量

- `uacpi_namespace_load()`、`uacpi_namespace_initialize()` 和`uacpi_set_interrupt_model()`的顶层失败
  均传播到启动主线；但uACPI内部允许部分SSDT、`_INI`或`_STA`失败后继续，当前实现尚未把逐项失败报告
  提升为完整namespace publication Gate，不能把顶层成功外推为所有AML初始化成功。
- ACPI 设备发布前求值 `_STA`。方法不存在时采用规范默认值 `0x0f`；求值失败或设备未同时
  标记为 present、enabled、functioning 时跳过该节点及整棵子树。
- MADT 解析验证 entry 边界、IOAPIC/ISO 数量上限、重复控制器、重复 override、保留 flag
  编码和非 ISA ISO。解析失败明确终止启动。
- 支持最多 8 个 IOAPIC，并在读取各控制器版本后建立 GSI 区间；重叠区间和指向空洞的
  ISO 均拒绝启动。
- IOAPIC redirection destination 使用启动 CPU 的真实 APIC ID，不再假定 APIC ID 0。
- uACPI SCI 安装经过 ISA source override 翻译，并把 polarity/trigger 写入 redirection
  entry。无 ISO 时采用 ACPI SCI 的 active-low、level-triggered 属性。
- 纯 MADT 拓扑解析和 ISA override 路由由 `unittests/acpi_test.c` 的合成表覆盖。

## 仍需真机证据的 Gate

以下不是静默降级；遇到超出当前模型的固件会明确拒绝启动：

- BSP APIC ID 大于 255 时需要 interrupt remapping，目前会 panic。Phase 2 支持矩阵必须
  明确排除该拓扑，或在发布前实现 IOMMU interrupt remapping。
- 当前仅接受 ACPI 定义的 bus 0（ISA）Interrupt Source Override。其他 bus 类型没有
  可证明正确的电气属性模型，因此会被拒绝。
- 静态容量为 8 个 IOAPIC、16 个 ISO；超过上限会被视作不受支持的 MADT，而不是截断。
- ACPI deferred work 仍未实现，因而 ACPI runtime event/GPE/Notify 不属于 Phase 2
  发布能力。SCI已安装并unmask，global-lock fixed event可能活跃；普通GPE因未finalize通常保持disabled。
  启用runtime event前必须由通用`INTERRUPT_EVENT`提供mask/snapshot/overflow/waitset/exact ACK/rearm，
  并由userspace firmware service提供drainable uACPI worker、Notify、controller dependency和关机同步。
- 当前uACPI IRQ binding使用固定slot/vector并把所有请求按ISA SCI路由，不能表达独立GPE block IRQ；
  `irq_unregister()`与OSL work-completion的同步假设也未闭合。该路径不得直接扩展为通用ACPI runtime。
- 正式 Gate 需要至少一台非零 BSP APIC ID 或多 IOAPIC 真机/虚拟平台的启动日志，证明
  destination 和跨控制器 GSI 选择；host 合成测试只能证明解析与路由算法。

## 验证命令

```sh
make -j4 all
make run-unittest
./scaffold debug qemu-integration
```

QEMU 的常见 q35 MADT 只有一个 IOAPIC，因而不能替代多 IOAPIC 真机 Gate。
