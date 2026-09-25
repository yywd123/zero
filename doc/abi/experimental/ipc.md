# Experimental IPC epoch 1

状态：`IMPLEMENTED EXPERIMENTAL EPOCH 1`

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

## Endpoint Epoch 1 Allocation

事实源：`include/zero/experimental/endpoint.h`、`endpoint_syscall.h`、`include/kernel/endpoint.h`。

| Syscall | Value |
|---|---:|
| create | `0x7f000500` |
| send | `0x7f000501` |
| receive | `0x7f000502` |
| shutdown | `0x7f000503` |
| inspect | `0x7f000504` |

Endpoint object type is 5. Rights are SEND bit 32, RECEIVE 33, SHUTDOWN 34 and INSPECT 35 plus explicitly granted
generic duplicate/transfer/close/revoke. A capability close drops one entry; it is not peer-visible shutdown.

## Endpoint Descriptors

| Layout | Size | Key fields |
|---|---:|---|
| create | 80 | queue/inline/attachment limits 16..47, rights 48, domain 64, lifetime owner 72 |
| send fixed prefix | 80 | deadline/token 16/24, transaction tag/cookie 32/40, opcode 48, inline/attachment metadata 56..71 |
| attachment | 32 | source 0, rights 8, flags 16, COPY/MOVE 20, expected type 22 |
| receive fixed prefix | 88 | deadline/token 16/24, capacities/offsets 32..47, result metadata 48..83 |
| attachment result | 24 | receiver-local handle 0, rights 8, object type 16 |
| inspect | 64 | lifecycle/state 16, queue counters 24, bytes 32/40, waiters 48/52, sequence 56 |

Descriptors are 8-byte aligned and bounded by`SYSCALL_DESCRIPTOR_MAX_SIZE`. Variable sections use 8-byte aligned
offsets at or after the fixed prefix, must fit the supplied descriptor size and must not overlap. Unknown flags,
message flags, reserved fields, attachment operations or object types return`-EINVAL`. Epoch mismatch returns
`-EABIEPOCH`.

Epoch 1 attachments accept only memory-slice object type 4. The expected type may be zero or 4; successful receive always
reports 4. COPY creates attenuated child authority; MOVE transfers the existing lineage location. Requested rights and
entry flags must attenuate the source.

## Send Linearization

Send snapshots the complete user descriptor and inline bytes before operating. For attachments it prepares a bounded
capability batch and computes total slice bytes. The linearization point, under endpoint/capability synchronization, is:

```text
source COPY/MOVE authority -> message escrow
+ complete message publication at FIFO tail
```

Before that point, failure leaves source capabilities and queue unchanged. After it, MOVE authority never returns to the
sender, including later receive shutdown/discard. The message becomes visible only with complete inline data and all
attachments.

Nonblocking full/capacity failure is`-EAGAIN`. WAIT retries only after releasing temporary capability preparation and user
snapshot ownership not safe across sleep. Deadline, token cancel, source close/move/revoke, endpoint shutdown and thread
death race through one formal-wait terminal result. A wake is only permission to retry; it does not reserve queue capacity.

## Receive Linearization And Delivery

状态：`IMPLEMENTED; NON-FAILING OUTPUT CORE GATE CLOSED`

Receive examines FIFO head and reports`-EMSGSIZE` without consuming it when inline or attachment capacity is insufficient.
It fills `inline_length`, `attachment_count` and `required_size`; output failure leaves the message queued.

For a fitting request, receive reserves invisible target capability slots, builds the complete kernel-owned output and
prepares the bounded writable output transaction before commit. Its state commit is:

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
均abort reservations并保持FIFO head。Blocking retry不得跨sleep保留output transaction。Returned handles
are receiver-local and cannot be interpreted in the sender table。内部精确契约见
`../../implementation/user-output-transaction.md`。

`-EMSGSIZE`当前回写完整fixed prefix；其中`inline_length`、`attachment_count`、`result_flags`和
`required_size`具有输出语义，其他字段保持kernel input snapshot值。并发修改同一descriptor没有同步语义。
Fitting path只发布fixed prefix、attachment result和inline spans，不回写未知尾部或gap。普通RAM backing限制
失败对public receive规范化为`-EFAULT`，不增加新的ABI errno。

Endpoint fitting path现由`cap_escrow_install_receive()`在receive cookie最终验证后执行有界output spans
precommit、capability install和FIFO dequeue；MOVE accounting通过escrow持有并在锁外finish的transfer ticket
闭合。`-EMSGSIZE`继续使用独立fixed-prefix普通copy路径。

## Close, Shutdown, Revoke And Death

- `SHUTDOWN_SEND` forbids new send. Queued messages remain drainable; empty receive then returns`-EOBJCLOSED`.
- `SHUTDOWN_RECEIVE` forbids new send/receive, discards the queue and closes all escrow authority. It wakes blocked
  senders/receivers with closed semantics.
- Owner death is implemented through the generic lifetime anchor/death subscription. It triggers receive-side shutdown,
  queue discard and bounded cleanup debt; handle transfer does not change the lifetime owner.
- Capability revoke prevents new operations and wakes waits whose authority dependency is revoked. It does not silently
  reinterpret ordinary close as endpoint shutdown.
- Lifecycle is LIVE, CLOSING, DEAD. Inspect remains available through inspect authority and reports state flags,
  queue/byte/waiter counts and monotonic state sequence.

## Errors And Limits

| Condition | Result |
|---|---|
| malformed descriptor/section/flag/type | `-EINVAL` |
| wrong epoch | `-EABIEPOCH` |
| bad user range/copy | `-EFAULT` |
| message exceeds endpoint per-message limit | `-EMSGSIZE` |
| queue or aggregate byte capacity unavailable | `-EAGAIN` |
| timeout / token cancel | `-ETIMEDOUT` / `-ECANCELED` |
| shutdown/dead endpoint | `-EOBJCLOSED` |
| source authority revoked while waiting | capability error, normally `-EKEYREVOKED` |
| target/source quota, slot or allocation | `-EDQUOT`, `-ENOSPC`, `-ENOMEM` |

Hard maxima are queue depth 64, inline bytes/message 256, attachments/message 8, queued inline bytes 16 KiB, slice bytes
per message 4 MiB, queued slice bytes 256 MiB and attached endpoint waiters 64. Create may select lower limits. Fixed
endpoint storage is charged to its resource domain; queued message storage is charged to both owner and sender policy
accounts; waiters and finite deadlines are separately charged.

## Epoch Boundaries

Waitset和Call/Completion已作为独立Experimental epoch 1 contract实现，不属于Endpoint message epoch的扩展；分别见
`waitset-design.md`和`call-design.md`。Notification、arbitrary attachment object types、capability-owned generic
transport escrow和multiple active waits per thread仍为后续工作。Registry Wire V1是独立serialized-byte format；
它不是Endpoint V1，也不promote Endpoint epoch 1。
