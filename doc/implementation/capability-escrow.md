# Capability 托管对象

状态：`已实现；ESCROW OWNERSHIP GATE 已关闭`

本文冻结现有Endpoint attachment从transport-owned batch transaction迁移为capability-owned opaque
escrow object的内部契约。本文中的托管对象、预留固定引用和接收cookie见`../learning/glossary.md`。

本阶段不修改Experimental Endpoint epoch 1描述符、系统调用、权限、对象类型或attachment限制，也不为
Call增加attachment。

## 目标与非目标

迁移前capability lineage node会反向保存Endpoint message内嵌transaction地址，target reservation还会反向保存
caller-owned receive transaction地址。该阶段性布局只能用于有界Endpoint，不能成为第二种transport或更宽
attachment能力的基础，现已删除。

本阶段必须完成：

- Endpoint message只持有`cap_escrow_t *`强引用，不再内嵌capability record布局；
- derivation node的ESCROW location只指向capability-owned allocation；
- target table reservation owner只指向capability-owned escrow，不指向Endpoint或syscall栈；
- MOVE accounting provenance和transfer ticket全部归escrow；
- receive install成功后清除全部reservation metadata，occupied entry不得残留escrow指针；
- account ticket在capability ranked lock内只完成数值结算，account引用在锁外释放；
- 所有状态检查和winner transition均在`capability_derivation_lock`内完成。

本阶段不包含：

- Call request/reply attachment；
- 第二种transport、多跳forwarding或异步receive reservation；
- attachment类型或数量扩展；
- Endpoint ABI epoch推进；
- 全局derivation lock拆分；
- queued attachment被revoke后的自动dequeue策略变更。

## 不透明类型

公共kernel header只公开：

```c
typedef struct cap_escrow cap_escrow_t;

typedef struct cap_escrow_receive_cookie {
	uint64_t value;
} cap_escrow_receive_cookie_t;

typedef struct cap_escrow_item_result {
	uint64_t rights;
	uint32_t flags;
} cap_escrow_item_result_t;

typedef struct cap_escrow_cleanup {
	cap_escrow_t *owner;
	uint64_t generation;
} cap_escrow_cleanup_t;
```

完整escrow、record、node locator、source/target table、accounting和receive reservation布局只存在于
`src/kernel/capability/capability.c`。Endpoint不得通过private header重新取得这些字段。

## 状态机

最小状态机为：

```text
PREPARED
    -> PUBLISHED
        -> RECEIVE_RESERVED
            -> PUBLISHED
            -> RETIRED
        -> RETIRED
    -> RETIRED
```

- prepare成功返回`PREPARED`。
- send publication把全部COPY/MOVE authority与transport message作为同一提交进入`PUBLISHED`。
- receive reservation成功进入`RECEIVE_RESERVED`。
- explicit abort或target table destroy使reservation回到`PUBLISHED`并使旧cookie失效。
- receive install或discard进入`RETIRED`。
- prepare abort直接进入`RETIRED`。
- revoke不直接改变escrow状态，只在derivation lock内清除对应node locator并设置sticky revoked标志。
- 任何record被revoke后receive final validation返回`-EKEYREVOKED`。

所有公共API必须先取得`capability_derivation_lock`，再检查和改变状态。禁止在锁外读取非原子state后决定
abort、discard、reserve或install路径。

现有ABI规定fitting receive任意commit前错误保持FIFO head，因此本阶段保留revoke后receive返回
`-EKEYREVOKED`且message仍在queue head的现有行为。是否增加显式terminal dequeue policy属于后续ABI语义
评审，不得在内部ownership重构中顺带改变。

## 引用所有权

每个`cap_escrow_t *`表示一个强引用：

- `cap_escrow_prepare()`成功返回caller reference；
- Endpoint send成功后把该reference移动给message；
- active receive通过其message reference保持transport owner存活；
- receive reservation成功后额外取得一个reservation pin；
- 任一需要锁外释放的winner把cleanup obligation和一个cleanup pin移动到`cap_escrow_cleanup_t`；
- table entry中的`reserved_owner`和derivation node中的`escrow_owner`本身不各自增加reference；
- capability内部临时引用只能从已有strong owner派生，不能从node裸指针复活对象。

关键不变量：

```text
任一node位于ESCROW
    -> escrow至少有transport/caller strong reference

任一target slot由IPC receive预留
    -> escrow持有reservation pin
```

