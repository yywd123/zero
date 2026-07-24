# Boot / Firmware Phase 2 发布 Gate

本文记录 UEFI entry、early paging、ExitBootServices、ACPI table policy 和 AP
bootstrap 的当前正式发布边界。这里的“通过”要求固件 ABI 与异常输入路径可证明，不能只以
单一 OVMF 正常启动代替。

## 已闭合的代码不变量

- EFI system table、boot services、runtime services 和 loaded-image protocol 的关键字段均有
  编译期 ABI offset 断言。入口在使用固件服务前校验 image handle、table signature、table
  size 和必要服务指针。
- `_start` 只负责把 UEFI Microsoft x64 ABI 的 `RCX/RDX` 与注入的 `_DYNAMIC/image_base`
  交给 `EFIAPI kernel_entry`；内核 authority 在入口校验后立即固化。当前构建使用 PIC small
  model，避免 large-model GOT 序列绕过项目仅支持的 `R_X86_64_RELATIVE` 重定位模型。
- early page table 明确只导入 firmware `root[0]` 的低 512 GiB identity window。固件可保留
  其他 lower-half root 中的 reserved/MMIO 映射，但它们不会被静默导入。所有新建 page-table
  page 都限制在该窗口，PGD 还额外限制在 4 GiB 以下以满足 AP trampoline 的 32-bit CR3。
- ExitBootServices 使用有界 buffer growth 和 `EFI_INVALID_PARAMETER` map-key retry。最后一次
  `GetMemoryMap` 到 `ExitBootServices` 之间不再分配；失败达到上限后 fail-stop。
- `SetVirtualAddressMap` 使用固件返回的原始 descriptor 顺序。只有带
  `EFI_MEMORY_RUNTIME` 的 descriptor 获得 higher-half `VirtualStart`，其他 descriptor 必须为
  0。usable RAM 与 runtime range 若超出 bootstrap direct map 会明确拒绝；reserved/MMIO 高
  descriptor 可以保留但不能被 allocator 导入。
- arch pmem 从 `physical_start` 构造 Zero 自己的 direct-map 地址，不再把 UEFI
  `VirtualStart` 错当作普通 RAM 地址。SetVirtualAddressMap 后的 EFI pointer 同时接受 identity
  physical 和已转换的 higher-half runtime 形式，并在访问 ACPI configuration table 前归一化。
- RSDP 在交给 uACPI 前验证 `"RSD PTR "` signature、revision、declared length、v1 checksum
  和 extended checksum。uACPI 启用 bad checksum fatal、bad expected-signature fatal 和
  proactive checksum，坏固件表不能降级进入 namespace/device discovery。
- ACPI runtime event 仍冻结：项目没有调用 `uacpi_finalize_gpe_initialization()`，deferred work
  接口稳定返回 `UNIMPLEMENTED`，因此 GPE/Notify 不属于 Phase 2 能力。namespace 初始化所需
  mutex/event 只提供当前同步语义；实现可 drain worker 前不得发布 runtime event API。
- AP bootstrap image 必须不超过一个 4 KiB executable page；参数 offset 与两页保留窗口有
  编译期断言。AP readiness 使用 release/acquire 发布，code copy 完成后 trampoline 页收紧为
  RX，再发送 INIT/SIPI。

## 异常输入证据

host 合成测试覆盖：

- RSDP 坏 signature、v1 checksum、extended checksum、revision、declared length 和短映射；
- EFI runtime map 保持 descriptor 顺序、非 runtime VirtualStart 清零、runtime 地址转换；
- usable/runtime range 超 direct-map window 明确返回 `-ERANGE`；
- descriptor stride、地址、页数和物理地址宽度溢出继续由 pmem validator 覆盖。

Debug host 当前通过 12/12 测试组。

隔离的 q35 OVMF、4 vCPU、seed=3、2 iterations QEMU matrix 已通过：27 项 guest
integration test 为 0 failure，AP 0-3 均完成启动，buddy 页计数 `131/131` 闭合。日志同时证明
strict ACPI policy 成功加载 RSDP/XSDT/DSDT/FADT/MADT/HPET/MCFG，namespace 初始化和静态
device discovery 完成。

## 尚未关闭的发布证据

- 需要至少一台非 OVMF 固件验证 ExitBootServices map-key retry、runtime descriptor 和 ACPI
  strict checksum policy。严格 policy 可能暴露真实机器的坏表；正式支持矩阵不能以放宽校验
  替代固件缺陷记录。
- Phase 2 明确不支持 usable RAM 或 EFI runtime range 位于 512 GiB 以上。高 reserved/MMIO
  descriptor 本身允许存在，但只有经过各设备资源窗口校验的范围才能访问。

## 验证命令

```sh
make -j4 all
make run-unittest
ZERO_TEST_ITERATIONS=2 ZERO_TEST_INJECT_MASK=0 ZERO_TEST_SEED=3 \
ZERO_QEMU_SMP=4 ZERO_QEMU_TIMEOUT=30 make run-qemu-integration
```
