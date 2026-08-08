# Device MMIO 映射发布事务

状态：`已实现；DEVICE MMIO PUBLICATION GATE 已关闭`

本文冻结 Experimental Device MMIO 映射的当前内部事务，不新增或修改公共描述符、系统调用、
权限、对象类型或 ABI epoch。本文使用的并发术语见`../learning/glossary.md`。

## 范围

一次 MMIO 映射需要发布四项关联效果：

- claim 内的幂等请求记录；
- 用户页表项；
- 地址空间映射记录；
- MMIO 映射 capability handle。

系统调用只有在四项效果全部提交后才能返回成功。任何正常错误返回都不得留下已提交的上述效果。
请求描述符必须按`../abi/experimental/device-schema.md`的要求，在地址空间预留或页表修改前完成
一次完整复制和验证。

本事务不覆盖普通 RAM 映射、DMA/IOMMU 映射、MMIO unmap，也不建立通用跨子系统事务框架。

## 操作准入

claim 的`active_operations`计数是操作准入票据，不只是诊断状态：

```text
claim ACTIVE
    -> 安装 PREPARING 幂等记录
    -> active_operations 加一
    -> 操作取得准入票据
```

- map 在`claim->operation_lock`内以 acquire 读取 claim 状态并增加操作计数。
- revoke 通过原子 compare-and-exchange 完成`ACTIVE -> REVOKING`，该转换不取得
  `claim->operation_lock`。
- map 在锁内观察到`ACTIVE`并取得票据后，其抽象顺序先于之后成功的 revoke 状态转换。
- revoke 若先完成`ACTIVE -> REVOKING`，之后的 map 在准入检查中不得再观察到`ACTIVE`。
- 已准入操作可以在 claim 进入`REVOKING`后完成当前发布。
- revoke 发现已准入操作时可以返回 cleanup debt 或`-EBUSY`。
- 最后一个操作票据释放后重试待完成的 revoke cleanup。

`ACTIVE -> REVOKING`是准入截止点，不是与所有已准入操作竞争的全局线性化点。并发 revoke 可以在
map 不可逆提交后立即撤销该映射，并在系统调用返回用户态前把对象标记为不可用。capability slot 可以
继续保存不可用对象，直到普通 close 或 capability table teardown。该结果属于正常并发撤销，不能把
已经不可逆提交的 map 改成负返回值。

## 幂等请求记录

事务活动期间，claim 映射表保存一个构造预留：

```text
ABSENT -> PREPARING -> COMMITTED -> ABSENT
```

当前实现可以用无效 handle 表示`PREPARING`，但必须满足：

- 相同 identity 和完全相同的请求在`PREPARING`期间返回`-EINPROGRESS`；
- 相同 identity 和不同参数返回`-EEXIST`；
- 完全相同的已提交请求在映射仍有效时返回既有 handle；
- abort 恰好一次移除`PREPARING`记录；
- 只有`COMMITTED`记录可以作为成功的幂等结果返回。

成功 unmap 或 revoke 恰好一次移除 claim 内的`COMMITTED`记录。对象关闭状态与capability slot生命周期
属于 capability/kobject 层，不增加新的 claim 幂等状态。

## 准备与提交顺序

固定顺序为：

```text
完整复制并验证描述符
    -> 保留resource并验证physical authority
    -> 分配并初始化mapping object
    -> 取得claim操作准入并发布PREPARING幂等记录
    -> 保留address-space active operation并阻止返回用户态
    -> 准备mapping capability slot和dependency
    -> 取得page-table lock
    -> 安装全部PTE
    -> 发布address-space mapping记录
    -> 释放page-table lock并完成必要TLB刷新
    -> capability commit安装slot
    -> 不可失败postcommit callback以release原子发布handle
    -> 释放user-return exclusion和operation ticket
    -> 返回handle
```

mapping object分配、quota、capability slot预留、描述符验证和physical authority验证必须发生在首次
PTE修改前。现有paging primitive可以在安装PTE期间按需分配缺失页表路径；该分配属于可回滚的paging
事务。已经发布到页表的路径页只有在必要TLB ACK后才能回收，尚未发布的私有分配可以立即释放。

`capability_publication_prepare()`仍可能失败，并预留普通lookup不可见的target slot。
`capability_publication_commit()`仍可能拒绝停止accepting的table或失效reservation，因此PTE发布发生在
capability commit前时必须能够精确回滚。

