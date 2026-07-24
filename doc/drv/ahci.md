# AHCI 启动期诊断器

> 发布边界：当前代码只在单线程启动阶段临时取得控制器所有权并执行
> IDENTIFY。它没有块设备 ABI、IRQ 生命周期、热插拔或通用 remove 回调，因此不会把
> PCI device 标记为已绑定。探测结束会停止所有 port DMA、释放全部 DMA backing、恢复
> GHC/PCI Command（IRQ enable 保持关闭）；若硬件无法 quiesce，内核 fail-stop，禁止带着
> 失控 DMA 继续启动。

## 1. 从 PCI 到 AHCI

AHCI 控制器是 PCI 设备，class=0x01（Mass Storage）、subclass=0x06（SATA）、prog-if=0x01（AHCI）。probe 入口：

```
pci_enumerate()            ← kernel_main() 调用，发现并记录所有 PCI 设备
  └─ driver_init_all()     ← 遍历 device_list，匹配 driver→probe
       └─ ahci_probe()    ← class 0x010601 匹配
```

`ahci_probe()` 临时完成：
- 从 PCI BAR5 读出 ABAR（AHCI Base Address Register）物理地址
- 通过 `vmem_higher_half()` 映射到更高半虚拟地址
- 读取 CAP / PI 寄存器获得端口信息
- 设置 GHC.AE（AHCI Enable）位，启用 AHCI 模式
- 对每个已实现的端口调用 `ahci_probe_port()`
- 停止所有端口并回收 CLB、Rx FIS、command table 和 IDENTIFY buffer
- 恢复进入 probe 前的 GHC 与 PCI Command，返回未绑定

### BAR5 解码

```
ctrl->abar = vmem_higher_half(PCI_BAR_MMIO_ADDRESS(pci_device_get_bar(pci_dev, 5)))
          = 0xFFFF800081010000           ← 更高半虚拟地址
```

## 2. HBA（主机总线适配器）寄存器布局

所有寄存器通过 ABAR 基址 + 偏移访问，使用 32-bit 读写。

### 2.1 全局寄存器（偏移 0x00–0x2C）

| 偏移 | 名称 | 功能 |
|------|------|------|
| 0x00 | CAP | 能力集 |
| 0x04 | GHC | 全局控制 |
| 0x08 | IS | 中断状态 |
| 0x0C | PI | 已实现端口位图（每位代表一个端口） |
| 0x10 | VS | AHCI 版本 |
| 0x24 | CAP2 | 扩展能力 |
| 0x28 | BOHC | BIOS/OS 切换控制 |

**CAP（能力寄存器）：**

```
bit 4:0   = NP (Number of Ports - 1)
bit 13:8  = NCS (Number of Command Slots - 1)
bit 18    = SAM (AHCI-only mode)
bit 20    = SSS (Staggered Spin-up)
bit 30    = NCQ (Native Command Queuing)
bit 31    = 64 (64-bit DMA capable)
```

初始化的第一步读 CAP：

```c
uint32_t cap = mmio_read32(ctrl.abar, AHCI_CAP);
int nr_ports = AHCI_CAP_NP(cap) + 1;        // NP 返回的是 (port count - 1)
int nr_slots = AHCI_CAP_NCS(cap);           // 同上
uint32_t pi = mmio_read32(ctrl.abar, AHCI_PI);  // 哪个端口物理上有引脚
```

**GHC（全局主机控制）：**

```
bit 0     = HR  (HBA Reset)，写 1 复位，自清除
bit 1     = IE  (Interrupt Enable)
bit 31    = AE  (AHCI Enable)，必须先写 1 才能操作端口
```

驱动启用 AHCI：

```c
mmio_write32(ctrl.abar, AHCI_GHC,
    mmio_read32(ctrl.abar, AHCI_GHC) | AHCI_GHC_AE);
```

**PI（已实现端口）：**

```
bit 0 = 1 → 端口 0 存在
bit 1 = 1 → 端口 1 存在
...
```

For ICH9 @ QEMU q35：`PI = 0x3F` → 端口 0-5 全部存在（6 个端口）。

