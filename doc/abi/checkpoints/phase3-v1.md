# Phase 3 V1 API 与 ABI

> 成熟度更正：本文记录已经实现并归档 milestone 的 pre-production ABI，不代表正式 stable
> promotion。按 `doc/abi/lifecycle.md`，Phase 3 syscall、rights、object type、descriptor 和 runtime API
> 只能按`../lifecycle.md`完成兼容承诺审计、旧构建拒绝证明和永久占位处置后破坏性换代；历史snapshot继续作为对应commit的验证证据。

时态说明：除明确引用现行`doc/abi/lifecycle.md`的句子外，本文中的“当前”“后续”“永久”“现有”和现在时都只描述Phase 3 V1归档
检查点及其当时确认的检查点内规则，不约束当前工作树或后续实验纪元；现行分配、实现和Gate事实只由`doc/abi/lifecycle.md`与
`doc/status/`记录。

本文是 Phase 3 endpoint、memory slice、直接阻塞等待和 private futex 的精确设计入口。它在
`doc/roadmap/*.md` 已确认语义与公共头文件之间提供 review 边界。

状态规则：

- 标为 `CONFIRMED` 的语义已经由项目维护者确认为该历史检查点内部语义；后续提交只在现行生命周期规则未取代它时遵守。
- 标为 `PROPOSED` 的编号、bit、layout 或上限仍需逐项 ABI review，不得提前视为已发布 ABI。
- 公共头文件只应接收完成 review 后的 `CONFIRMED` 数值。

## 1. 范围

状态：`CONFIRMED`

Phase 3 V1 包含：

- capability-backed bounded endpoint。
- small inline message。
- capability COPY/MOVE attachment transaction。
- 内核强制范围的 memory-slice attachment。
- nonblocking send/receive。
- 每 thread 单 active formal wait registration。
- blocking send/receive、absolute monotonic deadline 和显式 cancel。
- process-private aligned 32-bit futex wait/wake。
- endpoint close、authority revoke、unmap 和 process/thread teardown cleanup。

Phase 3 V1 不包含：

- 用户可见 waitset、多源 registration 和 notification。
- async call、reply capability 和 completion object。
- receive 时自动建立 memory mapping。
- shared、PI、robust、requeue 或 wake-op futex。
- signal interruption和 `-EINTR`。
- 将内部 `wqueue` 或 `ipcbuf` ID 公开给 ring 3。

waitset、notification、call 和 completion 保留到 Phase 6。系统服务在 Phase 3 可以使用
nonblocking retry 或专用 worker thread，但不能假设已有多源 event loop API。

## 2. 前置 Gate

状态：`CONFIRMED`

Phase 3 公共头文件和实现编码前必须：

1. 当时在已提交且clean的前置commit上运行旧`make milestone-snapshot`入口；当前入口为`./scaffold release milestone`。
2. 确认 Gate 前后 HEAD 不变且工作树 clean。
3. 当时将二进制和`manifest.txt`归档到`milestone-snapshots/<commit>/`。该旧式归档目录后续已从当前
   tree删除，历史artifact仍可从Git历史取回；当前里程碑使用Scaffold release result与receipt。
4. 在 `doc/status/current.md` 和 build/artifact Gate 中记录实际 commit、manifest 和 scope。
5. 保持 `scope=validated-software-qemu-q35-ovmf` 与正式硬件发布边界的区别。
6. 完成公共头文件所需数值的 ABI review；实现相关 limit 和 lock rank 可在对应机制 Gate 前冻结。

非 OVMF 和完整真机矩阵可作为独立发布工作并行推进，不改变 Phase 3 的软件正确性前置要求。

## 3. 已冻结基础 ABI

状态：`CONFIRMED`

- syscall `0..24` 永久保留原语义。
- x86_64 使用 `RAX` 编号，`RDI/RSI/RDX/R10/R8/R9` 传递最多六个参数。
- `RAX >= 0` 表示成功，`RAX < 0` 表示负 errno。
- capability handle 使用高 32-bit generation、低 32-bit slot，并保持成功返回值非负。
- descriptor 最大 4096 bytes。
- descriptor 使用固定宽度 `size/version/flags/reserved` 头。
- 未知 version 返回 `-EPROTONOSUPPORT`；未知 flags 或非零 reserved 返回 `-EINVAL`。
- 小于已知 V1 最小尺寸返回 `-EINVAL`，超过 4096 bytes 返回 `-E2BIG`。
- 已知 V1 的较长尾部可被旧内核忽略。

Phase 3 不修改上述约定。

## 4. Object 模型

### 4.1 Memory Slice

状态：`CONFIRMED`

Memory slice 是独立、immutable、capability-visible kobject，不是消息中由 sender 声明的
offset/length 元数据。语义字段：

```text
parent memory object strong reference
page-aligned offset
page-aligned non-zero length
maximum mapping protections
public kobject lifecycle
```

不变量：

- slice 范围完全位于 parent logical size 内，`offset + length` 必须检查 overflow。
- V1 只允许已 committed 范围。
- mapping 只能覆盖该固定 slice 范围，不能通过 map 参数扩大。
- requested protections 必须是 slice maximum protections 的子集。
- parent seal、W^X、NX 和 committed-page policy 继续生效。
- slice 不能 seal、resize、commit，也不支持 slice-of-slice。
- slice 持有 parent strong reference，不依赖创建它的 parent capability 继续存在。
- slice capability close/revoke 阻止新操作，但不追溯撤销已提交的 address-space-owned mapping。
- memory attachment 只接受 memory-slice capability，不接受 ordinary memory handle 加用户声明范围。

### 4.2 Endpoint

状态：`CONFIRMED`

Endpoint V1 是单一 bounded FIFO mailbox kobject，不拆分为两个 endpoint object。capability rights
区分发送、接收、shutdown 和 inspect authority。

Endpoint 完整拥有：

- bounded message ring/FIFO。
- inline-byte 和 attachment accounting。
- send/receive wait registrations。
- direction shutdown state。
- queued message escrow authority 和 strong references。

