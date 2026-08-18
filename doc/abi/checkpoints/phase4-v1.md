# Phase 4 V1 Init、Spawn 与 Registry ABI

> 成熟度更正：本文的“冻结”只表示对应 checkpoint 内部数值与实现一致，不表示正式 stable
> promotion。按 `doc/abi/lifecycle.md`，Phase 4 原生 syscall、rights、object type、kernel descriptor、
> bootstrap 和 runtime API 可在整体 ABI review 后破坏性重置。Registry V1 与 Native Image V1 是否作为
> 长期 wire 格式保留，需要在重写时单独确认，不能仅凭 `V1` 名称推导兼容义务。

时态说明：除明确引用现行`doc/abi/lifecycle.md`的句子外，本文中的“当前”“现有”和现在时都只指clean commit `10d31e3`及其后该
Phase 4检查点当时的实现与证据，不描述当前工作树；现行实现和Gate事实只由`doc/status/`记录。

本文冻结 Phase 4 V1 的历史最小实现边界。该检查点的通用 ABI 扩展事实基线是 clean commit `10d31e3`，并以
`doc/roadmap/services.md`、`doc/roadmap/phases.md`、`doc/roadmap/defaults.md` 和 Phase 4 前置
readiness 审查为长期语义来源。本文是公共头文件、ring 3 init/loader/registry 协议和实现 Gate
之间的精确 review 边界。

本文分为两类契约：syscall编号、rights、object type、kernel descriptor和production bootstrap layout
已经进入SDK-facing `include/zero/abi.h`及公共kernel头，属于该 checkpoint 的已实现 ABI；spawn和registry wire已进入
Phase 4.1 shared public userspace header并由production endpoint actor消费，但在该检查点仍是dirty实现协议，需在
clean milestone Gate后才视为该 checkpoint 的已验证协议。实现若发现数值或语义问题，必须停止编码并重新
review；编号换代必须服从`../lifecycle.md`的完整审计、旧构建拒绝证明和永久占位规则，不能只因迁移全部仓库内消费者就换号。

## 1. 目标与边界

Phase 4 V1 包含：

- capability-visible resource domain，作为 process/endpoint factory authority 和资源记账边界。
- `THREAD_CREATE` V2，增加两个初始整数参数和用户 FS base。
- `PROCESS_WAIT`，阻塞等待稳定、可重复读取的 process exit record。
- 通用 monotonic clock 和 versioned process inspect descriptor，供 ring 3 runtime
  使用而不依赖 integration-only probe。
- `ENDPOINT_CREATE` V2，允许显式选择 resource domain 和 optional lifetime owner。
- production init bootstrap block，以及 init 的 self process、initial thread 和 root resource-domain
  capabilities。
- 由 ring 3 loader 组合现有机制的 spawn transaction；`THREAD_START` 仍是唯一运行提交点。
- ring 3 registry 的 enroll、publish、connect、watch、overflow、generation、owner death 和 restart
  规则。

Phase 4 V1 不包含：

- 内核 `spawn`、ELF loader、registry、name service、service restart 或 dependency solver syscall。
- 新的 endpoint attachment 类型。Phase 3 V1 attachment 仍只允许 `MEMORY_SLICE`；Phase 4 registry
  control message 不使用 attachment。
- capability-space transaction object、用户指定 target slot、隐式全表继承或 fork/COW。
- waitset、notification、async call、reply capability 和 completion；这些仍属于 Phase 6。
- process ABI interception、非 native Zero ABI、native hostcall authorization 或 debug attach。
- endpoint lifetime owner transfer。V2 只在 create 时选择 owner，创建后不可改变。
- 可转移的 debug right。production `SYSCALL_DEBUG_WRITE=0` 只接受当前 process 内部不可变的
  `bootstrap_debug_write_authorized`；该位仅由 production init 的 kernel-internal constructor 在对象
  发布前设置。`PROCESS_CREATE_V2`、audit cookie、ABI identity、bootstrap data 和 capabilities 均不能
  设置、继承或转移该授权，普通 child 稳定返回 `-EPERM`，且拒绝发生在用户 buffer copy 之前。
- resource-domain hierarchy重绑定、quota借贷、动态扩容、跨domain迁移或统计订阅。

Production init 当前在 ready 前用确定性同步调度驱动单 enrollment：child 先 SEND request、
再阻塞 RECEIVE reply，init 调用 `zero_registry_actor_v1_process_one()` 完成一次事务。actor 同时保留
可调用的 `zero_registry_actor_v1_loop()`，但 ready 后扩展到多个并发 enrollment 时必须使用独立
workers 或 waitset 做公平 multiplex；不得让一个 endpoint 的阻塞 receive 饿死其他 enrollment。
- UTF-8 service name normalization、通配查询、持久 registry、分布式 registry 或多 namespace。

## 2. 已有 ABI 与空位检查

基线 `b687b98` 的公共编码为：

- syscall `0..34` 已占用，最后一个是 `FUTEX_WAKE=34`。
- object type `1..6` 已占用，依次为 memory object、process、thread、memory slice、endpoint、wait
  token。
- capability rights 已使用 bit `0..7`、`16..21`、`24..27` 和 `32..37`；bit `18` 是永久保留的
  historical `PROCESS_START` right，不得复用。

因此 Phase 4 V1 选择：

```text
syscall 35..39
KOBJECT_TYPE_RESOURCE_DOMAIN = 7
rights bit 38..42
```

进入公共头文件前必须搜索整个 `include/` 和 `src/`，并用 static assertions 再次证明这些位置仍为
空位。若并行开发已占用任一数值，不得让两个名称共享编码，也不得移动 `0..39` 的既有 rights；应
重新进行 ABI review。

## 3. Resource Domain 与 Factory Authority

### 3.1 对象模型

`RESOURCE_DOMAIN` 是 capability-visible kobject。它拥有独立 resource account、不可复用 64-bit
identity、quota 表和 child/process/endpoint usage accounting。它不拥有由其创建的 process 或
endpoint 强引用；被创建对象持有 domain/account reference，直到其全部 charge 解除。

一个 domain capability 同时表达两类边界：

- resource authority：本 domain 能承诺多少 process、thread、capability、memory 和 IPC 元数据。
- factory authority：caller 是否可以从该 domain 创建 child domain、process 或 endpoint。

知道 domain identity、process ID 或服务名称不授予 factory authority。普通 child process 默认不
收到 domain capability；spawn policy 必须显式安装经过衰减的 domain capability。

Domain 状态：

```text
LIVE -> CLOSING -> DEAD
```

- `LIVE` 接受具有对应 right 的新 reservation。
- capability close只关闭当前entry；revoke只撤销authority subtree，不销毁domain或已创建对象。
- `CLOSING` 后拒绝新 child/process/endpoint reservation，已提交对象和既有 charge 继续存活。
- `DEAD` 只表示不再存在 charge、child 和 active reservation；kobject record 可由 inspect capability
  继续保留。
- V1 不提供显式 `RESOURCE_DOMAIN_DESTROY` syscall。关闭/revoke 最后一个 authority 后，domain 在
  无 child、对象和 reservation时可自然释放；V1不承诺用户可观察独立的CLOSING/DEAD transition。

### 3.2 Stable Object Type

```text
KOBJECT_TYPE_RESOURCE_DOMAIN = 7
```

同步更新 `KOBJECT_TYPE_LAST`、typed reaper 表和 object-type ABI assertions。数值 `0` 仍只表示
attachment expected type 的“不额外约束”，不是合法 kobject type。

### 3.3 Capability Rights

```text
CAP_RIGHT_PROCESS_WAIT                 = BIT(38)
CAP_RIGHT_RESOURCE_DOMAIN_CREATE_CHILD = BIT(39)
CAP_RIGHT_RESOURCE_DOMAIN_CREATE_PROCESS = BIT(40)
CAP_RIGHT_RESOURCE_DOMAIN_CREATE_ENDPOINT = BIT(41)
CAP_RIGHT_PROCESS_BIND_LIFETIME        = BIT(42)
```

Allowed masks：

```text
PROCESS_ALL = existing process rights
            | PROCESS_WAIT
            | PROCESS_BIND_LIFETIME

RESOURCE_DOMAIN_ALL = RESOURCE_DOMAIN_CREATE_CHILD
                    | RESOURCE_DOMAIN_CREATE_PROCESS
                    | RESOURCE_DOMAIN_CREATE_ENDPOINT
                    | DUPLICATE | TRANSFER | CLOSE | REVOKE
```

