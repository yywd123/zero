# Zero Architecture Roadmap

本目录用于记录Zero后续实现前的专题设计、候选方案、已确认语义和阶段计划。整体内核架构及最高层裁决位于
`../architecture/`；本目录不得建立与已确认整体架构冲突的局部模型。完整文档权威规则见
`../architecture/document-authority.md`，ABI成熟度与稳定分叉规则见`../abi/lifecycle.md`。

这里的文档以专题划分为主，以实施阶段为辅。已被专题取代的总体规划文档移入`../archive/legacy/`，作为讨论输入和历史参考；只有经过重新讨论并确认的内容，才会作为既定决策写入本目录。

## 文档原则

- 每次只讨论一个范围明确的问题。
- 方案经确认后才写入对应 Markdown 文档。
- 未经确认的建议不能写成既定架构。
- 已确认决策与未决问题必须明确区分。
- 文档描述长期责任边界和实现约定，不为当前原型 API 保留兼容性。
- 整体architecture尚未裁决某问题时，本目录现有`CONFIRMED`决策继续有效；architecture草案不覆盖它。
- 干净里程碑保存验证证据；ABI成熟度、破坏性重置和兼容义务以`doc/abi/lifecycle.md`当前有效规则为准。
- 实现发现原决策不可行时，先重新讨论，再修改文档和代码。
- 专题文档记录稳定约定，阶段文档记录依赖关系、迁移顺序和验收条件。
- 实际代码进度和验证结果不与长期设计混写。

## 决策状态

专题中的条目使用以下状态：

```text
PROPOSED    已提出，尚未确认
CONFIRMED   已确认，后续实现默认遵守
SUPERSEDED  已被新的确认决策取代
DEFERRED    当前阶段明确不决定
```

进入 `CONFIRMED` 前，需要至少明确：

- 要解决的问题和适用范围。
- 采用的方案。
- 不采用的主要替代方案及原因。
- 必须保持的实现不变量。
- 与其他专题的依赖或影响。
- 当前仍然保留的未决问题。

## 计划专题

后续按讨论进度逐步创建专题文档，不预先填充未经确认的设计：

```text
principles.md
    总体目标、ring 0/ring 3 边界、机制与策略划分

microkernel-boundary-audit.md
    全局微内核边界审计、TCB扩张blocker、唯一事实源与专题迁移Gate

concurrency.md
    并发执行上下文、所有权、生命周期、锁、IPI/TLB 与前置验收 Gate

defaults.md
    剩余架构问题的权威默认决策、延后方向和重评触发条件

execution.md
    process、thread、CPU context、调度、退出和 fault

entry-abi.md
    ring 3 entry、interrupt/exception、syscall ABI 和用户态 ABI

memory.md
    address space、mapping、memory object、用户内存访问和 TLB

resource-account.md
    resource account/domain 配额、committed pages charge 点与受权动态 resize

capability.md
    kernel object、capability space、rights、transfer 和 revocation

ipc.md
    endpoint、message、call、completion、waitset 和 cancellation

device.md
    device ownership、MMIO、PIO、IRQ、DMA、IOMMU 和 driver death

device-graph.md
    firmware provider、operational device graph、Catalog重置、userspace uACPI与通用interrupt event

firmware-delivery.md
    ACPI/firmware 表交付的需求树、候选和 firmware window 方向（PROPOSED）

device-publication-tree.md
    LEGACY_IO/COM2 发布闭环的需求树（PROPOSED）

observability-tree.md
    root 终止证据子树（PROPOSED）

root-role-tree.md
    production root 的职责边界与可替换性（PROPOSED）

pci-window-tree.md
    P2b ECAM window 的需求、约束和生命周期（PROPOSED）

integration-roadmap.md
    Zero/ones 联调主线和内部修复的唯一顺序来源（PROPOSED）

dma-iova-contract.md
    DMA object、pin、IOVA/domain 和 requester attach 的双后端候选（PROPOSED）

xhci-hid-profile.md
    xHCI USB HID 首个 consumer 的最小 DMA/IRQ profile（CONFIRMED）

boot-pci-quiesce.md
    VT-d activation 前 endpoint Bus Master quiesce（CONFIRMED）

services.md
    init、service registry、driver manager、服务生命周期和启动关系

vfs.md
    namespace、VFS、filesystem、fd 和 file-like compatibility

debugging.md
    debug boot authority、debug manager、target capability 和安全代码 patch

syscall-interception.md
    target-bound syscall拦截、frame重写、多ABI server和模拟i386边界

compatibility.md
    Linux/Windows用户态profile、loader/runtime、ABI server、prefix和专有应用边界

distribution.md
    Wine等第三方兼容组件、许可证域、发行版package、SBOM和专有文件分发边界

observability.md
    logging、debug ID、trace、panic 和故障诊断

testing.md
    单元测试、SMP 集成测试、故障注入、安全退出和阶段验收

storage-manifest-bootstrap.md
    EFI启动介质的有界integration manifest、runtime测试参数迁移和真实VFS前置边界

storage-runtime-mainline.md
    Storage-backed runtime的长期阶段顺序、进入/退出Gate和停止条件

phases.md
    实施顺序、阶段依赖、迁移边界和验收标准
```

