# Resource Account 与动态配额

状态：`PROPOSED`

本文提出把 `resource_account` 的 per-category quota 从“创建后不可变”改为“受权可调整”，
并明确 `memory_object` 的 committed pages 在 commit 时 charge、在对象释放时 debit。
它只定义 resource account/domain 的配额生命周期和 authority；谁在什么时机申请更多内存
属于 userspace 策略（system_manager、broker 或启动 manifest），不进入内核。

本文为候选，尚未经独立复审；未实现的条目不得当作现状引用。

相关：

- `doc/roadmap/memory.md` 的 `Memory Object Extent Metadata 与容量边界`（P5 依赖本文）。
- `doc/roadmap/capability.md` 的 resource account transfer 与 target quota reservation。
- `doc/roadmap/defaults.md:26` 的 committed-memory quota 约束。
- `doc/roadmap/observability.md:203-213` 的 mandatory audit 语义。

## 要解决的问题

当前配额不可变：

```text
include/kernel/resource_account.h:4-8
    An account owns immutable per-category quotas ...

src/kernel/resource/resource_domain.c:97-104
    root domain 的每个 category 都是 RESOURCE_DOMAIN_IMPLEMENTATION_MAX_QUOTA

src/kernel/resource/resource_domain.c:106-136
    child domain 的 quotas 在创建时固定，且必须 <= parent quota
```

这适合“启动时就知道需要多少”的服务，但不适合真实业务：内存峰值无法预知，
AI/编译/浏览器/数据库都会在运行中增长。如果只能启动时声明，用户只能给一个远大于
实际需要的配额，或者在 `-EDQUOT` 后重启/迁移；两者都不可接受。

同时，`RESOURCE_COMMITTED_PAGES` 现在是在 mapping 时 charge、unmap 时 debit：

```text
src/mm/memory/memory_object.c:494
    resource_account_charge(process->resource_account, RESOURCE_COMMITTED_PAGES, page_count)

src/mm/memory/memory_object.c:781
    resource_account_debit(..., RESOURCE_COMMITTED_PAGES, nr_pages)
```

这会让 commit 但未 map 的页绕过配额，同一对象 map 两次会重复计费，共享对象跨进程各算各的。
如果配额要作为“实际占用”的限制，charge 点必须移到 commit，而不是 mapping。

## 提议模型

### 可变配额

`resource_account.quotas[]` 从 immutable 改为“只能通过受权 resize transaction 修改”。
修改与 charge/debit/transfer 共用现有全局 `resource_account_transaction_lock`，
使 quota 读取、usage 更新和 resize 有一个线性化点。

```text
resource_domain_resize(domain, category, new_quota, audit_cookie)
    1. authority：
       - 调用者持有目标 domain 的 RESIZE right
       - 非 root domain 还要求调用者持有 parent domain 的 RESIZE right
         （配额增长必须由 parent 预算批准，不能只凭 object-local right）
       - root domain 不可 resize；root 的 quota 固定为实现上限
    2. 校验 category、new_quota 范围（非 0、非 UINT64_MAX、<= 2^52）
    3. 增加：
         new_quota <= parent.quota
         更新 quotas[category]
    4. 减少：
         usage[category] + reservations[category] <= new_quota
         不遍历 descendant；child.quota 可以暂时大于新的 parent.quota，
         但 charge 沿祖先链检查，有效上限是 min(chain)
         更新 quotas[category]
    5. 发布 audit event：domain id、category、old、new、usage、caller、cookie
```

`new_quota <= parent.quota` 仍然保留为创建/增长时的策略，避免“显示配额大于父级预算”。
但 parent 收缩后可能出现 `child.quota > parent.quota`；这不是错误，有效上限由
`resource_account_charge` 沿祖先链逐级检查（`resource_account.c:133-146`）决定。
因此不需要 child 链表，也不需要 UAF/自死锁风险的 descendant 遍历。缺点是要在用户态
明确：child 的 quota 是“申请值”，不是“保证值”；显示值可能大于实际可用值。

quota 是上限，不是 reservation。增加 quota 不改变 usage；减少 quota 必须同时检查 usage
和 transfer reservations，避免把已经承诺的用量减到上限以下。

### Authority

新增 domain cap right：

```text
RESOURCE_DOMAIN_RIGHT_RESIZE
```

