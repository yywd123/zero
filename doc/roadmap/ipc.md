# IPC、Endpoint、Wait 与同步

> 当前状态：Phase 3 V1只描述clean commit `f58ca02`的历史checkpoint。Active native接口已迁入
> Experimental Memory Slice、Endpoint和Wait epoch 1，分配与精确契约见`doc/abi/experimental/`；历史低编号
> 当前没有active定义。旧`wqueue`/`ipcbuf`原型已物理退役；用户可见队列、共享内存、waitset和
> call/completion分别由Experimental Endpoint、Memory Slice、Waitset和Call epoch 1承担。

KARCH-005同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-009同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-011同步修订状态：`CONFIRMED; EFFECTIVE`

条件边界：KARCH-005/009已确认Endpoint、Call、Completion和Session规则继续有效；最终确认前只有`KARCH-011 IPC ABI重置同步候选`
不生效。精确原子采用/取代集合见`doc/architecture/kernel-architecture.md`第11节矩阵。

本文记录 Zero 的 endpoint queue、message transaction、blocking/nonblocking 操作、wait registration
和 futex 约定。用户可见waitset、notification、call和completion属于Phase 6，不是当前epoch 1接口。

## Historical Phase 3 V1 Object 与 API 边界

状态：`HISTORICAL CHECKPOINT`

- Endpoint V1 是单一 bounded FIFO mailbox kobject，以 capability rights 区分 SEND、RECEIVE、
  SHUTDOWN 和 INSPECT。
- 普通 capability `close` 只关闭当前 entry，不等于 peer-visible endpoint shutdown。
- send shutdown 禁止新 send，但允许 receiver drain 已排队 message；队列清空后 receive 返回
  `-EPIPE`。
- receive shutdown 禁止新 send/receive，丢弃 queued messages、释放 escrow，并以 `-EPIPE`
  完成相关 waiter。
- message attachment 使用 COPY/MOVE，并与 enqueue/dequeue 组成单一 capability transaction。
- queued attachment 位于 message escrow，持有稳定 authority 和 object reference。
- memory attachment 只接受 immutable memory-slice capability；receive 只安装 capability，不自动 map。
- 显式 cancel 使用一次性 wait-token capability，支持 cancel-before-arm，token 不可复用。
- 每 thread 同时只允许一个 active blocking wait registration。
- Phase 3 不提供用户 waitset；简单 worker 可使用 blocking API，dispatcher 可使用 nonblocking retry
  或独立 worker，直到 Phase 6 提供多源 event-loop mechanism。

精确 wire layout 和仍待 review 的数值不在本文重复，以 `doc/abi/checkpoints/phase3-v1.md` 为历史阶段
API/ABI 事实源。

当前Memory Slice/Endpoint/Wait epoch 1保持相同核心安全方向，但其syscall、descriptor和命名以
`doc/abi/experimental/ipc.md`及`doc/abi/experimental/wait.md`为事实源，不从本节继承兼容义务。

## Queue Send/Receive 的 Blocking 语义

状态：`CONFIRMED`

### 决定范围

本决策确定 endpoint queue send/receive 的 blocking flag、当前 thread 如何睡眠以及 wake/timeout/cancel 竞争的基础语义，不决定：

- endpoint object 的完整结构。
- inline message size 和 attachment count。
- waitset API。
- futex/user lock ABI。
- async call/reply/completion。
- blocking flag 和 deadline descriptor 的最终编码。

### 决策

queue send/receive 同时支持 nonblocking 和 blocking 模式。阻塞表示发起 syscall 的当前 thread 进入内核等待并由 scheduler 置为 BLOCKED，不是 CPU busy-wait，也不是让整个 process 停止。

```text
current thread enters blocking IPC syscall
    -> atomically register wait condition
    -> thread RUNNING -> BLOCKED
    -> scheduler runs another READY thread

queue condition / deadline / cancel / peer death occurs
    -> exactly one event wins wait registration
    -> thread BLOCKED -> READY
    -> scheduler later dispatches thread
    -> syscall rechecks condition and returns/retries
```