Endpoint 创建时绑定 creator process 为 V1 receive owner。RECEIVE capability 可以 duplicate/derive/
move 给其他 process 使用，但普通 capability transfer 不改变 owner。owner process 进入 DYING 时，
endpoint 自动执行 destructive receive shutdown，拒绝新 send/receive、丢弃 queued messages并结束
waiter。未来如需转移 owner，使用独立、显式、事务化的 ownership transfer API，不把它作为普通
capability MOVE 的副作用。

这里的 owner 是不可转移的 V1 lifetime owner，不等于当前持有 RECEIVE authority 的 process。
Process 内部维护 owned-endpoint registry：registry 对 endpoint 持有 ownership reference，endpoint
不以普通 strong reference反向保持 process。Owner DYING 时先在 process同步域内禁止新 binding并
detach registry，取得 endpoint稳定引用，随后在锁外执行destructive shutdown和清除owner关系，
避免 process/endpoint强引用环和锁序逆转。

Endpoint create 与 owner DYING 原子排序：create赢时owner registry relation在capability publish前
已可被DYING sweep观察；DYING赢时不发布endpoint capability、registry entry或quota charge。

普通 `CAP_CLOSE` 只关闭当前 capability entry，不等同于 peer-visible endpoint shutdown。

方向语义：

- send shutdown：禁止新 send；已排队消息仍可 receive/drain；队列清空后 receive 返回 `-EPIPE`。
- receive shutdown：禁止新 receive 和新 send；丢弃 queued messages，释放 escrow，并以 `-EPIPE`
  完成相关 waiter。
- both shutdown：不可逆关闭两个方向，完成 waiter、丢弃剩余消息并进入终止生命周期。
- 重复 shutdown 应幂等成功；flag 编码见第9.5节。
- receive owner teardown 与显式 receive shutdown 具有相同 destructive queue cleanup 边界。

### 4.3 Wait Token

状态：`CONFIRMED`

显式 cancel 使用一次性 wait-token kobject，而不是取消目标 thread 在调用时刻的任意当前 wait。

```text
IDLE
    -> ARMED
    -> COMPLETED | TIMED_OUT | CANCELED | CLOSED | REVOKED | UNMAPPED
    -> CONSUMED
```

规则：

- token 只能绑定一次，不能复用，避免 delayed cancel ABA。
- token 可在 bind 前被 cancel；后续 bind 立即返回 `-ECANCELED`，不睡眠。
- wait operation 需要 BIND authority，取消方需要 CANCEL authority。
- cancel 获胜时 `WAIT_CANCEL` 返回 0，阻塞 syscall 返回 `-ECANCELED`。
- 其他 terminal event 已获胜时，`WAIT_CANCEL` 返回 `-EALREADY`。
- 关闭 token capability 本身不隐式 cancel。
- process/thread teardown 无论 token capability 位于哪里，都必须结束目标 thread 的 active wait。

### 4.4 Resource Account

状态：`CONFIRMED`

Process 关联独立、可引用的 internal resource account。Account 可以在 `process_t` DEAD 后继续
存在，用于结算queued message、endpoint fixed storage、waiter、deadline、source dependency和
futex registration charge；它不是capability-visible object，不占用用户object-type编号。

- endpoint fixed storage计入lifetime-owner account。
- queued message/escrow admission同时检查owner和sender account，但物理资源只记一次。
- message出队/discard后两个policy debit各解除一次。
- sender process DEAD不丢弃已提交message；message只持account reference，不持sender process引用。
- owner DYING时detach queue并解除queued debit；fixed storage直到物理释放前保持charge。
- process DEAD不等待account ref归零；account在全部charge和reference释放后析构。

### 4.5 Object Type 编码

状态：`CONFIRMED`

建议在现有 object type 后追加：

```text
MEMORY_SLICE = 4
ENDPOINT     = 5
WAIT_TOKEN   = 6
```

现有 `MEMORY_OBJECT=1`、`PROCESS=2`、`THREAD=3` 也必须改成显式稳定值。0仅用于attachment
expected-type的“不约束”；object type不得重排或复用。同步更新typed reaper上界。

## 5. Capability Rights

### 5.1 语义

状态：`CONFIRMED`

新增 authority 至少包括：

```text
MEMORY_CREATE_SLICE

ENDPOINT_SEND
ENDPOINT_RECEIVE
ENDPOINT_SHUTDOWN
ENDPOINT_INSPECT

WAIT_BIND
WAIT_CANCEL
```

通用 `DUPLICATE/TRANSFER/CLOSE/REVOKE` 继续复用。duplicate/derive/move 只能 attenuation，不得扩大
slice 范围、maximum protections、endpoint authority 或 wait-token authority。

Slice capability 可以授予 MAP/PROTECT 和通用 authority，但不得授予 SEAL、COMMIT 或再次创建
slice 的 authority。

### 5.2 Rights Bit

状态：`CONFIRMED`

```text
MEMORY_CREATE_SLICE = BIT(7)
ENDPOINT_SEND       = BIT(32)
ENDPOINT_RECEIVE    = BIT(33)
ENDPOINT_SHUTDOWN   = BIT(34)
ENDPOINT_INSPECT    = BIT(35)
WAIT_BIND           = BIT(36)
WAIT_CANCEL         = BIT(37)
```

Allowed masks：

```text
MEMORY_OBJECT_ALL = MAP | PROTECT | SEAL | CREATE_SLICE
                  | DUPLICATE | TRANSFER | CLOSE | REVOKE
MEMORY_SLICE_ALL  = MAP | PROTECT | DUPLICATE | TRANSFER | CLOSE | REVOKE
ENDPOINT_ALL      = SEND | RECEIVE | SHUTDOWN | INSPECT
                  | DUPLICATE | TRANSFER | CLOSE | REVOKE
WAIT_TOKEN_ALL    = BIND | CANCEL | DUPLICATE | TRANSFER | CLOSE | REVOKE
```