`cap_escrow_put()`只允许最后一个引用在`RETIRED`且没有pending cleanup的状态释放allocation。非terminal或
cleanup pending last-put是kernel invariant failure，不自动取得未知锁执行隐式discard。正常路径必须显式调用
abort、discard或install完成语义终结，并完成对应cleanup token。

最后一个put不得发生在Endpoint、derivation或capability table ranked lock内。Endpoint现有message detach后锁外
release规则继续保持。

## Node Location

derivation node保持三种location：

```text
NOWHERE
TABLE(table, slot)
ESCROW(escrow, index)
```

在derivation lock内必须双向成立：

```text
node.location == ESCROW
    <=> node.escrow_owner == escrow
    && node.escrow_index < escrow.count
    && escrow.records[index].node == node
```

Revoke只执行：

```text
escrow.records[index].node = NULL
escrow.revoked = true
node.location = NOWHERE
node.escrow_owner = NULL
```

Revoke不得获取Endpoint lock、调用transport callback、释放最后一个escrow reference或直接free escrow。

## 接收预留

target entry的IPC receive owner固定为：

```text
entry->reserved_owner = escrow;
entry->reservation_kind = CAP_RESERVATION_IPC_RECEIVE;
entry->reserved_index = index;
```

escrow内部保存target table、future handles、active cookie、reservation count和MOVE ticket。cookie从零开始，
每次成功reserve生成新的非零值；溢出视为kernel invariant failure。

cookie用于区分：

- 当前active reservation；
- 已被abort或table destroy终结的旧reservation；
- 同一escrow后续重新建立的新reservation。

table destroy在derivation与target table lock下只操作capability-owned escrow：

- claim当前reservation winner；
- 在首次发布`reserved_owner`前，escrow已经取得reservation pin；
- 释放全部对应RESERVED slots；
- 清除entry owner、kind、index和charge metadata；
- 使cookie失效并把escrow恢复为`PUBLISHED`；
- 清空escrow内的target table、future handles、reservation count、active cookie和ticket ownership；
- 把ticket finish、account引用释放和恰好一个reservation pin移动到winner-owned cleanup token；
- 不写Endpoint transaction或caller栈。

Explicit abort、install、discard与table destroy必须在derivation lock内竞争同一个reservation winner。只有winner
可以取得cleanup token；loser返回`-ESTALE`或terminal no-op，不得再次finish ticket或drop pin。

成功install必须把每个entry完整转换为普通occupied entry：

```text
state = CAP_SLOT_OCCUPIED
reserved_owner = NULL
reservation_kind = CAP_RESERVATION_NONE
reserved_index = 0
reservation_charged = false
```

然后才允许retire并释放escrow allocation，禁止occupied entry残留悬空owner。

## MOVE Accounting

escrow内部拥有：

```text
move_count
move_source_account
move_resource_category
move_transfer_ticket
```

- send publish摘除MOVE source slot时不立即debit source usage；usage转为escrow-held provenance。
- escrow持有必要source account reference。
- reserve receive把fallible target reservation准备到escrow-owned ticket。
- abort receive撤销ticket但保留source provenance，允许重新reserve。
- install commit消费ticket并结束source provenance。
- discard先撤销active ticket，再debit source-held MOVE usage，MOVE永不退回sender。

现有`resource_account_transfer_commit()`和`resource_account_transfer_abort()`会同步释放ticket持有的account
reference，最后一个reference可能执行owner callback。为避免在capability rank 60/70锁内执行callback，本阶段新增
拆分接口：

```c
void resource_account_transfer_commit_deferred(
	resource_account_transfer_ticket_t *ticket);
void resource_account_transfer_abort_deferred(
	resource_account_transfer_ticket_t *ticket);
void resource_account_transfer_finish(
	resource_account_transfer_ticket_t *ticket);
```

- `commit_deferred()`和`abort_deferred()`完成不可失败的数值结算，保留source/target references。
- `finish()`只在所有ranked lock释放后drop references并清空ticket。
- 现有普通commit/abort继续由`deferred + finish`组成，保持其他caller行为。
- table destroy、receive install和discard必须使用deferred settlement并在锁外finish。

ticket状态从单一`prepared`布尔值改为：

```text
EMPTY
    -> PREPARED
        -> COMMIT_PENDING_FINISH
        -> ABORT_PENDING_FINISH
            -> EMPTY
```

