# 当前实现契约

本目录记录当前代码必须保持的子系统不变量，供实现、review 和 learning 文档引用：

- `concurrency.md`：当前 ownership、锁序、prepare/commit 和 teardown 协议。
- `capability-escrow.md`：Endpoint attachment的capability-owned opaque escrow当前协议。
- `device-mmio-publication.md`：Device MMIO映射的操作准入、页表项、capability和回滚事务。
- `slub.md`：当前 SLUB ownership、状态和演进边界。
- `user-output-transaction.md`：状态改变型syscall的有界非失败输出发布协议。
- `platforms/`：按架构组织的平台要求；`<arch>/baseline.md` 是主干，能力生态在子目录（如 `x86_64/iommu/`）。
- `x86-64-cpu-baseline.md`：CPU 相关的机制与策略（PAT layout、xstate、AVX 检测、构建参数）。
- `silent-boot-diagnostics.md`：silent boot、typed completion、diagnostic NMI和terminal dump契约。
- `vtd-deny-all-activation.md`：VT-d deny-all完整Stage 1事务、硬件commit和失败终态。
- `vtd-allowing-domain.md`：VT-d allowing-domain runtime 候选状态机、context/IOTLB 顺序和失败语义（PROPOSED）。
- `boot-environment.md`：当前Boot Environment状态机、provider边界、ledger和early paging限制。
- `storage-manifest-bootstrap.md`：当前integration manifest、EFI resource handoff和payload生命周期边界。
- `lifetime-anchor.md`：当前owner-death anchor/subscription与cleanup debt协议。
- `integration-runtime-payload.md`：当前integration runtime payload artifact与guest handoff契约。
- `integration-supervisor-manifest-spawn.md`：当前Supervisor manifest parse与Spawn transaction纵切。
- `root-bundle-index.md`：Root Bundle索引/外置source的Kernel侧实现契约（generic/device无隔离时bootstrap入口fail closed；embedded ELF过渡实现已删除）。

当前机制与验证入口：

- 当前实现、限制和偏差：`../status/current.md`。
- 当前关闭动作和阻塞：`../status/current_todo.md`。
- Waitset public/lifetime契约：`../abi/experimental/waitset-design.md`。
- Call/Completion transaction和terminal契约：`../abi/experimental/call-design.md`。
- Integration environment、suite/profile和backend边界：`../engineering/integration-test-authoring.md`。

长期目标写入 `../roadmap/`；历史迁移过程写入 `../archive/`。
