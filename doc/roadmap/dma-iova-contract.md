# DMA、IOVA 与 IOMMU domain 契约（候选）

状态：`PROPOSED`

本文件提出用户态 driver DMA 机制的职责边界、记录形状和撤销顺序：DMA object、page pin、IOVA mapping、
IOMMU domain、requester attach/detach，以及隔离与 `TRUSTED_UNISOLATED` 两种后端。它不定义具体设备的
匹配和策略，也不定义设备发现、IRQ/MSI 路由或 block/VFS 协议。

## 已有 owner 与本文件的边界

- `memory.md` 已决定基础 memory object 只表示受管 RAM pages；DMA 使用独立 DMA object，负责 pin、
  direction、device/domain 和 IOVA 生命周期。本文件只细化这个 DMA object 的机制。
- `device.md` D1/D2 已冻结首个隔离 consumer 的安全需求和撤销顺序；本文件不复制设备寄存器序列，
  只把其中对内核机制的要求归到 DMA/IOVA/requester 的接口和不变量。
- `architecture/isolation-optionality.md`（KARCH-015）已决定隔离机制可选，以及无隔离时
  `TRUSTED_UNISOLATED` 设备组只能整体交给受信 driver；本文件把这条裁决落到双后端。
- `implementation/vtd-deny-all-activation.md` 拥有 Stage 1 deny-all activation；本文件增加 allowing
  domain、requester attach 和 IOVA mapping 的候选，不改变 deny-all 的提交边界和停止条件。
- 接口编号、对象编号、rights bit、descriptor 布局和 wire record 不在本文件冻结；确认前不占公共 ABI。

## 当前门禁

VT-d Stage 1B 已闭合，xHCI USB HID 最小 DMA/IRQ profile 已冻结（2027-01-01）。在
allowing-domain runtime 契约、requester attach 和 QEMU xHCI guest lane 验证前，仍禁止产生真实
hardware effect 或对外 authority 的路径（AHCI/xHCI requester attach、allowing domain 硬件切换、
真实 bus master/设备 DMA、公共 DMA/IOVA syscall、userspace DMA claim）。无硬件路径、不占公共
ABI、不接入 production 控制流的 host-only 状态机候选和测试可以推进。

## 模型

```text
RAM memory object / memory slice
    │  capability + committed pages
    ▼
DMA object
    │  固定 page pin、direction、owner/claim generation
    ▼
IOMMU domain（隔离模式）
    │  blocked → allowing
    └─ IOVA mapping（device-visible address + direction + length）
           ▲
requester attach / detach（来自可信 topology/device graph，不从 driver 自报 BDF）
```

概念记录（用于讨论边界，不是 wire ABI）：

```c
enum dma_direction {
    DMA_DIR_TO_DEVICE = 1,       /* memory-to-device */
    DMA_DIR_FROM_DEVICE = 2,     /* device-to-memory */
    DMA_DIR_BIDIRECTIONAL = 3,   /* 两个方向都允许 */
};

struct dma_object {
    uint64_t identity;           /* 本次创建实例的身份，不复用 */
    uint64_t generation;         /* 绑定的 claim/owner generation */
    /* memory object/slice 引用，以及固定的 offset/length */
    uint64_t length;
    enum dma_direction direction;
    /* pinned page accounting 和状态；不暴露物理地址给调用者 */
};

struct dma_mapping {
    uint64_t iova;               /* device-visible address */
    uint64_t length;
    enum dma_direction direction;
    /* domain/claim generation 与映射状态 */
};
```

## 必须保持的不变量

1. DMA object 只能由受权的 memory object/slice capability 创建；范围必须已 committed、页对齐、非空且
   不溢出。不能接受裸物理地址或把 MMIO resource 伪装成普通 RAM。
2. 每个 backing page 的 pin 独立记账；object、mapping、pin 存在时页面不得回到 allocator。pin 失败或
   部分提交失败必须全部回滚，不能留下半 pin。
3. 调用者提交的是 IOVA 和 direction，不能提交或扩大 device-visible 地址、物理地址、BDF/requester 或
   domain id。requester 身份来自可信 topology/device graph 的当前 generation。
4. 同一 domain 内 IOVA mapping 不重叠；direction 是 IOMMU 权限，不只是日志字段。mapping 的 owner 和
   generation 必须与 DMA object、claim 和 requester 一致。
5. requester attach 前 domain 必须处于 blocked/deny-all；IOVA 映射和 IOTLB completion 后才能开放
   allowing 或开 bus master。任何失败顺序都不能提前让设备看到未验证映射。
