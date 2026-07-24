# IPC、Endpoint、Waitset 与同步

> 当前状态：本文是 Phase 3 长期设计，不是 Phase 2 用户 ABI。当前代码只有内部
> `wqueue`/`ipcbuf` 原型；没有用户可调用的 endpoint send/receive、waitset 或 futex syscall。

本文记录 Zero 的 endpoint queue、message transaction、blocking/nonblocking 操作、wait registration、notification、call 和 completion 约定。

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

blocking flag 为普通应用和简单 worker 提供易用同步 API，但系统 service 的唯一 dispatcher/event-loop thread 默认使用：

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
- caller 无法在一个 waitset 中组合多个 readiness source。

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
- `services.md` 的 event-loop 默认 nonblocking + waitset。
- `testing.md` 需要覆盖 lost wake、queue full/empty、multiple waiters、timeout/cancel/close race 和 process death cleanup。
- `phases.md` 可以先实现 nonblocking endpoint，再增加正式 wait registration 和 blocking flags。

### 未决问题

- WAIT/NONBLOCK 与 absolute deadline 的最终 flags/descriptor ABI。
- sender/receiver wake-one、公平性和 priority ordering。
- wait registration 存储在 thread、endpoint，还是独立 kobject/internal object。
- blocking operation wake 后从头重试，还是保留有限 validated request state。
- signal/interruption compatibility 是否需要 `-EINTR` 类结果。
- queue writable readiness 表示至少一个 message slot，还是完整 requested message admission capacity。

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

- futex word 使用 32-bit 还是同时支持 64-bit；建议首版 32-bit。
- private futex key 使用 process identity还是 address-space identity；当前一 process 一 address space 下等价，但实现需选定。
- mapping unmap 时如何高效定位并取消该 range 的 futex waiters。
- shared futex 是否要求 mapping显式标记 FUTEX_SHARED。
- wake waiter 选择 FIFO、priority-aware 还是近似公平。
- robust owner-death list 和 priority inheritance 的实施阶段。