### 2.2 端口寄存器（每个端口 0x80 字节，从 0x100 起）

```
端口 n 基址 = 0x100 + n × 0x80
```

| 端口偏移 | 名称 | 功能 |
|----------|------|------|
| 0x00 | PxCLB | 命令列表基址（低 32 位） |
| 0x04 | PxCLBU | 命令列表基址（高 32 位） |
| 0x08 | PxFB | Received FIS 基址（低 32 位） |
| 0x0C | PxFBU | Received FIS 基址（高 32 位） |
| 0x10 | PxIS | 中断状态 |
| 0x14 | PxIE | 中断屏蔽 |
| 0x18 | PxCMD | 端口命令/状态 |
| 0x20 | PxTFD | 任务文件数据（ATA Status + Error） |
| 0x24 | PxSIG | 设备签名（IDENTIFY 后生效） |
| 0x28 | PxSSTS | SATA 物理层状态 |
| 0x2C | PxSCTL | SATA 物理层控制 |
| 0x30 | PxSERR | SATA 物理层错误 |
| 0x34 | PxSACT | SATA 活动状态（NCQ 使用） |
| 0x38 | PxCI | 命令发出寄存器 |

## 3. 端口初始化流程

`ahci_probe_port()` 以一个端口为对象完成：
设备检测 → 资源分配 → 命令列表/FIS 缓冲区注册 → 端口启动 → 发送 IDENTIFY。

### 步骤 1：检测设备是否在线

读 `PxSSTS`（SStatus 寄存器），检查 DET 字段：

```
bits 3:0 = DET (Device Detection)
  0     = 无设备
  1     = 设备存在但未建立通信
  3     = 设备存在且 PHY 已就绪（可以通信）
  4-7   = 其他状态（PHY 离线等）
```

```c
uint32_t ssts = port_read(abar, port, AHCI_PxSSTS);
if((ssts & AHCI_PxSSTS_DET_MASK) != AHCI_PxSSTS_DET_PHY_READY)
    return 0;  // 跳过此端口
```

### 步骤 2：清除等待状态 + 等待引擎停转

写 `PxSERR` 全 1（清除所有待处理错误位），然后等待 `PxCMD.CR`（Command Running）和 `PxCMD.FR`（FIS Receive Running）同时清零：

```c
port_write(abar, port, AHCI_PxSERR, 0xffffffff);
port_poll_clear(abar, port, AHCI_PxCMD,
    AHCI_PxCMD_CR | AHCI_PxCMD_FR, 100ms);
```

### 步骤 3：分配命令列表 + Received FIS 缓冲区

命令列表需要 1KB alignment，Received FIS 需要 256B alignment——用 `buddy_alloc(ZONE_DMA32, 0)` 分配的单个 4KB 页天然满足。

```c
page_t *cl_page = buddy_alloc(ZONE_DMA32, 0);    // Command List
page_t *fis_page = buddy_alloc(ZONE_DMA32, 0);     // Received FIS
cl_paddr = pmem_paddr_from_page(cl_page);
fis_paddr = pmem_paddr_from_page(fis_page);
```

```c
// 清零
uint32_t *cl_vaddr = (uint32_t *)vmem_higher_half(cl_paddr);
for(int i = 0; i < 256; i++) cl_vaddr[i] = 0;     // 32 slots × 32 bytes = 1KB
uint32_t *fis_vaddr = (uint32_t *)vmem_higher_half(fis_paddr);
for(int i = 0; i < 64; i++) fis_vaddr[i] = 0;      // 256B
```

### 步骤 4：写入地址寄存器

```c
port_write(abar, port, AHCI_PxCLB,  (uint32_t)(cl_paddr));
port_write(abar, port, AHCI_PxCLBU, (uint32_t)(cl_paddr >> 32));
port_write(abar, port, AHCI_PxFB,   (uint32_t)(fis_paddr));
port_write(abar, port, AHCI_PxFBU,  (uint32_t)(fis_paddr >> 32));
wmb();
```

写入顺序：Intel ICH 要求先写高位再写低位，但不一定所有硬件如此。此处同时写了高低位，wmb() 保证后续 FRE 生效时硬件看到完整地址。

