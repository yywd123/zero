# 有界用户输出事务

状态：`IMPLEMENTED; DEVICE/ENDPOINT/CALL GATES CLOSED`

本文冻结状态改变型syscall交付有界用户输出时的当前内部契约。它约束
`user_output_transaction`、capability publication callback以及Endpoint/Call适配器，
不新增公共ABI编码。

## 问题与范围

状态改变型syscall不能先把future handle或payload写入用户内存，再执行仍可能失败的
capability、queue或object commit。否则错误返回后用户内存包含未提交结果，caller无法从
返回值判断哪些状态已经生效。

当前机制只处理满足以下条件的输出：

- 完整输出不超过`USER_OUTPUT_TRANSACTION_MAX_SIZE == 4096`。
- 输出覆盖不超过`USER_OUTPUT_TRANSACTION_MAX_PAGES == 2`个4 KiB页面。
- 完整range当前可写，并由受管理的普通RAM backing承载。
- 输出已经完整组装在kernel-owned稳定snapshot中。
- commit路径可以在有界临界区内执行不可失败的direct-map copy。

Device `SCAN_NEXT`、Endpoint fitting receive和Call fitting receive现已共用phased capability commit：
precommit在future handle仍为RESERVED时发布output，随后只执行不可失败state mutation和postcommit。

以下不属于当前机制：

- 任意大小、分散range或streaming输出。
- writable MMIO、device memory、COW、userfault、write notification或非普通RAM backing。
- byte-atomic、多页原子或共享alias不可观察的用户内存事务。
- 跨syscall持久结果、重复读取、caller死亡后的结果恢复。
- 用普通用户buffer替代completion、immutable result object或memory object。

## 生命周期与所有权

当前生命周期为：

```text
EMPTY
    -> PREPARED
        -> PUBLISHED
            -> RELEASED
        -> RELEASED
```

- `prepare`取得address-space active reference和完整可写range stabilization，解析每段
  physical backing，并保存对应direct-map地址。RAM筛选接受 buddy block head 的
  `PG_BUDDY_ALLOCATED`，或 `memory_object` 数据页的 `PG_MEMORY_OBJECT`；后者覆盖高阶
  block 的 tail page，不能用 block-head-only 标志代替。
- transaction独占其reservation；成功prepare后每条退出路径都必须恰好一次release。
- `publish`是一次性逻辑阶段，可以由一个或多个不重叠output span组成。每个source必须来自完整、稳定、
  kernel-owned snapshot；全部span必须位于prepare覆盖的range内。
- `publish`不分配、不阻塞、不执行普通user copy、不返回错误，也不取得未知锁。
- `release`只释放stabilization和active reference，不改变已经提交的capability、queue或
  object状态。
- blocking syscall不得跨sleep保留prepared transaction；每次wake/retry重新prepare。

`user_output_transaction_t`保存显式state、prepared span、published byte map和page fragments；重复或重叠
publish、越界span、错误长度、未finalize release和重复release均视为kernel invariant violation。

## Stabilization语义

`address_space_user_range_stabilize()`提供mapping-mutation exclusion：

- 验证完整canonical user range、overflow和写权限。
- 阻止并发unmap/protect/teardown替换或释放已解析backing。
- 保留address-space active reference直到release。

它不是一般page pin，也不禁止已经在用户态运行的sibling thread或共享同一physical page的
其他address space读取或写入这些bytes。因此：

- kernel保证commit排他窗口结束前完整direct-map copy已经执行。
- kernel不保证sibling thread观察不到copy中的部分bytes。
- caller只有在syscall返回成功，或通过自身同步收到成功结果后，才能把descriptor解释为已提交结果。
- 需要跨线程原子观察、失败后重读或更大输出时，必须使用immutable result/completion object或
  capability-backed memory，而不是扩大本机制承诺。

## Commit与发布顺序

Device、Endpoint和Call的capability-bearing fitting output采用：