语义：

- `PROCESS_WAIT` 允许等待并读取稳定 exit record，不隐含 inspect、terminate 或 debug authority。
- `PROCESS_BIND_LIFETIME` 允许把新创建的 owner-bindable object 的 lifetime owner 设为目标 process；
  它不允许改变既有对象 owner，也不允许向目标 cap table 安装 capability。
- domain create rights 彼此独立。只需要创建 endpoint 的服务不应获得 process factory authority。
- 通用 duplicate/derive/move 只能衰减 rights 和 capability flags。

### 3.4 Charge 与 Reservation

所有 factory 操作使用：

```text
validate descriptor and capability authority
    -> reserve domain quota
    -> allocate unpublished object/storage
    -> validate target owner and target capability slot
    -> atomically publish object + capability entry + committed charge
    -> release temporary reservation
```

失败必须撤销 reservation，不得留下不可见 usage、半初始化 object、target capability 或 owner link。
Domain `CLOSING` 与 reservation commit 由 domain lock 排序：commit 先赢则对象完整存在；close 先赢则
返回 `-EPIPE`，不发布任何结果。

V1 quota categories：

| Category | 单位 | 说明 |
|---|---:|---|
| `CHILD_DOMAINS` | object | 尚未 DEAD 的直接 child resource domain |
| `PROCESSES` | object | domain 创建且尚未 DEAD 的 process |
| `THREADS` | object | domain process 中尚未 DEAD 的 thread |
| `CAP_ENTRIES` | entry | domain process 中 OCCUPIED capability entry |
| `COMMITTED_PAGES` | 4 KiB page | domain process address space承诺的普通 RAM page |
| `ENDPOINT_FIXED_BYTES` | byte | endpoint ring 和固定 metadata |
| `QUEUED_MESSAGE_BYTES` | byte | message、inline、escrow metadata policy charge |
| `WAITERS` | registration | formal endpoint/process wait |
| `DEADLINES` | node | finite deadline node |
| `FUTEX_REGISTRATIONS` | registration | private futex waiter |

`CAP_ENTRIES` 和 `COMMITTED_PAGES` 的完整迁移可以分步实现，但 `PROCESS_CREATE_V2`、
`ENDPOINT_CREATE_V2` 和 `PROCESS_WAIT` 不得继续绕过 domain/account。若现有 memory/capability 代码尚未
接入统一 domain charge，初始 root/child quota必须保守，且 Phase 4 Gate 前必须完成接入。

## 4. Syscall Namespace

### 4.1 新增编号

| 编号 | 名称 | 作用 |
|---:|---|---|
| 35 | `RESOURCE_DOMAIN_CREATE` | 从 parent domain 创建 child domain |
| 36 | `PROCESS_CREATE_V2` | 从 resource domain 创建 inert process |
| 37 | `PROCESS_WAIT` | 等待 process DEAD 并读取 exit record |
| 38 | `CLOCK_MONOTONIC` | 读取通用 monotonic nanoseconds |
| 39 | `PROCESS_INSPECT_V2` | 读取稳定 state、identity 和 audit cookie |

既有 syscall 保持原号：

- `THREAD_CREATE=11` 接受 descriptor version `1` 或 `2`。
- `ENDPOINT_CREATE=26` 接受 descriptor version `1` 或 `2`。
- historical `PROCESS_CREATE=9` 的编号永久保留，但 Phase 4 production kernel稳定返回 `-EPERM`，
  避免绕过factory authority。现有测试必须迁移到 syscall 36或使用不进入production artifact的
  internal helper；不得以兼容测试为由保留无authority的production创建路径。
- historical `PROCESS_START=10` 继续永久返回 `-ENOTSUP`。

实现兼容说明：当前内核和 ring 3 smoke 已把 syscall 9 作为明确的 factory-authority bypass
拒绝路径，因此使用 `-EPERM`；syscall 10 仍以 `-ENOTSUP` 表示已移除的双提交操作。

### 4.2 Register ABI

| Syscall | `RDI` | `RSI` | `RDX` | `R10` | `R8` | `R9` | 成功返回 |
|---|---|---|---|---|---|---|---|
| `RESOURCE_DOMAIN_CREATE` | descriptor pointer | unused | unused | unused | unused | unused | child domain handle |
| `PROCESS_CREATE_V2` | descriptor pointer | unused | unused | unused | unused | unused | process handle |
| `PROCESS_WAIT` | process handle | descriptor pointer | unused | unused | unused | unused | 0 |
| `CLOCK_MONOTONIC` | unused | unused | unused | unused | unused | unused | non-negative ns |
| `PROCESS_INSPECT_V2` | process handle | descriptor pointer | unused | unused | unused | unused | 0 |

Unused registers被忽略。descriptor pointer必须 8-byte aligned。

`CLOCK_MONOTONIC` 没有参数。结果以 nanoseconds 表示且不因 wall-clock 调整回退；若当前值无法用
非负 `int64_t` 表示，稳定返回 `-EOVERFLOW`。QEMU integration 原有私有 monotonic probe 已移除，
deadline 测试直接调用 syscall 38。

`PROCESS_INSPECT_V2` 要求 process capability 具有 `PROCESS_INSPECT`。V1 descriptor固定输出前缀为
64 bytes：

| Offset | Size | Direction | Field |
|---:|---:|---|---|
| 0 | 4 | in/out | `size`，至少64且不超过4096 |
| 4 | 2 | in/out | `version=1` |
| 6 | 2 | in/out | `flags=0` |
| 8 | 8 | in/out | `reserved0=0` |
| 16 | 4 | out | stable `SYSCALL_PROCESS_STATE_*` |
| 20 | 4 | in/out | `reserved1=0` |
| 24 | 8 | out | non-reused `process_identity` |
| 32 | 8 | out | process create `audit_cookie` |
| 40 | 24 | in/out | `reserved2[3]=0` |

内核先 copyin 并严格验证全部 reserved，再 lookup authority并形成 kernel-owned snapshot，最后一次
fault-safe copyout。copyout `-EFAULT` 不消费、不修改 target，也不改变 capability authority，可用同一
handle重试。旧 `PROCESS_INSPECT=22` 继续只返回 stable scalar state，编号和行为不变。

## 5. 通用 Descriptor 规则

Phase 4 checkpoint 沿用 Phase 3 当时已确认的 descriptor 规则；这些规则仍可在 stable promotion 前整体重审：

```text
offset 0: uint32_t size
offset 4: uint16_t version
offset 6: uint16_t flags
offset 8: uint64_t reserved0
```

- 固定宽度 little-endian integer；禁止 pointer-sized field、C enum、bitfield、`size_t` 和内核 enum
  ordinal。
- maximum descriptor size 是 4096 bytes。
- unknown version 返回 `-EPROTONOSUPPORT`；unknown flags 或 non-zero reserved 返回 `-EINVAL`。
- 小于对应 version fixed size 返回 `-EINVAL`；大于 4096 返回 `-E2BIG`。
- 已知 version 的较长尾部可忽略，但同一 version 不得用尾部改变 authority、ownership、transaction
  或 blocking 语义。
- syscall 只使用一次 kernel-owned snapshot；不得在验证后重新读取用户 control field。
- 所有 `offset + count * stride`、quota相加和地址范围都做 overflow 检查。
- public header 对每个 descriptor 执行 `sizeof`、`_Alignof` 和关键 `offsetof` static assertions。

## 6. `RESOURCE_DOMAIN_CREATE`

要求 parent capability 具有 `RESOURCE_DOMAIN_CREATE_CHILD`。child quota 每项必须小于等于 parent
当前允许委派的 quota；创建成功时 parent 同时承担一个 child-domain charge。V1 不允许 quota 为
`UINT64_MAX`，root domain 是唯一由内核内部创建、可以使用实现定义大上限的 domain。