### 步骤 5：使能 FIS 接收引擎

写 `PxCMD.FRE = 1`，等待 `PxCMD.FR = 1`（FIS DMA 引擎运行中）：

```c
port_write(abar, port, AHCI_PxCMD,
    port_read(abar, port, AHCI_PxCMD) | AHCI_PxCMD_FRE);
port_poll_set(abar, port, AHCI_PxCMD, AHCI_PxCMD_FR, 100ms);
```

FRE（FIS Receive Enable）使 HBA 将收到的 FIS 写入 PxFB 指向的缓冲区。

### 步骤 6：启动端口 DMA 引擎

写 `PxCMD.ST = 1`，等待 `PxCMD.CR = 1`：

```c
port_write(abar, port, AHCI_PxCMD,
    port_read(abar, port, AHCI_PxCMD) | AHCI_PxCMD_ST);
port_poll_set(abar, port, AHCI_PxCMD, AHCI_PxCMD_CR, 100ms);
```

ST（Start）启动端口 DMA 引擎，使 HBA 可以处理命令列表中的命令。

### 步骤 7：检查设备签名

读 `PxSIG` 判断设备类型：

| 签名 | 设备类型 |
|------|----------|
| 0x00000101 | ATA 硬盘 |
| 0xeb140101 | ATAPI（光驱） |
| 0x96690101 | Port Multiplier |

```c
uint32_t sig = port_read(abar, port, AHCI_PxSIG);
if(sig == 0xeb140101) { /* ATAPI, skip */ }
if(sig == 0x96690101) { /* PM, skip */ }
```

## 4. 命令系统

### 4.1 内存数据结构总览

```
System Memory (物理内存):

┌─ Command List (PxCLB) ─────────────────────┐
│  Slot 0: 32 bytes (Command Header)         │ ← cl_vaddr[0..7]
│  Slot 1: 32 bytes                          │
│  ...                                        │
│  Slot 31: 32 bytes                         │
└─────────────────────────────────────────────┘

┌─ Received FIS (PxFB) ──────────────────────┐
│  [0x00] DMA Setup FIS (28B)                │
│  [0x20] PIO Setup FIS (28B)                │
│  [0x40] D2H Register FIS (20B)             │
│  [0x60] Device-to-Host Data FIS (var.)     │
│  [0x80] Set Device Bits FIS (var.)         │
└─────────────────────────────────────────────┘

┌─ Command Table (ctba from header) ─────────┐
│  [0x00] cfis[64] — Register H2D FIS        │
│  [0x40] acmd[16] — ATAPI CDB（仅 ATAPI）   │
│  [0x50] reserved[48]                        │
│  [0x80] prdt[] — PRDT entries               │
└─────────────────────────────────────────────┘

     Data Buffer (buf_paddr from PRDT dba)
     ┌───────────────────────────────────────┐
     │  512 bytes (IDENTIFY data)            │
     └───────────────────────────────────────┘
```

### 4.2 命令头（Command Slot）

每个 slot 32 字节，DW0-DW7。HBA 读 DW0-DW3 执行命令，DW4-DW7 保留。

**布局的跨实现差异：** Intel ICH / Linux 事实布局 vs AHCI 1.3 规范布局，见第 5 节。

### 4.3 命令表（Command Table）

`ahci_cmd_table_t` 结构：

```
偏移 0x00: cfis[64]        → 存放 SATA Register H2D FIS（20 字节，余量补齐）
偏移 0x40: acmd[16]        → ATAPI 命令包（仅 ATAPI 命令使用）
偏移 0x50: reserved[48]    → 填充至 0x80
偏移 0x80: prdt[]          → PRDT 条目（可变长度）
```

### 4.4 PRDT（Physical Region Descriptor Table）

每个 PRDT 条目 16 字节，描述一段 DMA 缓冲：

```
┌────────────┬────────────┬────────────┬────────────┐
│ dba_lo     │ dba_hi     │ reserved   │ dbc        │
│ (物理地址   │ (高32位)   │            │ (字节数-1) │
│  低32位)   │            │            │ + IOC bit  │
└────────────┴────────────┴────────────┴────────────┘
```

