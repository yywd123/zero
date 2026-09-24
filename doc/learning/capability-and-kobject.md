# Capability 与 Kernel Object

本文解释当前 capability table、derivation tree、authority reference、dependency 和
kobject strong reference 如何协作，以及 duplicate、derive、move、consume、close、
revoke、batch escrow 和 publication 的区别。

## 解决什么问题

用户态不能把 PID、物理地址或内核指针当作权限。每个 process 因此拥有独立的
capability table，用户只持有一个 64-bit handle。内核在每次操作时重新从 table entry
读取 object type、rights 和 flags。

主要代码：

- `include/kernel/capability.h`：handle、entry 状态和公共操作契约。
- `src/kernel/capability/capability.c`：slot 分配、lookup、duplicate 和 move。
- `include/kernel/kobject.h`、`src/kernel/object/kobject.c`：公共 strong reference 生命周期。
- `src/kernel/memory/memory_capability.c`：memory object 如何通过 capability 使用。

## Handle 与 Entry

Handle 使用固定的 32+32 布局：

```text
high 32 bits: generation
low  32 bits: slot
```

handle 本身不包含可信的 type 或 rights。lookup 会执行：

```text
解码 slot + generation
    -> 找到当前 process 的 entry
    -> 检查 generation 和 slot state
    -> 检查 object type
    -> 检查 required rights
    -> 普通操作检查 object lifecycle == LIVE
    -> 取得 operation strong reference
```

process/thread inspect 使用独立 inspect lookup：它执行相同的 handle、type 和
rights 检查，但允许 lifecycle 已是 DEAD/CLOSING 的记录，并在读取期间
取得 strong reference。因此普通 terminate/map 等操作仍会拒绝死亡对象，
supervisor 则可以通过 inspect 观察最终 process/thread state。

Slot状态机还包含batch receive和publication使用的预提交状态：

```text
FREE/TOMBSTONE -> RESERVED -> OCCUPIED
FREE/TOMBSTONE -------------> OCCUPIED
RESERVED -> FREE/RETIRED        普通reserve abort
RESERVED -> TOMBSTONE/RETIRED   已暴露future handle的publication abort
OCCUPIED -> FREE/RETIRED        close/move/revoke
```

`RESERVED`已经占用slot并可能消耗quota，但普通lookup不能把它当作已发布capability。opaque
`cap_escrow_t`通过非零receive cookie拥有当前reservation；process teardown必须显式竞争reservation winner，
不能静默丢失quota或ownership。每个IPC reserved entry只记录escrow owner、attachment index和COPY charge；
table destroy在derivation lock与table lock共同保护下使cookie失效、释放reservation并把cleanup obligation交给
锁外finish。它不回写Endpoint receive transaction。MOVE reservation继续由escrow保存source provenance。

Slot 关闭后可以复用，但每次复用必须增加 generation。旧 handle 因 generation mismatch
返回 stale error，不会命中新安装的 object。由于 syscall 使用“非负成功值、负 errno”约定，
有效 generation 上限是 `INT32_MAX`；达到上限的 slot 进入 `RETIRED`，不再复用，保证
handle 的 bit 63 始终为 0。

`TOMBSTONE`用于已经向外暴露、但其publication最终失败的future handle。它在同一generation
下保留明确的terminal error，避免调用者只看到一个含义不明的空slot；下一次reserve仍会递增
generation并清除旧错误。这里的slot tombstone是capability事务状态，不是syscall编号政策。

当前 handle ABI 允许 32-bit slot，但 table 实现只开放 `CAP_TABLE_MAX_SLOTS` 个 slot。
这是当前内部容量限制，不改变 handle 格式。当前table的occupied计数覆盖RESERVED和OCCUPIED；达到generation
上限的 slot 会永久进入 `RETIRED`，但尚未单独统计 retired 数量或提供接近耗尽告警。

同generation的entry被detach后，FREE slot会暂时保留最近的终止原因：

| 操作 | 旧handle的终止错误 |
|---|---|
| close/destroy | `-EBADF` |
| move | `-ESTALE` |
| revoke | `-EKEYREVOKED` |

下一次reserve会递增generation并清除此记录。需要清理旧handle的调用者通常可把三者视为terminal，但向用户
报告authority终止原因的路径应保留具体错误。