V1 descriptor，136 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | `size` |
| 4 | 2 | `version=1` |
| 6 | 2 | `flags=0` |
| 8 | 8 | `reserved0=0` |
| 16 | 8 | `parent_domain` |
| 24 | 8 | `child_domain_quota` |
| 32 | 8 | `process_quota` |
| 40 | 8 | `thread_quota` |
| 48 | 8 | `cap_entry_quota` |
| 56 | 8 | `committed_page_quota` |
| 64 | 8 | `endpoint_fixed_byte_quota` |
| 72 | 8 | `queued_message_byte_quota` |
| 80 | 8 | `waiter_quota` |
| 88 | 8 | `deadline_quota` |
| 96 | 8 | `futex_registration_quota` |
| 104 | 8 | `rights` |
| 112 | 4 | `capability_flags` |
| 116 | 4 | `reserved1=0` |
| 120 | 8 | `audit_cookie` |
| 128 | 8 | `reserved2=0` |

`audit_cookie` 是 caller 选择的诊断关联值，不参与授权和 identity。所有 quota必须非零；希望禁止某类
factory 时应移除对应 right，而不是创建零 quota 的含糊 domain。

Hosted/QEMU integration 构建保留独立且显式的编译期 syscall override，用于既有 ring 3 测试输出；
它不设置 production process 授权位，也不进入 production artifact。两条路径都保持单次调用最大
4096 bytes，并使用 fault-safe `copy_from_user`。

主要错误：

- `-EBADF/-ESTALE/-EKEYREVOKED`：parent handle 无效。
- `-EPERM`：缺少 create-child right、rights扩大或 quota委派不合法。
- `-EINVAL`：字段、flags、reserved、rights mask 或 zero quota 非法。
- `-ERANGE`：quota 超过 implementation hard maximum。
- `-EDQUOT/-ENOSPC/-ENOMEM`：parent policy、slot 或 allocator不足。
- `-EPIPE`：parent domain closing/dead。

## 7. `PROCESS_CREATE_V2`

`PROCESS_CREATE_V2` 创建一个 `INERT` process、空 address space 和空 capability table。它不创建
thread、不加载 image、不安装 self capability，也不启动 process。

V1 descriptor，64 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | `size` |
| 4 | 2 | `version=1` |
| 6 | 2 | `flags=0` |
| 8 | 8 | `reserved0=0` |
| 16 | 8 | `resource_domain` |
| 24 | 8 | `rights` |
| 32 | 4 | `capability_flags` |
| 36 | 4 | `process_policy_flags` |
| 40 | 8 | `audit_cookie` |
| 48 | 8 | `abi_identity` |
| 56 | 8 | `reserved1=0` |

V1 `process_policy_flags=0`。`abi_identity` 只接受：

```text
ZERO_NATIVE = 1
```

字段存在是为了保持 spawn descriptor 可扩展，但在 syscall interception 实现前，其他值一律返回
`-ENOTSUP`。该字段不授予 interception、debug 或 native hostcall authority。

要求：

- domain capability 有 `RESOURCE_DOMAIN_CREATE_PROCESS`。
- requested process rights 是 `PROCESS_ALL` 子集且非零。
- domain reservation、process object、address-space identity、PGD、resource account 和 caller cap
  slot 全部成功后才发布 handle。
- 新 process 的 resource account引用所选 domain；不得偷偷回退到 caller process account。

主要错误沿用 domain create，并增加 `-EOVERFLOW`（identity exhausted）和 `-ENOTSUP`（非 native ABI）。

## 8. `THREAD_CREATE` Descriptor V2

syscall number仍为 `11`。V1 的 72-byte layout 和语义保持不变；V2 增加初始 `RDI`、`RSI` 和 FS
base。V2 不增加任意 register write authority。

V2 layout，96 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | `size` |
| 4 | 2 | `version=2` |
| 6 | 2 | `flags=0` |
| 8 | 8 | `reserved0=0` |
| 16 | 8 | `process` |
| 24 | 8 | `instruction_pointer` |
| 32 | 8 | `stack_pointer` |
| 40 | 8 | `stack_base` |
| 48 | 8 | `stack_size` |
| 56 | 8 | `rights` |
| 64 | 4 | `capability_flags` |
| 68 | 4 | `reserved1=0` |
| 72 | 8 | `initial_argument0` -> initial `RDI` |
| 80 | 8 | `initial_argument1` -> initial `RSI` |
| 88 | 8 | `fs_base` |

验证：

- V2 保持 V1 RIP、RSP、stack range、W^X 和 final start revalidation。
- `fs_base=0` 表示初始 FS base 为 0；非零值必须是 canonical lower-half user address。V1 thread 的
  FS base固定为 0。
- 内核在创建 thread context 时保存 FS base，并在每次 context switch/user return 恢复；不得只在
  首次 dispatch 写 MSR。
- initial argument 是普通 64-bit scalar。若用作 pointer，用户 runtime负责其含义；内核不因数值
  看似地址而解引用。
- `THREAD_START` 成功前仍可因 mapping/owner teardown 失败；成功是唯一 process activation和用户
  代码可运行提交点。

## 9. Stable Process Exit Record 与 `PROCESS_WAIT`

### 9.1 Exit Record 生命周期

第一个成功执行 `PROCESS_INERT/ACTIVE -> DYING` 的事件原子冻结 primary exit record。后续 terminate、
fault 或 last-thread事件不得覆盖 primary fields，只能 OR bounded secondary flags。`PROCESS_DEAD` 后
record不再变化，并随 process kobject strong lifetime 保留。

Stable reason：

```text
SYSCALL_PROCESS_EXIT_REASON_NORMAL        = 1
SYSCALL_PROCESS_EXIT_REASON_TERMINATED    = 2
SYSCALL_PROCESS_EXIT_REASON_USER_FAULT    = 3
SYSCALL_PROCESS_EXIT_REASON_LAST_THREAD   = 4
SYSCALL_PROCESS_EXIT_REASON_CONSTRUCTION  = 5
```

Stable flags：

```text
SECONDARY_TERMINATE = BIT(0)
SECONDARY_FAULT     = BIT(1)
LAST_THREAD         = BIT(2)
OWNER_TEARDOWN      = BIT(3)
```

V1 exit record，80 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | `record_size=80` |
| 4 | 2 | `record_version=1` |
| 6 | 2 | `reason` |
| 8 | 4 | `flags` |
| 12 | 4 | `fault_vector`，无 fault 时 0 |
| 16 | 8 | `status`，normal/terminate 用户值或负 internal reason |
| 24 | 8 | `process_identity` |
| 32 | 8 | `winning_thread_identity`，未知时 0 |
| 40 | 8 | `timestamp_ns`，monotonic |
| 48 | 8 | `fault_address`，无有效地址时 0 |
| 56 | 8 | `fault_instruction_pointer`，无 fault 时 0 |
| 64 | 8 | `audit_cookie`，来自 process create |
| 72 | 8 | `reserved=0` |

`fault_vector`、fault address 和 RIP 只记录内核已验证的标量，不附带 memory capability、register
blob、kernel pointer 或可变 extension。

### 9.2 Wait Descriptor

要求 process capability 具有 `PROCESS_WAIT`。wait 是 level-triggered、非消费操作；同一 record 可以
被多个 waiter或同一 caller重复读取。

V1 descriptor，112 bytes：

| Offset | Size | Direction | Field |
|---:|---:|---|---|
| 0 | 4 | in | `size` |
| 4 | 2 | in | `version=1` |
| 6 | 2 | in | operation flags |
| 8 | 8 | in | `reserved0=0` |
| 16 | 8 | in | `deadline_ns` |
| 24 | 8 | in | optional `wait_token` |
| 32 | 80 | out | exit record |

Operation flag：

```text
PROCESS_WAIT_NONBLOCK = BIT(0)
```

规则：

- 没有 `NONBLOCK` 时，`deadline_ns` 是 absolute monotonic nanoseconds，`UINT64_MAX` 表示无限等待；
  optional wait token复用 Phase 3 one-shot cancel语义。
- `NONBLOCK` 时 deadline和token必须为0；目标尚未 `DEAD` 返回 `-EAGAIN`。
- 目标已 `DEAD` 时立即复制稳定 record，即使 deadline已经到期也优先成功。
- wait 只在 `PROCESS_DEAD` 完成，不在 `DYING/FINALIZING` 提前返回，保证 teardown和owner-bound
  revoke已经完成。
