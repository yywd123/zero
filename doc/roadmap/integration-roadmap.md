# Zero / ones 联调主线路图

状态：`PROPOSED`

本文件是当前跨仓工作的 **唯一顺序来源**。`current_todo.md` 只保留当前激活快照，
各模块的架构/实现/ABI 细节仍归对应 owner 文档；本文件不复制它们。

ID 规则：

- `RM-<n>` 是里程碑，只增不改；允许重排，不允许重编号。
- 每个里程碑必须指向一个需求树或 owner 文档、上游依赖、门禁和明确不做项。
- 同一时间只推进一个 mainline 里程碑；side lane 只有在 mainline 等待确认时才能开，
  且必须写明停止条件。
- 需求树先于实现；没有 R/C/A/N 的机制不进入 T。

## 当前基线

已确认可用：

    T-FW-1..5：firmware ledger / FIRMWARE_WINDOW / FWMW / epoch 4
    ones：RSDP 校验、uACPI initialize/namespace_load、PNP0501 COM2 发现
    P3a：device locator / generation / incarnation / claim 键
    P2a：ECAM allocation 的 protected interval
    memory：2 MiB leaf map/unmap/protect/split；完整对齐 extent 接 PMD leaf
    ones：COM2 claim 窄切片（静态目录 → INERT child → 0x2f8 字节）

尚未形成的闭环：

    uACPI discovery  →  PUBLISH  →  catalog  →  claim  →  设备 effect

当前 ones 的 COM2 probe 只校验 `_HID/_UID/_CRS`；
现有 COM2 claim 仍不是由 root 自己发布出来的设备。`PUBLISH` syscall/header、
P2b ECAM window、IRQ 投递和 P7 退休都还没有完成。

## 需求树入口

| G | 当前树 | 状态 |
|---|---|---|
| `G-FW-1` | `firmware-delivery.md` | 已形成 T-FW 树 |
| `G-DEV-1` | `device-publication-tree.md`（LEGACY_IO 子支） | PROPOSED |
| `G-OBS-1` | `observability-tree.md`（root 终止子支） | PROPOSED |
| `G-MEM-1` | `memory.md`、`resource-account.md` | tree 未建立 |
| `G-CAP-1` / `G-IPC-1` | `capability.md` / `ipc.md` | tree 未建立 |
| `G-BOOT-1` | `boot-environment.md`、root bundle 文档 | tree 未建立 |
| `G-USER-1` | ones `PLAN.md` / `progress.md` | 外部 owner |
| `G-ABI-1` | `abi/lifecycle.md` | tree 未建立 |

“tree 未建立”不是遗漏，也不是允许现在造空树；等对应里程碑真正需要 R/T 时再抽。

## 里程碑

### RM-001 LEGACY_IO 发布闭环（COM2）

状态：`COMPLETE`（ones uACPI 链路；production root 的显式 candidate 见残余项）

目的：让 ones 从真实 uACPI namespace 发现 COM2，由 root 发布到 catalog，再由 child
claim 并产生可观测的 PIO effect。

范围：

    public PUBLISH syscall / request layout / CATALOG_RIGHT_PUBLISH
    Kernel 对 LEGACY_IO locator + PIO resource 的校验、identity 派生、线性化提交
    ones firmware-probe 的 COM2 candidate → publish 请求
    claim 已发布 locator，INERT child 写 0x2f8
    删除 Kernel 静态 COM2 profile 的单一路径（不双写两份 authority）

不做：

    PCI_FUNCTION、P2b ECAM window、MMIO、IRQ 投递、DMA、P7 replacement/remove

依赖：

    G-FW-1（FWMW/window、uACPI namespace）
    P3a（locator/generation/incarnation/claim 键）
    G-CAP-1（catalog capability、PUBLISH right、claim cap）
    ones `ONS-003-A` 的 COM2 claim 路径

门禁：

    host：PUBLISH 正常 + EPERM/EINVAL/EEXIST/ESTALE/ENOSPC 负例
    QEMU：root publish → child claim → 0x2f8 字节被 COM2 捕获
    negative：未发布 locator/无 claim cap/错 resource key 明确拒绝
    check repository PASS；未提交的 dirty 结果不写成正式基线

决策点：

    `DEC-RM-001-1`：PUBLISH 公共 header、syscall 号、请求精确布局、
    `CATALOG_RIGHT_PUBLISH` 的 additive/epoch 处理。先冻结这个，才写公共实现。

需求树：`device-publication-tree.md`（R-DEV-1..6）。