- prepare只接受`EMPTY`；
- deferred settlement只接受`PREPARED`；
- finish只接受两种`PENDING_FINISH`；
- settled ticket在finish前不得复用、再次commit或再次abort；
- 现有同步wrapper固定执行`deferred -> finish`。

## 锁外Cleanup Token

所有可能从Endpoint rank 5或capability rank 60/70调用的escrow API都接受caller-owned、初始为空的
`cap_escrow_cleanup_t`。锁内winner执行：

```text
claim state/reservation winner
    -> 完成逻辑mutation和account数值settlement
    -> 把ticket、authority、node list和pin种类写入escrow内唯一pending cleanup payload
    -> 把payload语义ownership和cleanup pin发布到token
```

每个escrow内部最多存在一个pending cleanup payload。Payload保存ticket、source provenance、authority refs、node
cleanup list和需要释放的reservation/cleanup pin；`token.owner + token.generation`唯一定位该payload。Token不是payload
storage，只是其唯一锁外交接凭证。

调用者释放全部外层ranked lock后执行：

```c
void cap_escrow_cleanup_finish(cap_escrow_cleanup_t *cleanup);
```

finish先在derivation lock内按generation claim并清空pending状态，把payload内容移动到局部变量；释放derivation lock后
执行ticket reference release、source provenance release、authority release、node cleanup和reservation/cleanup pin
put，并清空token。空token的finish是安全no-op。每个非空token只能finish一次；复制token、覆盖非空token或遗漏finish
均是kernel invariant failure。

Pending payload存在时：

- 禁止publish或reserve等建立新ownership的操作；
- validate和使用旧cookie的abort/install仍可进入，只返回`-ESTALE`且不创建新payload；
- discard若需要把`PUBLISHED`终结为`RETIRED`，必须在derivation lock内完成terminal mutation；
- 若原payload尚未被finish claim，discard把authority、node和source cleanup追加到该payload并返回空token；
- 若原payload已经被finish claim并移出escrow，discard创建新的payload和token；
- token generation不因payload追加而改变，原token继续拥有合并后的全部cleanup obligation。

该合并规则允许target table destroy与Endpoint queue detach并发：table destroy可以先恢复`PUBLISHED`并取得token，
queue discard随后把escrow终结为`RETIRED`，而不等待、不丢失cleanup，也不产生double finish。

## API

### Prepare与ownership移动

```c
int cap_escrow_prepare(capability_table_t *source_table,
	const capability_batch_item_t *items, uint32_t count,
	cap_escrow_t **out_escrow);
void cap_escrow_abort(cap_escrow_t *escrow,
	cap_escrow_cleanup_t *cleanup);
void cap_escrow_put(cap_escrow_t *escrow);
```

- prepare失败时`*out_escrow == NULL`且source不变。
- prepare保留authority refs并锁外预分配COPY nodes，不修改source entry location。
- abort只终结`PREPARED`并释放authority/node资源。
- abort、discard和install只改变escrow语义状态，不消费caller持有的transport reference；caller在finish cleanup后
  显式put。

### Metadata accessors

```c
uint32_t cap_escrow_count(const cap_escrow_t *escrow);
int cap_escrow_item_result(const cap_escrow_t *escrow, uint32_t index,
	cap_escrow_item_result_t *out_result);
int cap_escrow_memory_slice_length(const cap_escrow_t *escrow,
	uint32_t index, uint64_t *out_length);
int cap_escrow_item_authority_acquire(const cap_escrow_t *escrow,
	uint32_t index, capability_authority_ref_t *out_ref);
```

Endpoint使用accessor计算slice bytes、构造rights/flags receive result和冻结blocking send authority；object type仍按
当前固定`MEMORY_SLICE`策略生成。Authority accessor返回独立strong reference和原incarnation，caller继续使用
`capability_authority_ref_release()`释放。Accessor不得暴露node、source table、account或record pointer。

### Send publication

```c
int cap_escrow_publish(cap_escrow_t *escrow,
	capability_batch_publish_t publish, void *context,
	cap_escrow_cleanup_t *cleanup);
```

- 调用者已持有Endpoint rank 5 lock。
- API取得derivation rank 60和source table rank 70 lock。
- 完成全部source revalidation后原子建立COPY child、摘除MOVE、把nodes切到ESCROW并进入`PUBLISHED`。
- transport callback为不可失败、已预留、有界mutation；不得分配、sleep、user copy、drop最后reference或取得未知锁。
- 失败保持`PREPARED`且callback不执行。

