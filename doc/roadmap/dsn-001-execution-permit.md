# DSN-001：执行许可与不可变性

状态：PROPOSED

从 `doc/status/current_todo.md` 迁出，内容原文保留；裁决前不改写，不激活实现。

- `DSN-001`：区分执行许可、W^X与永久不可变性。
  状态：讨论已收窄，待消费者审计与正式契约确认。矛盾：当前普通memory object的可执行映射要求EXEC_FINAL，后者隐含不可撤销NO_WRITE；
  需要持续原地更新的代码无法选择“不承诺永久不可变，但仍可执行”。
  本轮设计方向：保留不可撤销seal作为可选的对象内容不可变承诺，不再把执行许可与该承诺天然等同；持续修改的应用可以不seal。
  这尚未修改CONFIRMED契约或实现。不引入unseal、修改sealed对象的debug后门，也不预设新的动态代码object类别。
  分别审查单mapping W^X与同一object重叠页范围的跨mapping/跨process RW、RX alias；后者是否允许仍未裁定。
  backing指实际承载字节的底层存储，不是全系统页表的总和；seal须覆盖其范围的已有可写alias与未来写权限，
  但软件seal不单独证明DMA隔离，也不能掩盖未登记物理alias或TLB完成缺口。
  两个具体场景分别收紧：未sealed代码的RW生成/RX执行/再转RW修改；sealed A复制修改为B后，获授权替换目标指定映射。
  后者不改变A内容、不全局替换A的所有用途，说明可控执行本身不是否定seal的理由；完整暂停/重映射事务留给`DSN-002`，不在本项展开。
  依据入口：`src/mm/memory/memory_object.c`、`doc/roadmap/memory.md`、`doc/roadmap/defaults.md`及全部map/protect/seal消费者。
  依赖与风险：无新机制前置；公共memory契约、alias竞态、TLB完成与已seal消费者假设均为高风险，先设计不改检查。
  门禁：以真实调用链和具体RW生成/RX执行/再修改场景讲清每种候选的authority、跨alias不变量、失败语义与迁移范围，
  给出最小可落地切片及尚未证明项；测试或实现通过不能替代策略确认。
  必须先红的证人：后续实现前，构造当前seal规则明确拒绝的同backing执行后重新写入；若保留全局W^X，
  另构造一处RW、另一处RX及权限转换并发反例，证明不能只靠单mapping拒绝RWX。设计完成本身不冒称取得执行证人。