- 阻塞前复制并验证 input prefix，不跨 schedule保留用户 pointer或 writable-range reservation。
- wake 后重新 lookup authority和 target，读取 immutable record，再执行 fault-safe copyout。
- copyout `-EFAULT` 不消费 record；caller可以修复 mapping后重试。
- process close返回 `-EBADF`、move返回 `-ESTALE`、revoke返回 `-EKEYREVOKED`，使用 authority
  incarnation dependency固定 terminal reason。

`PROCESS_WAIT` 使用 current thread唯一 formal wait registration。一个 thread已在 endpoint/futex/
process wait中阻塞时再次发起 formal wait返回 `-EBUSY`。

## 10. `ENDPOINT_CREATE` Descriptor V2

syscall number仍为 `26`。V1 64-byte layout保持不变，继续隐式使用 caller process resource account并
把 caller设为 lifetime owner。Production init/registry必须使用 V2。

V2 layout，80 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0..63 | 64 | 与 V1 完全相同 |
| 64 | 8 | `resource_domain` |
| 72 | 8 | optional `lifetime_owner_process` |

规则：

- `resource_domain` 必须非零，并要求 `RESOURCE_DOMAIN_CREATE_ENDPOINT`。
- `lifetime_owner_process=0` 表示 endpoint 没有 process lifetime owner；它只由 capability/object refs
  和显式 shutdown控制。
- 非零 owner handle要求 target process `PROCESS_BIND_LIFETIME`，且目标必须处于 `INERT` 或
  `ACTIVE`。
- caller可以选择自身，但必须显式持有 self process capability及该 right；不存在“当前 process
  隐式特权”。
- owner relation在 endpoint capability publish前完成。owner `DYING` 赢得排序时不发布 endpoint；
  create赢得排序时 owner sweep必能观察并执行 destructive receive shutdown。
- owner只控制 lifetime shutdown，不获得 endpoint capability、SEND/RECEIVE authority或 resource
  charge ownership。
- owner relation不可 transfer；普通 endpoint capability COPY/MOVE不改变 owner。

V2 endpoint仍遵循 Phase 3 limits、FIFO、shutdown、waiter和escrow语义。Phase 4 不允许把 ENDPOINT
加入 attachment allowlist。

## 11. Production Init Bootstrap Block

### 11.1 创建边界

Production kernel boot在 scheduler开始普通 ring 3 workload前，通过可信 internal constructor创建：

1. root resource domain和 root factory capability。
2. init inert process。
3. init image、stack和一页 read-only bootstrap mapping。
4. init self process capability、initial thread self capability、root domain capability。
5. initial thread V2 context，`RDI=bootstrap_block_address`、`RSI=bootstrap_block_size`、FS base 0。
6. `thread_start`，作为 init 可运行的唯一提交点。

任一步失败都在启动阶段 fail-stop并打印阶段、errno和已回滚资源；不得启动一个缺少 root factory
或 self capability 的 degraded init。普通 production artifact不得依赖 integration payload、test helper
或硬编码内核指针。

### 11.2 Block Layout

Bootstrap block位于普通 user mapping，启动前由内核写入，随后只读+NX；它不是共享内核页。V1固定
128 bytes、8-byte aligned：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | magic `0x5a425354` (`ZBST`) |
| 4 | 2 | `version=1` |
| 6 | 2 | `flags` |
| 8 | 4 | `size=128` |
| 12 | 4 | `reserved0=0` |
| 16 | 8 | init process-self handle |
| 24 | 8 | initial-thread-self handle |
| 32 | 8 | root resource-domain/factory handle |
| 40 | 8 | optional debug-root handle |
| 48 | 8 | boot monotonic timestamp ns |
| 56 | 8 | boot generation |
| 64 | 8 | page size，V1为4096 |
| 72 | 8 | user virtual address minimum |
| 80 | 8 | user virtual address maximum exclusive |
| 88 | 8 | init audit cookie |
| 96 | 32 | `reserved1=0` |

Flags：

```text
DEBUG_ROOT_PRESENT = BIT(0)
```

普通 boot 的 debug handle必须为0且flag清零。debug boot mode可以安装独立 debug root，但 root factory
本身不包含 debug authority。

推荐初始 rights：

- process self：`CREATE_THREAD | MAP_MEMORY | INSTALL_CAPABILITY | INSPECT | WAIT | TERMINATE |
  BIND_LIFETIME` 加必要通用 rights。
- thread self：`START | INSPECT | TERMINATE` 加必要通用 rights；bootstrap进入用户态时 START已消费，
  保留该 bit只表示同一 stable mask，不允许第二次 start成功。
- root domain：全部 resource-domain factory rights加必要通用 rights。

## 12. Ring 3 Spawn Transaction

### 12.1 Authority

Loader/supervisor必须持有：

- child domain或受限 domain factory capability。
- 对新 process的 map/install/create-thread/wait/terminate/bind-lifetime rights。
- 将指定 bootstrap capabilities衰减并 derive/move到 child的 source authority。

Spawn service policy必须先验证 manifest、image source、argv/env bounds、requested capabilities和
resource budget，再开始创建 child。PID、路径、service name和caller提供的 handle数值不是授权。

### 12.2 Commit Protocol

```text
reserve spawn-service request state
    -> RESOURCE_DOMAIN_CREATE when a dedicated child domain is required
    -> PROCESS_CREATE_V2
    -> create/commit/map image, stack and bootstrap memory
    -> relocate only under RW+NX
    -> final protect + executable seal
    -> THREAD_CREATE V2 with args + FS base
    -> install process-self, thread-self and explicit bootstrap capabilities
    -> write and read-only seal the child bootstrap block
    -> final policy/authority/mapping revalidation
    -> THREAD_START                 single commit point
    -> publish child to supervisor/registry
```

`THREAD_START` 前任一步失败：

- child不得曾进入 ready queue或执行用户代码。
- loader关闭/撤销已安装到 child的临时 authorities，terminate inert child，并等待其 stable construction
  exit record。
- MOVE到 child且已提交的 capability不会自动回到 parent；spawn service必须在决定使用 MOVE前接受
  该语义。默认 bootstrap使用 DERIVE，只有显式 transfer policy使用 MOVE。
- child domain、memory objects、mappings、thread、cap slots和accounting回到基线。

`THREAD_START` 成功后：

- syscall成功返回即表示用户代码可能已经运行，不承诺透明 rollback。
- 后续 publication/enroll失败由 supervisor执行 terminate + `PROCESS_WAIT`，记录为 post-start
  failure。
- spawn response只在 supervisor已取得 process wait authority并记录 child identity后返回成功。

当前共享 `spawn_v1_transaction` backend在 `THREAD_START` 前通过
`PROCESS_INSPECT_V2` 固化 process identity，并支持以 revocable `CAP_DERIVE`
安装 process-self、thread-self和显式 source handle。production unauthorized-debug
probe使用同一 native-image parser和transaction，但其最小 child不读取bootstrap block，
因此该 probe请求零 bootstrap capabilities；这不改变共享transaction的self-capability
construction能力。

### 12.3 Spawn Service Descriptor

Spawn是 ring 3 protocol，不是 syscall。Phase 4 protocol完全不使用endpoint attachment。Client先通过
supervisor请求，把只读 `MEMORY_SLICE` 以现有跨表 `CAP_DERIVE` 安装到loader cap table；spawn request
只在bounded inline envelope中携带该loader-local handle。Loader完成一次kernel-owned snapshot后关闭
临时slice entry。不得把client-local handle直接发送给loader，也不能传 ENDPOINT/PROCESS/THREAD
object。

Spawn inline envelope固定32 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | magic `0x5a535057` (`ZSPW`) |
| 4 | 2 | protocol version `1` |
| 6 | 2 | opcode，V1 request为1 |
| 8 | 4 | `size=32` |
| 12 | 4 | `flags=0` |
| 16 | 8 | loader-local read-only memory-slice handle |
| 24 | 8 | request id |