### Receive reservation与install

```c
int cap_escrow_reserve_receive(cap_escrow_t *escrow,
	capability_table_t *target_table,
	cap_escrow_receive_cookie_t *out_cookie,
	cap_handle_t out_handles[CAP_BATCH_MAX_ATTACHMENTS]);

int cap_escrow_validate_receive(cap_escrow_t *escrow,
	cap_escrow_receive_cookie_t cookie);

int cap_escrow_abort_receive(cap_escrow_t *escrow,
	cap_escrow_receive_cookie_t cookie,
	cap_escrow_cleanup_t *cleanup);

int cap_escrow_install_receive(cap_escrow_t *escrow,
	cap_escrow_receive_cookie_t cookie,
	capability_precommit_t precommit, void *precommit_context,
	capability_batch_publish_t postcommit, void *postcommit_context,
	cap_escrow_cleanup_t *cleanup);

void cap_escrow_discard(cap_escrow_t *escrow,
	cap_escrow_cleanup_t *cleanup);
```

- reserve成功取得reservation pin并发布全部不可lookup target slots。
- reserve失败不留slot、ticket或pin。
- reserve必须在没有外层ranked lock时调用；失败产生的临时ticket可以在函数返回前安全finish。
- validate只检查当前state、cookie、target table和全部slot reservation仍匹配，不产生新ownership。
- validate的state、cookie、table或slot失配统一返回`-ESTALE`；node revoke只由install final validation返回
  `-EKEYREVOKED`。
- abort仅能终结匹配cookie的当前reservation；旧cookie返回`-ESTALE`。
- final validation或precommit失败保持当前reservation，caller可以retry或abort。
- precommit发布后，account commit、entry install、metadata清理、escrow retire和postcommit均不可失败。
- discard可以终结`PUBLISHED`或`RECEIVE_RESERVED`，关闭剩余authority且MOVE不退回sender。
- discard对`RETIRED`是安全terminal no-op，但仍要求传入空cleanup token。

## Endpoint迁移

`endpoint_message`改为：

```c
cap_escrow_t *escrow;
```

Call message保持`escrow == NULL`。

send API使用`cap_escrow_t **`表达pointer ownership移动，不需要额外`take` API：

- publish成功前`*caller_escrow`始终是唯一owner，message的`escrow`保持NULL；
- 不可失败transport publish callback同时执行message入队、`message->escrow = *caller_escrow`和
  `*caller_escrow = NULL`；
- queue admission或capability publish失败时没有发生ownership transfer，不存在失败回迁；
- success后caller pointer为NULL，message拥有reference，且不能还回。

Endpoint receive transaction保留现有endpoint pointer、message pointer、active状态和引用规则，只用cookie替换内嵌
`capability_batch_receive_t`。Reserve返回后重新取得Endpoint lock时必须调用`cap_escrow_validate_receive()`，防止
table destroy已经使future handles失效。

Terminal cleanup绑定到message离开queue ownership，而不是等待物理message destruction：Endpoint lock内只detach并
收集message，锁外对每个datagram escrow执行一次discard、finish cleanup，再释放queue message reference。Active receive
后续用旧cookie abort得到`-ESTALE`，只清理自己的endpoint/message reference。成功install后的统一析构可调用terminal
no-op discard，再put transport reference。

`endpoint_capability.c`的blocked send不再读取record字段，改用authority accessor。Receive descriptor、result layout、
errno与有界output transaction保持不变。

## 锁序与callback

冻结顺序：

```text
Endpoint rank 5
    -> capability derivation rank 60
        -> capability table rank 70
            -> resource account transaction locks
```

禁止：

- derivation/table/account lock反向获取Endpoint lock；
- ranked lock内执行account owner callback、最后一个escrow put或transport callback反向锁；
- revoke/table destroy回调Endpoint；
- public API依赖caller额外持有Endpoint lock才能避免double terminal winner。

cleanup继续采用锁内逻辑mutation和收集、锁外authority/account/node/reference release。

## 测试Gate

Capability host测试必须覆盖：