调用者必须持有目标 domain cap 且包含该 right，并且非 root domain 还必须持有 parent
domain 的 RESIZE right。普通进程不能只凭目标 cap 给自己加配额；它只能通过 IPC 向持有
parent RESIZE 的 manager/broker 申请。root domain 的 quota 固定为实现上限，不允许
resize root 自己。

这里有一个必须先修的前置缺陷：`resource_domain_capability_create_syscall` 目前只检查
`descriptor.rights` 属于全局 MASK，并未要求它是 parent cap rights 的子集
（`resource_domain.c:157-162`）。不先做 rights attenuation，任何持有 CREATE_CHILD 的进程
都可以给自己创建一个带 RESIZE 的 child cap，D1 的“不能自增”就只是策略约定。
P0 必须先补 `descriptor.rights ⊆ parent cap rights`，并把 RESIZE 从“全量 MASK 自动授予”
的语义中单独审查。

manager 可以：

```text
a. resize 现有 domain（推荐，进程不需要重启）
b. 创建新的 child domain，让新对象 charge 到新 domain
   需要额外的 object-create-in-domain descriptor；当前 process->resource_account
   是一次性绑定，不能原地 rebind。第一版先不做 b，或单列前置。
c. 拒绝，并要求调用者释放/缩小
```

具体 syscall/descriptor 形状不在本文冻结；它属于 construction experimental 接口，
落地时需同步 `doc/abi/lifecycle.md` 和 descriptor 校验。新增 right 和 syscall 是
additive：旧消费者不会发送新 right，也不会调用新 syscall；但把 RESIZE 加入
`RESOURCE_DOMAIN_RIGHT_MASK` 会让 production root 和 integration fixture 自动获得它，
这不是 additive——P0/P8 必须显式处理，不能笼统写“旧消费者不受影响”。

### Committed pages 的 charge 点

`memory_object` 在 create 时取得 resource account 引用，在 commit 前 charge
`RESOURCE_COMMITTED_PAGES` delta，在对象最后一个引用释放时按对象的
`charged_pages` 精确 debit。mapping 只做权限、地址空间和 seal 校验。

这要求：

```text
memory_object 持有 resource_account_t *（resource_account_try_get）
object 保存 charged_pages（range commit 时按 delta 累加）
commit 先 charge、后分配；失败不分配任何页
object release -> 按 charged_pages debit，再 resource_account_release
capability transfer 不移动 backing charge；对象由创建者/提供者的 domain 付费
```

这里只解决 backing 计费，不能顺手删掉 mapping/PTE 侧的消费者上限。当前 map 时按
`page_count` charge `RESOURCE_COMMITTED_PAGES` 是目标进程地址空间/页表增长的唯一 quota；
如果 backing 改到 commit 后 map 完全免费，100 个 consumer 映射同一个对象时 backing 只算
一次，但每个 consumer 的页表页、mapping metadata 和 VA 增长都没有任何失败点。
因此 D5 拆成 D5a（backing）和 D5b（mapping/PTE）；D5b 必须先决定：

```text
a. 新增独立的 RESOURCE_MAPPED_PAGES category（需要扩到 11 类，改 descriptor/root/所有
   RESOURCE_CATEGORY_COUNT 消费者）
b. 保留 map 侧 charge，但明确它计的是 mapping/PTE，不是 backing
c. 明确声明 consumer 的映射增长不再受 domain quota 约束，并给出替代 bound
```

第一版建议 a 或 b；在 D5b 关闭前，不得把“移除 map charge”写成已完成。

共享对象的计费策略（提供者付费 vs 每个 consumer 的 domain 分别计费）仍是未决问题；
第一版建议 backing 由对象归属的 account 付费一次，mapping/PTE 由各 consumer 的 D5b
预算承担，因为它们是两类不同资源。

### Runtime 流程

```text
launch:
    system_manager 创建 child domain，给默认 quota（具体值由策略决定）
    process 获得 domain cap / 或直接绑定该 domain

normal:
    process create/commit memory object
    commit charge 到 domain；quota 足够就成功

grow:
    commit 返回 -EDQUOT
    process 通过 IPC 向 system_manager/broker 请求更多 committed pages
    manager 检查系统余量、进程历史、策略
    manager 调用 resource_domain_resize（或创建新 domain + 新对象）
    process 重试 commit

shrink:
    manager 可以减少 quota，但必须 >= usage + reservations
    进程也可以主动释放对象，让 usage 下降后再缩
```

