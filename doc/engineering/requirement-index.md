# Zero 全局需求索引

本文件是跨模块的 **G 级目标索引**，不是第二份模块文档，也不是执行队列。

它只回答：系统最终要获得什么结果、当前由哪份文档拥有、依赖谁、验收入口在哪。
`R/C/A/N/D/T`、状态机、锁序、ABI 字段和具体测试细节仍归对应的 owner 文档；
本文件不复制它们。

## 使用规则

- `G-<area>-<n>` 使用结果语言，不把机制名写进目标。机制变化不应要求改 G。
- 每个 G 只能有一个 owner 文档/目录；出现两个 owner 时先合并，不能在这里并列。
- 若干领域还没有正式需求树，标为 `tree 未建立`，只登记 G 和现有 owner；不为凑树预建空 R。
- 现有文档不搬家。需要 R/T 时，先在 owner 文档内抽出树，再在这里增加叶子链接。
- `status/current_todo.md` 是执行队列，不是需求树；完成项从这里不产生“已完成目标”的历史日志。
  跨模块执行顺序以 `roadmap/integration-roadmap.md` 为准；本索引只拥有 G 级目标和链接。
- G 的 `ACTIVE` 只表示当前在推进，不把 owner 文档提升为 `CONFIRMED`；例如
  `G-FW-1` 的 owner `firmware-delivery.md` 仍是 `PROPOSED`。
- G ID 只增不改；允许重排，不允许重编号。目标被替代时保留行并标 `SUPERSEDED`，写替代链接。

## 当前全局目标

| G | 目标（结果语言） | 状态 | owner / tree | 主要上游 | 当前验收入口 |
|---|---|---|---|---|---|
| `G-BOOT-1` | 系统能从受控固件启动到可验证的 root，并在失败时留下有界、可复现的诊断 | ACTIVE | `roadmap/root-role-tree.md`（root 角色子支；启动/closure 正文仍归 `boot-environment.md`/KARCH-012） | firmware/boot environment、Kernel closure、root bundle | `scaffold debug qemu-root-bootstrap`；`scaffold check repository` |
| `G-MEM-1` | 进程只能通过受管内存对象和映射获得内存；大页、seal、配额与回收可独立验证 | ACTIVE | `roadmap/memory.md`、`roadmap/resource-account.md`；tree 未建立 | capability/address space、buddy、resource domain | host-unittest；`2m_leaf_map_unmap`；memory integration |
| `G-CAP-1` | 跨对象 authority 只能经 capability 显式授予、衰减、转移和撤销，不能由 handle 数值推断 | ACTIVE | `roadmap/capability.md`；tree 未建立 | process/thread、object lifecycle、resource account | capability/escrow host 与 integration suites |
| `G-IPC-1` | 进程间请求/回复、completion 和取消有界；owner death 有终止语义，不留下无限等待 | ACTIVE | `roadmap/ipc.md`；tree 未建立 | endpoint、waitset、process lifetime | IPC/endpoint host 与 integration suites |
| `G-DEV-1` | 设备 identity、资源和 claim 由可验证 evidence 派生；发布、使用和退休不建立第二份 authority | ACTIVE | `roadmap/device-publication-tree.md`（LEGACY_IO/COM2）、`roadmap/pci-window-tree.md`（P2b/MMIO）、`roadmap/legacy-io-multirange-tree.md`（多段 PIO）；architecture/authority 仍归 `device-publication.md`/`device-authority.md`；机制方向变更候选见 `roadmap/kernel-resource-arbitration.md` | PCI/firmware evidence、capability、VT-d | device host suites；COM2 claim guest slice；VGA framebuffer guest；P3a/P2a |
| `G-FW-1` | root 能完成固件设备发现，同时 Kernel 不成为 ACPI/AML 解释器，也不把任意 physical 变成用户 authority | ACTIVE | `roadmap/firmware-delivery.md`，已有 `G-FW-1` tree | boot ledger、firmware window、root uACPI OSL | production smoke；ones uACPI smoke（`initialize/namespace_load=0`，`\_SB` 可定位） |
| `G-USER-1` | ones 能独立构建、独立启动，并只通过公开 ABI 消费 Kernel 能力 | ACTIVE | ones `PLAN.md` / `doc/progress.md`（外部仓库）；已有 `ones:doc/ps2-input-tree.md`（`ONS-003-D` 输入子支，`G-INPUT-1`），其余 tree 未建立 | construction ABI、capability、device/firmware 输入 | ones unittest；ones + Zero production smoke |
| `G-OBS-1` | 启动、panic、termination 和测试结果可被稳定解码；诊断披露不得变成 ABI 判定依据 | ACTIVE | `roadmap/observability-tree.md`（仅 root 终止子支；G-OBS-1 其余启动/panic 仍归 `observability.md`/`debugging.md`，未建树） | terminal dump、diagnostic record、Scaffold receipts | `scaffold decode-dump`；Scaffold profiles；repository checks |
| `G-ABI-1` | 实验 ABI 的身份、epoch、消费者和迁移边界显式可追踪，不把测试通过或命名误当稳定承诺 | ACTIVE | `abi/lifecycle.md`；tree 未建立 | construction/device/memory public headers | `check-public-headers`；ABI epoch 测试；跨仓 ABI snapshot |

