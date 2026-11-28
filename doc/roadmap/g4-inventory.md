# G4 删除清单（自动生成，别手改）

生成：`python3 tools/g4_inventory.py --zero . --ones ../ones`

判据：**宏名与内联包装名都要数**。生产 init 调的是包装
（`zero_experimental_device_view_revalidate` 这种），只数宏会把
"生产在用"误判成"零消费者"——这个错我犯过一次，撤销了提交 f7f5c48。

只有 ABI 测试引用 → 可立即删；只有探针/驱动在用 → 先迁消费者；
生产 init 在用 → 最后删。

| 编号 | 宏 | 生产 | zero单测 | ones运行时 | ones驱动 | ones探针 | 判定 |
|---|---|---|---|---|---|---|---|
| 0x7f000100 | CATALOG_SCAN | 2 | 1 | 0 | 0 | 2 | 生产在用 → 最后删 |
| 0x7f000101 | SCAN_NEXT | 4 | 8 | 0 | 0 | 4 | 生产在用 → 最后删 |
| 0x7f000102 | VIEW_DESCRIBE | 2 | 1 | 0 | 0 | 2 | 生产在用 → 最后删 |
| 0x7f000103 | VIEW_REVALIDATE | 1 | 1 | 0 | 0 | 0 | 生产在用 → 最后删 |
| 0x7f000104 | CLAIM_PROPOSE | 1 | 1 | 0 | 0 | 1 | 生产在用 → 最后删 |
| 0x7f000105 | PROPOSAL_DESCRIBE | 1 | 1 | 0 | 0 | 1 | 生产在用 → 最后删 |
| 0x7f000106 | RECEIPT_OPEN | 0 | 1 | 0 | 0 | 0 | **无消费者 → 可立即删** |
| 0x7f000107 | RECEIPT_STATE_READ | 2 | 1 | 0 | 0 | 1 | 生产在用 → 最后删 |
| 0x7f000108 | RECEIPT_STATE_WAIT | 0 | 1 | 0 | 0 | 1 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000109 | RECEIPT_FORGET | 1 | 1 | 0 | 0 | 0 | 生产在用 → 最后删 |
| 0x7f00010a | CLAIM_COMMIT | 1 | 1 | 0 | 0 | 1 | 生产在用 → 最后删 |
| 0x7f00010b | MMIO_MAP | 0 | 13 | 0 | 0 | 4 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f00010c | MMIO_UNMAP | 0 | 1 | 0 | 0 | 2 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f00010d | CATALOG_OPEN | 2 | 1 | 0 | 0 | 5 | 生产在用 → 最后删 |
| 0x7f00010e | CONTROL_STATE_READ | 1 | 1 | 0 | 0 | 0 | 生产在用 → 最后删 |
| 0x7f00010f | CONTROL_REVOKE | 1 | 1 | 0 | 0 | 1 | 生产在用 → 最后删 |
| 0x7f000110 | BUNDLE_DESCRIBE | 0 | 1 | 0 | 0 | 0 | **无消费者 → 可立即删** |
| 0x7f000111 | PIO_READ | 0 | 1 | 0 | 1 | 2 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000112 | PIO_WRITE | 0 | 1 | 0 | 1 | 4 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000113 | IRQ_ARM | 0 | 1 | 0 | 1 | 4 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000114 | IRQ_WAIT | 0 | 7 | 0 | 2 | 3 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000115 | IRQ_DELIVERY_READ | 0 | 1 | 0 | 1 | 3 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000116 | IRQ_ACK | 0 | 1 | 0 | 1 | 3 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000117 | IRQ_MASK | 0 | 1 | 0 | 0 | 0 | **无消费者 → 可立即删** |
| 0x7f000118 | PUBLISH | 2 | 5 | 0 | 0 | 11 | 生产在用 → 最后删 |

## 结论（修正后）

1. **真正零消费者的只有 3 个**：`RECEIPT_OPEN 0x106`、`BUNDLE_DESCRIBE 0x110`、
   `IRQ_MASK 0x117`。删它们要同步 `unittests/syscall_abi_test.c` 与 entry-abi 号段表。
2. 生产 init 用到的比第一版清单多：还包含 `VIEW_REVALIDATE`、`PROPOSAL_DESCRIBE`、
   `CLAIM_COMMIT`、`RECEIPT_STATE_READ`、`CONTROL_REVOKE`、`PUBLISH`。
3. 所以 G4 的 P1 不只是"迁 COM2 的 PIO/IRQ"，还要处理 **PUBLISH 与 receipt/control
   这组状态机**——生产链的 claim 生命周期比探针重。

## 已完成：2 个零消费者 syscall 表面已删除（2026-11-28）

`RECEIPT_OPEN 0x106`、`BUNDLE_DESCRIBE 0x110`：宏、内联包装、dispatcher case、ABI 断言一并
删除，编号总数 85 → 83（Device 区 25 → 23）。

`IRQ_MASK 0x117` **不能删**：NASM 成员 `src/arch/x86_64/bin/member/com2_child.nasm` 在
176/367 行直接调 `0x7f000117`（字面数字，`%define` 本地宏），任何按源码符号统计的办法都
看不见它。恢复后 `make` 回到 83 个编号。

### 统计口径的三个盲区（都踩过）

1. 只数 `ZERO_..._SYSCALL_*` 宏 → 漏掉生产 init 用的内联包装；
2. 只数 C/H → 漏掉 NASM 成员里的字面 syscall 号（`src/arch/*/bin/member/*.nasm`）；
3. `make` 不编 production bundle 与 device-acceptance 成员 → 删错了也能绿。

判"零消费者"必须同时过这三层，并用 `./scaffold debug production-kernel-fatal-smoke`
（至少覆盖 init）兜底。

实现函数（`device_claim_receipt_open_syscall` 等）仍在，随 P1-4 删文件时一起消失。

## 第四层（复审 2026-11-28 发现）

前三条判据都是"**syscall 表面**有没有人调"。但实现删除还多一类消费者：内核集成 suite
`src/integration/tests/device.c`（794 行）直接调 `device_claim_*` / `catalog_bootstrap_open`
内部 API，并在 `src/integration/catalog.c:35,89` 注册为 `integration_test_device_suite`
（`debug.qemu-active-device` 的唯一条目）。删 claim 实现前必须先删这条 suite。

工具已加两处：`zero/int` 列（`src/integration`）与末尾的"实现消费者"表——后者用内部符号前缀
（`device_claim_`、`ownership` 等）扫描 `src/integration`、`unittests`、`user`，所以
"表面零消费者但实现有人用"会直接显示出来，例如：

    unittests/device_discovery_test.c     643 处
    src/integration/tests/device.c         58 处

另外 NASM 成员已改为引用生成的符号（`zero_syscall_numbers.inc`），不再只写字面号；
按字面号扫描同样会漏，需要连同符号名一起数。
