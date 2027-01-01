# Experimental IPC epoch 1

状态：`IMPLEMENTED EXPERIMENTAL EPOCH 1`

开发者调用速查见 `../../reference/endpoint.md`；本文保留规范契约，速查页不建立新语义。

Memory Slice与Endpoint原生ABI已从stable `zero/abi.h`和`zero/runtime.h`迁入experimental namespace。
迁移不保留旧typedef、macro、runtime wrapper或低位syscall入口；低端段此后不再分配给任何入口（迁移见
`doc/abi/lifecycle.md`第3.1节）。Historical Phase 3 V1只由checkpoint描述；其中的编号没有active定义，按unknown syscall返回`-ENOSYS`。

## Memory Slice Epoch 1

事实源：`include/zero/experimental/memory_slice.h`和`memory_slice_syscall.h`。

- Epoch：`ZERO_EXPERIMENTAL_MEMORY_SLICE_ABI_EPOCH == 1`。
- Syscall：create = `0x7f000400`。
- Object type：`KOBJECT_TYPE_MEMORY_SLICE == 4`。
- Parent authority：memory-object create-slice bit 7。
- Slice rights：memory map/protect和generic duplicate/transfer/close/revoke；slice不拥有seal、commit、resize或
  create-child authority。

Create descriptor为56 bytes：size/version/flags/reserved位于0..15，parent handle 16，offset 24，length 32，
maximum protections 40，capability flags 44，rights 48。Epoch 1要求flags/reserved为0，offset/length可表示为
host `size_t`，range non-empty、page aligned、无overflow、完整位于parent logical size且已committed。Maximum
protections必须是合法memory protections并继续受parent seal和W^X限制。

Create在parent authority/range、slice allocation和target capability installation全部成功后才发布handle。
失败不创建可见slice。Slice持有parent strong reference；parent capability close/revoke不销毁既有slice。Slice
close/revoke不追溯撤销已经提交、由address space拥有的mapping。Mapping只能覆盖固定slice range且protections
只能衰减。

主要错误：malformed`-EINVAL`、epoch`-EABIEPOCH`、overflow/range`-ERANGE`、rights`-EPERM`、
uncommitted/bad mapping state的具体memory error、quota/slot/allocation错误以及`-EFAULT` user copy。

## Endpoint epoch 1 分配

事实源：`include/zero/experimental/endpoint.h`、`endpoint_syscall.h`、`include/kernel/endpoint.h`。

| Syscall | 编号 |
|---|---:|
| create | `0x7f000500` |
| send | `0x7f000501` |
| receive | `0x7f000502` |
| shutdown | `0x7f000503` |
| inspect | `0x7f000504` |

Endpoint 对象类型是 5。权利包括 bit 32 的 `SEND`、bit 33 的 `RECEIVE`、bit 34 的 `SHUTDOWN` 和
bit 35 的 `INSPECT`，以及显式授予的通用 duplicate/transfer/close/revoke。capability `close` 只删除一个
entry，不是对端可见的 shutdown。

## Endpoint descriptor

| 布局 | 大小 | 关键字段 |
|---|---:|---|
| create | 80 | queue/inline/attachment 限制 16..47，rights 48，domain 64，lifetime owner 72 |
| send 固定前缀 | 80 | deadline/token 16/24，transaction tag/cookie 32/40，opcode 48，inline/attachment 元数据 56..71 |
| attachment | 32 | source 0，rights 8，flags 16，COPY/MOVE 20，expected type 22 |
| receive 固定前缀 | 88 | deadline/token 16/24，capacities/offsets 32..47，结果元数据 48..83 |
| attachment 结果 | 24 | receiver-local handle 0，rights 8，object type 16 |
| inspect | 64 | lifecycle/state 16，queue 计数 24，bytes 32/40，waiters 48/52，sequence 56 |

Descriptor 按 8 字节对齐，并受 `SYSCALL_DESCRIPTOR_MAX_SIZE` 限制。可变区使用位于固定前缀之后且按 8 字节
对齐的 offset，必须落在提供的 descriptor size 内且不得重叠。未知的 flags、message flags、reserved 字段、
attachment operation 或 object type 返回 `-EINVAL`。epoch 不匹配返回 `-EABIEPOCH`。

Epoch 1 的 attachment 只接受 object type 4 的 memory slice。expected type 可以是 0 或 4；成功的
receive 总是报告 4。COPY 创建衰减后的子 authority；MOVE 转移已有 lineage 位置。请求的 rights 和 entry
flags 必须衰减于 source。

## Send 线性化

Send 在开始操作前先快照完整用户 descriptor 和 inline bytes。对于 attachment，它准备有界 capability batch
并计算总 slice bytes。在 endpoint/capability 同步下，线性化点是：

```text
source COPY/MOVE authority -> message escrow
+ complete message publication at FIFO tail
```

在该点之前失败，source capability 和 queue 保持不变。在该点之后，MOVE authority 永不返回给 sender，包括
之后 receive shutdown/discard 的情况。只有 inline data 和所有 attachment 都完整时，消息才可见。