capability derivation lock或table lock持有期间不得获取claim operation lock、page-table lock、physical
registry lock或hardware lock。PTE修改不能放入capability precommit callback。本事务的postcommit callback
不可失败，只执行handle原子发布，不获取未知锁。

## 不可逆提交点

capability commit先把预留slot改为`OCCUPIED`，然后在继续持有capability derivation lock和table lock时调用
不可失败postcommit callback。callback仅把已准备的handle以release原子store写入mapping。该store是map的
不可逆提交点和幂等结果发布点，不是claim准入与revoke之间的排序依据。

相同identity查询必须使用acquire原子load读取mapping handle。claim映射记录发布后，所有并发handle访问都
必须使用原子load/store，不得再依赖`operation_lock`下的普通读写。查询只能观察到以下两种完整状态：

- `CAP_HANDLE_INVALID`，表示`PREPARING`；
- 完整的已提交handle。

不可逆提交后：

- 系统调用不得因为重新读取claim状态而改成错误返回；
- map错误路径不得再补偿调用`capability_close()`；
- 已发布handle是幂等请求的提交结果；
- 并发revoke和close沿普通mapping dependency与cleanup路径处理。

handle可能在提交后立即失效，这与其他创建型系统调用成功后立刻遭遇并发revoke等价。

## 中止与回滚

capability不可逆提交前的任意失败按以下顺序回滚：

```text
若PTE和address-space mapping记录已发布，先移除它们
    -> 对每个曾修改的VA完成remote TLB ACK
    -> 释放page-table reclaim pages
    -> 移除PREPARING claim记录
    -> abort capability publication reservation
    -> 释放address-space和claim operation ticket
    -> 释放对象引用
```

- 部分PTE安装失败时，返回前必须撤销全部已安装页面。
- 完整映射回滚必须检查unmap结果，禁止忽略。
- production页表回滚属于内核不变量操作。意外失败表示内核状态损坏，必须fail-stop，不能释放仍处于
  mapped状态的对象，也不能让进程带着无authority映射返回用户态。
- rollback和revoke不得重复移除同一记录、重复减少mapping count、重复完成dependency或重复释放对象。
- page-table reclaim继续延迟到全部必要TLB ACK完成之后。

## 用户可见性

address-space active operation和user-return exclusion必须覆盖首次PTE修改前到capability不可逆提交或完整
rollback结束。目标进程不能在“存在PTE但没有已提交capability”的窗口返回用户态。

该gate不保证事务对任意内核observer全局原子。内部observer必须遵守`PREPARING`状态和claim操作准入票据。
address-space teardown遵守active operation reservation；claim revoke遵守`active_operations`。

## 必需测试

Host测试至少覆盖：

- capability allocation或prepare失败时不得调用map backend；
- capability prepare成功后map失败，reservation完整abort；
- map成功后capability commit失败，恰好一次unmap，address-space和claim registry均为空；
- target table在prepare与commit之间停止accepting；
- 操作准入后发生revoke，capability不可逆提交成功时syscall仍返回非负结果，随后revoke移除mapping；
- `PREPARING`期间完全相同请求、已提交请求重试和冲突identity复用；
- 不发生double unmap、double mapping-count debit、double dependency completion或double object put。

Production和ring3 Gate必须继续覆盖：

- UC、NX和fixed-no-replace MMIO语义；
- 正常map、访问、unmap和幂等重试；
- revoke后VA不可访问且mapping authority不可用；
- rollback先完成TLB ACK再回收页表页；
- focused Device、q35 acceptance、active aggregate和page baseline全部通过。

## 扩展边界

本工作不关闭capability escrow扩展Gate。增加第二种capability transport、扩大Endpoint attachment类型、增加
异步receive reservation或forwarding前，仍必须把Endpoint attachment迁移到capability-owned opaque escrow。

## 当前验证证据

- Host：`43/43`测试组通过，包含prepare allocation失败、map失败、commit失败回滚、`PREPARING`
  幂等重试、冲突identity和准入后revoke。
- Repository static Gate通过。
- GCC和Clang Debug production build通过。
- Active Device focused：`3/3`，pages `137/137`。
- Device V1 supplementary regression：`5/5`，pages `137/137`。
- Production q35 acceptance smoke通过。
- Active aggregate使用90秒TCG预算完成`864/864`，pages `137/137`。
- 两轮独立设计审查和一轮独立实现审查最终均无correctness blocker。