同一 process 的其他 thread 可以继续运行。

#### Send

```text
queue has admission capacity
    -> atomically commit message + attachments
    -> enqueue
    -> wake eligible receiver
    -> success

queue full + NONBLOCK
    -> -EAGAIN

queue full + WAIT
    -> arm writable/capacity wait registration
    -> block current thread
    -> wake and revalidate
```

#### Receive

```text
queue has message
    -> reserve receiver output/cap slots as required
    -> atomically dequeue and install attachments
    -> wake eligible sender
    -> success

queue empty + NONBLOCK
    -> -EAGAIN

queue empty + WAIT
    -> arm readable wait registration
    -> block current thread
    -> wake and revalidate
```

基础/default IPC operation 使用 nonblocking 语义。caller 显式提供 WAIT flag 和 optional absolute monotonic deadline 获得同步便利：

```text
NONBLOCK or deadline == immediate
    -> never sleep

WAIT + finite absolute deadline
    -> block until condition or deadline

WAIT + UINT64_MAX deadline
    -> wait indefinitely, still cancellable by peer/process teardown
```

### Wait Registration

blocking path 必须使用正式 wait registration，而不是简单设置 thread BLOCKED 后解锁：

```text
lock endpoint/object condition
    -> check queue state
    -> create/arm wait registration
    -> bind registration to current thread and condition generation
    -> release object lock
    -> atomically enter scheduler block path
```

以下事件竞争同一个 registration：

- queue condition satisfied。
- deadline expired。
- explicit cancellation。
- endpoint/peer closed。
- process/thread DYING。
- capability/lease revoked，若 operation 依赖该 authority。

只能有一个 winning terminal result。losing event 只能观察已完成状态并执行幂等 detach。

条件 wake 不保证原 queue operation 必然成功。thread 恢复后必须重新验证：

- 多个 waiter 可能竞争同一 capacity/message。
- capability 可能已 revoke。
- endpoint 可能已 close。
- process 可能进入 DYING。
- deadline 可能同时到期。

### 不持有半完成 Transaction 睡眠

blocking send 在 queue full 时不能带着半完成 capability move 或可见 target entry 睡眠：

```text
validate enough to decide attempt
    -> lock/check admission

if must wait:
    -> release/discard temporary reservations not safe to retain
    -> arm wait
    -> block
    -> retry transaction

if can commit:
    -> reserve all target slots/quota/references
    -> atomically install attachments + enqueue complete message
```

不得在 block 时持有：

- endpoint queue spinlock。
- scheduler spinlock。
- 半移动的 source capability。
- 用户不可见但会长期占用的无界 target slot reservation。
- 不允许跨 schedule 保持的 user-copy/SMAP access region。

如果以后为性能保留有限 reservation，必须有严格 quota、cancel cleanup 和 deadline，不作为初始默认。

### 系统服务建议

blocking flag 为普通应用和简单 worker 提供易用同步 API。Phase 3 尚无用户 waitset，系统 service
的唯一 dispatcher 不应同步等待下游 queue/RPC；可以使用 nonblocking retry、明确的 polling
budget 或额外 worker thread。Phase 6 提供 waitset 后，默认模型升级为：

```text
nonblocking operation
    -> -EAGAIN
    -> waitset waits for READABLE/WRITABLE/completion
    -> retry
```

避免 dispatcher 同步等待下游 queue/RPC，导致分层服务死锁。服务可以使用额外 worker thread 执行 blocking API，但必须明确状态 ownership。

### 采用原因

- caller 可以用熟悉的同步 send/receive，而 CPU 在等待期间运行其他工作。
- 默认 nonblocking 适合 event loop、backpressure 和有界资源。
- wait registration 关闭 check-condition 与 block 之间的 lost wake 窗口。
- 重新验证允许多个 sender/receiver 安全竞争。
- 不持有半 transaction 睡眠保持 capability move 和 message admission 的原子性。