Create的unknown rights返回`-EINVAL`；derive/move请求扩大source authority返回`-EPERM`。

## 6. Syscall Namespace

### 6.1 操作集合

状态：`CONFIRMED`

Phase 3 V1 需要以下用户操作：

```text
memory_slice_create
endpoint_create
endpoint_send
endpoint_receive
endpoint_shutdown
endpoint_inspect
wait_token_create
wait_cancel
futex_wait
futex_wake
```

Memory slice map/unmap/protect 优先复用现有 memory syscall，并按 object type dispatch 到受范围约束
的内部实现。该选择在 ABI review 时最终确认；若现有 syscall 语义不能安全表达，才追加专用操作。

### 6.2 编号提案

状态：`CONFIRMED`

建议连续追加：

| 编号 | 名称 |
|---:|---|
| 25 | `MEMORY_SLICE_CREATE` |
| 26 | `ENDPOINT_CREATE` |
| 27 | `ENDPOINT_SEND` |
| 28 | `ENDPOINT_RECEIVE` |
| 29 | `ENDPOINT_SHUTDOWN` |
| 30 | `ENDPOINT_INSPECT` |
| 31 | `WAIT_TOKEN_CREATE` |
| 32 | `WAIT_CANCEL` |
| 33 | `FUTEX_WAIT` |
| 34 | `FUTEX_WAKE` |

现有 `0..24` 不受影响。

### 6.3 寄存器参数提案

状态：`CONFIRMED`

| Syscall | `RDI` | `RSI` | `RDX` | `R10` | `R8` | `R9` | 成功返回 |
|---|---|---|---|---|---|---|---|
| `MEMORY_SLICE_CREATE` | descriptor pointer | unused | unused | unused | unused | unused | slice handle |
| `ENDPOINT_CREATE` | descriptor pointer | unused | unused | unused | unused | unused | endpoint handle |
| `ENDPOINT_SEND` | endpoint handle | descriptor pointer | unused | unused | unused | unused | 0 |
| `ENDPOINT_RECEIVE` | endpoint handle | descriptor pointer | unused | unused | unused | unused | 0 |
| `ENDPOINT_SHUTDOWN` | endpoint handle | shutdown flags | unused | unused | unused | unused | 0 |
| `ENDPOINT_INSPECT` | endpoint handle | descriptor pointer | unused | unused | unused | unused | 0 |
| `WAIT_TOKEN_CREATE` | descriptor pointer | unused | unused | unused | unused | unused | token handle |
| `WAIT_CANCEL` | token handle | unused | unused | unused | unused | unused | 0 |
| `FUTEX_WAIT` | user address | expected value | flags | deadline | token handle | 0 | 0 |
| `FUTEX_WAKE` | user address | maximum count | flags | unused | unused | unused | selected count |

遵循既有ABI：unused register被忽略。只有明确语义参数才验证。`FUTEX_WAIT` expected value和
`FUTEX_WAKE` maximum count只使用低32-bit，高位必须为零；`FUTEX_WAIT.R9`是显式reserved参数，
必须为零。

## 7. 通用 Descriptor 规则

状态：`CONFIRMED`

V1 descriptor 逻辑头：

```text
uint32 size
uint16 version
uint16 flags
uint64 reserved0
```

要求：

- 所有字段使用固定宽度 little-endian 整数。
- 不包含 kernel pointer、`size_t`、C bitfield 或内部 enum ordinal。
- syscall 先将已知 descriptor 前缀复制到 kernel-owned buffer，再验证和使用。
- 验证后不得重新读取用户 control fields 作关键决定。
- variable section 使用 descriptor 内 offset/count，不使用嵌套用户指针。
- offset、count、size 的乘加必须检查 overflow、范围、alignment 和 section overlap。
- 空 section 的 offset 必须为零；非空 section 的 offset 必须满足其 alignment。
- variable section 必须完整位于 `size` 内，不得覆盖 fixed prefix 或彼此重叠。
- 已知 V1 的额外尾部只能位于所有已声明 section 之外；未知尾部不能改变已知 section 边界。
- blocking 前必须退出 user-copy region，不能跨 schedule 保存用户 descriptor 指针。
- receive in/out descriptor 必须在 commit 前解决结果可交付问题。

同一version的兼容尾部只能增加旧内核忽略后仍安全的advisory input或output；改变authority、
transaction、blocking/cancel、section解释、mapping protection或shutdown语义必须使用新version、
新syscall或旧内核必然拒绝的feature flag。Reserved字段不得在同一version内重定义。

Phase 3 descriptor pointer必须8-byte aligned；现有Phase 2 syscall行为不追溯改变。头文件阶段以
`sizeof`、`_Alignof`和`offsetof` static assertions固定全部layout。

### 7.1 Proposed Descriptor Header

状态：`CONFIRMED`

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | `uint32_t size` |
| 4 | 2 | `uint16_t version` |
| 6 | 2 | `uint16_t flags` |
| 8 | 8 | `uint64_t reserved0` |

Descriptor pointer 建议要求 8-byte alignment。V1 `version=1`。

## 8. Memory Slice API

### 8.1 `MEMORY_SLICE_CREATE`

状态：`CONFIRMED`

输入字段：

```text
parent_memory handle
offset
length
maximum protections
requested rights
requested capability flags
```

成功返回新的 slice handle。

验证：

- descriptor/version/flags/reserved。
- parent handle type、generation、lifecycle 和 `MEMORY_CREATE_SLICE` authority。
- offset/length page alignment、non-zero、overflow 和 object bounds。
- requested protections 满足 W^X、seal 和 parent authority。
- requested rights/flags 是 source 的子集。
- 范围已 committed。
- object、lineage、slot 和 quota reservation。

主要错误：

