# Zero Architecture

状态：`ACTIVE; KARCH-001 THROUGH KARCH-015 CONFIRMED`

本目录拥有Zero跨专题Kernel/System trust boundary、职责分配和长期高层不变量。
架构正文直接表达当前有效语义；详细演进历史由Git保存。

## 目录职责

- `document-authority.md`：authority层次、条目状态、冲突处理、共同理解和修改规则。
- `kernel-architecture.md`：KARCH-001至KARCH-011的整体内核架构总纲。
- `root-bundle-and-kernel-closure.md`：KARCH-012 Root Bundle与Kernel production closure边界。
- `isolation-optionality.md`：KARCH-015（CONFIRMED）DMA隔离机制可选性与TRUSTED_UNISOLATED边界。
- `decision-register.md`：条目状态、语义基线和当前正文位置的索引。

一条KARCH只拥有必须跨专题统一的职责与高层不变量。
专题协议、ABI值与layout、实现算法、验证策略和当前进度必须留在对应下层owner，不能吸收到KARCH正文。

## 与下层文档的关系

- `roadmap/`展开单一专题长期设计，服从已确认architecture边界。
- `abi/`拥有精确外部契约、身份、编码和maturity，不自行创造新职责。
- `implementation/`拥有当前机制、状态机、锁序和硬件步骤，不以实现现状改写架构。
- `gates/`拥有验证方法和证据边界，只证明指定环境中的声明。
- `status/`拥有当前代码事实、偏差、阻塞和下一步。
- `learning/`与`archive/`提供理解材料，不覆盖当前authority层次。

没有对应architecture裁决时，最新适用的`roadmap/` `CONFIRMED`专题决策继续有效。
发生冲突时按`document-authority.md`定位canonical owner并形成精确裁决，不按文件时间或实现数量选择。

## 当前工作方式

1. 从真实代码路径、公共契约和可复现反例确定最小问题边界。
2. 展示危险窗口、拟改变的不变量与失败语义、现实替代方案、验证方法和未知范围。
3. 尚未建立共同理解时保持`PROPOSED`，不先改高风险实现或公共契约制造既成事实。
4. 维护者确认精确语义后，直接更新当前架构正文和全部受影响下层owner。
5. AI review用于发现反例、职责错位和不可满足条件，不以数量或一致意见产生authority。
6. 实现与验证完成后，把当前事实写入`status/`，把精确机制和证据写入各自责任文档。

当前正文不保存确认过程、review流水或旧规则；需要追溯时使用条目的`上次语义基线`和Git历史。
