# AHCI 启动期诊断发布 Gate

## 发布边界

当前 AHCI 代码只允许作为 boot-time IDENTIFY 诊断器。它不发布块设备、IRQ、热插拔或
用户态驱动 ABI，也不会占用 PCI driver binding。通用 device/driver framework 在具备
resource claim/revoke、quiesce/remove 和 DMA transaction 生命周期前保持冻结。

## 必须成立的不变量

- CLB、Rx FIS、command table 与 IDENTIFY buffer 在硬件可见前进入 `ahci_port_data_t`
  的唯一所有权；禁止在途局部裸指针。
- buffer 只能在 `PxCMD.CR/FR` 均清零后释放；随后清除 CLB/FB、port/global interrupt
  状态并保持 GHC.IE 关闭。
- 正常完成和可恢复错误都恢复 probe 前的 PCI Command 与 GHC（GHC.IE 强制关闭），清空
  `driver_data`，返回 0 或负 errno，driver core 不得绑定 AHCI。
- 若 port 无法在有界时间内 quiesce，必须 panic fail-stop；不得释放 DMA backing，也不得
  把控制器标记为成功绑定后继续启动。

## QEMU 定向故障注入

旧`inject_mask` 8/16/32/256 Gate及其Make/shell编排已经退役，当前named manifest registry不包含AHCI injection。
在QEMU/storage介质提供真实ATA target前，本节不是可执行发布Gate。重建时必须使用唯一named injection ID分别表达
command-table allocation failure、IDENTIFY-buffer allocation failure、transaction timeout和permanent quiesce failure，
不得恢复数字mask、共享bit或无consumer注册项；permanent quiesce failure仍预期受控fatal-stop，而不是继续执行integration tests。

重建后的每条named injection必须验证对应错误原因、driver保持unbound、DMA/PCI/GHC回滚和资源基线；permanent quiesce failure必须进入
受控fatal-stop。历史数字mask、固定marker和旧测试总数只描述旧提交，可从Git恢复，不再构成当前release Gate。

## 尚不能由 QEMU 证明的边界

QEMU AHCI 能响应 ST/FRE clear，无法稳定模拟“控制器永久保持 CR/FR”这种硬件失控。因此
`port_release_dma_buffers()` 的第二次有界 quiesce 仍失败时只验证代码上的 fail-stop 分支，
尚无真实硬件/故障设备执行证据。正式块服务或真实硬件支持不得以本 Gate 替代 IOMMU、HBA
reset、IRQ drain、remove/shutdown 与掉电测试。

D2首个DMA consumer已冻结为独立次级ICH9 AHCI的单扇区只读service；其IOMMU/requester、fault、restart和revoke Gate见
[`d2-ahci-dma-isolation.md`](d2-ahci-dma-isolation.md)。两条Gate不能互相替代。