当前实现（2026-11-07）：公共 `PUBLISH` request（920 B）、syscall `0x7f000118`、
Catalog `PUBLISH=bit4`、首次 `LEGACY_IO` 以及 expected_generation update 已落。
Kernel 静态 COM2 发布已删除；ones 已跑通 uACPI discovery -> PUBLISH -> claim ->
0x2f8（"G"）；device-acceptance root 使用显式 bootstrap COM2 candidate。
PCI_FUNCTION 和 P7 仍未完成。production root 的 COM2 输入仍是显式 bootstrap
candidate，不属于本里程碑已证明的 uACPI 发现链。

本里程碑不重新打开 `ONS-007-A1` 的 table directory/private copy；只使用当前
FWMW + uACPI namespace 的已交付路径。`ONS-007-A1` 的暂停状态不变。

### RM-002 P2b ECAM window 与 PCI 事实

目的：让 root 在一个有界只读窗口内读 PCI config/枚举 BAR，为 ones 的 PCI 设备
（Bochs VGA 等）提供真实 locator/resource，而不是硬编码 BDF/物理地址。

范围：

    window object 的 ABI 形状与生命周期
    2 MiB 分块映射、部分失败回滚、RO/NX/WB 边界
    root 读取 ECAM 并核对 PCI function 事实
    PCI_FUNCTION 的 publish 输入（仍受各自 claim/生命周期约束）

不做：

    P7 replacement/remove；DMA/IOMMU authority；通用 PCI driver framework

依赖：

    P2b 设计（`current_todo.md` 待裁决）
    memory P0/P2/P6：range commit/per-extent presence、2 MiB 条件与回滚
    G-CAP-1；`2m_leaf_map_unmap`

门禁：

    窗口内 config 读取成功；越界/未对齐/重叠/跨段拒绝
    2 MiB 映射失败保留原 mapping，不留下 present PMD
    QEMU 能读到 Bochs BAR，root 不获得任意 physical map
    host + integration；不把 QEMU 单 topology 写成真机证明

决策点：

    `DEC-RM-002-1`：P2b window 的公共对象/rights/OPEN-DESCRIBE-MAP 形状，
    以及 2 MiB 分块/分配失败的回滚语义。

需求树：`pci-window-tree.md`（R-WIN-1..6）；公共 window ABI 已按
`DEC-RM-002-1` 落地，root 已在 guest 内枚举 bus0 并核对 Bochs VGA
`1234:1111/0x030000`，通过 PUBLISH 让 Kernel 复核后发布；Kernel 已用
`pci_function_query_bar_info` 生成 BAR MMIO resource，PCI MMIO claim backend
的 prepare 已落地。下一步是 ones VGA claim 与 framebuffer。

### RM-003 ones 第一个 PCI/输入设备服务

目的：把 RM-002 的 PCI 事实接到 ones 的真实设备服务，先做 Bochs display 和
PS/2 键盘的最小路径；不让 driver 直接拿到任意物理地址。

范围：

    Bochs VGA：BAR/MMIO、固定模式、readback、范围校验、QEMU 画面
    PS/2：PIO/IRQ、唯一控制器 owner、键盘状态机、超时/溢出
    `INTERRUPT_EVENT`：non-wrapping sequence、exact ACK、mask/rearm、
    owner-death revoke（没有它不开放 IRQ authority）

不做：

    DMA、GPU、通用显示/输入框架、所有键位布局、鼠标（ONS-005）和 compositor
    （ONS-006）

依赖：

    RM-002、G-IPC-1、G-CAP-1、ones `ONS-002` 服务路径、`ONS-003-C/D`
    `INTERRUPT_EVENT` 的实现/契约

门禁：

    QEMU 真实画面 + 键盘按下/释放；慢 consumer 不阻塞无关路径
    错误 BAR/范围、错 ACK、丢失释放、控制器回复误判均有具体负例
    host-only 解析不能冒充 guest 硬件验证

决策点：

    `DEC-RM-003-1`：`INTERRUPT_EVENT` 的 exact ACK/overflow/owner-death 语义；
    在实现前冻结。

### RM-004 root 终止证据（side lane）

目的：给 root 一个一次性、有界、可被 Scaffold 看到的最终报告，不依赖
observability service。

范围：

    `R-OBS-2..5`：Kernel 提供的 bounded slot、root 一次写入、terminal 一次读取
    size 前缀/容量校验、缺失/截断/未冻结的严格拒绝
    不新增 syscall/capability，不改变 completion/ABI verdict

门禁：

    QEMU 正常退出可看到 userspace 来源的 report section
    未写/超容量/截断/stop 覆盖不足时 ERROR/INCOMPLETE
    删除该 section 不改变既有 ABI PASS/FAIL

决策点：

    `DEC-RM-004-1`：报告 object 的前缀/容量/冻结协议；冻结前不实现。