阶段的历史精确 API/ABI 位于 `doc/abi/checkpoints/`，工程流程位于 `doc/engineering/`：

```text
doc/engineering/phase-workflow.md
    架构参考、API 文档、头文件、实现和 Gate 的固定推进流程

doc/abi/checkpoints/phase3-v1.md
    Phase 3 已确认语义、待 review 数值、事务和验收 checklist
```

Roadmap 专题负责长期语义；`doc/abi/checkpoints/` 保存阶段精确契约及当时的 `PROPOSED/CONFIRMED` 数值；
公共头文件只包含完成 ABI review 的编码；Gate文档记录验证契约和证据边界，当前实现状态由`status/`、当前机制由`implementation/`维护。

实际文件可以根据讨论结果继续拆分；如果一个专题过大，应优先拆成更小的独立决策文档。

## 讨论与落盘流程

每个小议题按以下顺序推进：

1. 检查当前代码和已有文档中的约束。
2. 明确本次只决定什么，以及暂时不决定什么。
3. 给出候选方案、权衡和推荐方案。
4. 与项目维护者确认选择。
5. 将确认结果写入对应专题文档。
6. 检查该决策是否影响其他已确认文档。
7. 需要实现时，再拆成可验证的小步骤进入阶段计划。

涉及完整 Phase 推进时执行 `doc/engineering/phase-workflow.md`。进入参考实现对照阶段时，执行者必须
主动询问用户本机 Linux 内核源码绝对路径；路径在使用流程时询问，不在文档中假设固定位置。

## 与旧文档的关系

归档历史文档包括：

- `doc/archive/legacy/microkernel-plan.md`
- `doc/archive/legacy/vfs-service-plan.md`

处理原则：

- 归档文件保留历史上下文，不从中推导当前阶段、默认值或 ABI 兼容义务。
- 旧文档中的内容不自动视为本目录的最终决策。
- 已确认内容可以逐步提炼到新的专题文档。
- 与已确认`architecture/`决策冲突时，以architecture为准并登记迁移；没有对应整体裁决时，以本目录最新
  `CONFIRMED`决策为准。
- 专题文档中仍保留的旧“未决问题”由 `defaults.md` 统一回答；若文字冲突，以 `defaults.md` 的明确默认值为准。
- 标为 `DEFERRED` 的项目不阻塞当前阶段，并按 `defaults.md` 记录的真实需求或性能证据触发重评。
- 旧文档是否归档，等主要专题迁移完成后再单独确认。

## 当前状态

Roadmap只记录长期架构、确认过的语义和阶段依赖，不复制当前实现进度、测试数字或最近一次
milestone的历史流水。当前代码与验证边界以`../status/current.md`为入口，下一工作包以`../status/current_todo.md`为入口；
阶段的长期顺序与验收条件仍以本目录的专题文档为准。
