# 单 PCI function 窄 device lease

状态：`CONFIRMED`

本文件冻结第一个 xHCI USB HID consumer 的公共窄 lease 接口。lease 只允许
production root 调用，内核拥有 VT-d isolated domain、DMA role 页、MSI-X
entry0（无 MSI-X 时为单 vector MSI）route 和 Bus Master 开关顺序；driver
不接触 raw PCI config、MSI-X table 或 MSI capability。实现见
`src/kernel/device/device_lease.c` 和 `src/kernel/device/irq_route_msi_pci.c`，
公共形状见 `include/zero/experimental/device_lease.h`。

## 接口

公共 area 为 `0x0f`，操作 `0x00..0x06`：

- `OPEN(bdf)`：校验 PCI function 存在、读取 BAR0 64-bit base、强制
  Memory Space 开启且 Bus Master 关闭、建立 VT-d allowing domain 和
  requester audit；若 requester 被 DMAR RMRR 覆盖，则把对应 RMRR 范围
  identity-map 进该 lease domain（映射失败销毁 domain 并 fail closed）。
  所有 lease 共享同一个 domain-id allocator（避免多个设备 lease 分配同一
  domain id），并跳过 boot preserve entries 实际占用的 id。返回 lease handle。
- `DMA_ROLE(lease, role, direction, length, result)`：创建并 commit 一个
  4 KiB memory object，安装 `MAP|CLOSE` cap 给调用者，映射到 low 4 GiB
  IOVA；结果返回 `memory_handle` 与 `iova`。首切片最多 80 个 role、每
  role 固定 4 KiB，方向为 1 TO_DEVICE、2 FROM_DEVICE、3 BIDIRECTIONAL。
  真机 xHCI 的 49 个 role（含 34 个 scratchpad 页）需要超过最初的 16 个上限。
- `ALLOW(lease)`：requester attach 后把 domain 切到 ALLOWING；不要求必须
  通过 `DMA_ROLE` 建 role（只要有 RMRR 或 role 的映射）。若替换了该
  requester 的 boot preserve context，成功后执行 boot domain retire
  （context/IOTLB invalidate 后释放表页）；retire 失败保留 boot entry 并
  记录 kernel log。
- `MSIX_ROUTE(lease)`：发现 MSI-X capability 时分配 external vector，
  安装 entry0 masked 路由、注册内核 handler 并开启 function MSI-X
  enable（readback 校验）；设备没有 MSI-X capability 但存在 MSI
  capability 时，改为关闭 MSI、写入单个 message address/data 并回读，
  注册同一 handler 后保持 MSI 禁用直到 `ARM`。两者皆无返回 `-ENODEV`。
- `ARM(lease)`：从 `ROUTED` 或没有中断 route 的 `ALLOWING` 状态开启
  Bus Master 并 readback；有 route 时 MSI-X 路径 unmask entry0，MSI 路径
  置 MSI Enable 并 readback；无 route 时不操作中断控制器，适用于 igfx
  这类 polling 驱动。
- `WAIT_IRQ(lease, since_sequence, deadline_ns, flags, event)`：等待本次
  lease 的 MSI-X/MSI 投递序号变化；`event.sequence` 单调递增，`NONBLOCK` 无变化
  返回 `-EAGAIN`，撤销唤醒等待者返回 `-EKEYREVOKED`。当前每 lease 至多
  一个等待者（窄切片，不提供多线程广播/ACK 队列）。
- `REVOKE(lease)`：按 mask/disable → unregister/quiescent → route revoke
  （MSI 路径清空 address/data）→ MSI-X disable（若适用）→ Bus Master off →
  domain block/detach → unmap → destroy 的顺序撤销。任一步失败保留 lease/domain/pins，返回错误。

## 顺序与边界

固定顺序：`OPEN → DMA_ROLE×N → ALLOW → MSIX_ROUTE → MMIO grant/map →
ARM → 控制器命令`。BAR0 的 driver MMIO 窗口仍走现有 `resource_grant`
（首消费者为 `0x0000..0x2fff`）；内核在 `OPEN` 建立 BAR0 的 UC 映射
供 MSI-X table 访问，root 之后对该窗口建 grant 时会 quarantine 前
3 页，table 页（`0x3000` 起）保留给 route provider。

首切片限制（不构成稳定 ABI 承诺）：

- 仅 root；正常路径显式 `REVOKE`，进程 finalizer 在异常退出时调用 `device_lease_process_exit()` 尝试同一撤销顺序；撤销失败时保留 lease、断开 owner 并 `printk` 暴露 orphan（fail closed，无自动恢复）。
- BAR0 假定 16 KiB、MSI-X 使用 entry0、单 vector（或单 vector MSI）；
  只支持一个 xHCI function，不支持 hotplug/remap。真机 xHCI 的 DBOFF
  位于 0x3000，因此 driver 的 MMIO grant 需要覆盖到 16 KiB 末尾。
- 当前 route 的 handler 记录单调中断序号并唤醒 `WAIT_IRQ`；待处理事件仍在
  xHCI event ring 里由 driver 消费。尚无通用 waitset IRQ source 或多向量队列。
- `owner_generation` 由 lease generation 生成，供内部 VT-d/route 撤销
  使用；尚未与 driver capability 或 device graph generation 合并。
- 真机 hardware effect、真实设备 DMA 和公共 DMA/IOVA syscall 仍需单独
  授权；本 lease 只证明 QEMU `qemu-xhci` 的虚拟设备路径。
