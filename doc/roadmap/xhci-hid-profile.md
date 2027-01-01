# xHCI USB HID 最小 DMA/IRQ profile

状态：`CONFIRMED`

本文件冻结首个 xHCI USB HID consumer 的**最小硬件、DMA 和中断范围**，供 DMA/IOVA 核心、
IRQ route/MSI-X backend、host 夹具和后续 QEMU integration lane 共用。它不定义公共 syscall、
对象编号、rights 位、driver manifest 或 userspace HID 协议；这些仍由各自的 owner 文档决定。
任何实现不得超出本 profile；扩展需要新的 profile 或明确修订。

## 范围和首验收环境

- 首验收 lane 固定 QEMU 9.2.1 `q35`、TCG、SMP1，显式添加一个 `qemu-xhci` function
  （实测 PCI identity `vendor=0x1b36`、`device=0x000d`、class/subclass/prog-if `0c/03/30`，
  BAR0 memory 64-bit、16 KiB），并显式添加与 `doc/implementation/vtd-deny-all-activation.md`
  一致的 `-device intel-iommu,aw-bits=39,intremap=off,caching-mode=off,device-iotlb=off`；
  DMA translation/drain 开启，interrupt remapping、scalable mode、PASID 关闭。claim 前必须
  readback `GSTS.TES=1`、`CAP.SAGAW`/39-bit HAW 匹配且 activation receipt 为 `ACTIVE`；
  否则 fail，不得把未经过 VT-d 的 DMA 当作 allowing-domain 证据。不使用默认 southbridge 的
  其他 USB controller。
- 一个 root port 上挂一个 USB boot HID 设备（键盘或鼠标二选一），不使用 hub、USB3 设备、
  多 slot、多 port、hotplug 或第二个 HID interface。
- 不使用 xHCI streams、不启用 PASID/ATS/PRI/SVA；`CONFIG.MaxSlotsEn=1`，只启用 slot 1、
  interrupter 0、EP0 control 和 EP1 interrupt IN。
- xHCI BAR0 是唯一 MMIO resource；driver surface 允许 BAR0 内 xHCI capability、operational、
  runtime（仅 interrupter 0）和 doorbell（仅 slot 1）所需窗口，具体 offset/长度白名单随 driver
  authority 测试冻结。BAR1 及以后、ECAM、PCI raw config、MSI-X table、未列入白名单的 BAR0
  offset、其余 interrupter/slot 不进入 driver surface。实际 BAR base、BDF 和 requester ID 来自
  trusted PCI topology，不由 driver 自报。

## 中断路由

- 首 profile 使用 **单个 MSI-X vector**（MSI-X table entry 0），只绑定 interrupter 0；
  其余 MSI-X entries 保持 masked，其余 interrupter 保持 disabled。
- 不接收 INTx、不使用 MSI（非 MSI-X）32-bit message、不共享 GSI/vector、不做 interrupt
  remapping；QEMU 首验收保持 `intremap=off`，不得把该结果推广为 remapping 支持。
- 选择 MSI-X 的原因：per-vector mask bit 可以在 route provider 的 `mask/unmask` 中建立可
  readback 的硬件后置条件；MSI 没有等价的 per-vector mask，首版不为它引入设备专用 mask
  分支。
- route provider 需要 `install-masked`、`mask`/`unmask` readback verify、`uninstall-drain`
  和 owner 死亡撤销；`INTERRUPT_EVENT` 公共形状和 exact ACK 语义仍归后续通用契约，不在本
  profile 冻结。
- hard handler 只做有界 acknowledge/snapshot；不得在 handler 中访问或等待 userspace。
  event ring 的消费和 HID report 处理留在 driver process context。

## DMA 角色

每个角色都是独立的 4 KiB pinned page，4 KiB aligned、低 4 GiB IOVA、独立不重叠 mapping；
每角色最大 1 segment。除下面列出的 CPU-owned 初始化写入外，driver 不能扩大方向或范围。

| 角色 | 大小/对齐 | IOMMU direction | 生命周期 | 用途 |
| --- | --- | --- | --- | --- |
| command ring | 4 KiB / 4 KiB，含 256 TRBs（末项 Link TRB） | TO_DEVICE | claim generation 内持久 | command ring segment |
| event ring | 4 KiB / 4 KiB，256 event TRBs | FROM_DEVICE | claim generation 内持久 | interrupter 0 event segment |
| ERST | 4 KiB / 4 KiB，1 entry | TO_DEVICE | claim generation 内持久 | event ring segment table |
| DCBAA | 4 KiB / 4 KiB，entry 0（scratchpad count>0 时指向 pointer array）和 entry 1（slot 1） | TO_DEVICE | claim generation 内持久 | device context base address array |
| input context | 4 KiB / 4 KiB | TO_DEVICE | claim generation 内持久 | slot/EP context 安装输入 |
| output context | 4 KiB / 4 KiB | BIDIRECTIONAL | claim generation 内持久 | slot 1/EP0/EP1 output context |
| EP0 transfer ring | 4 KiB / 4 KiB，256 TRBs | TO_DEVICE | claim generation 内持久 | control transfer TRBs |
| EP0 data | 4 KiB / 4 KiB | FROM_DEVICE | claim generation 内持久 | GET_DESCRIPTOR 数据缓冲 |
| EP1 IN transfer ring | 4 KiB / 4 KiB，256 TRBs，admission depth 1 | TO_DEVICE | claim generation 内持久 | interrupt IN TRB |
| EP1 report | 4 KiB / 4 KiB，实际长度 ≤ 64 B | FROM_DEVICE | 单 active report 复用 | boot HID input report |

补充约定：