非阻塞 full/capacity 失败返回 `-EAGAIN`。只有在释放临时 capability 准备和不能在 sleep 间保留的 user
snapshot ownership 后才重试；WAIT 只是重试许可，不预留 queue capacity。deadline、token cancel、source
close/move/revoke、endpoint shutdown 和 thread death 通过同一个 formal-wait terminal result 竞争。

## Receive 线性化与投递

状态：`IMPLEMENTED; NON-FAILING OUTPUT CORE GATE CLOSED`

Receive 检查 FIFO head；inline 或 attachment capacity 不足时报告 `-EMSGSIZE` 且不消费它。它会写入
`inline_length`、`attachment_count` 和 `required_size`；输出失败时消息仍留在 queue 中。

对于能放下的请求，receive 在 commit 前预留不可见的 target capability slots，构造完整 kernel-owned output，
并准备有界可写 output transaction。它的状态 commit 是：

```text
all escrow attachments -> receiver table
+ FIFO head dequeue
```

当前实现要求capability层完成全部fallible validation后、修改entry/dequeue状态前，在同一
endpoint/capability排他窗口内执行不可失败direct-map precommit callback。Future handles可能被共享alias提前
读到，但仍不可lookup；callback返回后target entry install和FIFO dequeue必须不可失败。Kernel不承诺用户bytes
与kernel state具有单一全局原子瞬间，只保证任何错误返回不修改fitting descriptor，且authority可见前完整
output已经发布。

除`-EMSGSIZE`fixed-prefix回写外，fitting receive任意非零返回都必须保持完整descriptor逐字节不变。
Output prepare、reservation、slot、quota或final commit失败
均abort reservations并保持FIFO head。Blocking retry不得跨sleep保留output transaction。返回的 handle 是
receiver-local，不能在 sender table 中解释。内部精确契约见
`../../implementation/user-output-transaction.md`。

`-EMSGSIZE`当前回写完整fixed prefix；其中`inline_length`、`attachment_count`、`result_flags`和
`required_size`具有输出语义，其他字段保持kernel input snapshot值。并发修改同一descriptor没有同步语义。
Fitting path只发布fixed prefix、attachment result和inline spans，不回写未知尾部或gap。普通RAM backing限制
失败对public receive规范化为`-EFAULT`，不增加新的ABI errno。

Endpoint fitting path现由`cap_escrow_install_receive()`在receive cookie最终验证后执行有界output spans
precommit、capability install和FIFO dequeue；MOVE accounting通过escrow持有并在锁外finish的transfer ticket
闭合。`-EMSGSIZE`继续使用独立fixed-prefix普通copy路径。

## Close、Shutdown、Revoke 与 Death

- `SHUTDOWN_SEND` 禁止新的 send。已排队消息仍可 drain；队列为空时 receive 返回 `-EOBJCLOSED`。
- `SHUTDOWN_RECEIVE` 禁止新的 send/receive，丢弃队列并关闭所有 escrow authority。它用 closed 语义唤醒阻塞的
  sender/receiver。
- owner death 通过通用 lifetime anchor/death subscription 实现。它触发 receive 侧 shutdown、丢弃队列并形成
  有界 cleanup debt；handle transfer 不改变 lifetime owner。
- capability revoke 阻止新操作，并唤醒 authority dependency 已被撤销的 wait。它不会把普通 close 静默重解释为
  endpoint shutdown。
- 生命周期是 `LIVE`、`CLOSING`、`DEAD`。只要持有 inspect authority，`Inspect` 仍可用，并报告 state flags、
  queue/byte/waiter 计数和单调递增的 state sequence。

## 错误与限制

| 情况 | 结果 |
|---|---|
| descriptor/section/flag/type 格式错误 | `-EINVAL` |
| epoch 错误 | `-EABIEPOCH` |
| 用户范围/copy 错误 | `-EFAULT` |
| 消息超过 endpoint 的 per-message 上限 | `-EMSGSIZE` |
| queue 或总 byte capacity 不可用 | `-EAGAIN` |
| 超时 / token cancel | `-ETIMEDOUT` / `-ECANCELED` |
| endpoint 已 shutdown/dead | `-EOBJCLOSED` |
| 等待期间 source authority 被撤销 | capability 错误，通常为 `-EKEYREVOKED` |
| target/source quota、slot 或分配失败 | `-EDQUOT`、`-ENOSPC`、`-ENOMEM` |

硬性上限是 queue depth 64、inline bytes/message 256、attachments/message 8、queued inline bytes 16 KiB、
slice bytes per message 4 MiB、queued slice bytes 256 MiB 和 attached endpoint waiters 64。Create 可以选择
更低的上限。固定 endpoint storage 记入其 resource domain；queued message storage 同时记入 owner 和 sender
的 policy accounts；waiters 和 finite deadlines 分别计费。

## Epoch 边界

Waitset和Call/Completion已作为独立Experimental epoch 1 contract实现，不属于Endpoint message epoch的扩展；分别见
`waitset-design.md`和`call-design.md`。Notification、任意 attachment object type、capability-owned generic
transport escrow和每 thread 多个 active wait仍为后续工作。Registry Wire V1是独立serialized-byte format；
它不是Endpoint V1，也不提升Endpoint epoch 1。