### 不采用的方案

不采用 queue full/empty 时 busy-wait。

主要原因：

- 浪费 CPU，并可能阻止负责改变条件的低优先级 thread 运行。
- SMP 下产生 cache contention。
- 无法自然处理 deadline、cancel 和 peer death。

不采用 blocking 作为默认且没有 nonblocking 模式。

主要原因：

- event-loop service 无法实现有界 admission/retry。
- 分层服务容易因唯一 dispatcher 阻塞形成死锁。
- Phase 6 waitset 上线后，caller 仍需要 nonblocking 模式组合多个 readiness source。

### 实现不变量

- blocking IPC 只阻塞当前 thread，不阻塞整个 process 或 CPU。
- thread 进入 BLOCKED 前 wait registration 必须已经原子可见。
- wake 只能将合法 BLOCKED waiter 变为 READY，不直接在 waker stack 上执行 waiter。
- wake、timeout、cancel、close、revoke 和 process death 只能有一个 winning result。
- resumed thread 必须重新验证 queue condition 和 authority。
- nonblocking operation 永不进入 scheduler sleep path。
- endpoint lock 和 scheduler lock 不能跨 block 持有。
- capability attachment transaction 在 commit 前失败不改变 source/target authority。
- message 只有完整 header/payload/attachments 全部提交后才对 receiver 可见。
- process DYING 后 pending waiter 必须 detach并结束，不能永久阻止 DEAD。
- queue capacity、waiter count、reserved quota 和 attachment bytes 必须有界。

### 专题影响

- `execution.md` 的 BLOCKED/READY 状态和 prepare-block 协议是 blocking IPC 的基础。
- `capability.md` 的 attachment copy/move 与 message enqueue 必须组成单一 transaction。
- `memory.md` 的 inline descriptor使用 user-copy，大 payload 使用 committed memory object slice。
- 大payload默认通过已提交的`memory_object`/`memory_slice` capability共享；若未来consumer需要生产者逐页发布，才可重新评估
  `memory.md`中延期的显式Page-granular Ownership Handoff Stream扩展；普通slice或裸`#PF`等待不得扩展成stream。
- `services.md` 的 Phase 3 dispatcher 使用 nonblocking retry/worker；Phase 6 event-loop 默认
  nonblocking + waitset。
- `testing.md` 需要覆盖 lost wake、queue full/empty、multiple waiters、timeout/cancel/close race 和 process death cleanup。
- `phases.md` 可以先实现 nonblocking endpoint，再增加正式 wait registration 和 blocking flags。

### 未决问题

- WAIT/NONBLOCK、deadline、wait-token 和 descriptor 的精确 wire 编码，见
  `doc/abi/checkpoints/phase3-v1.md` 的 `PROPOSED` checklist。
- wait registration 的最终 C 布局；语义上保持每 thread 单 active registration。
- signal/interruption compatibility；Phase 3 V1 明确不实现 `-EINTR`。
- endpoint/message/waiter 的精确 hard limit；WRITABLE 语义已确认是完整请求 admission。

### Formal Wait 的唯一生命周期模型

状态：`CONFIRMED ARCHITECTURE; REQUIRED BEFORE EXPANSION`

当前Phase 3过渡实现以每thread内嵌registration和syscall kernel-stack context编排source、deadline、
wait-token、capability dependency及scheduler cleanup。该实现已经覆盖现有endpoint、process wait和
private futex，但不能继续复制到wait-many、waitset、notification或新的wait source。

在实现Phase 6 waitset或增加第四类formal wait source前，必须引入不位于thread kernel stack上的
引用计数`wait_operation`：

- scheduler只持有`wait_operation *`并负责block、wake和thread-death participant。
- source、deadline、token和authority dependency各自注册participant并拥有自己的detach/settle。
- winner只发布唯一terminal result；operation在全部participant settle后销毁。
- scheduler reaper不得认识endpoint、process、deadline或capability-specific destructor。
- thread退出不能依赖仍位于其旧kernel stack上的wait transaction context。

