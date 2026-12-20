# 整体架构决策索引

状态：`ACTIVE`

本文只索引当前整体架构条目，不替代各条正文。
详细演进历史由Git提交拥有；需要追溯时从条目的上次语义基线和提交历史进入。

| ID | 领域 | 状态 | 上次语义基线 | 当前正文 |
|---|---|---|---|---|
| KARCH-001 | Kernel使命、TCB与职责边界 | CONFIRMED | `a00d532` | `kernel-architecture.md`第1节 |
| KARCH-002 | 执行上下文与异步工作 | CONFIRMED | `fffc78db39b4` | `kernel-architecture.md`第2节 |
| KARCH-003 | 内核对象、能力、权限与已建立作用 | CONFIRMED | `fffc78db39b4` | `kernel-architecture.md`第3节 |
| KARCH-004 | 权威状态、身份与世代 | CONFIRMED | `fffc78db39b4` | `kernel-architecture.md`第4节 |
| KARCH-005 | 生命周期、等待、取消、死亡与清理 | CONFIRMED | `fffc78db39b4` | `kernel-architecture.md`第5节 |
| KARCH-006 | 内存、映射、DMA、中断与资源所有权 | CONFIRMED | `a00d532` | `kernel-architecture.md`第6节 |
| KARCH-007 | Root启动与系统交接 | CONFIRMED | `a00d532` | `kernel-architecture.md`第7节 |
| KARCH-008 | 设备、固件、声明与驱动边界 | CONFIRMED | `fffc78db39b4` | `kernel-architecture.md`第8节 |
| KARCH-009 | IPC、服务、监督与恢复 | CONFIRMED | `fffc78db39b4` | `kernel-architecture.md`第9节 |
| KARCH-010 | 可观测性、调试与终态证据 | CONFIRMED | `fffc78db39b4` | `kernel-architecture.md`第10节 |
| KARCH-011 | 架构演进与兼容边界 | CONFIRMED | `b5ced33bca8e` | `kernel-architecture.md`第11节 |
| KARCH-012 | Root Bundle与Kernel Production Closure | CONFIRMED | `a00d532` | `root-bundle-and-kernel-closure.md` |
| KARCH-013 | 资源配额与授权边界 | CONFIRMED | `6128587` | `kernel-architecture.md`第12节 |
| KARCH-014 | 时间基的Owner与形态边界 | CONFIRMED | `1d2026b` | `kernel-architecture.md`第13节 |
| KARCH-015 | DMA隔离机制可选性与TRUSTED_UNISOLATED边界 | CONFIRMED | 无（新条目） | `isolation-optionality.md` |

## 索引规则

- Register只记录条目身份、领域、状态、上次语义基线和当前正文位置。
- `CONFIRMED`正文直接表达当前有效语义，不在register中复制摘要或裁决过程。
- 语义演进、讨论和review证据由baseline commit及Git历史保存。
- 当前代码状态、实现偏差、验证进度和下一步只进入`doc/status/`及其责任文档。
- 条目拆分、合并或被取代时更新本索引；正文仍是对应语义的唯一authority。