- `dba` = 数据缓冲的物理地址（HBA 通过 DMA 读写）
- `dbc` = 字节计数 - 1（零基），bit 31 = IOC（完成时发中断）
- PRDTL（命令头中的字段）= PRDT 条目数

### 4.5 FIS（Frame Information Structure）— Register H2D

这是向设备发送命令的方式。`ahci_fis_reg_h2d_t`，20 字节：

```
字节 0：FIS Type = 0x27（Register H2D）
字节 1：bit 7 = C（Command/Control），bit 3:0 = PM Port
字节 2：Command（ATA 命令码，如 0xEC = IDENTIFY）
字节 3：Features（低字节）
字节 4-6：LBA 7:0, 15:8, 23:16
字节 7：Device（0xE0 = LBA master）
字节 8-10：LBA 31:24, 39:32, 47:40
字节 11：Features（高字节）
字节 12-13：Count 低/高（sector count）
字节 14：ICC
字节 15：Control（Device Control Register）
字节 16-19：Reserved
```

## 5. 当前命令头编码

当前实现直接按 AHCI command-header 的固定 DWORD 布局编码，不存在运行时 layout 或
controller-specific quirk 选择：

```c
ahci_chead_write_cfl(cl, 0, 5);          // DW0 bits 4:0
ahci_chead_write_prdtl(cl, 0, 1);        // DW0 bits 31:16
ahci_chead_write_ctba_lo(cl, 0, ct_paddr);       // DW2
ahci_chead_write_ctba_hi(cl, 0, ct_paddr >> 32); // DW3
```

这些 helper 定义在 `include/drv/ahci.h`。如果后续真实硬件需要 controller quirk，必须
依据硬件资料单独登记和验证，不能假设存在另一套通用的 command-header layout。

## 6. IDENTIFY DEVICE 完整流程

以 IDENTIFY DEVICE（0xEC）为例展示完整命令生命周期。

### 6.1 准备命令表

```c
ahci_cmd_table_t *ct = (ahci_cmd_table_t *)vmem_higher_half(ct_paddr);
for(int i = 0; i < 128; i++) ((uint32_t *)ct)[i] = 0;
```

### 6.2 填写 FIS

```c
ahci_fis_reg_h2d_t *fis = (ahci_fis_reg_h2d_t *)ct->cfis;
fis->fis_type = FIS_TYPE_REG_H2D;    // 0x27
fis->c = 1;                           // Command bit
fis->command = ATA_CMD_IDENTIFY;      // 0xEC
fis->device = 0xE0;                   // LBA mode, master
```

IDENTIFY 不需要设置 LBA/count/features——设备忽略它们。

### 6.3 填写 PRDT

```c
ahci_prdt_t *prdt = ct->prdt;
prdt->dba_lo = (uint32_t)buf_paddr;
prdt->dba_hi = (uint32_t)(buf_paddr >> 32);
prdt->dbc = 512 - 1;                 // 512 bytes, zero-based
```

- dba = 数据缓冲物理地址（`buddy_alloc` 分配的页）
- dbc = 511（512-1），因为硬件计数从 0 开始

### 6.4 填写命令头（Slot 0）

```c
const ahci_slot_layout_t *l = ctrl->layout;
cl_vaddr[0] = ahci_enc_cfl(l, 5)     // CFL=5 (20-byte FIS ÷ 4)
            | ahci_enc_prdtl(l, 1);  // PRDTL=1 (1 个 PRDT 条目)
cl_vaddr[1] = 0;                      // status, HBA 完成时写入总传输字节
cl_vaddr[2] = (uint32_t)ct_paddr;    // 命令表物理地址
cl_vaddr[3] = (uint32_t)(ct_paddr >> 32);
```

### 6.5 发起命令

```c
wmb();                                 // 保证所有内存写入对 HBA 可见
port_write(abar, port, AHCI_PxCI, 1); // Issue slot 0
```

`PxCI` 写入位掩码：bit N = 1 表示 HBA 执行 slot N 的命令。