所有formal wait source最终必须复用该生命周期模型；当前wait epoch 1可以在迁移期间保留用户可见语义，
但不能以thread-stack registration继续增加新的wait source。若最终需要不兼容ABI变化则推进epoch；这是
Phase 6横向扩展和任何新等待来源的架构验证关卡，不是稳定分叉准入条件。

#### KARCH-005正式等待同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- KARCH-005最终确认时，本候选取代上文“引用计数`wait_operation`”这一算法限定；长期架构只要求等待操作独立于线程栈、具有
  稳定存储生命周期和有界参与关系，引用计数只是允许的实现。
- 布防遵循准备私有状态、公开参与者、提交完整布防、提交调度阻塞四阶段协议。提前事件必须锁存或立即提交终态；部分布防失败
  整体幂等脱离；等待胜者与调度阻塞提交原子协调，禁止事件已胜出后线程仍进入阻塞。
- 普通条件就绪只触发重新检查。若后续进程间通信协议需要消费式结果，必须在自身有界提交闸门中预留资源、原子提交有类型结果、
  选出唯一消费者并为失败参与者结算，不能把普通唤醒隐含为消息预留。
- 普通等待取消和期限到达只结束本地观察。只有取消参与者与被观察操作的提交闸门共同线性化时，才能证明“确定未提交”；提交
  已发生时只能进入具体协议定义的终止或结算。
- 精确取消令牌是不可复用的一次性授权并支持取消先于布防；能力位置关闭不触发取消。期限容量和时钟必须在布防提交前准入，
  迟到期限回调持有独立存储保护并只能结算自身参与关系。

## Futex 风格的用户态锁慢路径

状态：`CONFIRMED`

### 决定范围

本决策确定普通用户 mutex/condition variable 的用户态快路径和内核 wait/wake 慢路径，以及 futex wait 如何阻塞 thread，不决定：

- futex word 的 libc/runtime bit layout。
- robust mutex owner-death ABI。
- priority inheritance futex。
- shared futex 的首个实施阶段。
- requeue、wake-op 和复杂 Linux futex 兼容操作。
- POSIX pthread ABI。

### 决策

普通用户锁状态位于用户内存。无竞争 lock/unlock 使用用户态 atomic operation，不进入内核：

```text
lock fast path
    atomic compare-exchange unlocked -> locked
    success: enter critical section
    failure: enter futex slow path

unlock fast path
    atomic release store/exchange locked -> unlocked
    no waiter indication: return without syscall
    waiter indication: call futex_wake
```

内核提供最小 compare-and-sleep/wake mechanism：

```text
futex_wait(user_addr, expected_value, deadline, flags)
futex_wake(user_addr, max_count, flags)
```

`futex_wait`：

```text
validate aligned user address/range
    -> derive futex key
    -> atomically compare current user word with expected value
    -> if mismatch, return -EAGAIN without sleeping
    -> register waiter under futex bucket/key synchronization
    -> revalidate value as required to close lost-wake window
    -> current thread RUNNING -> BLOCKED
    -> scheduler runs another thread
    -> wake/deadline/cancel/process death wins
    -> thread BLOCKED -> READY
    -> return to user runtime
```

`futex_wake`：

```text
derive same futex key
    -> select at most max_count eligible waiters
    -> complete their wait registrations
    -> transition BLOCKED -> READY
    -> return number selected
```

`wake` 不直接把 mutex ownership 交给某 thread，也不保证醒来的 thread获得锁。用户 runtime 醒来后必须重新执行 atomic CAS/check condition。

### Futex Key

初期优先支持 process-private futex：

```text
key = owning address-space/process identity + aligned user virtual address
```

- 同 process threads 使用同一 key。
- 不同 process 即使 virtual address 数值相同，也不会错误共享 wait queue。
- process-private futex 不需要 pin page 或把 physical address 作为长期 key。

