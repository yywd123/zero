# G4 删除清单（自动生成，别手改）

生成：`python3 tools/g4_inventory.py --zero . --ones ../ones`

判据只看"谁在使用宏"：生产 init 在用 → 最后删；只有探针在用 → 先迁消费者；
只有 ABI 测试引用 → 可立即删（删时同步那条测试）。

| 编号 | 宏 | 生产 | zero单测 | ones运行时 | ones驱动 | ones探针 | 判定 |
|---|---|---|---|---|---|---|---|
| 0x7f000100 | CATALOG_SCAN | 1 | 1 | 0 | 0 | 2 | 生产在用 → 最后删 |
| 0x7f000101 | SCAN_NEXT | 1 | 1 | 0 | 0 | 2 | 生产在用 → 最后删 |
| 0x7f000102 | VIEW_DESCRIBE | 1 | 1 | 0 | 0 | 2 | 生产在用 → 最后删 |
| 0x7f000103 | VIEW_REVALIDATE | 0 | 1 | 0 | 0 | 0 | **无消费者 → 可立即删** |
| 0x7f000104 | CLAIM_PROPOSE | 0 | 1 | 0 | 0 | 1 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000105 | PROPOSAL_DESCRIBE | 0 | 1 | 0 | 0 | 1 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000106 | RECEIPT_OPEN | 0 | 1 | 0 | 0 | 0 | **无消费者 → 可立即删** |
| 0x7f000107 | RECEIPT_STATE_READ | 0 | 1 | 0 | 0 | 1 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000108 | RECEIPT_STATE_WAIT | 0 | 1 | 0 | 0 | 1 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000109 | RECEIPT_FORGET | 0 | 1 | 0 | 0 | 0 | **无消费者 → 可立即删** |
| 0x7f00010a | CLAIM_COMMIT | 0 | 1 | 0 | 0 | 1 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f00010b | MMIO_MAP | 0 | 1 | 0 | 0 | 2 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f00010c | MMIO_UNMAP | 0 | 1 | 0 | 0 | 2 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f00010d | CATALOG_OPEN | 1 | 1 | 0 | 0 | 5 | 生产在用 → 最后删 |
| 0x7f00010e | CONTROL_STATE_READ | 0 | 1 | 0 | 0 | 0 | **无消费者 → 可立即删** |
| 0x7f00010f | CONTROL_REVOKE | 0 | 1 | 0 | 0 | 1 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000110 | BUNDLE_DESCRIBE | 0 | 1 | 0 | 0 | 0 | **无消费者 → 可立即删** |
| 0x7f000111 | PIO_READ | 0 | 1 | 0 | 1 | 2 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000112 | PIO_WRITE | 0 | 1 | 0 | 1 | 4 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000113 | IRQ_ARM | 0 | 1 | 0 | 1 | 4 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000114 | IRQ_WAIT | 0 | 1 | 0 | 2 | 3 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000115 | IRQ_DELIVERY_READ | 0 | 1 | 0 | 1 | 3 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000116 | IRQ_ACK | 0 | 1 | 0 | 1 | 3 | 仅探针/驱动在用 → 先迁消费者 |
| 0x7f000117 | IRQ_MASK | 0 | 1 | 0 | 0 | 0 | **无消费者 → 可立即删** |
| 0x7f000118 | PUBLISH | 0 | 1 | 0 | 0 | 8 | 仅探针/驱动在用 → 先迁消费者 |

## 结论

1. **现在能删的只有 6 个**（上面标"可立即删"的），它们只被 ABI 测试引用，删掉要同步
   `unittests/syscall_abi_test.c` 与 `doc/roadmap/entry-abi.md` 的号段表。
2. **真正的阻塞是生产链**：`CATALOG_OPEN → CATALOG_SCAN → SCAN_NEXT → VIEW_DESCRIBE`
   四个仍在 `user/init/production_init.c` 里（propose/receipt/control 也还在用）。
   在把生产 COM2 的 claim 生命周期迁到 grant 之前，claim 的 4504 行一行都不能删。
3. 顺序：先迁生产链（P1）→ 再迁探针（device_probe / publish_probe / pci_window_probe）
   → 最后删 syscall + 文件 + object 类型。

## 已完成：6 个零消费者 syscall 的**表面**已删除（2026-11-21）

`VIEW_REVALIDATE 0x103`、`RECEIPT_OPEN 0x106`、`RECEIPT_FORGET 0x109`、
`CONTROL_STATE_READ 0x10e`、`BUNDLE_DESCRIBE 0x110`、`IRQ_MASK 0x117`

删的是"表面"：公共宏、内联包装、dispatcher case、ABI 断言、entry-abi 号段表。
用户态已经不可能再调用它们；实现函数（如 `device_claim_irq_mask_syscall`）还在，
等 P1 迁完生产链之后随文件一起删——那时删文件是自然的，而不是把函数切成孤儿。

syscall 编号总数 85 → 79（Device 区 25 → 19），audit 脚本的"零消费者"归零。
号段留空不复用：这三个号以后若要复用，必须先显式登记（与"编号不复用"的既有裁决一致）。