- `-EBADF/-ESTALE/-EKEYREVOKED`：parent handle 无效或 revoked。
- `-EPERM`：authority 或 attenuation 失败。
- `-EINVAL`：alignment、flags、protection 或 zero length。
- `-ERANGE`：范围超出 parent。
- `-EPIPE`：parent closing/dead。
- `-ENOMEM/-ENOSPC/-EDQUOT`：资源或 quota 不足。
- `-EFAULT/-E2BIG/-EPROTONOSUPPORT`：descriptor 错误。

Proposed V1 layout，56 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | `size` |
| 4 | 2 | `version` |
| 6 | 2 | `flags`，V1 必须为 0 |
| 8 | 8 | `reserved0` |
| 16 | 8 | `parent_memory` |
| 24 | 8 | `offset` |
| 32 | 8 | `length` |
| 40 | 4 | `maximum_protections` |
| 44 | 4 | `capability_flags` |
| 48 | 8 | `rights` |

`maximum_protections`只允许READ/WRITE/EXEC，必须包含READ，且WRITE和EXEC不能同时设置。

## 9. Endpoint API

### 9.1 `ENDPOINT_CREATE`

状态：wire layout `CONFIRMED`，limits见第15节

输入字段：

```text
queue depth
maximum inline bytes per message
maximum attachments per message
maximum queued inline bytes
maximum queued slice bytes
maximum slice bytes per message
initial rights
capability flags
```

成功返回 endpoint handle。所有请求必须受 kernel hard maximum 和 caller/process quota 限制。零值不能
表示无界资源；允许为零的功能必须逐字段定义。

Proposed V1 layout，64 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | `size` |
| 4 | 2 | `version` |
| 6 | 2 | `flags`，V1 必须为 0 |
| 8 | 8 | `reserved0` |
| 16 | 4 | `queue_depth` |
| 20 | 4 | `maximum_inline_bytes` |
| 24 | 2 | `maximum_attachments` |
| 26 | 2 | `reserved1` |
| 28 | 4 | `maximum_queued_inline_bytes` |
| 32 | 8 | `maximum_queued_slice_bytes` |
| 40 | 8 | `maximum_slice_bytes_per_message` |
| 48 | 8 | `rights` |
| 56 | 4 | `capability_flags` |
| 60 | 4 | `reserved2` |

Static admission envelope 在 endpoint 创建后保持稳定，包括单消息 inline bytes、attachment count、
slice logical bytes 和 endpoint 累计 bytes。请求超过单消息 envelope 返回 `-EMSGSIZE`，不得进入
blocking wait；请求本身合法但当前累计容量不足才返回/等待 `-EAGAIN`。descriptor 超过系统上限
仍返回 `-E2BIG`。

零值规则：`queue_depth>=1`；inline maximum为0表示禁止inline；attachment maximum为0表示禁止
attachment。inline enabled时queued-inline maximum至少容纳一个最大inline message；attachment
enabled时per-message和queued slice maximum必须非零且前者不大于后者。V1允许空控制message，
因此inline和attachment maximum可以同时为0。

### 9.2 `ENDPOINT_SEND`

状态：`CONFIRMED`

逻辑输入：

```text
endpoint handle
operation flags
absolute monotonic deadline
optional wait-token handle
transaction tag
user cookie
opcode
inline payload section
attachment section
```

无 WAIT flag 时：

- deadline 和 wait token 必须 absent/zero。
- operation 永不进入 scheduler sleep path。
- 完整请求当前不能 admission 时返回 `-EAGAIN`。

有 WAIT flag 时：

- 先尝试一次完整 operation。
- finite deadline 使用 absolute monotonic time。
- `UINT64_MAX` 表示无限等待，但仍可被 cancel、shutdown、revoke 或 teardown 结束。
- 等待时不保留 source capability reservation、半移动 node 或 user-copy region。
- wake 后从头重新验证 endpoint、authority、source handles 和 admission。
- registration 为 endpoint authority 和每个有界 attachment source 建立失效 dependency；source
  close、move 或 revoke 都必须结束/唤醒等待，恢复后从头验证。dependency 只保存 identity和
  cancel linkage，不保留半完成 COPY/MOVE reservation。Dependency持有独立、可计数的
  authority-incarnation observer reference；node释放必须等待dependency detach。

Non-sleeping commit attempt取得stable operation guard；该attempt赢得线性化后普通close不追溯
取消。进入capacity wait前释放guard，registration跟踪原handle/node incarnation；close、move、
revoke分别固定完成为`-EBADF`、`-ESTALE`、`-EKEYREVOKED`。

Send commit：

```text
prepare kernel-owned message storage
    -> validate complete request
    -> check complete endpoint admission
    -> validate all source authorities
    -> atomically move/copy all attachments into message escrow
    -> publish complete message
    -> update accounting
    -> wake eligible receiver
```

commit 前任意失败不得改变 source authority或 queue。commit 后 MOVE authority 不退回 sender。

Proposed operation flag：

```text
ENDPOINT_OP_WAIT = BIT(0)
```

Proposed V1 send descriptor fixed prefix，80 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | `size` |
| 4 | 2 | `version` |
| 6 | 2 | operation flags |
| 8 | 8 | `reserved0` |
| 16 | 8 | `deadline_ns` |
| 24 | 8 | optional `wait_token` |
| 32 | 8 | `transaction_tag` |
| 40 | 8 | `user_cookie` |
| 48 | 4 | `opcode` |
| 52 | 4 | `message_flags`，V1 必须为 0 |
| 56 | 4 | `inline_length` |
| 60 | 2 | `attachment_count` |
| 62 | 2 | `reserved1` |
| 64 | 4 | `attachments_offset` |
| 68 | 4 | `inline_offset` |
| 72 | 8 | `reserved2` |

`attachment_count==0` 时 `attachments_offset` 必须为零；`inline_length==0` 时 `inline_offset`
必须为零。非空 section offset 必须 8-byte aligned，且 sections 不得重叠。

### 9.3 Attachment Record

状态：`CONFIRMED`

每个 attachment 逻辑字段：

```text
source capability handle
COPY or MOVE
requested rights
requested capability flags
expected stable object type, optional
reserved
```

规则：