Memory slice内容是V1 spawn descriptor fixed prefix，112 bytes，后接variable sections：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | total descriptor `size`，maximum 4096 |
| 4 | 2 | `version=1` |
| 6 | 2 | `flags=0` |
| 8 | 8 | `reserved0=0` |
| 16 | 8 | image source handle，loader-local |
| 24 | 8 | requested child-domain handle，0表示使用enrollment默认domain |
| 32 | 8 | entry point policy value，0表示从image metadata取得 |
| 40 | 8 | requested FS base，0表示loader分配TLS后填写 |
| 48 | 8 | construction absolute deadline ns |
| 56 | 8 | audit cookie |
| 64 | 4 | argv count |
| 68 | 4 | argv record offset |
| 72 | 4 | environment count |
| 76 | 4 | environment record offset |
| 80 | 4 | bootstrap capability count |
| 84 | 4 | bootstrap capability record offset |
| 88 | 4 | string bytes length |
| 92 | 4 | string bytes offset |
| 96 | 8 | process rights |
| 104 | 4 | process capability flags |
| 108 | 4 | `reserved1=0` |

String record固定8 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | offset into string byte section |
| 4 | 4 | byte length |

Bootstrap capability record固定32 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | loader-local source handle |
| 8 | 8 | requested rights |
| 16 | 4 | requested capability flags |
| 20 | 2 | operation：`DERIVE=1`、`MOVE=2` |
| 22 | 2 | stable expected object type，0表示不额外约束 |
| 24 | 8 | child bootstrap tag |

Variable sections必须8-byte aligned、位于112-byte prefix之后、互不重叠；空section的count/length和
offset都必须为0。String record范围必须完整位于string byte section，不要求NUL terminator。Image
source V1只接受read-only `MEMORY_SLICE`，其内容由loader按image格式解析；内核不解释。

V1 implementation limits：

| Resource | Limit |
|---|---:|
| argv entries | 64 |
| environment entries | 64 |
| argv+environment UTF-8 bytes | 由4096-byte total descriptor剩余空间决定 |
| explicit bootstrap capabilities | 32 |
| load segments | 32 |
| total spawn descriptor | 4096 bytes |
| construction deadline | service policy，默认10 s absolute monotonic |

字符串必须以 length-delimited UTF-8保存；内核不解释argv/environment。Loader拒绝 embedded NUL，
但不执行Unicode normalization。

## 13. Ring 3 Registry V1 Protocol

### 13.1 Deployment 与 Trust Boundary

V1 registry可以作为 trusted init binary内模块部署，但协议只能通过 endpoint和capability边界调用，
不得依赖跨模块裸指针。拆成独立 process时协议和 kernel ABI不变。

Registry不是内核授权系统：

- kernel只验证 capability、rights、owner binding和resource quota。
- registry执行名称、interface、version和caller policy。
- client知道名称不等于有权 connect。
- registry不接收或返回 endpoint attachment。

V1使用 enrollment 建立 caller identity。Supervisor在 spawn commit后向 registry登记：

```text
process identity
attenuated PROCESS_INSTALL_CAPABILITY capability held by registry
policy class
dedicated client control endpoint
```

普通 registry request通过该 dedicated endpoint到达。Registry worker/context把这个唯一endpoint映射到
enrollment record，从而确定caller；endpoint内核对象本身不新增sender identity metadata。Registry绝不
相信request内自报PID/process handle。

### 13.2 Name、Interface 与 Properties

Service key由 `(name, interface_id)` 组成：

- name长度 `1..96` bytes，只允许 ASCII `[A-Za-z0-9._/-]`。
- name不得以 `/` 开头或结尾，不得包含空 segment、`.` segment、`..` segment、连续 `/`。
- 大小写敏感，byte-for-byte比较。
- `interface_id` 是16-byte opaque stable identifier，不是 C string，不得全零。
- version是 `(major, minor)` 两个 `uint16_t`；major必须非零。
- properties最多8项，每项 key `1..24` ASCII `[a-z0-9._-]`，value `0..32` opaque bytes；key唯一且
  按byte升序存储，便于 canonical compare。

V1 connect只支持 exact name + exact interface + compatible version：provider major必须等于 requested
major，provider minor必须大于等于 requested minimum minor。Properties只支持 request中全部 exact
key/value匹配，不支持range、OR或通配。

### 13.3 Common Message Header

所有 registry request/reply/event都是 endpoint inline payload，最大256 bytes，不含attachment。较大的
publish/connect/watch/rescan输入使用预先安装到registry cap table的只读memory-slice descriptor；inline
message只携带registry-local slice handle。Common header：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | magic `0x5a524547` (`ZREG`) |
| 4 | 2 | protocol version `1` |
| 6 | 2 | opcode |
| 8 | 4 | total size |
| 12 | 4 | flags |
| 16 | 8 | request id |
| 24 | 8 | optional registry-local descriptor slice handle |

Header固定32 bytes。Reply/event的descriptor handle必须为0；无需descriptor的request也必须为0。
Request ID由client选择，registry原样返回；0允许但不具特殊授权语义。Unknown opcode返回protocol
status `NOT_SUPPORTED`，unknown flags返回 `INVALID_ARGUMENT`。

Opcodes：

```text
PUBLISH          = 1
PUBLISH_REPLY    = 2
UNPUBLISH        = 3
UNPUBLISH_REPLY  = 4
CONNECT          = 5
CONNECT_REPLY    = 6
WATCH_CREATE     = 7
WATCH_REPLY      = 8
WATCH_EVENT      = 9
RESCAN           = 10
RESCAN_REPLY     = 11
```

Protocol status：

```text
OK                 = 0
INVALID_ARGUMENT   = 1
NOT_AUTHORIZED     = 2
NOT_FOUND          = 3
ALREADY_EXISTS     = 4
NOT_SUPPORTED      = 5
RESOURCE_EXHAUSTED = 6
STALE_GENERATION   = 7
PROVIDER_DEAD      = 8
OVERFLOW_REQUIRED  = 9
INTERNAL_ERROR     = 10
```

Kernel errno不直接穿透为registry status；registry记录完整内部errno用于audit，但reply只返回稳定
protocol status。

Registry descriptor通用头为16 bytes，与syscall descriptor相同：`size/version/flags/reserved0`；最大
4096 bytes、8-byte aligned、一次snapshot、variable section规则也相同。所有request descriptor slice
必须只有MAP/read authority，不得包含write authority；registry snapshot后立即关闭临时entry。

Property record固定64 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 1 | key length `1..24` |
| 1 | 1 | value length `0..32` |
| 2 | 2 | `flags=0` |
| 4 | 24 | zero-padded key bytes |
| 28 | 32 | zero-padded value bytes |
| 60 | 4 | `reserved=0` |

Publish descriptor fixed prefix为192 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 16 | common descriptor header，`version=1` |
| 16 | 1 | name length `1..96` |
| 17 | 1 | property count `0..8` |
| 18 | 2 | major version |
| 20 | 2 | minor version |
| 22 | 2 | `reserved1=0` |
| 24 | 16 | interface ID |
| 40 | 96 | zero-padded name bytes |
| 136 | 4 | requested listener queue depth `1..64` |
| 140 | 4 | requested maximum inline bytes `1..256` |
| 144 | 4 | requested maximum queued inline bytes `1..16384` |
| 148 | 4 | `reserved2=0` |
| 152 | 8 | provider instance nonce |
| 160 | 8 | expected previous generation，首次发布为0 |
| 168 | 4 | property records offset |
| 172 | 4 | `reserved3=0` |
| 176 | 16 | `reserved4=0` |

Property records按64-byte stride存放；count为0时offset必须为0，否则offset必须8-byte aligned且不小于
192。Connect descriptor fixed prefix同样为192 bytes：name/interface/version/property字段和offset相同；
136处是requested endpoint rights，144处是requested capability flags `uint32_t`加4-byte reserved，
152处是minimum acceptable publication generation，160..191 reserved为0。

Watch-create descriptor固定160 bytes：16-byte header，offset16的name-prefix length，offset17的
interface-present flag，offset18..19 reserved，offset20的16-byte optional interface ID，offset36的
96-byte zero-padded prefix，offset132的watch flags `uint32_t`，offset136..159 reserved。V1 watch flags
只允许 `INCLUDE_EXISTING=BIT(0)`。

Rescan descriptor固定48 bytes：16-byte header，offset16 watch identity，offset24 snapshot cursor
（第一页为0），offset32 expected registry epoch，offset40 reserved=0。