- scratchpad：按 `HCSPARAMS2` 报告的 `MaxScratchpadBuffers` 增加一个 4 KiB pointer array
  （TO_DEVICE）和对应数量的 4 KiB scratchpad pages（BIDIRECTIONAL）；首验收 QEMU 要求
  count=0，非零时必须按上限（≤ 16）精确分配，超限 fail closed，不得忽略。count>0 时
  DCBAA entry 0 指向该 pointer array，array 前 count 项为各 scratchpad page 的 64-bit 物理
  地址，其余项清零；pointer array 与 scratchpad page 均 4 KiB 对齐、低 4 GiB IOVA。
- EP0 data 的单个 control data stage 最大 4 KiB；EP1 report 的单个 TRB 最大 64 B，页内
  其余 byte 保持 canary，除非控制器按 TRB length 写入。
- ring 的 Link TRB、Cycle State、doorbell 写入和 controller 写回的 dequeue pointer 都
  只落上述对应角色；不得把 output context 合并到 input context，也不得把 event ring 与
  ERST 共享 page。
- 所有角色（核心 10 个及非零 scratchpad 的 pointer array/pages）在 requester attach 前完成
  pin、map、IOTLB completion；attach 仍发生在 blocked domain，之后才切换为 allowing；
  allowing 切换与 Bus Master 开启严格按下面生命周期顺序。持久 ring/context 在每个 claim
  generation 内保持地址和方向稳定，不为单个 HID report unmap/remap。

## 生命周期要求

1. trusted topology 确认 xHCI identity、BAR0、singleton/安全 group 和 requester；保持
   Bus Master 关闭。同时满足 `doc/implementation/vtd-deny-all-activation.md` 的 claim 前置：
   VT-d runtime 为 `ACTIVE`、`GSTS.TES=1`，requester 唯一 DRHD 归属且不在 RMRR（否则以
   `-EPERM` 拒绝），claim 前全量 requester readable/covered 复核成功；任一条不满足不得
   attach、切换 allowing 或开启 Bus Master，并按 Stage 1 的 pre-commit 拒绝或 commit 后
   fatal-stop/quarantine 语义处理。
2. 建立 blocked domain；按上表 pin/map 所有角色（核心 10 个及非零 scratchpad 的 pointer
   array/pages）并完成 IOTLB completion；在 blocked domain 上 attach requester，此时设备
   仍命中 deny-all context；校验全部角色覆盖、方向和 IOTLB 完成证据。
3. 将 context/domain 从 blocked 切换为 allowing，完成 context cache/IOTLB invalidation、
   readback 和 receipt；失败保持 blocked、保留 pins/domain，不得继续控制器命令或开启
   Bus Master。
4. 只向 driver 安装 BAR0 和受控 PCI config/route authority；安装 interrupter 0 的 MSI-X
   route（masked），配置 ERST/event ring/command ring/DCBAA/context；scratchpad count>0 时
   同步建立 DCBAA[0] 指向的 pointer array 与 scratchpad pages。
5. 在 MSI-X 仍 masked 状态开启 Bus Master 并 readback；随后 unmask MSI-X 并 readback，
   确认 handler/route ready。只有 allowing、Bus Master=1 和 MSI-X unmask 均成功后才允许
   controller reset/handoff、等待 bounded ready，以及 enable slot/address device/configure
   EP0/EP1 等会产生 DMA 的控制器命令；任一步失败保持 blocked/masked、保留 pins/domain，
   不得发布 `RELEASED`。
6. normal revoke、driver crash、manager death 或 HID timeout 必须走 DMA/IRQ 的统一撤销顺序：
   停新 I/O → 撤 driver access/本地与远端 TLB → mask MSI-X vector 并 readback →
   bounded 等待在途 handler 越过 quiescent barrier 并完成 route uninstall-drain（失败即
   quarantine、保留 pins/domain）→ 关闭并 readback Bus Master → stop/halt/reset controller →
   block/detach requester → 等 IOTLB completion → unmap → unpin → terminal receipt。任一步
   不能证明时保留 pins/domain，fail closed，不得发布 `RELEASED`。
7. 旧 claim generation 的 ring、event、MSI-X vector、IOVA 和 capability 不得控制重启后的
   generation；event delivery 和撤销不得有在途 handler 越过 quiescent barrier。

## 验收边界

- 先有 host-only 夹具验证 10 个核心页 + 非零 scratchpad 的 pointer array/pages 角色集合、
  方向、低 4 GiB IOVA、非重叠、单页 pin 和 profile 级部分失败回滚；ring/event/ERST/DCBAA
  的具体 TRB/entry 布局随 xHCI controller/guest lane 实现再验证；之后才接 QEMU guest lane。
- guest lane 至少验证：真实 DMA translation fault、event ring completion、MSI-X vector
  0 mask/unmask readback、HID input report 单次传递、controller/bus-master revoke 顺序及
  requester detach；错误/超时必须 bounded，不能挂死。
- 本 profile 不证明真机 xHCI、其他 USB controller、hub、USB3、多 HID、MSI、INTx、
  interrupt remapping、hotplug、suspend/resume 或 HID output/LED；这些需要新的 profile/gate。

## 已冻结的取舍

- 单 MSI-X vector 而非单 MSI vector：以可验证 mask 换路由 backend 复杂度。
- scratchpad 上限 16：覆盖常见控制器并保持有界；若实际目标硬件超过该值需另建 profile 扩展。
- 10 个独立 4 KiB DMA page 的最低角色拆分：优先方向与所有权清晰，代价是约 40 KiB 固定开销。
- 先完成通用 host 夹具与 VT-d allowing-domain 第二级页表候选，再接 QEMU 9.2.1 guest lane；
  公共 ABI 不在此 profile 定义。