## 现有文档的并入方式

这里采用“**登记叶子，不搬正文**”：

| 现有文档 | 处理 |
|---|---|
| `roadmap/firmware-delivery.md` | 已是完整 leaf tree；G 行直接引用 `G-FW-1`，不重复其 R/T |
| `roadmap/device-publication-tree.md` | `G-DEV-1` 的 LEGACY_IO/COM2 子树；PCI/P2b/P7 不在该树内 |
| `roadmap/pci-window-tree.md` | `G-DEV-1` 的 P2b ECAM window 子树；不复制 authority 正文 |
| `roadmap/legacy-io-multirange-tree.md` | `G-DEV-1` 的多段 PIO 子树；不含 PS/2 驱动语义（归 ones） |
| `roadmap/device-publication.md`、`device-authority.md`、`device-graph.md` | `G-DEV-1` 的架构/authority owner；本索引不复制其正文 |
| `roadmap/kernel-resource-arbitration.md` | `G-DEV-1` 的方向变更候选 owner：内核只做资源仲裁、设备描述归用户态注册表（2026-11-15 方向确认，机制待定）；迁移完成后取代上面三份的机制选择 |
| `roadmap/device-registry-record.md` | 设备表项形状（事实段/绑定段/状态机）；`G-DEV-1` 方向变更后的描述载体 |
| `roadmap/resource-grant-contract.md` | 硬件 resource grant 的记录、派生与撤销契约（含公共 ABI 影响，待确认） |
| `roadmap/dma-iova-contract.md` | DMA object、pin、IOVA/domain、requester attach 的双后端契约候选（PROPOSED，待确认） |
| `roadmap/xhci-hid-profile.md` | xHCI USB HID 首个 consumer 的最小 DMA/IRQ profile（CONFIRMED，2027-01-01；不定义公共 ABI） |
| `roadmap/memory.md`、`resource-account.md` | 先作为 `G-MEM-1` owner；已有 D/P 条目继续归原文 |
| `roadmap/capability.md`、`ipc.md` | 先作为 `G-CAP-1`/`G-IPC-1` owner；tree 未建立 |
| `roadmap/root-role-tree.md` | `G-BOOT-1` 的 root 角色子支；判断 production root 的可替换性 |
| `roadmap/boot-environment.md`、`architecture/root-bundle-and-kernel-closure.md` | `G-BOOT-1` 的启动/closure owner；本索引不复制正文 |
| `roadmap/observability-tree.md` | `G-OBS-1` 的 root 终止证据子树；只登记 R/C/A/N，不复制 terminal schema |
| `status/current.md`、`status/current_todo.md` | 当前事实与执行队列，不并入需求树；只从 G 行链接入口 |
| `creed/` | 方针投影，不产生 G/R 裁决；冲突时以 architecture/roadmap 为准 |

## 依赖与边界

```text
G-BOOT-1
  依赖 G-MEM-1、G-CAP-1、G-USER-1

G-DEV-1
  依赖 G-FW-1、G-CAP-1

G-FW-1
  依赖 G-BOOT-1 的 boot ledger/root construction；不依赖 device publication

G-USER-1
  依赖 G-BOOT-1、G-ABI-1；通过公开 ABI 消费 G-MEM/G-CAP/G-DEV/G-FW

G-OBS-1、G-ABI-1
  横切目标；不拥有任何子系统的机制
```

明确不做：

- 不把本索引当 issue tracker 或“当前进度百分比”。
- 不因为某个 G 存在就为它预建空 R/T、plugin registry 或第二套生命周期。
- 不把 Kernel 的 safety/authority 决定搬到本文件；索引只链接 owner。
- 不用“全局树完整”掩盖尚未抽取的模块需求。