所有reply以32-byte common header后接固定reply body：前4 bytes stable protocol status、后4 bytes
reserved=0。Publish reply再接generation、registry epoch、provider-local listener handle和provider-local
lease handle各8 bytes，总72 bytes；connect reply再接
client-local handle、generation、registry epoch各8 bytes及selected major/minor各2 bytes和4-byte
reserved，总72 bytes；watch reply再接watch identity、watch endpoint client-local handle、snapshot
sequence和registry epoch各8 bytes，总72 bytes。

Rescan reply固定88 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 32 | common header |
| 32 | 4 | status |
| 36 | 4 | `reserved0=0` |
| 40 | 8 | snapshot sequence |
| 48 | 8 | next cursor，结束时0 |
| 56 | 8 | client-local read-only result-slice handle，无record时0 |
| 64 | 4 | record count `0..16` |
| 68 | 4 | record stride，V1为192；count为0时也固定为192 |
| 72 | 8 | registry epoch |
| 80 | 8 | `reserved1=0` |

Publication snapshot record固定192 bytes，不含capability handle：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 1 | name length |
| 1 | 1 | property count |
| 2 | 2 | major version |
| 4 | 2 | minor version |
| 6 | 2 | state：`LIVE=1`、`REMOVING=2` |
| 8 | 16 | interface ID |
| 24 | 96 | zero-padded name |
| 120 | 8 | publication generation |
| 128 | 8 | provider instance nonce |
| 136 | 8 | registry global sequence |
| 144 | 4 | property count duplicated for bounded parser consistency |
| 148 | 4 | property table offset from start of result slice |
| 152 | 8 | registry epoch |
| 160 | 32 | `reserved=0` |

Result slice先放`record_count * 192` snapshot records，再按record顺序放各自property records；所有property
offset必须8-byte aligned并位于snapshot record array之后。Registry先把完整immutable result slice derive
到client cap table，再发送rescan reply；send失败时关闭client entry。它不通过attachment交付。

Watch event固定176 bytes，作为event endpoint inline payload：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 32 | common header，opcode=`WATCH_EVENT`，descriptor handle=0 |
| 32 | 2 | event type |
| 34 | 2 | remove reason，非REMOVED时0 |
| 36 | 1 | name length；OVERFLOW时0 |
| 37 | 1 | `reserved0=0` |
| 38 | 2 | major version；OVERFLOW时0 |
| 40 | 2 | minor version；OVERFLOW时0 |
| 42 | 2 | `reserved1=0` |
| 44 | 16 | interface ID；OVERFLOW时全0 |
| 60 | 96 | zero-padded name；OVERFLOW时全0 |
| 156 | 4 | `reserved2=0` |
| 160 | 8 | publication generation；OVERFLOW时0 |
| 168 | 8 | global sequence；OVERFLOW时为`overflow_from_sequence` |

### 13.4 Capability Handoff Without Attachments

Registry V1使用现有跨process `CAP_DERIVE`/`CAP_MOVE` construction path，不扩展endpoint attachment：

1. Enrollment使registry持有provider process的attenuated `PROCESS_INSTALL_CAPABILITY` capability和
   provider process identity；provider不获得向registry任意安装capability的authority。
2. `PUBLISH` 时registry使用`ENDPOINT_CREATE` V2创建listener和lease，resource domain由registry policy
   选择，两个endpoint的lifetime owner都设为provider process。
3. Registry把listener `RECEIVE|SHUTDOWN|CLOSE`和lease `SEND|SHUTDOWN|CLOSE` derive到provider cap table；registry
   保留listener `SEND|INSPECT|SHUTDOWN`和lease `RECEIVE|INSPECT|SHUTDOWN`。
4. listener固定禁止attachment和slice bytes；业务session negotiation只使用provider协议的inline消息。
5. connect成功时，registry从自己的listener source entry向enrolled client cap table derive attenuated
   capability。
6. `PUBLISH_REPLY`/`CONNECT_REPLY` 只返回已经安装完成的接收方local handle数值。

任何 message中的 handle都必须由接收方在明确的本地cap table语境中解释。不得把 provider-local
handle直接发给registry，也不得把registry-local handle直接发给client。

V1 publication只创建 ENDPOINT listener/session-factory capability；不发布memory、process、thread、
wait token或resource domain。该限制是registry protocol限制，不修改Phase 3 attachment allowlist。

### 13.5 Publish 与 Lease

`PUBLISH` body逻辑字段：

```text
name + interface + version + bounded properties
listener queue/inline limits
provider instance nonce
```

Publication lease使用普通 endpoint，不新增内核 lease object：

- registry通过 `ENDPOINT_CREATE` V2创建 depth=1、inline=0、attachments=0的 lease endpoint。
- lifetime owner设为 provider process。
- registry保留 RECEIVE|INSPECT；provider得到 SEND|SHUTDOWN。
- provider显式 `UNPUBLISH` 时registry先关闭publication gate，再shutdown lease both；provider death由
  owner binding触发destructive shutdown，registry worker的blocking receive返回`-EPIPE`。
- 普通`CAP_CLOSE`只放弃provider当前entry，不等于lease release；V1的显式lease release操作就是
  `UNPUBLISH`。未来若需要close-detectable lease，必须设计独立object，不能改变endpoint close语义。
- lease shutdown是publication removal的terminal signal，不传业务payload。

Registry只有在listener、lease、provider target slots、policy和record storage全部prepare完成后一次
提交provider handles和publication record。失败不消耗generation，不留下provider handle或可connect的
partial record。

Actor在single-owner串行区内先完成core commit，再发送成功reply。Publish prepare必须预检generation floor
和global sequence耗尽，使该owner不被打断时commit不再因资源条件失败。若已commit后reply send失败，actor
执行显式unpublish compensation：保留已消耗的generation floor，提交带新global sequence的REMOVED事件，
再撤销尚未交付的provider target branch并清理source handles。不得把generation倒退成“从未发生”。

Target branch在成功reply交付后仅剩本地staging source的`CAP_CLOSE`。Close失败是可重试cleanup debt：target
capability继续有效，已确认的publication/connect core状态不回滚，也不得对branch执行revoke。Prepare或reply
失败需要rollback时，必须先`CAP_REVOKE`再`CAP_CLOSE`；任一步失败都保留branch ownership和transaction/debt，
由actor后续`process_one()`/loop重试，不能关闭root source或清零状态伪装成功。

Registry V1状态机遵循single-actor contract：所有public API必须由同一registry actor串行调用，异步
capability安装、result构造和endpoint I/O只能发生在prepare与commit之间。实现提供owner assertion hook供
host/runtime在每次状态入口验证actor归属；hook不是锁，也不得用于放宽串行调用要求。Publish/connect每次
prepare分配不可复用incarnation，commit/abort同时核对slot与incarnation，禁止slot ABA命中新事务。

每个 service key维护不可回绕 `uint64_t next_generation`：

- 首次成功 publish generation=1。
- 每次成功 replacement/restart严格递增。
- failed publish不递增。
- 到达 `UINT64_MAX` 后该key永久拒绝新publish并进入diagnostic FAILED；不得wrap。

同key已有LIVE publication时，默认返回 `ALREADY_EXISTS`。Replacement只允许 supervisor policy明确
授权，且必须先把旧record标为REMOVING、阻止新connect，再发布新generation；旧session不变成新实例。

### 13.6 Connect

Connect流程：

```text
authenticate enrolled client session
    -> canonicalize and validate query
    -> select one LIVE publication under registry lock
    -> retain record/listener authority and generation
    -> release registry lock
	-> derive attenuated endpoint capability into client
	-> recheck record is same LIVE generation
	-> commit connect transaction while actor ownership is still exclusive
	-> reply with client-local handle + generation + selected version
```

若final recheck发现owner death、unpublish或replacement：撤销刚安装的target branch并返回
`PROVIDER_DEAD`或`STALE_GENERATION`。撤销失败时保留branch和transaction ownership作为cleanup debt，重试
成功前不得清零。不得把旧record的handle标成新generation。
状态机输出必须设置`rollback_required`并保留installed client-local handle；同时保留prepare阶段实际选择的
major/minor及attenuated rights/flags，使worker即使在final recheck失败后也能精确关闭entry并审计选择结果。

V1返回listener/session-factory endpoint，不替provider创建任意业务session。Client随后按provider协议
建立session。Provider restart创建新listener、新publication generation和新session；已有旧session继续
指向旧endpoint并最终按旧provider death语义关闭。

### 13.7 Watch、Overflow 与 Rescan

