# Zero 文档导航与权威层次

本文是 `doc/` 的入口。阅读或修改文档时，先按内容所属层次选择目录，不把当前实现、长期设计、
验证证据和历史讨论写入同一文件。

## 权威顺序

| 目录 | 回答的问题 | 内容约束 |
|---|---|---|
| `status/` | 当前代码、验证和下一步是什么 | 只保留当前事实，不保存完整 review 流水 |
| `architecture/` | 整体内核架构和最高层裁决是什么 | 不包含ABI编码、实现算法、当前进度或Gate结果 |
| `roadmap/` | 专题长期设计和阶段依赖是什么 | 服从已确认整体架构；未确认内容明确标记 |
| `creed/` | 我们想做成什么、保持什么、不做什么 | 非规范；不写实现细节和当前状态；冲突时以 architecture/roadmap 为准 |
| `abi/` | 原生 ABI 处于什么成熟度，精确 checkpoint 契约是什么 | lifecycle 是成熟度事实源；checkpoint 不等于 stable promotion |
| `engineering/` | 代码、接口、文档和 Phase 如何开发与 review | 集中项目通用规范，不混入子系统实现细节 |
| `implementation/` | 当前内核子系统具体依赖哪些不变量 | 描述当前实现契约，不承担长期路线规划 |
| `gates/` | 某类验证如何执行，证据边界是什么 | 区分规则、当前结果和正式硬件发布 |
| `learning/` | 新读者如何理解当前实现 | 解释代码，不建立新的架构或 ABI 决策 |
| `reference/` | 如何调用当前实验 API、字段怎么填和最小示例是什么 | 派生速查，不建立新契约；规范以对应 `abi/`/`roadmap/`/`implementation/` 为准 |
| `archive/` | 历史上讨论、验证或采用过什么 | 永不作为当前事实源 |

发生冲突时：

1. 当前代码与验证状态以 `status/current.md` 为入口。
2. 整体架构以`architecture/`中明确标为`CONFIRMED`的决策为最高裁决层。
3. 没有对应整体裁决时，以`roadmap/`最新`CONFIRMED`专题决策为准；architecture草案不能覆盖它。
4. ABI成熟度、实验接口的破坏性换代和稳定分叉以`abi/lifecycle.md`为准，但精确ABI不能自行创造整体架构未允许的职责。
5. 当前实现锁序和机制不变量以`implementation/`为准；与目标架构不同应记录为偏差。
6. `learning/`和`archive/`不覆盖上述事实源。
7. `creed/` 只是方针投影，不参与裁决；与 `CONFIRMED` 冲突时以对应层为准。

当前全部接口和实现属于实验主线；验证关卡、干净里程碑、公开头文件、`V1`名称或生产环境
使用都不会自动建立稳定分叉。稳定分叉只从精确实验契约修订创建新的稳定身份和带不可变目录版本标签的基线目录；新增可观察语义创建
新身份，不在同一身份下递增版本。原实验身份继续演进；基线目录最低保存契约、公开声明、符合性测试和发布清单，不强制实现副本。

## 当前入口

- 项目方针（短篇，非规范）：`creed/README.md`
- 当前实现、限制与偏差：`status/current.md`
- 当前未完成工作与阻塞：`status/current_todo.md`
- 整体内核架构与裁决层：`architecture/README.md`
- Root Bundle与Kernel closure决策：`architecture/root-bundle-and-kernel-closure.md`
- 专题设计与阶段路线：`roadmap/README.md`
- 平台基线（按架构组织的支持范围）：`implementation/platforms/`
- 设备 authority 与派生设备：`roadmap/device-authority.md`
- 设备发布与 ACPI 快照（S2 候选）：`roadmap/device-publication.md`
- 设备发布需求树（LEGACY_IO/COM2）：`roadmap/device-publication-tree.md`
- Zero/ones 联调主线路图：`roadmap/integration-roadmap.md`
- production root 角色树：`roadmap/root-role-tree.md`
- P2b ECAM window 需求树：`roadmap/pci-window-tree.md`
- ABI 生命周期：`abi/lifecycle.md`
- 历史 ABI checkpoint：`abi/checkpoints/`
- Phase 推进流程：`engineering/phase-workflow.md`
- 需求树与方案决策流程：`engineering/requirement-tree-workflow.md`
- 全局 G 级需求索引：`engineering/requirement-index.md`
- 文档与实现双向约束：`engineering/document-centered-development.md`
- 实验 API 速查（Endpoint 试点）：`reference/endpoint.md`
- Scaffold构建与调试框架：`engineering/build-test-framework.md`
- Scaffold工作区准备事务契约：`engineering/workspace-preparation.md`
- Scaffold Prepare与Build输入隔离已确认修订：`engineering/workspace-preparation-revision.md`
- Scaffold Prepare可信边界已确认简化修订：`engineering/workspace-preparation-simplification.md`
- KVM预实机调试：`engineering/kvm-pre-hardware-debugging.md`
- 代码与文档 Review 规范：`engineering/review-standard.md`
- 单人维护指南：`engineering/maintenance-guide.md`
- 当前实现契约：`implementation/README.md`
- 构建与硬件 Gate：`gates/README.md`
- 学习顺序：`learning/`
- 外部架构对照：`learning/managarm-comparison.md`
- 硬件实现导读：`learning/hardware/`
- 历史文档：`archive/README.md`
- 静态语义分析探索迁出记录：`archive/semantic-analysis-exploration.md`

## 命名规则

- 文件名表达具体主题，不使用 `abi.md`、`review.md`、`status.md` 等脱离目录仍无法判断内容的名称。
- `*-architecture.md` 仅用于确实描述完整架构的文档；当前实现专题优先直接使用职责名。
- 历史材料使用日期、阶段或 `legacy`/`superseded` 标记。
- `V1/V2` 只用于确需识别的 wire/schema 或历史 checkpoint，不用于尚未稳定的内部迭代。
- 一个文件只承担一个主要层次；需要同时引用当前事实和长期设计时，用链接连接，不复制整段内容。

## 维护要求

- 移动或重命名文档时同步更新全仓 Markdown、源码注释和脚本引用。
- `status/current.md` 只保留当前摘要；长篇历史 Gate 证据迁入对应 checkpoint 或 `archive/`。
- 通用代码规范集中在 `engineering/review-standard.md`，Phase 顺序集中在
  `engineering/phase-workflow.md`；专题文档只补充本专题特有规则。
- 新增文档前先检查现有目录是否已有同类事实源，避免创建第二份权威说明。