跨 process shared futex 需要基于共享 backing identity：

```text
key = memory object identity/generation + object page/byte offset
```

不能仅使用 virtual address，因为同一 shared object 在不同 process 中可以映射到不同地址。shared futex 在 memory object mapping/identity 稳定后实现。

### Compare-and-Sleep 原子性

内核必须关闭以下 lost-wake 窗口：

```text
waiter reads locked value
    -> owner unlocks and wakes
    -> waiter has not entered wait queue
    -> waiter sleeps forever
```

因此 value compare、wait registration publication 和 block transition 必须按 futex bucket synchronization形成原子协议。典型方式：

```text
lock futex bucket
    -> fault-safe read/compare user word
    -> enqueue registration
    -> release bucket
    -> atomic scheduler block
```

如果 user word 在登记前/重检时不再等于 expected，必须取消 registration并返回 `-EAGAIN`，不能睡眠。

内核不会在 waiter 睡眠期间持有用户 page raw pointer、普通 user-copy region 或 futex bucket lock。

### Wake、Spurious Wake 与 Deadline

- futex wait 允许 spurious wake；正确用户 runtime 必须循环检查条件。
- wake count `1` 用于常见 mutex，较大 count/broadcast 用于 condition variable。
- deadline 使用 absolute monotonic time。
- deadline、wake、explicit cancel、unmap和 process/thread DYING 竞争同一 wait registration，只能有一个结果。
- unmap futex address 后，private waiter不能永久悬挂；mapping teardown 需要使相应 wait registration 失败或通过 generation/revalidation检测失效。
- syscall return 只说明 wait 结束，不说明锁已获得或条件一定仍成立。

### 采用原因

- 无竞争 mutex lock/unlock 只执行用户态原子指令，性能接近普通轻量锁。
- 内核只处理真正竞争的 sleep/wake，减少 syscall 和 kobject 数量。
- mutex owner、递归、condition predicate 等策略保留在用户 runtime。
- futex wait 与 scheduler BLOCKED/READY 模型自然对应。
- private/shared key 分离可以在简单实现后扩展跨 process synchronization。

### 不采用的方案

不采用每个普通 mutex 都是 kernel kobject 且每次 lock/unlock 都 syscall。

主要原因：

- 无竞争快路径也支付 ring transition 和 capability lookup 成本。
- 大量语言/runtime mutex 会产生大量 kernel objects 和 quota pressure。
- 内核被迫理解 mutex owner、递归和用户 runtime policy。

不采用纯 spin + yield 作为长期普通锁。

主要原因：

- 长临界区和单核/过载场景浪费 CPU。
- owner 被抢占时 waiter 可能持续竞争 cache line。
- timeout、condition variable、process teardown 和未来 priority inheritance 难以统一。

### 实现不变量

- futex wait 只阻塞当前 thread，不阻塞 process 或 CPU。
- user address 必须满足对齐、canonical lower-half 和访问权限要求。
- compare mismatch 必须不睡眠并返回明确结果。
- waiter publication 与 scheduler block 必须防止 lost wake。
- wake 不授予锁 ownership，用户态必须重新检查。
- futex bucket lock 不得跨 schedule 持有。
- 内核不得长期保存裸 user pointer 作为 futex key。
- private key 必须包含 process/address-space identity。
- shared key 必须使用 memory object identity/offset，不能使用 virtual address或 physical page 复用身份。
- mapping teardown、process death 和 thread cancel 必须 detach waiter。
- waiter count 和每 process futex wait registrations 必须受 quota 限制。
- futex syscall 不能绕过 memory object/capability 权限访问其他 process memory。

### 专题影响

- `execution.md` 的 BLOCKED/READY 和 wait registration 支撑 futex wait。
- `memory.md` 的 user-copy/fault fixup 用于读取 futex word，mapping teardown 需要与 wait key 协调。
- `capability.md` 的基础 private futex 不要求每个锁有 capability；跨 process shared futex authority来自共享 memory mapping。
- `services.md`/runtime 提供 mutex、condition variable 和 semaphore policy。
- `testing.md` 需要覆盖 no-contention fast path、lost wake、spurious wake、timeout/wake race、unmap和 process death。
- `phases.md` 可以在最小 ring3/syscall 后实现 private futex，再实现 shared futex 和高级 PI/robust extensions。