6. 撤销是带后置条件的转移，顺序固定为：停止新 I/O → 撤销 driver BAR/执行权并等本地/远端 TLB →
   mask interrupt → 关闭并 readback bus master → 停设备/复位 → block/detach requester → 等 IOTLB
   completion → unmap IOVA → unpin → 发布 terminal receipt。D2 的具体设备步骤和 fault 紧急顺序仍归
   `device.md` 和 `gates/d2-ahci-dma-isolation.md`。
7. 无法证明 requester 已停止、IOTLB 已完成或 bus master 已关闭时 fail closed：保留 pins 和 domain，
   进入 quarantine/fatal-stop，不能伪装 `RELEASED`。
8. claim、process 或 driver 死亡后，旧 generation 的 DMA object、domain、IOVA、fault record 和
   capability 不能控制新 generation；重启创建新的 identity。

## 双后端

隔离模式（当前是 Intel VT-d，legacy 39-bit AGAW）：

- 只允许在 deny-all activation 已生效且 requester/group topology generation 校验通过时使用。
- 每个 claim generation 建立独立 blocked domain；requester attach、允许的 IOVA 映射与 IOTLB
  invalidation 绑定同一 domain。
- 越界 DMA 由 IOMMU fault 拦截；fault record 绑定 claim/domain/requester/IOVA，故障后按紧急顺序
  阻止新 I/O、block requester 并等待 drain。
- 无 IOMMU 或不允许建立 allowing domain 时，要求隔离的 claim 必须拒绝，不能降级。

`TRUSTED_UNISOLATED` 模式（KARCH-015）：

- 只在启动/平台选择未启用隔离、且设备组被 kernel 标记为该信任类别时走；设备 claim 必须整体交给
  受信 driver，DMA authority 不单独从受信 driver 的控制权中拆出。
- kernel 仍维护 typed DMA 授权记录、范围/方向/pin/owner/generation 检查和撤销记录；可以提供诊断用的
  dry-run 检查，但不得声明 containment 或“未授权 DMA 不能写”。
- 设备看到的是物理地址，不能把不连续 RAM pages 伪装成连续 IOVA。是使用 DMA32 连续分配、bounce
  buffer 还是限定受信 driver 的缓冲区形状，仍待确认；这不是隔离模式的替代证明。

## 首个 consumer

首个实现 consumer 已确定为 xHCI USB HID（当前路线 `VT-d Stage 1B → xHCI USB HID → 单目标 NIC`），它同时需要
DMA ring 和中断，不能把 DMA 和 IRQ 分开做两套专用机制。xHCI 的最小 DMA/IRQ profile 还需要单独冻结：至少列出
command/event ring、transfer ring、方向、最大段、持久/请求生命周期和中断方式，再据此收缩本契约的 host 测试夹具。

已冻结的 D2 ICH9 AHCI 单扇区只读 profile 仍保留为隔离模式的最小参考夹具（`device.md`、
`gates/d2-ahci-dma-isolation.md`），但存储方向暂停，不作为本轮的 consumer 入口。二者都必须使用同一
DMA/IOVA 核心，不按设备复制状态机。

在 consumer profile 冻结前建议的纯 host 切片（不触硬件、不占 ABI）：

1. DMA object 与 per-page pin accounting：创建、部分失败回滚、最后引用、释放/隔离终态。
2. IOVA allocator 与 mapping ledger：4 KiB 粒度、低 4 GiB 约束、重叠拒绝、方向权限、unmap 记账。
3. domain/requester 状态机：blocked → allowing，attach/detach，IOTLB completion 的抽象代价。
4. 撤销顺序验证：用可注入 backend 证明 D2 的 normal/fault 顺序，缺证据时保留 pins。

## 未决问题

- xHCI USB HID 的最小 DMA/IRQ profile 具体值（ring 数量/大小/方向、最大段、中断路由方式）。
- DMA object 创建入口的 public syscall、对象类型和 rights 位；在确认前不占 area。
- IOVA 范围是固定低 4 GiB 还是按 domain 配置；大页/2 MiB 映射是否在首个实现支持。
- `TRUSTED_UNISOLATED` 下连续物理内存或 bounce buffer 的策略，以及它和普通 memory object 的关系。
- domain 的 canonical owner 是 claim generation、DMA object 还是 process 生命周期 scope；谁负责最后
  teardown 和重启后的 generation 递增。
- host-only DMA 状态机已获准在 Stage 1B 闭合前推进（不触硬件、不占公共 ABI、不接入 production 控制流）；
  Stage 1B 已闭合，公共 syscall、allowing domain 和 guest lane 仍需先冻结 xHCI USB HID 最小 DMA/IRQ
  profile 后再开始。
