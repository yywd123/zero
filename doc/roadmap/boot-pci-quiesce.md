# Boot 期 VT-d 前 endpoint Bus Master quiesce

状态：`CONFIRMED`（2027-01-01 维护者确认）

本文件补充 `doc/implementation/vtd-deny-all-activation.md` 的 production
`VTD_DENY_ALL_ACTIVATION` lane：在 VT-d activation 之前由 Kernel 清零未认领 PCI
endpoint 的 Bus Master。它不改变 activation 事务本身、不改公共 ABI，也不改变
userspace 的 `device_lease` 权限。

## 问题与范围

Sample 真机在 VT-d deny-all activation 后，仍由 UEFI 固件保持扫描输出的 iGPU
（`00:02.0`，requester `0x0010`）会持续产生 DMA fault；FSTS `PFO` 触发当前
fault handler 的 fail-stop，导致 root 尚未运行就 panic。用户态枚举发生在 root
启动之后，早于 VT-d activation，不能作为 boot quiesce 的输入；Kernel 已有
MCFG/ECAM 枚举和 PCI config 访问，使用同一条内核枚举链路完成前置 quiesce。

## 固定顺序与语义

Production `VTD_DENY_ALL_ACTIVATION` 在调用 `vtd_runtime_activate_deny_all()` 前执行：

1. `pci_enumerate_mcfg()` 建立有界 PCI topology；返回错误或发现 0 个 function
   时 panic（fail closed）。
2. `pci_topology_snapshot_capture()` 捕获快照并通过 topology validation。
3. 对快照中每个 endpoint function（`header_type` 为 normal 且 base class 不是
   `0x06`）：读取 2-byte `PCI_COMMAND`；若 `BUS_MASTER=1`，清除该位并保留其余位，
   写回后再次读取；readback 必须与期望值一致。
4. 任一 config 访问、readback 或 enumeration 失败立即 panic，不进入 VT-d
   activation，不允许部分设备进入隔离域。

bridge/root port（base class `0x06` 或 bridge header type）不在本切片清零，避免
截断下游转发；bridge 自身的 Bus Master 策略另行裁决。`pci_requester_audit_deferred`
仍保持，之后的 `device_lease` requester audit 照旧走 deferred 路径。

## 影响与边界

- 所有未认领 endpoint 在 VT-d activation 前关闭 Bus Master；之后需要 DMA 的
  device 必须通过已有 lease/authority 路径重新开启。
- iGPU 扫描输出停止，显示会黑屏；串口/headless 路径继续工作。正式显示共存需要
  后续 iGPU allowing domain（拒绝把全物理内存或 pass-through 当作 allowing domain）。
- 清零 BME 不等价于撤销 BME=1 之前已完成的 DMA；本决定只保证 activation 提交前
  未认领 endpoint 不再产生新的 Bus Master 事务，并在 activation 前完成 readback。
- 不发布公共 ABI，不改变 `device_lease` 的 `OPEN→ARM` 顺序，也不改变 VT-d
  activation 的 fatal-stop 契约。

## 验证

- Host unit：`unittests/pci_test.c` 覆盖 endpoint 清零、bridge 跳过、read/write/
  readback 失败。
- QEMU：`./scaffold debug production-vtd-deny-all-smoke`（含现有 activation 测试）
  与 `production-vtd-deny-all` 构建。
- 真机：家庭 Q270 机 `production-vtd-deny-all` + `xhci-monitor`，验证 activation
  不再被 iGPU fault 打断，`xhci-hid: monitor ready` 后串口出现 `kbdstate`/
  `mousestate` 变化。QEMU 结果不能代替真机 BME 对 iGPU 扫描输出的实际效果。