### 6.6 等待完成

```c
port_poll_clear(abar, port, AHCI_PxCI, 1, 100ms);
```

HBA 完成命令后清 PxCI 对应位（non-NCQ 命令在收到 D2H Register FIS 后清除）。

### 6.7 检查状态

```c
uint32_t tfd = port_read(abar, port, AHCI_PxTFD);
if(tfd & (AHCI_PxTFD_ERR | AHCI_PxTFD_BSY))
    return -1;
```

PxTFD 高字节是 ATA Status，低字节是 Error。正常值：

- Status = 0x50 → DRDY=1, DSC=1（就绪，无数据请求）
- Status = 0x58 → DRQ=1（数据请求进行中）
- Error = 0 → 无错误

### 6.8 读取结果

```c
mb();                                    // 保证看到 HBA 的 DMA 写入
uint16_t *ident_buf = (uint16_t *)vmem_higher_half(buf_paddr);
identify_dump(ident_buf);
```

IDENTIFY 返回 256 个 16-bit word（512 字节）。ATA 字符串字段（如序列号/型号/固件版本）在每个 word 内以大端排列：

```
word[10] = 0x514d → byte[0] = 0x4d('M'), byte[1] = 0x51('Q')
→ 字符串读到 buf 中时先取高字节（>> 8）再取低字节（& 0xff）→ "QM..."
```

## 7. 关键寄存器值速查

### 设备状态（PxTFD——ATA Status Register）

```
bit 7 = BSY  (Busy)
bit 6 = DRDY (Drive Ready)
bit 5 = DF   (Drive Fault)
bit 4 = DSC  (Device Seek Complete)
bit 3 = DRQ  (Data Request)
bit 2 = CORR (Corrected Data)
bit 1 = IDX  (Index)
bit 0 = ERR  (Error)
```

典型值：

| 值 | 含义 |
|----|------|
| 0x50 | 就绪（DRDY+DSC，无数据等待） |
| 0x58 | 有数据待传输（DRQ=1） |
| 0x00 | 全零 = 软复位状态 |
| 0x7F | 复位默认值（BSY=0 外的所有位） |

### PxIS（Port Interrupt Status）

```
bit 0  = DHRS (D2H Register FIS received)
bit 1  = PSS  (PIO Setup FIS received)
bit 2  = DSS  (DMA Setup FIS received)
bit 3  = SDBS (Set Device Bits FIS received)
bit 4  = UFS  (Unknown FIS received)
bit 5  = DPS  (Descriptor Processed)
bit 6  = PCS  (Port Connect Status Changed)
bit 22 = PRCS (PhyRdy Changed)
bit 24 = OFS  (Overflow — PRDT exhausted)
bit 30 = TFES (Task File Error Status)
```

每次写入 PxIS 会清除对应位（写 1 清零）。

## 8. 内存屏障说明

| Barrier | 指令 | 位置 | 用途 |
|---------|------|------|------|
| `wmb()` | `sfence` | 设置命令列表/表之后，CI 之前 | 保证 HBA 读到的内存内容是最新的 |
| `wmb()` | `sfence` | ABAR 寄存器写之后 | 保证 MMIO 写已到达 HBA |
| `mb()` | `mfence` | CI 清零后，读数据之前 | 保证看到 HBA 的 DMA 写入 |

## 9. QEMU 与 Intel ICH9 的差异说明

QEMU 的 AHCI 实现基于 Intel ICH9 芯片组。`-machine q35` 提供的恰好是这颗南桥。核心特性：

- AHCI 版本 1.0 (VS = 0x10000)
- 6 个端口（CAP NP = 5，PI = 0x3F）
- 32 个命令槽（CAP NCS = 31）
- 当前驱动只提交 slot 0 的 non-NCQ IDENTIFY 命令，不修改只读的 CAP 能力位
- command header 使用 `include/drv/ahci.h` 中的固定 AHCI 编码 helper

真实 ICH9 以外控制器尚未覆盖；接入前需要验证 BIOS ownership handoff、DMA 地址能力、
端口停止/恢复和错误恢复路径。
