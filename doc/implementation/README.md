# 当前实现契约

本目录记录当前代码必须保持的子系统不变量，供实现、review 和 learning 文档引用：

- `concurrency.md`：当前 ownership、锁序、prepare/commit 和 teardown 协议。
- `capability-escrow.md`：Endpoint attachment的capability-owned opaque escrow当前协议。
- `device-mmio-publication.md`：Device MMIO映射的操作准入、页表项、capability和回滚事务。
- `slub.md`：当前 SLUB ownership、状态和演进边界。
- `user-output-transaction.md`：状态改变型syscall的有界非失败输出发布协议。
- `x86-64-cpu-baseline.md`：当前 CPU 最低能力、可选特性和验证要求。

当前机制与验证入口：

- Wait operation、Waitset和Call/Completion当前事实：`../status/current.md`。
- Waitset public/lifetime契约：`../abi/experimental/waitset-design.md`。
- Call/Completion transaction和terminal契约：`../abi/experimental/call-design.md`。
- Integration environment、suite/profile和backend边界：`../engineering/integration-test-authoring.md`。

长期目标写入 `../roadmap/`；历史迁移过程写入 `../archive/`。