当前 thread control rights 是 START、SUSPEND/RESUME、TERMINATE 和 INSPECT。process rights 命名空间的
bit 18 当前不属于可授予的process right；历史低位syscall没有active定义，按unknown syscall返回`-ENOSYS`。
rights是object-local，
resource-domain epoch 1 可独立复用 bit 18 为 `CREATE_WAITSET`。长期兼容义务必须经过
`../abi/lifecycle.md` 定义的显式 promotion。

## Strong Reference

`kobject_t.strong_refs` 保证 object 内存仍然存在，但不保证具体操作仍被允许。
对象 lifecycle 和 object 自身状态仍需独立检查。

`kobject_try_get_live()` 的职责是把“operation 是否在 CLOSING 发布前开始”线性化，而不是冻结
concrete object 的全部业务状态。它成功后，process/thread/memory 等操作仍必须在各自同步域中
检查具体 state；这是分层状态机，不是遗漏的第二次通用 lifecycle 检查。

常见引用关系：

```text
object create
    -> 初始 reference

capability_install
    -> derivation node reference；entry 记录 node 的当前位置

capability_lookup
    -> operation reference

capability_close
    -> detach 当前 entry；node 无 entry 且无 children 时才剪枝并释放 reference

operation 完成
    -> kobject_put(operation reference)
```

一次性token类authority使用`capability_consume()`而不是`lookup`后再`close`。consume在derivation lock
和table lock下同时验证generation、type、rights及可选authority incarnation，原子摘除entry，并把
operation reference与detached derivation ownership交给调用者。并发close/consume只有一个winner；
事务完成后调用`capability_detach_release()`释放两类ownership。这样发布外部状态的操作不会在commit后
再因close失败形成unknown-commit。

每个 derivation node 持有一份 object strong reference。entry 本身不单独持有引用，因此关闭
仍有 descendants 的 parent entry 不会立即减少引用；lineage node 会保留到最后一个 child
关闭或 subtree 被 revoke。lookup 成功返回的 operation reference 必须由调用者
`kobject_put()`，否则 object 会永久保留。non-hosted 内核的最后一次 put 先进入公共 retire
queue，再由 `kobject_reap()` 调用 object 的 `release` 回调。

## 四层模型

当前系统应从四个不同层次理解：

```text
用户可见层：handle = slot + generation
                    |
进程命名空间层：capability_table -> capability_entry
                    |
全局授权关系层：capability_node derivation tree
                    |
对象生命周期层：kobject strong reference -> concrete object
```

各层身份不能互相替代：

```text
handle identity     process-local slot + generation
entry identity      table slot当前安装的incarnation
node identity       derivation tree中的一个授权节点
authority identity  object + authority_incarnation
object identity     kobject及其concrete object
```

用户handle只负责定位table entry。entry保存当前位置的rights、flags和指向node的指针；node
保存parent/children、当前位置、dependency和object strong reference。正常安装时双方满足：

```text
table[slot].derivation == node
node.table == table
node.slot == slot
node.location == CAP_NODE_TABLE
```

但这不是永久关系。move会把同一node换到另一张table，batch send会把node暂存到escrow，
consume和close会让node暂时或永久离开table。因此，entry是node的当前位置，node才是稳定的
授权血缘单位。

Capability table本身是固定root加按需leaf的slot索引结构；derivation tree则是跨process、跨
table的全局授权树。前者负责handle lookup、generation、quota和reservation，后者负责派生、
移动、subtree revoke、authority incarnation和dependency。不要把table的root/leaf层级误认为
授权树。

## 从 Duplicate 开始看授权树

Duplicate 在同一 table 创建新 entry：

- source 保持有效。
- 新建一个以source node为parent的child node。
- child和source引用同一个object，但node identity不同。
- rights 和 flags 只能减少，不能扩大 authority。

调用链如下：

```text
capability_duplicate(table, source, rights, flags)
    -> capability_copy(source_table=table, target_table=table,
         require_delegatable=false)
        -> 第一次验证source
        -> 为target准备slot/leaf
        -> 锁外分配child node
        -> 取得derivation lock和table lock
        -> 第二次验证source
        -> capability_node_initialize(child, object, source_node)
            -> child.parent = source_node
            -> child.depth = parent.depth + 1
            -> child.authority_root = parent.authority_root
            -> child.authority_incarnation = parent.authority_incarnation
            -> parent.children += child
            -> object strong reference +1
        -> reserve target OCCUPIED slot
        -> capability_node_attach(child, table, slot, entry, rights, flags)
        -> 返回新的slot + generation handle
```