- COPY 创建 source lineage 的 attenuated child 并放入 message escrow。
- MOVE 将同一 lineage node 从 source table 原子迁移到 escrow，不创建平行 authority。
- requested rights/flags 必须是 source 子集。
- memory attachment 必须是 `MEMORY_SLICE`。
- V1 attachment object type仅允许`MEMORY_SLICE`。V1禁止attachment `ENDPOINT`、`WAIT_TOKEN`、
  `PROCESS`、`THREAD`和ordinary `MEMORY_OBJECT`，避免escrow/object graph引用环、自陷MOVE和绕过
  slice authority。未来其他object transfer需先设计cycle-break或专用bootstrap/session机制。
- 同一 batch 中 source slot/generation 或同一 derivation node 不得重复；初版也拒绝 batch 内
  ancestor/descendant lineage overlap，返回 `-EINVAL`。
- attachment count、lineage metadata 和 queued references 必须有界。
- message discard 关闭 escrow authority；MOVE 不回滚到 sender。

Proposed attachment operation：

```text
COPY = 1
MOVE = 2
```

Proposed V1 attachment record，32 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | source capability handle |
| 8 | 8 | requested rights |
| 16 | 4 | requested capability flags |
| 20 | 2 | COPY/MOVE operation |
| 22 | 2 | expected stable object type，0 表示不额外约束 |
| 24 | 8 | `reserved` |

### 9.4 `ENDPOINT_RECEIVE`

状态：`CONFIRMED`

逻辑输入/输出：

```text
endpoint handle
operation flags
absolute monotonic deadline
optional wait-token handle
inline output capacity/offset
attachment output capacity/offset

transaction tag
user cookie
opcode
message flags
actual inline length
actual attachment count
required size
installed receiver-local handles
```

规则：

- queue empty 的 nonblocking receive 返回 `-EAGAIN`。
- send 已 shutdown 且 queue 已 drain 时返回 `-EPIPE`。
- queue head 超出 caller capacity 时不 dequeue、不安装 capability、不跳过 FIFO head，返回
  `-EMSGSIZE` 并尽可能写回 required sizes。
- receive 只安装 capability；memory slice 不自动 mapping。
- receiver target slots 在 commit 前不可 lookup。
- 任一 commit 前失败保持 message 在 queue head。

Receive 必须解决输出 fault 与 authority commit 的一致性：

```text
copy/validate request
    -> reserve queue head for a bounded non-sleeping attempt
    -> reserve invisible receiver slots and determine future handles
    -> use fault-safe writable-range stabilization/copy_to_user
    -> revalidate reservation, authority and target process
    -> atomically publish all target entries and dequeue message
```

不能先 publish capability/dequeue，再执行可能失败的普通 `copy_to_user`。实现前必须补齐 fault-safe
`copy_to_user` 和与 concurrent unmap/protect 的稳定化协议。

Proposed V1 receive descriptor fixed prefix，88 bytes：

| Offset | Size | Direction | Field |
|---:|---:|---|---|
| 0 | 4 | in | `size` |
| 4 | 2 | in | `version` |
| 6 | 2 | in | operation flags |
| 8 | 8 | in | `reserved0` |
| 16 | 8 | in | `deadline_ns` |
| 24 | 8 | in | optional `wait_token` |
| 32 | 4 | in | `inline_capacity` |
| 36 | 2 | in | `attachment_capacity` |
| 38 | 2 | in | `reserved1` |
| 40 | 4 | in | `attachments_offset` |
| 44 | 4 | in | `inline_offset` |
| 48 | 8 | out | `transaction_tag` |
| 56 | 8 | out | `user_cookie` |
| 64 | 4 | out | `opcode` |
| 68 | 4 | out | `message_flags` |
| 72 | 4 | out | `inline_length` |
| 76 | 2 | out | `attachment_count` |
| 78 | 2 | out | `result_flags` |
| 80 | 4 | out | `required_size` |
| 84 | 4 | in/out | `reserved2`，输入必须为 0 |

Proposed V1 receive attachment result，24 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | receiver-local installed handle |
| 8 | 8 | installed rights |
| 16 | 2 | stable object type |
| 18 | 2 | attachment result flags，V1 必须为 0 |
| 20 | 4 | `reserved` |

Receive descriptor 和 output sections 在 syscall 返回成功前不可由程序解释为已提交结果。其他共享
同一 address space 的 thread 即使观察到预写入 future handle，也必须等待 receive syscall 成功；
commit 前 lookup 该 handle 不得命中 prepared entry。失败返回时 caller 忽略所有 output 字段，
只有 `-EMSGSIZE` 明确允许读取 actual/required size 信息。

`required_size` 精确定义为：按当前 descriptor version、alignment、attachment result records 和
inline payload 计算出的最小总 descriptor byte size。`-EMSGSIZE` 时同时写回 required
`inline_length`、`attachment_count` 和 `required_size`，其他 output 未指定；required 信息写回
失败返回 `-EFAULT`，message 仍保持 queue head。inline 或 attachment 任一 capacity 不足都不得
部分安装、部分复制或跳过 FIFO head。

Canonical V1 packing与caller当前offset无关：fixed prefix为88 bytes；非空attachment section从88
开始；inline section位于attachment section末尾向上对齐到8 bytes的位置。V1 attachment result为
24 bytes，因此`required_size = 88 + attachment_count * 24 + inline_length`。所有乘加做overflow检查。

### 9.5 `ENDPOINT_SHUTDOWN`

状态：`CONFIRMED`

要求 `ENDPOINT_SHUTDOWN` right。支持 send、receive 或 both，语义见对象模型。shutdown 不等于
关闭 caller capability，也不由任意 alias `CAP_CLOSE` 隐式触发。

Proposed flags：

```text
ENDPOINT_SHUTDOWN_SEND    = BIT(0)
ENDPOINT_SHUTDOWN_RECEIVE = BIT(1)
```

至少一位必须设置，其他位必须为零。

### 9.6 `ENDPOINT_INSPECT`