- prepare allocation逐点失败与PREPARED abort；
- COPY/MOVE/mixed publish全有或全无；
- source revoke与publish竞争；
- revoke后record sticky terminal和receive `-EKEYREVOKED`；
- target quota/slot不足；
- duplicate reserve；
- abort后重新reserve，新旧cookie隔离；
- target stop accepting与table destroy；
- install后occupied entry所有reservation metadata清零；
- receive commit/abort/discard/table destroy winner互锁；
- target table destroy cleanup与Endpoint queue detach/discard竞争；
- MOVE transfer commit/abort/discard及shared ancestor accounting；
- account owner callback不在capability ranked lock内执行；
- account、authority和kobject最后引用也不在Endpoint rank 5 lock内释放；
- explicit terminal后最后put，allocation与node计数回到基线。

并发证据采用真实pthread调用公开API，但只在host test backend的最外层capability lock入口排序每个actor的第一次
linearization attempt。排序器必须满足：

- 全部actor到达lock边界后才放行首个actor；
- 每个actor只排序第一次最外层lock，后续cleanup重入不再受控；
- 不使用sleep、yield、固定自旋轮数或重复执行等待偶然winner；
- 每个顺序使用全新table、escrow和object fixture；accounting顺序使用独立account fixture；
- cleanup token始终由取得它的线程finish，caller reference保留到全部worker join；
- test-only调度状态不得进入production API、escrow布局或Endpoint实现。

Terminal矩阵至少固定覆盖install、abort receive、discard和target table destroy各自首先linearize；revoke/install
另用双actor矩阵证明revoke-first保留可abort reservation并返回`-EKEYREVOKED`，install-first则由后续ancestor revoke
清除已安装descendant。Target destroy取得cleanup token后与discard的pending payload合并使用独立condition-variable
interleave，证明真实第二线程返回空token且唯一原token承担合并后的cleanup obligation。

Endpoint测试必须保留：

- mixed COPY/MOVE send/receive；
- queue full和oversized send把PREPARED escrow还给caller；
- receive fault/target quota失败保持FIFO head；
- shutdown discard MOVE；
- active receive与message destruction生命周期；
- Call路径完全不使用escrow且全部回归通过。

代码review必须检查：

```text
Endpoint source不引用escrow private record字段
endpoint_message不内嵌capability transaction
capability node不指向Endpoint/message/caller storage
IPC receive reserved_owner不指向caller transaction
旧capability_batch_transaction_t/record/receive类型引用为0
include/zero/experimental/endpoint.h的任何可观察变化按experimental ABI lifecycle同步迁移全部consumer
```

完整验证组合保持Host、GCC/Clang build、Endpoint focused、Call focused、active aggregate、q35 acceptance和page
baseline全部通过；repository checks只证明各自仍声明的窄事实，不覆盖上述source-shape review结论。

## 停止条件

出现以下任一需求时停止扩包并重新review：

- 需要修改Endpoint公共descriptor或epoch；
- 需要开放Call attachments或第二种transport；
- 需要扩大attachment type/count；
- revoke路径必须回调Endpoint或取得rank 5 lock；
- account reference无法移出ranked lock释放；
- 为保留旧内部API需要形成长期双实现或兼容wrapper。

## 当前验证证据

- 当前source review直接观测到旧`capability_batch_transaction_t`、record、receive和全部旧batch API全仓引用为0，
  隐藏旧实现已删除；Endpoint只持有opaque escrow，node与receive reservation owner均指向capability-owned escrow，
  不指向Endpoint、message或caller storage。
- Host：GCC与Clang均`43/43`测试组通过；真实pthread矩阵确定性覆盖install/abort/discard/table destroy四种
  terminal-first顺序和revoke/install双向顺序，condition-variable interleave覆盖table destroy/discard pending
  cleanup合并；GCC Host二进制连续30轮通过。
- Shared-ancestor MOVE discard证明root/source/target usage与reservation均在owner callback前回零，account callback、
  object最后release和cleanup interleave均发生在capability ranked lock外；allocation计数回到基线。
- GCC和Clang Debug production build通过。
- Endpoint focused：`2/2`，pages `137/137`。
- Call focused：`2/2`，pages `137/137`，证明Call路径未引入escrow。
- Production q35 acceptance smoke通过。
- Active aggregate使用90秒TCG预算完成`864/864`，pages `137/137`。
- Host、focused与QEMU行为测试不等价证明上述全部源码shape，仍须在代码review中直接检查这些边界。
- 三轮设计审查和两轮实现审查最终无correctness blocker。