```text
snapshot并验证完整输入
    -> reserve FIFO head
    -> reserve不可lookup的future capability slots
    -> prepare全部fallible accounting transfer tickets
    -> 组装完整kernel output snapshot
    -> prepare user output transaction
    -> 准备可回滚的附属状态，例如Call server binding
    -> 取得endpoint/capability commit锁并最终重验全部状态
    -> capability/message commit排他窗口
         执行precommit callback
             可在发布前返回验证错误
             一旦发布output，后续必须不可失败
         内部安装target entries并dequeue
         完成不可失败postcommit callback
    -> 释放capability/endpoint锁
    -> release user output transaction
    -> 返回0
```

Capability层必须在所有table、generation、reservation和consume验证成功后、任何entry/dequeue状态改变前
调用precommit callback。Callback可以在发布前返回错误；一旦调用output publish，必须返回成功，且剩余
capability、queue和附属状态提交不可失败。Future handle可能被sibling从用户内存提前读到，但此时仍是
reserved且lookup不可见；caller不得在
syscall成功前解释output。Kernel不承诺用户bytes与kernel state对所有observer形成单一原子瞬间，只保证：

- 任何正常错误返回都发生在precommit publish前，因此descriptor不变。
- precommit publish后不再存在可恢复错误路径。
- authority和dequeue可见时，完整output已经写入prepared backing。

Endpoint MOVE attachment现使用有界`resource_account_transfer_ticket_t`，不在receive state commit中调用仍可失败的
`resource_account_transfer()`：

```text
prepare ticket before commit exclusion
    validate source charge/category/account lifetime
    reserve target-exclusive hierarchy quota delta
    do not double-charge shared ancestors

abort before output publication
    release target reservations
    leave source accounting unchanged

commit after output publication
    consume reserved target delta
    debit source-exclusive hierarchy
    preserve shared ancestors
    cannot fail
```

Ticket最大层级继续受`RESOURCE_ACCOUNT_MAX_DEPTH`限制，并持有必要account references。COPY attachment仍在slot
reservation阶段完成普通target charge；MOVE使用ticket，不能在publish后调用现有fallible transfer API。

禁止以下顺序：

```text
fallible copy_to_user
    -> fallible capability/message commit
```

也禁止：

```text
commit kernel state
    -> release exclusion
    -> user_output_transaction_publish
```

后一顺序虽然copy本身不可失败，仍允许其他线程在descriptor完整发布前lookup或使用已提交authority。

也禁止在precommit publish后执行仍可能返回错误的capability、queue、binding或policy操作。当前fresh-root
路径由`capability_publication_commit_phased()`表达该边界；Endpoint attachment路径由
`cap_escrow_install_receive()`以receive cookie、precommit和postcommit表达同一边界。

## Endpoint Receive

### Fitting message

- attachment target slots保持不可lookup，直到commit排他窗口完成。
- fixed prefix、inline payload和全部attachment result作为一组有界output spans发布；未知尾部和span间gap
  不回写。
- 任意非零返回都保持caller提供的完整descriptor逐字节不变。
- commit前失败释放target reservations，保留FIFO head和message escrow。
- MOVE accounting ticket prepare失败视为普通precommit失败；abort释放ticket，source/target usage保持原值。
- precommit publish后不再允许返回错误；随后全部attachments安装并dequeue FIFO head。
- returned handle只在receiver capability table中解释。

### `-EMSGSIZE`

`-EMSGSIZE`不安装capability也不dequeue，可以继续使用普通fault-safe output路径。当前ABI允许从
kernel input snapshot回写完整fixed prefix，其中只有`inline_length`、`attachment_count`、`result_flags`
和`required_size`具有新输出语义；其他字段保持snapshot值。并发修改同一descriptor没有同步语义。写回
失败返回`-EFAULT`并保持FIFO不变。该路径不要求普通RAM backing。

blocking receive只有在prepare成功取得FIFO reservation后才准备output transaction，不得在
formal wait期间保留user range stabilization或future slot reservation。

## Call Receive

### Fitting request