状态：`CONFIRMED`

输出稳定 snapshot：

```text
public lifecycle
effective state flags
queue count/depth
queued inline bytes
queued slice bytes
send waiter count
receive waiter count
state sequence
```

snapshot 不构成后续 operation reservation，也不授予 queue credit。用户 lifecycle 使用独立稳定编码，
state 使用正交 flags，不暴露内部 enum ordinal。

Proposed lifecycle：

```text
LIVE    = 1
CLOSING = 2
DEAD    = 3
```

Proposed state flags：

```text
SEND_CLOSED          = BIT(0)
RECEIVE_CLOSED       = BIT(1)
DRAIN_PENDING        = BIT(2)
DISCARD_COMPLETED    = BIT(3)
OWNER_DEATH_TRIGGERED = BIT(4)
```

合法组合：open时无flag；send shutdown设置SEND_CLOSED，queue非空时同时设置DRAIN_PENDING，drain
完成后清除DRAIN_PENDING；receive shutdown设置SEND_CLOSED|RECEIVE_CLOSED，queue从可见FIFO逻辑
detach后设置DISCARD_COMPLETED。Owner death参与shutdown时永久增加OWNER_DEATH_TRIGGERED cause。
DISCARD_COMPLETED表示logical detach完成，不表示deferred destructor全部执行。

Send-only shutdown不关闭kobject lifecycle。Receive/both shutdown开始时进入CLOSING；logical queue
detach和waiter termination完成后可发布DEAD final record，物理释放仍由strong refs/reaper保护。
`state_sequence`在effective snapshot变化时按modulo-2^64递增，caller只比较是否相等。

Proposed V1 inspect descriptor，64 bytes：

| Offset | Size | Direction | Field |
|---:|---:|---|---|
| 0 | 4 | in | `size` |
| 4 | 2 | in | `version` |
| 6 | 2 | in | `flags`，V1 必须为 0 |
| 8 | 8 | in | `reserved0` |
| 16 | 2 | out | stable lifecycle |
| 18 | 2 | out | effective state flags |
| 20 | 4 | in/out | `reserved1`，输入必须为 0 |
| 24 | 4 | out | queue count |
| 28 | 4 | out | queue depth |
| 32 | 8 | out | queued inline bytes |
| 40 | 8 | out | queued slice bytes |
| 48 | 4 | out | send waiter count |
| 52 | 4 | out | receive waiter count |
| 56 | 8 | out | state sequence |

## 10. Capability Transaction 与 Escrow

状态：`CONFIRMED`

Phase 3 需要内核内部 batch transaction，但不直接向用户公开 transaction object。

概念接口：

```text
begin
prepare copy/move
reserve target slots/quota
determine future handles
commit
abort
```

Capability lineage node 必须能表达唯一 location：

```text
NONE
TABLE(table, slot)
ESCROW(message, attachment index)
```

不变量：

- prepared target entry 在 commit 前不可 lookup。
- send prepare/abort 不改变 source。
- send MOVE source invalidation 和完整 message publish 属于同一线性化提交。
- receive ESCROW 到 receiver TABLE、target entry publish 和 message dequeue 属于同一提交。
- target process 进入 DYING 后不得完成普通 install commit。
- revoke 能逻辑失效 escrow authority，并结束依赖该 authority 的 blocking wait。
- capability close/move/revoke 还必须通知阻塞 send 注册的 source dependency；不能让已不可能成功的
  full-queue send 无限等待。
- complex cleanup、last-put 和 destructor 在 ranked lock 外执行。

## 11. Formal Wait Registration

状态：`CONFIRMED`

V1 每 thread 同时只允许一个 active blocking wait registration。registration 可以内嵌在 thread，
但 endpoint、futex、deadline、token 和 revoke dependency 必须竞争同一 terminal result。

语义状态：

```text
IDLE
    -> PREPARING
    -> ARMED
    -> WON_CONDITION
     | WON_TIMEOUT
     | WON_CANCELED
     | WON_CLOSED
     | WON_REVOKED
     | WON_UNMAPPED
     | WON_THREAD_DEATH
    -> CLEANING
    -> CONSUMED
```

要求：

- 只有 `ARMED -> WON_*` 的第一个成功 CAS 是 winner。
- loser 只能幂等 detach，不能覆盖 result或产生新的 wake authorization；底层 runnable commit
  必须幂等，thread不得重复进入 ready queue。
- `PREPARING` 不可真正阻塞；source node、unmap index、token binding 和 dependency 全部可观察后，
  才以 release publication 进入 `ARMED`。
- registration 和 scheduler state 分离：registration 可 ARMED 而 thread仍在当前 CPU，winner也可在
 真正 switch-out 前产生。
- registration 在 thread 进入 BLOCKED 前必须可观察。
- condition wake 允许 syscall 恢复后重试；timeout/cancel/revoke/close 等 terminal reason 不得被后续
  queue 状态覆盖。
- endpoint/futex source lock、scheduler lock 和 user-copy region 不跨 schedule 持有。
- process/thread DYING 必须完成并 detach registration，不能阻止最终 DEAD。
- non-sleeping attempt的authority guard与close线性化；capacity wait不保留guard，而使用可存活的
  authority-incarnation dependency，因此原source close/move/revoke可以结束等待。
- `CONSUMED -> IDLE` 时递增不可回绕 registration generation；deadline/cancel callback 必须验证
  generation，旧 callback不得命中新 wait。

## 12. Deadline 与 Cancel API

### 12.1 Deadline

状态：`CONFIRMED`

- deadline 单位是 absolute monotonic nanoseconds。
- `UINT64_MAX` 表示不安装 deadline node的无限等待。
- condition 在首次尝试即可完成时优先完成 operation，不因 deadline 恰好到期而跳过可用结果。
- timed wait 使用可取消 timer/deadline queue，不使用 busy-wait。
- timer queue lock 下只摘取到期 node；释放后再竞争 registration winner。
- deadline cleanup 必须防止 registration reuse ABA。

