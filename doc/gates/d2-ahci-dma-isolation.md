# D2 ICH9 AHCI DMA隔离Gate

## Consumer边界

D2只支持QEMU q35上显式添加的独立次级`ich9-ahci` function和一块只读disk。driver在port 0启动时执行一次
`IDENTIFY DEVICE`，随后向独立client提供固定512-byte单扇区read service。每次只允许slot 0上的一个非NCQ
`READ DMA EXT`，使用一个PRDT并轮询完成。

该结果不是通用AHCI支持，也不覆盖默认q35 southbridge AHCI、真实硬件、write、IRQ或无IOMMU运行。

## 设备与资源

| 项目 | D2冻结值 |
| --- | --- |
| PCI function | acceptance lane固定segment 0、`0000:00:04.0`、requester ID `0x0020` |
| identity | vendor `0x8086`、device `0x2922`、class/subclass/prog-if `01/06/01` |
| group | trusted topology必须得出singleton `{0000:00:04.0}`，否则拒绝claim |
| controller | 显式次级`ich9-ahci`；排除默认`0000:00:1f.2` |
| MMIO | 只授予BAR5，32-bit non-I/O，长度至少`0x1000`，映射恰好一页UC、RW、NX |
| register coverage | runtime验证六port模型至少覆盖`0x3bc` bytes；越界register访问拒绝 |
| port | 只使用port 0；要求`PI[0]=1`、ATA signature、logical sector size 512、非零LBA48 capacity |
| interrupt | polling only；`GHC.IE=0`、`PxIE=0`，无Device IRQ capability |
| queue | slot 0、一个active command、service admission depth 1、非NCQ |
| command | startup `IDENTIFY DEVICE (0xec)`；service仅`READ DMA EXT (0x25)`、sector count 1 |
| transfer | 每request恰好512 bytes，一个PRDT、一个4 KiB data page |
| IOVA | 4 KiB aligned，所有extent末端低于`0x1_0000_0000` |
| no-IOMMU | 拒绝claim；不得enable bus master或把BAR安装给driver |

BAR4、ECAM、parent bridge、其他port、其他slot、INTx、MSI/MSI-X和raw PCI config均不进入bundle。受控PCI config
surface只允许读取identity/class/BAR5/Command，并修改、readback验证Memory Space和Bus Master位；Bus Master必须最后开启。

## DMA角色

| 角色 | 大小/对齐 | IOMMU direction | 生命周期 |
| --- | --- | --- | --- |
| command list | `1024/1024` | bidirectional | claim generation内持久 |
| received FIS | `256/256` | device-to-memory | claim generation内持久 |
| command table | `256/256` | memory-to-device | claim generation内持久 |
| read data page | `4096/4096` | device-to-memory | 单active request复用或idle时替换 |

driver只可把上述typed DMA object映射到其绑定的requester/domain；不能提交physical address、任意BDF、任意IOVA或提升
direction。command只能写data page的`[0, 511]`，`[512, 4095]`必须保持client canary不变。

## 启动顺序

1. 通过trusted PCI discovery确认identity、BAR5和singleton safe group。
2. claim committed时保持PCI Bus Master关闭。
3. 建立deny-all/blocked domain并attach trusted requester `0x0020`。
4. pin四个DMA角色并建立direction-bounded低4 GiB IOVA mapping。
5. 完成context/IOTLB invalidation并等待acknowledgement。
6. 向driver安装BAR5和受控PCI config authority，enable Memory Space。
7. 最后enable Bus Master并readback验证。
8. 完成最多2 s的BIOS ownership handoff；关闭global/port interrupt。
9. stop port，最多100 ms等待`CR|FR`清零；安装CLB/FB。
10. 分别启动`FRE`和`ST`，各最多100 ms等待`FR`和`CR`。
11. IDENTIFY成功、service endpoints就绪且driver READY后才发布Registry service。

当前QEMU-evidenced stop代码同时clear `ST|FRE`。是否为了真实硬件改成`ST -> CR`、再`FRE -> FR`保持TBD，不在D1猜测。

## Revoke顺序

normal revoke、driver crash、manager death和command timeout必须按以下安全顺序推进：

1. 原子进入`REVOKING`，拒绝新service request、DMA map和submit。
2. 停止driver process执行或撤销其BAR5 mapping，并完成remote TLB shootdown。
3. 保留kernel-owned UC cleanup mapping和IOMMU mapping。
4. 写`PxIE=0`、`GHC.IE=0`并清理port/global interrupt status。
5. 清除PCI Bus Master并readback验证。
6. 清`ST|FRE`，最多100 ms等待`CR|FR`清零；随后清CLB/FB和pending status。
7. normal stop失败时尝试该独立controller的`GHC.HR` reset；reset timeout当前保持TBD，必须由D2实现和QEMU evidence决定。
8. 将requester切到blocked domain或等价deny-all状态，并等待context/IOTLB invalidation完成。
9. 删除IOVA mapping、unpin pages、释放DMA object。
10. 释放BAR/config/requester authority，最后发布terminal receipt。