Watch按 exact name prefix + optional exact interface过滤。Registry为每个watch创建 dedicated event
endpoint：

- 当前固定内存实现queue depth 16。
- maximum inline bytes 256。
- attachments 0。
- lifetime owner为watcher process。
- registry持有SEND|INSPECT，watcher持有RECEIVE|SHUTDOWN。

Event types：

```text
ADDED    = 1
REMOVED  = 2
OVERFLOW = 3
```

每个event包含 service key、publication generation、registry global sequence和remove reason。Global
sequence是不可回绕 `uint64_t`；耗尽时registry停止修改并进入FAILED，不wrap。

Watch queue规则：

- registry mutation先提交record和global sequence，再尝试enqueue event。
- event queue full时，不阻塞registry mutation，不丢弃既有queued event去伪装连续历史。
- 每个watch维护 `overflow_pending`。首次无法enqueue普通event时，记录 `overflow_from_sequence`。
- queue出现空间后，下一条必须是唯一 `OVERFLOW` event；在其成功enqueue前不再enqueue普通event。
- watcher收到 `OVERFLOW` 后必须调用 `RESCAN`，丢弃其本地增量假设，并从snapshot建立新状态。
- `RESCAN_REPLY` 返回 snapshot sequence。之后只接受 sequence大于该值的增量event。
- watcher death由owner binding关闭event endpoint并删除watch；不依赖watcher主动cleanup。

V1当前实现rescan每页最多8条record，cursor是 registry生成的 opaque `uint64_t` snapshot cursor；cursor
绑定watch identity、owner identity和snapshot sequence，最多存活5秒。Cursor保存创建时完整、immutable的
record与properties，不保存publication slot。每页使用prepare/commit/abort；成功reply对应的cursor commit
一旦完成即不回滚。随后本地result branch close失败只形成cleanup debt，client slice保持有效、协议仍返回成功，
后续worker调用重试close。Reply尚未交付时的abort若revoke失败则保留branch与cursor transaction，重试成功前
不推进cursor。过期、不匹配或跨client使用返回`STALE_GENERATION`/`NOT_AUTHORIZED`，client从第一页
重试。当前固定内存实现最多同时保留4个snapshot cursor。

### 13.8 Restart 与 Registry 自身故障

Provider restart：

- supervisor必须等待旧process `DEAD`，旧owner-bound lease/listener已shutdown。
- 新process获得新process identity、新listener、新lease和新publication generation。
- registry不得复用旧client-local handles或把旧session重定向到新provider。

Registry module/service restart：

- registry state V1不持久化。
- restart生成新的 registry epoch；所有旧watch cursor和control session失效。
- providers通过supervisor重新enroll和republish，因此generation由supervisor保存的 per-key generation
  floor继续递增，不能因registry重启回到1。
- 若supervisor没有可验证的generation floor，必须拒绝声称连续恢复，启动新的service namespace epoch；
  client必须全量rescan/reconnect。

Registry crash-loop、backoff和degraded policy属于init/supervisor，不进入kernel。
Registry一旦因sequence、generation、watch/cursor identity或transaction incarnation耗尽进入FAILED，所有
后续状态操作都由统一状态门拒绝且identity不回绕。Cursor expiry和supervisor restart deadline使用饱和加法；
指数backoff按`min(base * 2^attempt, maximum)`精确饱和，包括奇数maximum。

## 14. Limits

Wire ABI limits：

| Resource | Limit |
|---|---:|
| syscall descriptor | 4096 bytes |
| registry inline message | 256 bytes |
| service name | 96 bytes |
| interface ID | 16 bytes |
| properties | 8/publication |
| property key/value | 24/32 bytes |
| spawn argv/env aggregate | 必须完整包含在4096-byte total descriptor内 |

初始实现级 hard limits，不是永久wire ABI：

| Resource | Limit |
|---|---:|
| child domains/root domain | 由resource-domain quota决定 |
| processes/domain | 由resource-domain quota决定 |
| threads/process | 由resource-domain quota决定 |
| publications | 16 |
| publications/provider | 16（受全局上限约束） |
| watches | 8 |
| watches/client | 8（受全局上限约束） |
| watch queue | 16 events |
| snapshot cursors | 4 |
| concurrent connect transactions | 16 |
| enrollment dispatch without waitset | ready前固定同步一次处理一个enrollment |
| supervisor poll work per call | 固定budget，由caller提供且不创建无界worker |

超过wire field能力返回 `-ERANGE` 或registry `INVALID_ARGUMENT`；超过policy quota返回 `-EDQUOT`/
`RESOURCE_EXHAUSTED`；固定table/ring耗尽返回 `-ENOSPC`；allocator失败返回 `-ENOMEM`。实现不得通过
无界链表、每请求永久thread或busy polling绕过limit。超过64个publication lease时，V1 registry必须
拒绝新publish，等待Phase 6 waitset后再提高，而不是创建无界worker。

### 14.1 Phase 4.1 Production 完成边界

- production init、QEMU integration共用freestanding runtime、native image parser、spawn transaction、
  registry actor和supervisor runtime；kernel service isolation静态Gate禁止production kernel/service引用
  integration harness actor/backend。
- 每个registry enrollment由request和reply两个单向endpoint组成。inline request携带descriptor token，
  actor只接受enrollment中预登记的token/slice，映射后复制到私有snapshot，再执行publish/connect等解析。
- production ready闭环覆盖provider/client spawn、publish/connect、provider death withdrawal、nonblocking
  process inspect/wait、generation 2 republish和old session no redirect。
- supervisor terminate/wait/unenroll/close及registry target/source branch rollback允许形成有界、可重试
  cleanup debt；已提交publication/connect不因staging close失败回滚，未交付branch则保持ownership直到
  revoke/close补偿完成。
- watch/overflow/rescan core、wire codec、immutable snapshot/result-slice和host worker prepare/commit/abort
  在该检查点已完成。当时的production ready smoke没有实际发送`WATCH_CREATE`/`RESCAN`，所以该smoke不构成production
  watch/rescan端到端证据。
- Phase 4.1检查点没有waitset。固定同步调度与worker上限是当时的production约束；增加公平多enrollment、watch或
  lease multiplex必须以Phase 6 waitset为前置Gate。
- 该检查点的host test count为`28/28`，QEMU integration表为`52 tests`。这些历史dirty软件/QEMU事实不宣称
  非OVMF或真机硬件验证。

## 15. Error 与 Terminal Mapping

Kernel API主要结果：

| Condition | Result |
|---|---|
| nonblocking process尚未DEAD | `-EAGAIN` |
| deadline获胜 | `-ETIMEDOUT` |
| wait token cancel获胜 | `-ECANCELED` |
| process/domain/owner closing | `-EPIPE` |
| authority revoke | `-EKEYREVOKED` |
| wrong object type/version/flags/reserved | `-EINVAL/-EPROTONOSUPPORT` |
| rights不足 | `-EPERM` |
| unsupported ABI identity | `-ENOTSUP` |
| identity/generation即将回绕 | `-EOVERFLOW` |
| implementation hard maximum | `-ERANGE` |
| policy quota | `-EDQUOT` |
| slot/ring/table容量 | `-ENOSPC` |
| allocation | `-ENOMEM` |
| user descriptor/result mapping | `-EFAULT` |

并发terminal event不设静态优先级；第一个成功完成formal wait terminal CAS的事件获胜。唯一同步优先
规则是：调用时目标已经 `DEAD` 的可交付record优先于恰好到期deadline。

## 16. Locks、Publication 与 Teardown

新增建议rank：

```text
registry userspace lock                 ring 3 only
process/endpoint wait source            5
deadline queue                          7
scheduler                              10
resource_domain                        15
process.state                          20
address_space.lifecycle               25
memory_object                         30
address_space.page_table              40
futex range                           45
capability.derivation                 60
capability.table                      70
```

要求：

- domain lock只保护quota、reservation、child relation和state，不在锁内分配、user-copy、schedule、
  capability subtree traversal或object destructor。
- owner binding需要 `resource_domain -> process.state -> endpoint` 的prepare顺序；复杂 endpoint
  shutdown在detach owner registry后于锁外执行。
- process exit在 `state_lock` 内冻结exit record并关闭new-operation gate，在锁外终止wait、endpoint和
  address space；`PROCESS_DEAD`发布前全部owner-bound relation已逻辑detach。