### 12.2 `WAIT_TOKEN_CREATE`

状态：`CONFIRMED`

创建一次性 token，并请求 BIND/CANCEL rights 和 capability flags。成功返回 token handle。

Proposed V1 descriptor，32 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | `size` |
| 4 | 2 | `version` |
| 6 | 2 | `flags`，V1 必须为 0 |
| 8 | 8 | `reserved0` |
| 16 | 8 | `rights` |
| 24 | 4 | `capability_flags` |
| 28 | 4 | `reserved1` |

### 12.3 `WAIT_CANCEL`

状态：`CONFIRMED`

输入具有 CANCEL right 的 wait-token handle：

- token IDLE：原子变为预取消，返回 0。
- token ARMED：若 cancel 赢得 terminal CAS，返回 0。
- token 已由其他 terminal event 完成：返回 `-EALREADY`。
- stale/revoked/wrong-right 按通用 capability 错误返回。

## 13. Private Futex API

### 13.1 范围

状态：`CONFIRMED`

- aligned 32-bit futex word。
- process-private key。
- wait/wake，不授予 mutex ownership。
- 允许 spurious wake；用户 runtime 必须循环重检条件。
- deadline 和 wait-token 复用 formal wait registration。
- shared、PI、robust、requeue 和 wake-op deferred。

Private key：

```text
non-reusable address-space internal identity + aligned user virtual address
```

不能使用 address-space pointer、PGD、physical page 或只有 hash 值的 identity。

### 13.2 `FUTEX_WAIT`

状态：`CONFIRMED`

逻辑输入：

```text
user address
expected uint32 value
flags
absolute deadline
optional wait-token
```

语义：

```text
validate canonical aligned address and mapping
    -> derive private key
    -> compare current 32-bit value
    -> mismatch: -EAGAIN, never sleep
    -> atomically publish registration against unmap/wake
    -> block current thread
    -> wake/deadline/cancel/unmap/death selects one result
```

同步结果优先级：先验证 ABI/token/address/mapping，再执行最终 32-bit compare；mismatch 返回
`-EAGAIN`，不消耗或绑定 token。值匹配后才处理 token预取消和已经到期的 deadline。值匹配但
deadline已到时返回 `-ETIMEDOUT`，不进入 scheduler。

Wait token绑定整个blocking syscall operation，而不是某一轮registration。Condition wake后若
operation重试并再次阻塞，token保持BOUND并覆盖后续registration generation；只有operation成功
commit或timeout/cancel/close/revoke/unmap/death终止时才进入terminal/consumed状态。

Proposed register ABI：

```text
RDI = user address
RSI = expected value，低 32-bit 有效
RDX = flags，V1 必须为 0
R10 = absolute monotonic deadline
R8  = optional wait-token handle，0 表示 absent
R9  = reserved，必须为 0
```

### 13.3 `FUTEX_WAKE`

状态：`CONFIRMED`

逻辑输入为 user address、maximum wake count 和 flags。返回实际选中并完成的 waiter 数。wake 不保证
目标 thread 获得用户锁。

Wake 要求当前地址仍存在可读用户 mapping；未映射或不可读返回 `-EFAULT`。`maximum_count==0`
返回 0。返回值只统计本次成功赢得 `WON_CONDITION` 的 registration，不统计扫描、key match或
scheduler调用次数，并且不超过 maximum count。V1 同 key waiter 使用 FIFO 选择。

Proposed register ABI：

```text
RDI = user address
RSI = maximum count，低 32-bit 有效
RDX = flags，V1 必须为 0
R10/R8/R9 = unused，内核忽略
```

### 13.4 Unmap Index

状态：`CONFIRMED`

Address space 必须具有不可复用 identity，以及按 VA range 定位 private futex waiter 的有界 index。
Unmap/protect-to-inaccessible/process teardown 必须在 mapping mutation transaction 中使重叠 waiter
赢得 UNMAPPED 或 death result，再在锁外完成 futex source detach 和 scheduler wake。

旧 `(address-space identity, VA)` waiter 绝不能被同一 VA 上的新 mapping 唤醒。

Address-space identity 使用不可回绕的 kernel-internal 64-bit sequence；接近耗尽时拒绝创建新
address space并诊断，不能 wrap。Unmap/protect-to-inaccessible 必须先使重叠 waiter逻辑完成并从
range index移除，再允许同一 VA 的新 mapping publish。只将 RW降为只读不结束只读 compare waiter。

## 14. Error ABI

### 14.1 新增 errno

状态：`CONFIRMED`

新增 Linux-compatible 稳定数值：

```text
EAGAIN     = 11
EMSGSIZE   = 90
ECANCELED  = 125
```

加入公共头文件时必须增加toolchain static assertions。

### 14.2 结果映射

状态：`CONFIRMED`

| 条件 | 结果 |
|---|---|
| endpoint full/empty 且 nonblocking | `-EAGAIN` |
| futex initial compare mismatch | `-EAGAIN`，不得睡眠 |
| message 或 receive output capacity 不足 | `-EMSGSIZE` |
| absolute deadline 获胜 | `-ETIMEDOUT` |
| wait-token cancel 获胜 | `-ECANCELED` |
| endpoint semantic shutdown/peer unavailable | `-EPIPE` |
| operation authority revoke | `-EKEYREVOKED` |
| futex mapping 被移除 | `-EFAULT` |
| wrong object type/flags/alignment | `-EINVAL` |
| rights 不足 | `-EPERM` |
| quota/slot/metadata 不足 | `-EDQUOT/-ENOSPC/-ENOMEM`，按资源来源区分 |

Endpoint static envelope violation 使用 `-EMSGSIZE`；当前动态 backpressure 使用 `-EAGAIN`；create
参数超过当前 kernel hard maximum 使用 `-ERANGE`。对象/进程 policy quota 使用 `-EDQUOT`，固定
table/ring/slot 无空间使用 `-ENOSPC`，allocator failure 使用 `-ENOMEM`。