树和table的变化例如：

```text
Process A table                  Derivation tree for Object X

slot 5 -> Node R                Node R [A:slot 5]
                                    |
duplicate()                         +-- Node C [A:slot 9]
slot 9 -> Node C
```

Duplicate不是“给同一个node增加第二个handle”。它创建新node，因此之后可以只revoke child，
也可以revoke source并递归收回整个child subtree。

Duplicate要求source具有`CAP_RIGHT_DUPLICATE`。requested rights必须非零且为source rights的
子集，requested flags也必须为source flags的子集。权限沿派生树只能单调衰减：

```text
Root:       RWX + DUPLICATE + TRANSFER + REVOKE
  |
  +-- Child: RX + DUPLICATE + REVOKE
        |
        +-- Grandchild: R
```

## Derive：跨 Table 创建 Child

`capability_derive()`与duplicate共用`capability_copy()`。两者产生完全相同的parent-child
关系，区别是derive把child安装到另一张table，并额外要求source具有
`CAP_ENTRY_DELEGATABLE`：

```text
Process A table                    Process B table
slot 5 -> Node R                   slot 8 -> Node C
             \                       /
              +-- parent/child -----+

Derivation tree:
Node R [A:slot 5]
└── Node C [B:slot 8]
```

因此当前实现可以概括为：

```text
duplicate = 同table派生child
derive    = 跨table派生child
```

两者都创建新node、增加一份node-owned object strong reference并保留source。

## Move：搬 Node，不长新树枝

Move 在两个 table 之间转移 entry：

```text
验证 source
    -> 在 target 预留 slot
    -> 成功：安装 target 并清除 source
    -> 失败：回滚 target，source 保持不变
```

两个 table 按地址顺序加锁，因此并发的 A→B 和 B→A move 不会形成 ABBA 死锁。

Move不创建child，也不复制object reference，而是改变原node的位置：

```text
移动前：                         移动后：

Parent                           Parent
└── Node X [A:slot 5]            └── Node X [B:slot 8]
    └── descendants                  └── descendants
```

保持不变的是node identity、parent/children、authority root、authority incarnation、object
reference和subtree membership。变化的是table、slot、handle、rights/flags以及必要时的
resource-account归属。成功后旧source handle以`-ESTALE`终止；失败则回滚target reservation，
source保持原样有效。

## Node 位置状态机

Derivation node的位置有三种：

```text
CAP_NODE_NOWHERE
CAP_NODE_TABLE
CAP_NODE_ESCROW
```

统一状态图：

```text
创建node
    |
    v
NOWHERE
    |
    | install / duplicate / derive / publication commit
    v
TABLE
    |
    | ordinary move ----------------------> another TABLE
    | batch COPY/MOVE send ---------------> ESCROW -> receiver TABLE
    | close / consume / revoke / destroy -> NOWHERE
    v
NOWHERE
    |
    | 无children、dependency和detach owner
    v
prune -> kobject_put() -> free(node)
```

`TABLE`时`table + slot`有效；`ESCROW`时`escrow_owner + escrow_index`有效；`NOWHERE`时没有
用户可lookup的entry，但node仍可能因descendant、dependency或consume ownership而存活。

## Close、Consume 与 Revoke

Close只摘除当前entry，不撤销descendants。以下树中关闭`A`后，`A1`仍然有效：

```text
关闭前：                  关闭后：

R                         R
├── A [TABLE]             ├── A [NOWHERE]
│   └── A1 [TABLE]        │   └── A1 [TABLE]
└── B [TABLE]             └── B [TABLE]
```

`A`因为仍是`A1`的ancestor而不能释放。等`A1`也关闭后，prune会从leaf向ancestor连续清理
所有满足以下条件的node：

```text
location == NOWHERE
&& !detach_owned
&& children为空
&& dependencies为空
```

`capability_consume()`用于一次性token类authority。它在derivation lock和table lock下原子
完成lookup与entry摘除，并把两类ownership交给调用者：

