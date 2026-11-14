# 硬件 grant：资源授权的契约

状态：`PROPOSED`（含公共 ABI 影响，需维护者确认形状后才实现）

方向 owner 是 `kernel-resource-arbitration.md`。本文定 grant 的记录、派生与撤销语义。
**本文件不含实现**；实现顺序见文末。

## 一句话

资源授权用 cap 表达：持有 fragment 的一方可以派生子范围，内核只验"子集、未占用、形状良构、
撤销已收回"。内核不知道端口/地址上是什么设备。

## 记录

按 `tagged record + 按 kind 分派`，不用 union（与现有记录风格一致）：

```text
header.type        GRANT_DERIVE | GRANT_DESCRIBE | GRANT_RELEASE
header.size        记录字节数
kind               PIO | MMIO | IRQ
flags              kind 相关的修饰位
rights             按 kind 分派的权利位（见下）
base               端口号 / 物理地址 / GSI
length             端口长度 / 映射字节数 / 1
parent             父 grant identity（根 grant 为 0）
generation         派生或撤销时递增，用于失效判定
```

rights 按 kind 各自定义，不共用一个位空间：

```text
PIO   READ | WRITE
MMIO  MAP | UNMAP        （映射粒度与对齐由 length 与页大小决定）
IRQ   ROUTE | ARM | WAIT | READ_DELIVERY | ACK | MASK
```

## 派生规则（内核只做这四件事）

1. **子集**：`child.base >= parent.base` 且 `child.base + child.length <= parent.base + parent.length`。
2. **权利衰减**：`child.rights ⊆ parent.rights`；派生不能扩大。
3. **不重叠**：同一父下同时活跃的兄弟不得重叠；重叠返回 `-EBUSY`，不静默裁剪。
4. **形状良构**：PIO 必须落在 ISA 端口空间；IRQ 的 GSI 在合法范围且 trigger/polarity 有值；
   MMIO 必须页对齐。这些是"形状"，不是"设备语义"。

派生需要一个额外的 `DERIVE` 权，且只能由持有父 grant 的一方派生。谁能派生是 authority；
派生给谁是 policy，归 root。

## 撤销后置条件

撤 grant（无论撤父还是撤子）是一次**带前置条件的转移**，不是 flag 翻转：

| kind | 后置条件 |
|---|---|
| PIO | 该范围不再有任何有效租约；已登记的租约转 `TERMINAL_RELEASED`；不能留下"无主但有效"的状态 |
| IRQ | 已 mask、route 拆除、pending 投递收回或丢弃；之后 `ARM` 返回引用失效而不是静默成功 |
| MMIO | 映射已撤销；访问按缺页/故障处理，不留半映射 |

撤父必须连带所有子 grant；**子 grant 的持有者必须能观察到自己的 grant 终止**，否则
"撤销"只是账面上的。

## 与现有零件的映射（迁移参考，不是并行保留）

```text
pio_lease_acquire(base,length,claim)        → 对 PIO grant 的占用登记（claim 退化成 owner tag）
device_claim_authority_prepare_isa_irq()    → IRQ grant 派生 + route 形状校验
resource_domain                             → 只有配额（进程/线程/页/cap），不承载硬件范围；不复用
device.h 的 claim/PUBLISH/catalog 记录       → 删除；这个头瘦成资源与 IRQ 操作
```

## epoch

这次是公共 ABI 的破坏性变化（删 claim/PUBLISH/catalog 记录，加 grant 记录）。按
`doc/abi/lifecycle.md`：只在旧、新消费者可能混跑时才递增 epoch。仓库内所有消费者在同一
变更里迁移，因此**不递增**，但要在同一次提交里删除旧记录与旧 syscall，不保留兼容层。

## 实现顺序（等确认后）

```text
G1  根 grant：boot 把范围集合交给 root（先只 PIO + IRQ，MMIO 跟随 P2b 现状）
G2  派生与撤销：子集/衰减/不重叠/后置条件，host 全覆盖
G3  把 PS/2 键盘改成"驱动自匹配 + root 派生 grant"，旧 claim 路径在同一次变更删除
G4  删除 claim/catalog/PUBLISH 记录与 backend 形状表（含 class_identity 的 authority 用法）
```

## 未定项

1. **根 grant 怎么进 boot**：bootstrap attachment 新增一段"范围集合"，还是 root 从固件
   自己算出范围后向内核"登记"？前者把事实固化在启动数据里，后者需要一条"登记根 grant"
   的 syscall 且内核无从验证——两者信任结构不同，需维护者定。
2. **`DERIVE` 权与"谁能派生"**：是否允许转授链无限深；是否需要每域上限。
3. **MMIO 的 length 语义**：映射字节数还是 BAR 原始长度，取决于 P2b 现有窗口记录，不在这里定。

## 不做

- 不做"按设备类别校验资源形状"（那是被本文取代的旧机制）。
- 不做 grant 的配额预算（属于 resource_domain 的职责，不是硬件范围）。
- 不把 grant 记录放进 registry（registry 只有描述，没有 authority）。