### 未决问题

- futex syscall 的精确寄存器和 flags 编码；V1 word 已确认是 aligned 32-bit。
- address-space identity 和 mapping generation 的具体分配/耗尽实现。
- mapping unmap 时如何高效定位并取消该 range 的 futex waiters。
- shared futex 的显式 mapping/flag ABI，保留到后续阶段。
- priority-aware wake；V1 同优先级 FIFO wake-one。
- robust owner-death list 和 priority inheritance 的实施阶段。

## KARCH-009 IPC与调用同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- Endpoint创建时固定消息或调用监听模式，取代同一FIFO混合datagram/call的实验语义。普通能力`close`不shutdown；receive shutdown
  与新enqueue/Call准入共同线性化并结算既有队列，不能形成关闭后无人可收的新工作。
- Send提交、shutdown、取消、期限和调用者退出共同线性化；MOVE与完整消息发布同一提交。任何提交后可能丢失结果的同步、异步或代理
  Send都必须在发布前建立故障域外操作身份、查询授权和墓碑。
- 用户可见Call提交前由Caller持有Completion公共对象。Submit绑定Listener/Provider，Server receive才绑定精确Server并取得由
  Completion派生的一次性reply authority。
- Call准入一次性认领`PRISTINE` Completion；Reply、timeout/cancel、Caller/Server death、shutdown和回复撤销竞争同一终态闸门，
  唯一胜者消费/终止reply authority并发布不可变Completion。任何传输终态都不证明业务operation未提交。
- Connect使用绑定Publication/Provider/Service-scope撤销域的内核租约，最终能力包安装是提交锚；Session、Publication和Watch
  保持用户态协议，不新增通用内核对象。

## KARCH-011 IPC ABI重置同步候选

状态：`CONFIRMED; EFFECTIVE`

- `Endpoint`、`Call`和`Completion`的新实验纪元采用KARCH-009确认的固定模式、`Completion`认领、唯一终止结果和发送恢复；旧混合队列、
  回复cookie或不完整关闭语义不保留兼容系统调用、描述符或转换适配层。
- `Endpoint`、`Call`、`Completion`及附件托管固定创建纪元。破坏性换代审计绑定兼容承诺索引和编号清单修订并封锁新承诺，再关闭旧入队、
  调用和连接准入及签发者；旧在途关系按旧契约结算到唯一终止结果或隔离。KARCH-003业务authority的唯一canonical owner在业务准入时验证
  精确source incarnation、目标操作、允许字段和恢复委托，并把query issuance authorization、操作、序列、槽、query capability安装槽和`PENDING`写入同一事务；类型化
  query issuer只能按该授权在不可逆commit前把凭据写入caller-owned事务槽，capability/authority domain唯一owner按业务授权建立prepared branch并安装衰减后的query capability；业务operation canonical owner作为唯一协调/恢复记录owner，最终commit原子消费两者并仅发布
  业务准入和已经就绪的稳定query locator/凭据/能力，不再执行签发或可失败交付。签名凭据/locator不是KARCH-003 authority或query capability。这不是capability derive/reparent，旧执行authority或签发者撤销不删除该查询路径。查询凭据、完成/发送/调用结果和有界
  防重放摘要转交只具提交/保管/按凭据披露权的故障域外纪元中立责任主体后，才删除旧分派器；`PENDING`占用预留槽并须终止或隔离，
  不永久保存逐操作墓碑，排空未闭合时不发布新纪元。
- 服务协议或线格式稳定基线与内核IPC稳定基线分离；Registry或兼容线格式建立稳定分叉，不会自动为`Endpoint`/`Call`建立稳定分叉。