```text
TABLE entry -> Node X
    |
    | capability_consume()
    v
Node X [NOWHERE, detach_owned=true]
    |
    | 调用者执行长事务
    v
capability_detach_release()
    -> detach_owned=false
    -> conditional prune
    -> release operation strong reference
```

这避免`lookup -> 发布外部状态 -> close`在最后一步输给并发close而形成unknown commit。

Revoke则隔离并删除目标node的整个subtree：

```text
revoke A之前：             revoke A之后：

R                          R
├── A                      └── B
│   ├── A1                     └── B1
│   └── A2
└── B
    └── B1
```

目标、children和更深descendants以`-EKEYREVOKED`终止；ancestor、sibling及其subtree不受
影响。全局derivation lock先标记并从parent隔离subtree root，再遍历清除TABLE entry或
ESCROW ownership；object put、node free和dependency callback都在高阶锁外完成。
树深由`CAP_DERIVATION_MAX_DEPTH`限制，每棵authority tree的node数由
`CAP_AUTHORITY_MAX_NODES`限制，table slot和quota也为同步遍历提供硬上限。

因此三个操作的边界是：

```text
close(node)   放弃当前可见位置，descendants继续有效
consume(node) 原子取得一次性操作权并摘除当前位置
revoke(node)  主动收回整个授权subtree
```

## Authority Root 与 Incarnation

每次独立`capability_install()`或publication install都会创建新的authority root和不可复用的
`authority_incarnation`。Duplicate/derive创建的descendants继承root incarnation；move不会
改变它。

同一个object可以存在多棵互不相关的授权树：

```text
Object X

incarnation 100              incarnation 101
Root A                       Root B
└── Child A1                 └── Child B1
```

Revoke `Root A`不会影响`Root B`。因此长事务不能只比较object pointer。稳定authority
reference保存：

```text
capability_authority_ref = object strong reference + authority_incarnation
```

它保持object存活并标识授权树incarnation，但不固定table slot或node当前位置。它用于batch
prepare/commit二次验证、dependency attach、publication consume和其他跨线性化点检查。

一次普通move后，旧handle改变，但同一authority reference仍描述被移动的node所属授权树；
同一object被重新独立install后，新的incarnation则不会错误匹配旧authority reference。

## Dependency：挂在 Node 上的异步边

Node除了parent/children树边，还可以挂载dependency：

```text
Node X
├── children
└── dependencies
    ├── asynchronous wait/state
    └── publication-installed dependent object
```

Dependency不是child capability，而是“某项异步状态依赖这个authority node”的关系。当前有
两种模式：

| 模式 | close/destroy/consume | move | revoke |
|---|---:|---:|---:|
| `ALL_DETACHES` | terminal | `-ESTALE` | `-EKEYREVOKED` |
| `REVOKE_ONLY` | 忽略 | 忽略并继续跟随node | `-EKEYREVOKED` |

`ALL_DETACHES`的具体非revoke错误由触发操作决定，例如普通close为`-EBADF`，publication
consume或abort可传播事务错误。`REVOKE_ONLY`跟随node identity，因此普通move只改变node位置，
不会终止dependency。

终止时，dependency先在derivation lock下从node摘除并写入terminal error，再加入completed
list；释放capability锁后才调用wake callback。`readers`计数使同步detach可以等待in-flight
callback离开，`try_detach`则在callback正在执行时返回false而不阻塞。

## Batch Attachment 与 Escrow

Endpoint attachment当前只接受`MEMORY_SLICE` source，并支持`CAP_BATCH_COPY`和
`CAP_BATCH_MOVE`：

```text
source table
    -> batch_prepare
        -> 验证source和attenuation
        -> snapshot authority reference
        -> COPY预分配child node
    -> commit_send
        -> COPY创建source child
        -> MOVE摘除原source node
        -> 所有待传node进入ESCROW
        -> 与message publish原子提交
    -> receive_prepare
        -> target slots进入RESERVED，future handles不可lookup
    -> receive_commit
        -> ESCROW nodes原子安装到target TABLE
        -> 与receive publish原子提交
```

COPY的树变化：

```text
Source S -> Source S
            └── Child C [ESCROW]
                    -> Child C [receiver TABLE]
```

MOVE不改变树关系：

```text
Node M [sender TABLE] -> Node M [ESCROW] -> Node M [receiver TABLE]
```