内核只负责 charge、拒绝和审计；它不判断“这个 AI 任务值不值得 64 GiB”。root 也不需要
观察每一次分配：它只在收到申请或看到用量/失败信号时做策略决定。

## 不变量

| ID | 不变量 | 状态 |
| --- | --- | --- |
| D1 | resize 需要目标 domain 的 RESIZE right；非 root 还需要 parent domain 的 RESIZE right；descriptor rights 必须被 parent cap rights 衰减；root domain 不可 resize | `ASPIRATIONAL`（P0/P2） |
| D2 | 增加 quota 不改变 usage；减少 quota 要求 `usage + reservations <= new_quota`，否则 `-EBUSY`；不遍历 descendant | `ASPIRATIONAL`（P1/P4） |
| D3 | 有效上限是祖先链 `min(quota)`；parent 收缩后允许 `child.quota > parent.quota`，但 charge 会在祖先处失败 | `HELD`（charge 路径）；resize 语义 `ASPIRATIONAL`（P4） |
| D4 | quota 修改与 charge/debit/transfer 使用同一 transaction lock；`resource_account_read` 必须在同一锁内返回 usage/reservations/quota 的一致快照 | `ASPIRATIONAL`（P1；当前 read 未入锁） |
| D5a | backing `RESOURCE_COMMITTED_PAGES` 在 commit 时按对象 delta charge、release 时精确 debit；对象保存 `charged_pages` | `ASPIRATIONAL`（P3） |
| D5b | mapping/PTE 增长必须有独立的 consumer-side 上限；在替代机制落地前不得删除现有 map charge | `OPEN`（P5） |
| D6 | 内核不决定配额政策；申请/批准/拒绝协议属于 userspace | `OPEN`（P7） |
| D7 | 每次 resize 产生可审计记录（domain、category、old/new、usage、caller、cookie） | `ASPIRATIONAL`（P6） |
| D8a | 新增 resize right/syscall 本身是 additive；但把 RESIZE 加入全量 MASK 会静默扩权，必须单独处理 | `OPEN`（P8） |
| D8b | charge 点从 map 移到 commit 改变既有 syscall 的失败位置/错误集合（create 可能出现 -EDQUOT，map 不再出现），必须列出旧/新错误表并判断是否需要 epoch | `OPEN`（P8） |

## 不采用的方案

| 方案 | 不采用原因 |
| --- | --- |
| 只支持启动时声明 quota | 业务峰值不可预知；只能过度预留或失败重启 |
| 进程自己 `setrlimit` 式提高 quota | 无 authority；任何进程都能吃光内存 |
| 固定 per-object 上限代替 domain quota | 限制放错层；大对象仍被随意截断，且无法表达“这个进程总共能用多少” |
| 只靠软限制/overcommit | 无法提供 fail-closed 的资源隔离；OOM 时机不可控 |
| 只允许“新 domain + 新对象”，不允许 resize | 可行但用户体验差；已有账户不能增长，必须替换对象/进程；保留为隔离场景的备选 |
| 由 kernel 直接向 root 通知“某进程要更多内存” | 内核不保存业务策略；通知协议和决策属于 userspace |

## 落地前置

| ID | 缺什么 | 当前证据 | 解锁 |
| --- | --- | --- | --- |
| P0 | rights attenuation：child cap rights ⊆ parent cap rights；RESIZE 不因全量 MASK 自动授予；列出现有 charge/debit 消费者与 integration gate 的迁移 | `resource_domain.c:157-162`；`production_init.c:135`；`src/integration/tests/root_bootstrap.c:31-33,83,128-131` | D1/D8a |
| P1 | `resource_account_resize` 事务：quota 可写、与 charge/debit/transfer 共用锁、失败无部分修改；`resource_account_read` 在锁内返回一致快照 | `resource_account.c:126-171`、`:405-412` | D2/D4 |
| P2 | `RESIZE` right、syscall/descriptor、目标+parent authority、root domain 不可 resize、审计 | `construction.h:73-85`；`resource_domain.c:150-186` | D1 |
| P3 | `memory_object_create_accounted` / boot account；对象保存 `charged_pages`；commit 先 charge、release 精确 debit；移除/替代 map charge | `memory_object.c:494`、`:781`；`memory_capability.c:47-49`；`resource_account.c:73-100` | D5a |
| P4 | 有效上限 min(chain)；parent 收缩不遍历 descendant；`child.quota > parent.quota` 的用户态解释 | `resource_domain.c:106-136`；`resource_account.c:133-146` | D2/D3 |
| P5 | mapping/PTE 的 consumer-side 上限：新 category、保留 map charge，或给出替代 bound | `memory_object.c:493-500` | D5b |
| P6 | mandatory audit 事件；引用 `doc/roadmap/observability.md:203-213`，预留失败则 resize 不提交 | 现有 audit_cookie 只是标签，无 sink | D7 |
| P7 | userspace 申请协议（system_manager 或 broker） | 尚未定义 | D6 |
| P8 | construction ABI/epoch 复审；列出 create/commit/map 旧/新错误表；确认 RESIZE 全量授予的兼容性 | `doc/abi/lifecycle.md` | D8a/D8b |