说明：这是独立支线，只在 RM-001 等待 ABI 确认、且没有更靠前的消费者时推进；
不得与 RM-001 同时改 catalog/device 主路径。

### RM-005 runtime observability / DEBUG_WRITE 退役

目的：用 attenuated kernel-log-read + userspace observability service 取代
受限 `DEBUG_WRITE` marker seam。

状态：暂不展开。需要先有 reader ABI、IPC/UART serial service 和
`DEV-005` 的替代消费者；当前只保留登记，不删除 seam。

### RM-006 VT-d Stage 1B / DMA authority

状态：暂不展开。需要在 fault drain、epoch identity、quiesce、terminal 窗口
闭合后，才允许 AHCI/DMA/userspace DMA claim。不是 Bochs MMIO/PS2 PIO 的前置。

### RM-007 设备图 / firmware_service 深迁移

状态：暂不展开。`DEV-001/002/004` 是更大的 userspace/provider 迁移；
RM-001 的 LEGACY_IO publish 不依赖完整 firmware_service，也不得把它写成已完成。

## 现在 / 下一步 / 以后

现在：

    RM-001：先做 P3b 的 host/内部实现，等 `DEC-RM-001-1` 公共 ABI 确认后接 QEMU 闭环。
    如果确认未到，只允许 RM-004 的 schema/负例准备，不并行走 P2b。

下一步：

    RM-002：P2b window + memory P0/P2/P6 前置。
    RM-003：Bochs/PS2 服务，依赖 RM-002 和 INTERRUPT_EVENT。

以后：

    RM-005、RM-006、RM-007；按真实消费者出现再启，不预建空 R/T。

## Zero 内部修复归属

| 修复项 | 归属 | 现在怎么处理 |
|---|---|---|
| P3b publish/header/identity | RM-001 | 主路径；先 R/C/A/N，后 T |
| P2b window/2 MiB 回滚 | RM-002 | 等 P3b 闭环后 |
| memory P0/P2/P6 | RM-002 前置 | 与 P2b 同批验证，不单独扩张 |
| INTERRUPT_EVENT / IRQ exact ACK | RM-003 | Bochs/PS2 前置 |
| P7 replacement/remove | RM-002 之后 | 当前保持 `-ENOTSUP` |
| DEV-005 DEBUG_WRITE | RM-005 | 不删除；等 reader/service |

`SUPERSEDED`（2026-12-13）：`DEV-005` 已由 `DEV-011` 关闭，删除已完成；替代路径是 userspace 自有 COM2 授权而非 reader/service。替代：`doc/status/current_todo.md`。
| DEV-001/002/004 | RM-007 | 深迁移，不阻塞 RM-001 |
| VT-d Stage 1B | RM-006 | 不阻塞 MMIO/PIO |
| DEV-006/007/008 Scaffold/transport | 暂不激活 | 不进入 mainline |
| DSN-001 执行许可 | 暂不激活 | 已有设计，等裁决 |
| root 终止报告 | RM-004 | side lane，独立于 device |

## 明确不做

- 不把 userspace observability service 当作 `DEBUG_WRITE` 的短期替代。
- 不在 RM-001 里顺手做 PCI_FUNCTION、P2b、P7、DMA 或通用 driver registry。
- 不把 Kernel 静态 COM2 profile 与 root publish 并行保留成两份 authority。
- 不用 green QEMU/串口文本证明 identity、claim 或 retirement。
- 不为 `G-MEM/G-CAP/G-IPC/G-BOOT/G-ABI` 预造空需求树；到对应里程碑再抽。
- 不在没有真实消费者时增加 plugin/bus/manager 框架。

## 决策队列

| 决策 | 所属 | 进入实现前需要确认 |
|---|---|---|
| `DEC-RM-001-1` | RM-001 | PUBLISH public header/syscall/right/布局；是否 additive |
| `DEC-RM-002-1` | RM-002 | P2b window ABI、2 MiB 分块/回滚 |
| `DEC-RM-003-1` | RM-003 | INTERRUPT_EVENT exact ACK/overflow/owner-death |
| `DEC-RM-004-1` | RM-004 | root report slot 前缀/容量/冻结协议 |

未确认时可以做 host 模型、负例设计和依赖核对；不能把候选写成已冻结 ABI。

## 与其他文档的关系

- `engineering/requirement-index.md`：G 级入口；本路线图不复制 G 正文。
- `engineering/requirement-tree-workflow.md`：G/R/C/A/N/D/T 的规则。
- `current_todo.md`：只保留当前激活快照；完成的 RM 条目删除，不追加历史。
- ones `PLAN.md`：ones 侧 ONS-* 顺序的唯一 owner；本文件只引用，不重排 ONS ID。