- `PROCESS_WAIT` registration不得让process无法进入DEAD。Waiter持有稳定operation/object ref，但
  process finalizer不能等待waiter释放该ref才能发布DEAD；物理free仍由strong ref保护。
- domain teardown不能等待由其对象last-put路径才能解除的charge同时持有domain lock。
- registry不得在自身record lock内执行blocking endpoint syscall、跨process derive/move、allocator
  slow path或provider protocol。
- publication/connect/watch均使用prepare -> revalidate -> commit；失败清理在registry lock外关闭临时
  handles/endpoints。

Teardown顺序：

```text
process DYING + stable primary exit record
    -> stop new cap installs/factory owner binds
    -> terminate threads and waits
    -> detach and shutdown owner-bound lease/watch/listener endpoints
    -> drain address space and mappings
    -> destroy capability table and release domain charges
    -> publish PROCESS_DEAD + immutable final exit record
    -> wake PROCESS_WAIT registrations
    -> deferred physical release after last strong ref
```

## 17. Static Assert 计划

公共头文件实现时至少加入：

- syscall `35..39` 数值 assertions，且 `FUTEX_WAKE==34`。
- `KOBJECT_TYPE_RESOURCE_DOMAIN==7`、`KOBJECT_TYPE_LAST==7`。
- rights bit `38..42` 与既有mask互不重叠，`PROCESS_START_RESERVED==BIT(18)`保持不变。
- 所有 descriptor/record 的 `sizeof`、`_Alignof==8` 和本文列出的每个关键 `offsetof`。
- `THREAD_CREATE_V1_SIZE==72`、V2 size `96`，V1 prefix offsets不变。
- `ENDPOINT_CREATE_V1_SIZE==64`、V2 size `80`，V1 prefix offsets不变。
- bootstrap magic、size、version和handle offsets。
- exit reason/flags、registry opcode/status/event type的稳定数值。
- spawn/registry common header、request descriptor、property/bootstrap/string records和全部reply body的
  size/offset assertions；所有inline message `<=256`。
- implementation limit与field width关系，例如watch queue `<=UINT32_MAX`、property count适配wire count。
- Linux-compatible errno assertions继续覆盖本阶段使用的全部errno。

Hosted ABI test必须独立包含public header并编译这些 assertions，避免只在kernel translation unit中因
packing选项偶然通过。禁止使用 `#pragma pack` 修正错误layout；字段顺序和显式reserved padding必须
自然得到目标布局。

## 18. 实施顺序

1. 在 clean `b687b98` 上完成本文和roadmap同步，确认无编码冲突。
2. 扩展 resource account为capability-visible domain，完成quota reservation和fault injection。
3. 增加 object type、rights和syscall 35；实现 child domain create/inspect内部基础。
4. 实现 `PROCESS_CREATE_V2`，关闭production路径对legacy syscall 9的依赖。
5. 实现稳定exit record、process wait source和syscall 37。
6. 实现 `THREAD_CREATE` V2、FS base context switch和initial arguments。
7. 实现 `ENDPOINT_CREATE` V2 optional owner/domain transaction。
8. 实现production init image/bootstrap block，不复用integration test payload。
9. 实现ring 3 spawn rollback/commit和supervisor wait/restart。
10. 实现registry enrollment、publish/lease、connect、watch/overflow/rescan和generation floor。
11. 完成aggregate Gate，归档clean milestone snapshot。

## 19. Phase 4 V1 测试 Gate

### 19.1 ABI 与 Validation

- syscall/object type/rights/descriptor/registry wire static assertions全部通过。
- unknown version/flags、non-zero reserved、short/oversize descriptor、unaligned pointer和overflow均返回
  指定错误。
- ring 3 实际调用 syscall 38/39，验证 monotonic 非负不回退、inspect authority/layout、旧 syscall 22、
  reserved/alignment/version错误以及 copyout fault 后重试。
- legacy syscall `0..34` 和 Phase 3 aggregate Gate无回归。
- `THREAD_CREATE` V1 binary仍得到FS=0、initial args=0；V2参数和FS base在1/2/4/8 CPU切换后保持。
- `ENDPOINT_CREATE` V1 owner/account语义不变；V2 zero owner确实不因creator death自动shutdown。

### 19.2 Domain 与 Factory

- 无domain capability、wrong right、revoked domain不能create。
- concurrent domain close vs reservation只有完整commit或完整abort。
- process/endpoint allocation、cap slot、owner bind各阶段fault injection后usage回到基线。
- child quota不能扩大parent委派，identity/generation不复用不回绕。
- legacy process create不能从production ring 3绕过factory authority。

### 19.3 Exit 与 Wait

- normal exit、external terminate、user fault、last-thread和construction abort得到正确stable record。
- primary reason只冻结一次，secondary flags不覆盖primary fields。
- wait immediate、nonblocking、timeout、cancel、close、move、revoke、target death只有一个terminal结果。
- 多waiter和重复wait读取相同record；copyout fault后可重试且record不丢失。
- waiter存在不阻止target进入DEAD，target kobject只在最后ref后释放。
- owner-bound endpoint shutdown在PROCESS_WAIT成功返回前已经逻辑完成。

### 19.4 Init 与 Spawn

- production init从非测试artifact启动，bootstrap page只读+NX，magic/version/handles正确。
- normal boot没有`DEBUG_ROOT`；debug boot只增加独立debug handle，不扩大factory rights。
- spawn在每个prepare阶段注入失败，child从未运行，page/object/cap/domain charge回到基线。
- `THREAD_START`前final mapping/context/FS验证失败不激活process。
- start成功后立即并发terminate仍产生唯一exit record，无半发布supervisor/registry record。
- DERIVE与MOVE bootstrap policy分别验证，MOVE提交后失败不伪造authority回滚。

### 19.5 Registry

- 非enrolled client、自报PID/handle、invalid name/interface/property被拒绝。
- publish listener/lease任一步失败不产生visible record或generation gap。
- provider death、显式UNPUBLISH和registry撤销publication使新connect失败并产生REMOVED event。
- connect derive与concurrent unpublish/restart竞争时，不泄漏client handle、不把旧handle标成新generation。
- restart后generation严格增加，旧session仍指向旧instance并按旧owner death关闭。
- watch FIFO、queue full、单一OVERFLOW、rescan cursor、cursor expiry和post-rescan sequence正确。
- registry不发送或接受任何endpoint attachment；Phase 3 attachment allowlist仍只有MEMORY_SLICE。
- registry/provider/supervisor crash和restart后所有temporary handles、workers、watch endpoints、leases和
  cursor storage回到limit内。

### 19.6 Aggregate

- hosted unit tests、Debug/Release build、QEMU integration全部通过。
- deterministic interleaving覆盖domain close/create、owner death/create、process DEAD/wait arm、connect/
  unpublish和watch overflow。
- Release完整registry至少100轮，`ZERO_QEMU_REQUIRE_NO_SKIPS=1`。
- 1/2/4/8 CPU matrix无double wake、lost publication removal、stale handle命中或accounting leak。
- fault injection覆盖allocator、cap slot、domain reservation、copyin/copyout、deadline、endpoint create、
  derive/move和registry record allocation。
- aggregate前后buddy pages、kobject counts、cap entries、domain usage、waiters、deadlines、registry
  records和worker counts回到各自基线。
- 在最终工作树运行 `git diff --check`；正式里程碑另按phase workflow从clean commit生成snapshot。

## 20. Review 结论

Phase 4 V1 的内核职责止于resource/factory authority、精确construction参数、stable exit wait、可选
owner-bound endpoint和production init bootstrap。Spawn原子性由ring 3在唯一`THREAD_START`提交点周围
组织；registry的名称、policy、generation、watch和restart全部留在ring 3。V1不通过新增内核spawn/
registry syscall或扩大endpoint attachment类型来绕过这些边界。

Phase 4.1 clean commit `3fd9aca32dc7d19fbc4c8654fce2c9d959df52f2`已满足shared runtime/native image/spawn、production registry actor和supervisor
lifecycle完成边界，并形成对应milestone验证证据；这不等于stable ABI promotion。Production watch/rescan真实
smoke、waitset并发扩展和真机硬件证据不包含在该完成声明中。
