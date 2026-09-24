# 架构文档裁决规则

状态：`CONFIRMED`

本文规定Zero文档的authority层次、架构条目状态、冲突处理和当前修改规则，不决定具体内核架构。

## 内容层次

| 层次 | 拥有的内容 | 不得承担 |
|---|---|---|
| `architecture/` | 跨专题Kernel/System trust boundary、高层职责和长期不变量 | ABI数值与layout、实现算法、checker/Scaffold/Gate策略、当前进度、review流水 |
| `roadmap/` | 单一专题的长期设计、依赖方向和分阶段落点 | 覆盖已确认整体架构或建立平行authority |
| `abi/` | 精确外部契约、身份、编码、行为和maturity | 未经上层允许创造新职责或扩大authority |
| `implementation/` | 当前机制、状态机、锁序、硬件步骤和可调试不变量 | 以现有实现替代长期架构裁决 |
| `gates/` | 验证声明、环境、oracle和证据边界 | 从验证便利或单次结果推导架构职责 |
| `status/` | 当前代码事实、偏差、阻塞和下一步 | 保存长期架构正文或替代契约owner |
| `learning/`、`archive/` | 学习材料和不再生效的讨论资料 | 覆盖任何当前authority层次 |

Architecture只保存必须跨专题统一的Kernel/System信任边界、canonical ownership、authority、lifecycle、failure和重评不变量。
专题协议、ABI字段、实现机制、验证方法和当前进度必须留在各自下层owner，不能为集中展示复制进architecture。

## 条目状态

```text
OPEN        已登记问题，尚未形成可审阅语义
PROPOSED    已形成精确语义，但尚未成为当前架构authority
CONFIRMED   维护者已确认精确语义，正文成为当前约束
DEFERRED    已明确延后，当前工作不得假定其结论
SUPERSEDED  已由另一项CONFIRMED条目取代
```

文件存在、标题、公开header、实现完成或验证通过都不能自行建立`CONFIRMED`状态。
`PROPOSED`可以指导讨论和验证设计，但不能覆盖现有`CONFIRMED`约束，也不能先实现制造既成事实。
`SUPERSEDED`必须指向当前替代owner；旧语义由Git保存，不继续混入当前正文。

## Authority与冲突

1. `CONFIRMED`的`architecture/`条目是跨专题长期职责和高层不变量的最高裁决层。
2. 没有对应architecture裁决时，最新适用的`roadmap/` `CONFIRMED`专题决策继续有效。
3. `abi/`拥有精确外部契约；`implementation/`拥有当前机制；二者都必须服从上层职责边界。
4. `gates/`只能证明指定环境中的声明，`status/`只能记录当前事实；两者都不能创建架构authority。
5. 同层冲突不能按文件时间、篇幅、实现数量、测试数量或AI意见数量决定。

发现冲突时，先定位每个陈述的owner、适用identity和authority层次，再判断是否真有语义重叠。
当前有效约束明确时继续服从该约束；无法确定时保持受影响工作不可提交，并形成精确`PROPOSED`条目。
裁决完成后直接更新当前正文及受影响下层文档，不在正文保留平行旧规则。

## 架构条目最低内容

每个可进入`CONFIRMED`的架构条目至少包含：

- 问题、适用范围和明确非目标。
- Canonical owner、trust/authority边界及不可歧义的identity要求。
- 必须保持的核心不变量、提交边界和fail-closed失败语义。
- 对roadmap、ABI、implementation等下层owner的边界与触发重评的条件。

内容确实不适用时可以省略对应子项，但必须由责任边界本身证明不适用，不能为形式完整虚构机制。
替代方案、危险反例和验证方案属于确认输入与Git历史，不强制永久保留在当前KARCH正文。

## 共同理解与修改规则

中高风险改写开始前，执行者必须展示当前真实代码路径、要阻止的具体反例、拟改变的不变量与失败语义、现实替代方案、
验证方法和仍不能证明的范围。维护者能够定位主要代码与验证入口、质疑关键取舍并改变方向，才构成足够共同理解。

维护者确认已经展示的精确语义后，直接修改当前架构正文和必要下层契约；确认只覆盖已共同理解的范围。
AI review提供反例、风险和技术意见，但不是投票，不因多个context意见一致而产生authority，也不能替代维护者判断。

若源码、硬件事实或可复现反例证明现有`CONFIRMED`约束错误，不为服从旧文本保留错误机制。
执行者必须重新建立共同理解，确认替代语义后直接替换当前正文，并同步所有受影响owner。
若替代语义尚未确认，则保持`PROPOSED`，不得先修改高风险实现或公共契约制造既成事实。

低风险、边界明确且不改变公共契约、authority、lifecycle或失败语义的局部工作，可以按实际风险缩短说明，
但仍必须以当前源码和证据为依据，不能借局部修改绕过架构裁决。

## 语义基线与历史

每个KARCH条目必须记录`上次语义基线`，指向本次改写前最后承载该条语义的已有commit。
本次尚未落盘的commit不能自引用为baseline；未来再次修改时，baseline更新为上一次已经落盘且承载当前语义的commit。
Baseline用于进入Git追溯，不表示旧正文仍有效，也不替代当前条目的typed identity和状态。

架构正文不保留修订说明、确认记录、review流水或采用矩阵。
Git拥有语义历史，`decision-register.md`只索引当前条目，`status/`只记录当前事实和偏差。
需要理解旧取舍时从baseline commit和Git历史读取，不把旧流程材料恢复为当前authority。
