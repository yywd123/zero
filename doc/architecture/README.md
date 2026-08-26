# Zero Architecture

状态：`FRAMEWORK CONFIRMED; KARCH-001 THROUGH KARCH-012 CONFIRMED; KARCH-013 PROPOSED`

本目录用于固定Zero整体内核架构及其最高层裁决规则。KARCH-001至KARCH-012已按决策登记确认并生效。历史“只确认框架”阶段已经结束，但任何未标为
`CONFIRMED`的正文仍不能因位于总纲中自动生效。

## 目录职责

- `document-authority.md`：文档层次、决策状态、冲突处理和变更流程。
- `kernel-architecture.md`：整体内核模型的唯一总纲；只记录跨专题架构边界和不变量。
- `decision-register.md`：架构问题、状态、讨论顺序和最终落点的索引。
- `root-bundle-and-kernel-closure.md`：KARCH-012 Root Bundle、init外置和Kernel production closure隔离决策。
- `abi-revision-identity.md`：KARCH-013 `base_revision + unstable_epoch`及promotion候选。

后续可能增加：

- 子系统边界或权限/生命周期专题，但只有总纲无法清晰承载且不会制造第二事实源时才拆分。
- 架构侧可增加对偏差类别及目标裁决的稳定说明，但当前偏差、状态和关闭进度只由`doc/status/current.md`登记。

## 与现有文档的关系

- 本目录负责整体架构裁决，不记录当前实现进度、ABI编码、实现算法或Gate结果。
- `roadmap/`继续承载专题设计、候选方案和阶段依赖，但必须服从已确认的整体架构。
- 迁移期间，现有`roadmap/`中的`CONFIRMED`决策继续有效；只有明确标为`CONFIRMED`的architecture决策才能覆盖它。
- `status/`记录代码事实和工作清单。实现与目标架构不同属于偏差，不表示实现自动修改架构。
- `abi/`、`implementation/`和`gates/`分别负责精确契约、当前机制和验证证据，不能反向扩大整体架构职责。

## 当前工作方式

1. 从`decision-register.md`选择一个范围明确的问题。
2. 由执行者基于当前代码和文档形成初步设计，明确来源、假设、冲突和未决项，登记为`PROPOSED`。
3. 第一阶段确认范围、术语、目标、非目标和总体模型；根据反馈修订，但不进入`CONFIRMED`。
4. 第二阶段确认不变量、允许的例外、跨专题依赖、失败边界和重评条件。
5. 第二阶段后由独立复审者至少从架构健壮性、用户/API友好性和性能/可扩展性检查候选；发现核心模型风险时
   回到对应确认阶段，不能以复审无异议代替维护者确认。
6. 完成至少两次实质确认和独立复审后，再单独请求最终落盘确认；只有该次明确批准才能标记`CONFIRMED`。
7. 总纲稳定后再重排implementation和status工作，不以实现便利倒推架构。

当前实现相对已确认架构的偏差由`doc/status/current.md`唯一登记；本目录只定义目标架构和偏差所对应的裁决，不维护当前关闭进度。