如果message被丢弃，`cap_escrow_discard()`竞争并释放active target reservation，把剩余escrow nodes变为
NOWHERE并按close-like descendant语义prune；`cap_escrow_cleanup_finish()`在全部ranked lock外释放ticket、
account、authority、node和pin。MOVE的resource-account charge在escrow期间仍由source account承接，
receive install时才转入target；COPY reservation则在target单独charge。

## Publication：原子发布新 Root

Publication用于把多个新capability、可选consume、future handle、dependency attachment和外部
状态发布放进同一个事务边界。它安装的是新的authority roots，不是某个source的children：

```text
BUILDING
    -> add install / dependent install / consume / future / adopted reservation
PREPARED
    -> target slots为RESERVED
    -> handles已经确定但普通lookup不可见
    -> prepared roots已持有object references
ADMITTED（可选）
    -> consume entry已原子摘除，node暂为NOWHERE
COMMITTING
    -> install roots取得新authority incarnation
    -> RESERVED entries变为OCCUPIED
    -> dependencies在publish前原子挂到新node
    -> optional consumed node终止并prune
    -> publish callback
COMMITTED
```

Future reservation set允许一期事务先发布稳定handle，后续事务再按tag adopt并填入对象。若事务
或reservation set失败，已经暴露的handle进入`TOMBSTONE`并保留terminal error，不能静默回到
普通FREE状态。Table destroy也会在derivation lock保护下查找并abort仍持有reservation的active
publication，防止泄漏quota、root reference或transaction ownership。

## 操作总表

| 操作 | Derivation tree | Node位置 | Source结果 |
|---|---|---|---|
| `install` | 创建新root | `NOWHERE -> TABLE` | 不适用 |
| `duplicate` | 创建child | 新child进入同table | 保留 |
| `derive` | 创建child | 新child进入另一table | 保留 |
| `move` | 不创建node | 原node换table/slot | 旧handle失效 |
| batch `COPY` | 创建child | `ESCROW -> target TABLE` | 保留 |
| batch `MOVE` | 不创建node | `source TABLE -> ESCROW -> target TABLE` | 旧handle失效 |
| `lookup` | 不改变 | 不改变 | 保留并返回operation reference |
| `consume` | 不改变父子关系 | `TABLE -> NOWHERE`并交给detach owner | entry失效 |
| `close` | descendants保留，空node可prune | `TABLE -> NOWHERE` | entry失效 |
| `revoke` | 删除目标subtree | subtree全部终止 | 目标和descendants失效 |
| publication install | 创建新root | `RESERVED -> TABLE` | 不适用 |

统一逻辑链图：

```text
capability_install / publication install
    -> authority root Node R
        -> duplicate: 同table child
        -> derive: 跨table child
        -> move: 同一node换位置
        -> batch: node经ESCROW跨越IPC边界
        -> lookup: 取得临时operation strong reference
        -> consume: 原子摘entry并转交detach ownership
        -> close: 只摘当前entry，保留descendants
        -> revoke: 终止整个subtree
        -> dependency: 将异步终止语义挂到node
        -> kobject strong reference: 保证对象内存生命周期
```

可以把整个系统压缩为：handle定位entry，entry描述当前位置和局部权限，node描述授权血缘，
authority incarnation标识整棵授权树，dependency把异步生命周期挂到node，kobject strong
reference保证对象内存存活；duplicate/derive增加树枝，move搬node，close放弃位置，revoke砍
subtree。

## 当前限制

- memory、process 和 thread 已接入 capability-backed construction 与操作；
  terminate、inspect、derive、move 等入口已接入 syscall dispatcher。
- table 当前是容量受限的固定 root + 按需 leaf，而不是完整 32-bit 稀疏 radix namespace。
- revoke cleanup 当前仍同步完成，全局 derivation lock 覆盖 subtree 关系遍历和 entry
  摘除，但不覆盖 object/node 的实际释放；object-specific revoke callback 和 deferred
  batch 尚未接入。
- process teardown 调用 table destroy 前，依赖上层先停止新的 capability operation。

继续阅读：

- `doc/roadmap/capability.md`：长期 capability 设计。
- `doc/learning/process-and-thread.md`：process 生命周期和 teardown。
- `doc/learning/virtual-memory.md`：memory object 与 mapping。