只有步骤1到10均形成可审计证据时才能发布`TERMINAL_RELEASED`。requester block、IOTLB completion或bus-master disable无法
证明时必须fail-stop且保留pins；reset失败但deny-all已证明时进入quarantine，不能自动rebind。

## IOMMU Fault

fault record至少绑定claim identity/generation、segment、requester ID、IOVA、read/write access、硬件可提供的fault category、
timestamp，以及requester block、bus-master disable和reset的结果。driver提交的BDF/requester不能参与authority判断。

fault处理先持久化immutable record并fault当前claim generation，再立即阻止新I/O、block requester并完成IOTLB invalidation；
随后停止driver/BAR访问、disable bus master、mask interrupt、reset/quiesce，最后才允许unmap和unpin。旧generation的domain、
DMA object、endpoint和service session不能控制restart后的generation。

## Acceptance

positive lane必须：

- 使用只读deterministic disk image，至少100次跨多个LBA的独立client read，逐扇区与host image匹配。
- 每次恰好512 bytes、slot 0、一个PRDT、无重叠command；data page canary保持不变，host disk hash不变。
- generation 1正常read并在active read中被terminate；generation 2使用全新claim/domain/IOVA/service完成read；generation 3保持
  resident。
- 每次completion后pin、IOVA和request mapping回到per-request baseline；最终domain、requester attach、capability、physical
  lease、process、endpoint和cleanup debt回到预期baseline。

negative/fault lane必须覆盖：

- 无IOMMU、group扩大、requester mismatch、BAR shape错误和非ATA/非512/LBA48设备拒绝。
- 四个DMA角色的allocation/pin/map失败，以及domain create、requester attach、IOTLB completion失败。
- enable bus master前后、`FRE`后、`ST`后、`PxCI` publish前后、completion前后的driver/manager death。
- PRDT越过mapping、跨data page末端、stale IOVA和错误direction产生可归属IOMMU fault。
- command timeout、`CR|FR`不清、HBA reset timeout、bus-master clear/readback失败、requester block失败和IOTLB timeout。
- 第二个并发request得到有界backpressure；malformed opcode、长度、attachment、rights、LBA和stale session只造成request-local错误。

Gate必须对实际ack/readback后的事件记录校验以下相对顺序，不能只检查提前打印的marker。Normal revoke、driver crash、
manager death和command timeout使用：

```text
stop-new-I/O
driver-BAR-access barrier
interrupt mask
bus-master disable/readback
port stop/reset
requester block/detach
IOTLB completion
IOVA unmap
unpin
terminal publication
```

IOMMU fault使用独立紧急顺序：

```text
fault persist
stop-new-I/O
requester block/detach
IOTLB completion
driver-BAR-access barrier
bus-master disable/readback
interrupt mask
port stop/reset
fault-handler/ISR quiescent barrier
final FRCD drain
fault epoch handoff
IOVA unmap
unpin
terminal publication
```

Faulted generation在requester block/IOTLB completion后仍须disable Bus Master并完成controller quiesce/reset，随后与
fault handler、in-flight ISR和RID-generation切换建立原子quiescent barrier，再执行最终FRCD drain并发布fault epoch handoff
receipt。只有确认设备不再产生DMA、旧handler已退出且全部pending hardware record已persist/ack，才允许IOVA unmap、terminal
publication或下一generation rebind。同RID的late record不得归属新claim generation；无法建立producer-quiescent cut或完成
final drain时sticky fail-stop并禁止rebind。

## 明确非目标

- 通用AHCI、默认q35 AHCI、真实ICH9硬件、ATAPI、port multiplier、hotplug和多port。
- write、flush、discard、write-zeroes、partition或filesystem。
- NCQ、多slot、多segment、超过512-byte transfer和64-bit IOVA。
- INTx、MSI/MSI-X、interrupt remapping、PASID、ATS、PRI、SVA。
- expanded IOMMU/reset group、FLR、secondary bus reset和`TRUSTED_UNISOLATED`。
- 稳定DMA/IOMMU/block ABI promotion，或把D2结果推广为任意class `01/06/01`设备支持。

## 保持TBD

- VT-d root/context table和invalidation API的具体实现及public syscall/rights/record编号。
- DMAR scope到minimum safe group的算法和fault delivery机制。
- `GHC.HR` reset timeout及reset失败后可释放pins的精确证明条件。
- command list在目标QEMU模型上的最小IOMMU permission是否确需bidirectional。
- service wire和Registry key；D1只冻结行为和authority边界。
- QEMU版本下限、OVMF分配的BAR base/legacy IRQ line、disk model/serial/capacity。
- D2 artifact是否禁用现有boot-time AHCI diagnostic，避免同一function重复ownership。

现有[`ahci-boot-diagnostic.md`](ahci-boot-diagnostic.md)只证明boot-time IDENTIFY ownership和rollback，不是IOMMU、userspace
service、requester fault或restart证据。