- one-shot reply capability保持不可lookup，直到commit排他窗口完成。
- fixed prefix和request payload作为一组有界output spans发布；未知尾部和span间gap不回写。
- 任意非零返回都保持caller提供的完整descriptor逐字节不变。
- output transaction应在server lifetime binding prepare前准备，避免无效output range创建participant。
- server binding状态为`UNBOUND -> PREPARED -> COMMITTING -> COMMITTED`。Prepare在capability锁外通过正常
  lifetime API安装可重试subscription；precommit在最终death/terminal检查后附加一次性participant并取得Call
  private leaf lock，postcommit按既有
  Call leaf -> wait-operation participant leaf顺序结算terminal，不在capability锁内取得rank 27 lifetime lock。
- death callback与precommit activation竞争同一Call leaf lock。`PREPARED`期间death只记录pending；precommit
  若先观察到pending，在任何output发布前返回`-EPEERDEAD`，binding可abort且同一request可由后续server重试。
- precommit若先成功执行`PREPARED -> COMMITTING`，随后发布output；从该转换起death只记录pending，不能发布
  terminal或让receive commit失败。
- postcommit必须先dequeue request，再执行`COMMITTING -> COMMITTED`并结算pending death。只有`COMMITTED`
  状态下的新death可以立即竞争terminal。
- precommit publish后reply capability publication和request dequeue必须不可失败。

### `-EMSGSIZE`

`-EMSGSIZE`可以从kernel input snapshot回写完整fixed prefix，其中只有`inline_length`和`required_size`具有
新输出语义；其他字段保持snapshot值。它不绑定server、不发布reply authority、不dequeue request。并发修改
同一descriptor没有同步语义；写回失败返回`-EFAULT`并保持request不变。

## 错误与失败后状态

| 阶段 | 结果 | 必须保持的状态 |
|---|---|---|
| null、zero size或超过4096 | `-EINVAL` | 无reservation |
| primitive range非法、只读或未映射 | primitive当前range错误 | 无commit，释放partial prepare |
| primitive backing不是受管理普通RAM | `-EPERM` | 无commit，释放stabilization |
| primitive page shape超过实现上限 | `-E2BIG` | 无commit，释放stabilization |
| Device/Endpoint/Call output eligibility失败 | public `-EFAULT` | adapter规范化internal错误，无commit |
| quota、slot或publication prepare失败 | 原始capability错误 | descriptor、queue和source不变 |
| MOVE accounting ticket prepare失败 | transfer/quota错误 | descriptor、queue和两侧usage不变 |
| final commit失败 | 原始transaction错误 | descriptor不变；全部reservation/binding回滚 |
| publish内部状态或长度不一致 | kernel panic | 表示实现违反已冻结不变量 |

Endpoint与Call的reservation abort语义可以不同：Endpoint batch slot在后续复用时推进generation，
Call publication可以保留same-generation tombstone。本机制只要求失败时不存在lookup-visible authority，
不把两种capability reservation内部状态强行统一。

## 锁与执行上下文

- `prepare`可以fault或取得address-space锁，必须发生在capability/endpoint commit锁之外。
- `publish`只执行固定上限direct-map copy，可以在capability precommit callback中运行。
- callback不得分配、sleep、普通user copy、取得address-space锁或等待IPI/timer/其他CPU进度。
- callback source snapshot在进入commit前已经完整构造，callback不得调用subsystem policy或用户
  descriptor parser。
- 4096 bytes是stabilized descriptor span上限，不是默认锁内copy预算。Endpoint当前最多发布88-byte fixed
  prefix、8个24-byte attachment results和256-byte inline，共536 bytes；Call最多发布64-byte fixed prefix和
  256-byte inline，共320 bytes；Device scan为16 bytes。实现必须按实际output spans复制，不回写未知尾部或gap。
- Gate必须记录host/QEMU所用最大span和最大实际copy bytes；扩大任一操作copy预算前重新评估IRQ-off时间和
  global capability derivation lock竞争，不能只修改常量。
- Endpoint路径符合endpoint rank 5 -> capability derivation rank 60 -> capability table rank 70。
- Call lifetime subscription在上述链之前prepare；precommit取得Call private leaf，postcommit允许使用
  `concurrency.md`已确认的Call leaf -> wait-operation participant leaf嵌套，不取得lifetime rank 27或其他ranked
  lock。Death callback取得Call leaf，并在`COMMITTED`立即terminal时允许同样的participant leaf嵌套；它不取得
  lifetime、Endpoint或capability锁。