Blocking send dependency固定映射：source close为`-EBADF`，source move为`-ESTALE`，source revoke为
`-EKEYREVOKED`。Terminal reason由dependency保存，不由恢复后的slot lookup重新推断。普通已经完成
revoke后的旧handle仍遵循通用table状态，可能返回`-EBADF/-ESTALE`；只有in-flight dependency
明确因revoke结束时保证`-EKEYREVOKED`。

同时事件不使用静态优先级；第一个成功完成 terminal CAS 的事件决定结果。

## 15. Resource Limits

状态：`CONFIRMED`（实现级上限，不是永久wire ABI）

初始 review 建议值：

| 资源 | 建议上限 |
|---|---:|
| endpoint queue depth | 64 messages |
| inline payload | 256 bytes/message |
| attachments | 8/message |
| queued inline bytes | 16 KiB/endpoint |
| active blocking registration | 1/thread，语义已确认 |
| descriptor | 4096 bytes，已冻结基础 ABI |
| endpoint send waiters | 64/endpoint |
| endpoint receive waiters | 64/endpoint |
| private futex bucket waiters | 256/bucket |
| private futex waiters | 256/address space |

Queued slice bytes按每个attachment暴露的logical length逐项累加，即使多个attachment引用同一
slice也不去重。Endpoint fixed storage计入lifetime-owner resource account；queued message和escrow
metadata同时debit owner及sender account，message出队/discard后解除；COPY lineage继续计入
authority tree quota；receiver target entries在receive commit后计入receiver account。Waiter、deadline
node和futex registration也必须有硬quota。其具体数值需结合当前512 KiB memory-object实现上限和
fault-injection结果review，不能把当前实现限制误写为永久wire ABI。

## 16. 锁序和禁止操作

状态：`CONFIRMED`

建议扩展当前锁序：

```text
endpoint/futex wait source       5
deadline queue                   7
scheduler                       10
process.state                   20
address_space.lifecycle         25
memory_object                   30
address_space.page_table        40
futex unmap index               45
capability.derivation           60
capability.table                70
```

Revoke、unmap 和 timer completion 必须在其自然保护锁下取得稳定 registration reference并选择或
记录 terminal winner，释放后再取得低 rank source/scheduler锁完成 detach/wake，禁止形成
derivation->endpoint、page-table->futex bucket或deadline->source的逆序。

持任一 ranked spinlock时禁止：

- `copy_from_user`/`copy_to_user` 或其他可能 fault 的用户访问。
- 动态分配和可能阻塞的资源获取。
- schedule/yield/block。
- 等待远端 TLB/IPI acknowledgement。
- complex destructor、last-put 和无界 subtree traversal。

## 17. 实施顺序

状态：`CONFIRMED`

1. 闭合前置阶段的 clean milestone snapshot。
2. 完成剩余resource limit、mapping syscall复用和lock rank的ABI/实现review。
3. 实现 fault-safe `copy_to_user` 和 writable-range stabilization Gate。
4. 实现 formal wait registration、deadline 和 wait-token core。
5. 实现 capability batch transaction 和 message escrow。
6. 实现 immutable memory-slice object 和 range mapping。
7. 实现 inline-only nonblocking endpoint。
8. 接入 capability/memory-slice attachments。
9. 接入 blocking endpoint、deadline 和 explicit cancel。
10. 实现 private futex 和 unmap index。
11. 完成 Phase 3 aggregate Gate 和 clean milestone snapshot。

具体工程方法遵循 `doc/engineering/phase-workflow.md`。

## 18. 验收 Gate

状态：`CONFIRMED`

Phase 3 V1 至少验证：

- syscall/descriptor/rights/object type ABI static assertions。
- queue full/empty、oversize、head-too-large 和 FIFO。
- send MOVE failure 保持 source authority。
- message 与全部 attachments 全有或全无。
- receive output fault 不 publish target entries、不 dequeue。
- endpoint shutdown/discard 释放全部 escrow、refs 和 accounting。
- wait condition、timeout、cancel、close、revoke、death 只有一个 winner。
- cancel-before-arm 不丢失，token 不可复用。
- nonblocking path 永不进入 scheduler sleep。
- memory slice 不能扩大 range 或 protections。
- futex mismatch 返回 `-EAGAIN` 且不睡眠。
- wake count、spurious wake 和用户重新检查语义。
- unmap/remap/process death 不留下 waiter，也不发生 key ABA。
- process DEAD 不被 registration、deadline、escrow 或 address-space ref 永久阻止。
- allocation/quota/copy/timer/slot fault injection 后资源回到基线。
- 1/2/4/8 CPU、Release 重复和 deterministic interleaving。
- 现有 syscall `0..24` 与 Phase 2 Gate 无回归。

## 19. ABI Review Checklist

已完成review并确认：

- syscall `25..34` 的编号和参数方式。
- object type `1..6` 的显式稳定编码。
- rights bit 和 allowed-rights mask。
- endpoint operation/shutdown flags。
- 每个descriptor/record的精确字段、offset、alignment和V1 minimum size。
- attachment result flags在V1恒为0，不暴露COPY/MOVE来源。
- endpoint inspect lifecycle/state flags。
- `EAGAIN/EMSGSIZE/ECANCELED`数值。

实现review已关闭：

- memory slice复用现有map/unmap/protect syscall并执行range/protection衰减。
- endpoint/message/slice-byte上限、waiter/deadline/futex resource account和实现级quota均已落地。
- deadline queue rank `7`、futex range index rank `45`已进入ranked lockdep。
- receive writable-range stabilization保证copyout成功后才publish target capability/dequeue。
- capability TABLE/ESCROW及blocking source-incarnation dependency已有commit/abort/teardown测试。

当前ABI和实现已在clean commit `f58ca02`完成aggregate软件/QEMU Gate；对应milestone snapshot已由
归档commit `7d9ab19`纳入仓库。该里程碑仍只覆盖既定QEMU软件范围，不代表正式硬件发布。