## 复审处置（2026-10-25）

| finding | 处置 |
| --- | --- |
| BLOCKER：RESIZE 只查目标 cap，rights 不衰减，child 可自增到 parent 预算 | `ACCEPTED`：P0 增加 rights attenuation；非 root resize 还需 parent RESIZE；root domain 不可 resize |
| BLOCKER：shrink 要求遍历 descendant，但 account 无 child 链接，会 UAF/自死锁 | `ACCEPTED`：取消 descendant 遍历；有效上限改为祖先链 `min(quota)`，允许 `child.quota > parent.quota` |
| MAJOR：D3 的 HELD 依赖 quota 不可变；create_child 锁外读 parent quota | `ACCEPTED`：D3 改为有效上限语义；P0/P4 处理 attenuation 与层级 |
| MAJOR：`resource_account_read` 不在锁内，usage/quota 不是一致快照 | `ACCEPTED`：P1/D4 要求锁内快照，header 的 immutable 注释同步删除 |
| MAJOR：P3 没有 account 来源；boot 路径无 process/domain | `ACCEPTED`：增加 `memory_object_create_accounted` 与具名 boot account；禁止用户路径 NULL |
| MAJOR：backing 移到 commit 后，consumer 的 mapping/PTE 增长失去唯一上限 | `ACCEPTED`：D5 拆成 D5a/D5b；D5b 保持 OPEN，未替代前不得删除 map charge |
| MAJOR：charge-at-commit 需要 per-object charged_pages；destructor debit 失败会 panic | `ACCEPTED`：对象保存 `charged_pages`；commit 先 charge、release 精确 debit；失败用诊断/断言 |
| MAJOR：方案 b“新 domain + 新对象”与 process account 一次性绑定冲突 | `ACCEPTED`：第一版不做 b，或单列 object-create-in-domain 前置 |
| MAJOR：charge 点搬家会改变 root_bootstrap 等 integration gate 的故障窗口 | `ACCEPTED`：P0 列消费者与 gate 迁移，P3 验收重算 fault window |
| MINOR：resize 无 CAS/expected-old；audit_cookie 不是 audit sink；锁 rank 未登记 | `ACCEPTED/PARTIAL`：CAS 与锁 rank 列入未决；P6 改为 mandatory audit 的 owner，预留失败则不提交 |
| MINOR：D8 “旧消费者不受影响”掩盖失败点变化 | `ACCEPTED`：拆成 D8a additive 与 D8b 失败语义/epoch 判定 |

## 未决问题

- RESIZE right 由谁持有：parent domain、root/system_manager，还是专门的 memory broker。
- 用户态如何展示 effective quota（min chain）与 child 自己申请的 quota；是否需要一个只读的 effective-limit 查询。
- resize 是 per-category，还是允许一次提交整个 quota 数组；后者更容易做原子策略，但 ABI 更大。
- manager 如何观察 usage：拉取查询、事件通知，还是只在 `-EDQUOT` 后被动处理。
- 共享 memory object 的 charge 归属：提供者 domain 付费一次，还是每个 consumer 的 domain 分别计费。
- 运行时申请协议放在 system_manager、独立 broker，还是由启动 manifest 预授权一组 domain。
- 新增 right/syscall 是否构成 construction 接口纪元变化；按“旧消费者会不会在混跑中失败”判断，而不是按改动大小。
- account 锁尚未纳入 ranked lock；resize 与 release 期 debit 的锁序（capability → account，禁止持 account 锁做 kobject_put）需要单独登记和审计。
- resize 是否需要 expected-old/CAS 语义，避免两个 manager 的批准被后到的 shrink 静默覆盖。