- Device scan在进入capability commit前取得discovery domain rank 28 commit exclusion，并保留scan operation
  reference；随后按discovery rank 28 -> capability ranks 60/70提交。Postcommit cursor mutation使用already-locked
  helper，不得在capability callback中重新取得discovery lock。
- Accounting ticket prepare发生在commit exclusion前；ticket commit只执行已预留的有界原子usage迁移，不取得
  capability之外的新ranked lock，也不返回错误。

## 拒绝的方案

### Commit后普通`copy_to_user`

拒绝。copy可能fault，产生unknown commit。

### Commit后锁外direct-map publish

拒绝用于capability-bearing output。它避免copy fault，但不保证authority外部可见前descriptor已经完成。

### 继续声明错误返回后的output未指定

拒绝。未指定bytes会掩盖未提交future handle，并阻止caller可靠重试。

### 本次改为immutable result object

暂不采用。当前descriptor有界且已有output transaction机制；引入result object会改变公共object、rights、
syscall和lifetime surface。出现大于4 KiB、重复读取、跨caller恢复、共享alias原子观察或锁内copy预算不可接受
的真实需求时重新评估。

## 验收矩阵

Host必须确定性覆盖：

- primitive单页、跨页、4096-byte、只读、未映射、非RAM backing和partial prepare rollback。
- primitive重复publish、错误size和release路径断言。
- capability commit在所有fallible validation后调用precommit publish，publish后路径无可注入错误。
- Device scan capability commit失败保持descriptor/cursor不变；成功路径在view authority可见前完成output。
- Endpoint output prepare失败、target quota失败和prepare后commit失败均保持descriptor/FIFO不变。
- Endpoint MOVE transfer ticket覆盖source不足、target quota、共享祖先、abort和commit；publish后不得调用
  fallible `resource_account_transfer()`。
- Endpoint成功时全部attachment handles可lookup，FIFO只dequeue一次。
- Call output prepare、server binding prepare和capability final validation各失败点均保持descriptor/request不变。
- Call binding在`PREPARED`期间server death后可在publish前失败并由其他server重试；`COMMITTING`期间death只
  pending，postcommit dequeue后才发布terminal。Commit/abort后participant恰好结算一次。
- Device scan持有discovery commit exclusion完成output precommit、view install与cursor commit，失败时cursor不前进。
- Call成功时reply handle、payload和dequeue共同完成；旧的“错误返回仍保留future handle”断言必须反转。
- capability slot/quota、server participant和address-space stabilization回到baseline。

Focused ring 3必须覆盖：

- Endpoint attachment receive向只读输出失败后使用有效buffer重试同一message。
- Call receive向只读输出失败后重试同一request。
- 至少一个descriptor跨两个普通RAM页面。
- syscall成功返回后立即使用attachment/reply handle。
- 重复失败和成功后的page、quota及queue baseline。

当前证据：GCC host `43/43`、GCC/Clang production Debug build、Endpoint focused QEMU `2/2`、Call focused
QEMU `2/2`、production q35 acceptance smoke、active Release `864/864`且pages `137/137`、repository static
Gate和`git diff --check`均PASS。Call ring3覆盖只读fitting receive失败后重试与跨两页descriptor；Endpoint
ring3覆盖MOVE attachment只读receive失败后重试、future handle成功发布与立即close，host继续确定性覆盖
precommit/abort/MOVE accounting矩阵。

## 未证明边界

- 当前Gate不证明shared alias观察byte-atomic，也不声称user bytes与kernel state具有单一全局原子瞬间。
- host replacement backend不证明真实PTE翻译、RAM筛选或direct-map copy；这些必须由QEMU路径覆盖。
- 当前机制不支持非RAM backing、COW或未来pager协作。
- 当前机制不解决大结果、持久receipt或caller无法确认syscall是否返回的恢复问题。
