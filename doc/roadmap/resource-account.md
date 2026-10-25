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
- `doc/roadmap/defaults.md` 的 committed-memory quota 默认值。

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
    1. caller 必须持有 domain 的 RESIZE right
    2. 校验 category、new_quota 范围（非 0、非 UINT64_MAX、<= 2^52）
    3. 增加：
         new_quota <= parent.quota（保持 child <= parent 不变量）
         更新 quotas[category]
    4. 减少：
         usage[category] + reservations[category] <= new_quota
         所有直接/间接 child 的 quotas[category] <= new_quota
         否则 -EBUSY
         更新 quotas[category]
    5. 发布 audit event：domain id、category、old、new、usage、caller、cookie
```

`new_quota <= parent.quota` 是现有创建不变量的延续；parent 自己不够时，先由更高层
resize parent。若未来允许“child quota 大于 parent”，parent 的 usage 上限仍是有效上限，
但会引入“配额看起来够、实际不可用”的状态；第一版不这样做。

quota 是上限，不是 reservation。增加 quota 不改变 usage，也不需要在祖先链上预留；
祖先的 usage 上限仍由祖先 quota 和 charge 路径执行。减少 quota 必须同时检查 usage
和 transfer reservations，避免把已经承诺的用量减到上限以下。

### Authority

新增 domain cap right：

```text
RESOURCE_DOMAIN_RIGHT_RESIZE
```

调用者必须持有目标 domain cap 且包含该 right。普通进程不能给自己加配额；它只能通过
IPC 向持有 RESIZE right 的 manager/broker 申请。manager 可以：

```text
a. resize 现有 domain（推荐，进程不需要重启）
b. 创建新的 child domain，把新对象 charge 到新 domain（旧对象留在旧 domain）
c. 拒绝，并要求调用者释放/缩小
```

具体 syscall/descriptor 形状不在本文冻结；它属于 construction experimental 接口，
落地时需同步 `doc/abi/lifecycle.md` 和 descriptor 校验。新增 right 和 syscall 是
additive：旧消费者不会发送新 right，也不会调用新 syscall；是否递增 construction epoch
按 `AGENTS.md` 的“接口纪元”规则判断，不能仅因为“加了字段”就 bump。

### Committed pages 的 charge 点

`memory_object` 在 create 时取得 resource account 引用，在 commit 成功前 charge
`RESOURCE_COMMITTED_PAGES`，在对象最后一个引用释放时 debit。mapping 只做权限、
地址空间和 seal 校验，不再 charge/debit committed pages。

这要求：

```text
memory_object 持有 resource_account_t *（resource_account_try_get）
commit 失败 -> 回滚 charge
object release -> resource_account_release
capability transfer 不移动 charge；对象由创建者/提供者的 domain 付费
```

共享对象的计费策略（提供者付费 vs 每个 consumer 的 domain 分别计费）是未决问题；
第一版建议“对象归属的 account 付费一次”，因为 committed pages 是对象级资源，不是
mapping 级资源。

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
| D1 | 只有持有 `RESOURCE_DOMAIN_RIGHT_RESIZE` 的调用者能修改 quota；进程不能给自己加配额 | `ASPIRATIONAL`（P2） |
| D2 | 增加 quota 不改变 usage；减少 quota 要求 `usage + reservations <= new_quota`，否则 `-EBUSY` | `ASPIRATIONAL`（P1/P4） |
| D3 | 保持 `child.quota <= parent.quota`；parent 减少时必须检查所有 descendant quota | `HELD`（创建路径）；resize 路径 `ASPIRATIONAL`（P4） |
| D4 | quota 修改与 charge/debit/transfer 使用同一 transaction lock，任何时刻不会出现 quota 读到一半或 usage 越过新上限 | `HELD`（charge/transfer）；resize 需 P1 复核 |
| D5 | `RESOURCE_COMMITTED_PAGES` 在 commit 时按对象 charge 一次，map/unmap 不再 charge/debit | `ASPIRATIONAL`（P3） |
| D6 | 内核不决定配额政策；申请/批准/拒绝协议属于 userspace | `OPEN`（P7） |
| D7 | 每次 resize 产生可审计记录（domain、category、old/new、usage、caller、cookie） | `ASPIRATIONAL`（P6） |
| D8 | 新增 resize right/syscall 是 additive；旧消费者不受影响；是否递增 epoch 按生命周期规则单独判定 | `OPEN`（P8） |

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
| P1 | `resource_account_resize` 事务：quota 可写、与 charge/debit/transfer 共用锁、失败无部分修改；`quotas[]` 的读取改为 atomic 或同锁读取 | `resource_account.c:126-171`、`:405-412` | D2/D4 |
| P2 | `RESIZE` right、syscall/descriptor、authority 校验与审计 | `construction.h:73-85`；`resource_domain.c:150-186` | D1 |
| P3 | memory object 持有 account 引用；commit charge、release debit；移除 map/unmap charge | `memory_object.c:494`、`:781`；`resource_account.c:73-100` | D5 |
| P4 | 层级检查：child <= parent、parent 减少时 descendant quota、usage + reservations | `resource_domain.c:106-136` | D2/D3 |
| P5 | usage/quota 查询接口及授权；让 manager 能看到“谁接近上限” | `resource_account_read` 当前仅内部 | D6 |
| P6 | audit event 与可观测性 | 现有 audit_cookie 字段 | D7 |
| P7 | userspace 申请协议（system_manager 或 broker） | 尚未定义 | D6 |
| P8 | construction ABI/epoch 复审；确认新增 right/syscall 的兼容性 | `doc/abi/lifecycle.md` | D8 |

## 未决问题

- RESIZE right 由谁持有：parent domain、root/system_manager，还是专门的 memory broker。
- parent 减少 quota 时，是拒绝“有 descendant quota 大于新值”的情况，还是允许并让 parent 的 usage 上限成为有效上限。
- resize 是 per-category，还是允许一次提交整个 quota 数组；后者更容易做原子策略，但 ABI 更大。
- manager 如何观察 usage：拉取查询、事件通知，还是只在 `-EDQUOT` 后被动处理。
- 共享 memory object 的 charge 归属：提供者 domain 付费一次，还是每个 consumer 的 domain 分别计费。
- 运行时申请协议放在 system_manager、独立 broker，还是由启动 manifest 预授权一组 domain。
- 新增 right/syscall 是否构成 construction 接口纪元变化；按“旧消费者会不会在混跑中失败”判断，而不是按改动大小。
