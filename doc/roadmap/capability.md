# Kernel Object 与 Capability

本文记录 Zero 的 kernel object identity、per-process capability space、handle、rights、delegation、transfer、revocation 和 object lifetime 约定。

KARCH-005同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-006同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-009同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-010同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

## Per-Process Capability Table 与 Handle

状态：`CONFIRMED`

### 决定范围

本决策确定 capability table 的 process 归属、用户 handle 表达的信息和 lookup 的可信数据来源，不决定：

- slot 与 generation 的具体位宽。
- capability table 的 radix tree/array/slot allocator 实现。
- rights bit 的具体分配。
- copy、move、derive 和 revoke 的事务协议。
- generation 回绕的最终处理。
- handle `0` 是否保留为 invalid。

### 决策

- 每个 process 拥有独立 capability table/capability space。
- 用户态 capability handle 是 process-local 64-bit scalar。
- handle 只编码定位和 stale detection 所需的 `slot + generation`。
- 同一个数值 handle 在不同 process 中没有全局相同含义。
- PID/TID、kernel object address、device ID、port number 和 physical address 都不能替代 capability handle。

概念格式：

```text
cap_handle_t
    slot
    generation
```

内核 cap table entry 至少保存：

```text
object reference
object type
rights
entry flags
generation
optional parent/revocation metadata
```

以下数据不由用户 handle 授权：

- object pointer。
- object type。
- rights。
- transferable/delegatable state。
- parent lease/revocation state。
- target generation，例如 device claim 或 debug target generation。

用户 descriptor 可以声明“期望的 object type”或“希望 delegated rights”，但内核必须从 cap table entry 读取真实 type/rights，并验证用户请求是其子集。

### Lookup

基本 lookup：

```text
decode slot + generation
    -> validate slot exists in current process cap table
    -> acquire/stabilize cap entry
    -> compare entry generation
    -> validate entry is occupied and active
    -> validate object type expected by syscall
    -> validate requested rights subset
    -> validate entry/parent/object revocation state
    -> acquire operation-safe object reference
    -> perform operation
```

lookup failure必须稳定区分或映射为明确错误：

```text
invalid slot
stale generation
closed/revoked capability
wrong object type
insufficient rights
object/peer dead
```

具体 errno 映射以后确认，但不能因 lookup 失败访问空 object pointer 或新复用对象。

### Slot Reuse

- capability close 后，slot 可以以后复用。
- slot 每次进入新的 capability incarnation 时必须改变 generation。
- 旧 handle 在 slot 复用后必须因 generation mismatch 稳定失败。
- generation 不能由用户指定或重置。
- slot allocator 不得在 entry 尚有并发 lookup/reference 时复用该 slot。
- generation 回绕不能静默让极旧 handle 重新命中新 capability；具体位宽和 quarantine/retire policy 后续确认。

### 采用原因

- per-process table 保证 handle 猜测只在本 process authority namespace 内发生。
- slot 使 lookup 高效并支持有界 table/quota。
- generation 防止 close/reuse ABA，使 stale handle 不会访问新 object。
- rights 和 type 只存在内核 entry，避免用户伪造 handle bits 扩权。
- 64-bit scalar 可以直接通过已确认 syscall register ABI 和 IPC payload 传递。
- object reference 与 handle 分离，允许 queued message、debug lease 和内部 operation 独立持有对象生命周期。

### 不采用的方案

不采用仅使用 slot index 且依靠延迟复用降低 stale 风险。

主要原因：

- 无法从协议上保证旧 handle 不命中新 object。
- 高 churn capability workload 最终仍会复用 slot。
- 延迟时间不是安全边界，也难以与并发 lookup 协调。

不采用把 rights/type 作为可信 handle bit。

主要原因：

- 用户可以修改 scalar bits。
- copy/attenuation/revocation 后 handle 中缓存信息容易过期。
- syscall 仍必须读取 table entry 验证，编码没有授权收益。
- object type 与 rights 演进会被固定 handle layout 绑死。

### 实现不变量

- capability authority 只能来自 current process cap table 中有效 entry。
- handle 不能直接解引用为 kernel pointer。
- 每次 lookup 都必须验证 generation。
- 每次 operation 都必须验证真实 object type 和 requested right。
- user-supplied rights 只能表示请求子集，不能覆盖 entry rights。
- live derivation node持有有效object strong reference；entry只记录node当前位置和本地
  rights/flags。清除entry后，node在仍有children、dependency或detach owner时继续存活。
- slot 在并发 lookup 未稳定完成前不得复用。
- close/revoke 与 operation start 的竞争必须由原子 entry state 决定唯一结果。
- stale handle 永远不能命中复用 slot 中的新 capability incarnation。
- process DYING 后不得安装新的普通 capability。
- process teardown 必须关闭全部 entries 并释放 object references。
- capability handle 只在所属 process 中有意义；跨 process 传递必须由内核执行正式 transfer/derive。
- syscall、IPC 或日志不得把 raw cap entry/kernel address 暴露给用户态。

### 专题影响

- `execution.md` 的 process 拥有 capability table，并在 DYING 后禁止新安装。
- `entry-abi.md` 将 capability handle 作为 64-bit syscall scalar，但 dispatcher 必须 lookup/validate。
- `memory.md`、`device.md` 和 `debugging.md` 的所有 authority 都以不同 object type 的 cap entry 表达。
- `ipc.md` 的 capability attachment 需要在发送/接收 table 之间事务化安装。
- `observability.md` 可以使用独立 debug ID 描述 object，不能打印 raw pointer 作为 handle。
- `testing.md` 需要覆盖 stale handle、wrong type、rights forgery、slot reuse 和 concurrent close/lookup。

### 未决问题

- cap table 是否分层以支持稀疏大 slot namespace。
- lookup 返回 `-EBADF`、`-ESTALE`、`-EPERM`、`-EKEYREVOKED` 等错误的精确规则。
- entry flags 中 transferable、inheritable、revocable、lease-bound 等如何表达。

## Capability Handle 的 32+32 布局

状态：`CONFIRMED`

### 决定范围

本决策确定 64-bit capability handle 中 slot/generation 位宽、零值保留和 generation 回绕策略，不决定：

- C bitfield/shift helper 的具体命名。
- cap table 的内存布局。
- slot allocator 的 free-list 策略。
- process capability quota 的默认数值。
- 用户日志中 handle 的格式化方式。

### 决策

capability handle 使用固定 32+32 布局：

```text
63                         32 31                          0
+----------------------------+----------------------------+
|       generation: 32       |          slot: 32          |
+----------------------------+----------------------------+
```

概念编码：

```c
handle = ((uint64_t)generation << 32) | slot;
```

约定：

- slot `0` 永久保留，不分配给 capability entry。
- generation `0` 永久保留，不用于有效 capability incarnation。
- handle `0` 永久表示 invalid/no capability。
- 新 slot 的首个有效 generation 从 `1` 开始。
- slot 每次被安装为新的 capability incarnation 时使用新的非零 generation。
- generation 的编码字段为 32-bit，但有效值不超过 `INT32_MAX`，保证 handle 的 bit 63
  为 0，满足 syscall 非负成功值约定。
- generation 到达 `INT32_MAX` 后，不允许继续增长或回绕到 `1`。
- generation 无法继续递增时，永久 retire 该 slot；该 process 生命周期内不再复用。
- cap table implementation 必须能区分 FREE、OCCUPIED 和 RETIRED slot。

解码 helper 必须使用 shift/mask，不使用 compiler-dependent packed C bitfield 作为公共 ABI 定义。

### 采用原因

- 32-bit slot 提供每 process 最多约 42 亿逻辑 slot，远超合理 capability quota。
- 31-bit 有效 generation 在正常使用中仍极难耗尽；配合 retirement 提供确定的无回绕
  语义，并避免与负 errno 返回范围冲突。
- 高低各 32 位便于调试、原子读取和跨语言 runtime 实现。
- handle 0 可自然用于 optional capability 字段和初始化状态。
- 固定布局不编码 type/rights，为后续 object/rights 演进保留空间。

### 不采用的方案

不采用更大的 slot、较小 generation 布局。

主要原因：

- 单 process 不需要超过 2^32 slot。
- 较小 generation 更容易因高 churn slot 复用而耗尽。
- capability quota 会远早于 slot namespace 限制资源使用。

不采用 generation 回绕后继续复用 slot。

主要原因：

- 极旧 stale handle 可能重新匹配相同 slot/generation。
- 时间隔离或概率假设不能替代确定的 stale-handle safety。
- retire 单个耗尽 slot 的成本远低于错误 authority revival 风险。

### 实现不变量

- `handle == 0` 必须在所有 capability syscall 中稳定视为 invalid，除非某参数明确允许 optional no-capability。
- slot 0 和 generation 0 不得出现在有效 cap entry。
- encode/decode helper 必须检查非零 slot/generation。
- 新 capability installation 不得使用 entry 当前或历史 incarnation 的同一 generation。
- generation 更新和 entry occupation 必须在 cap-table synchronization 下原子提交。
- RETIRED slot 永不返回 free list。
- process teardown 可以释放 retired slot metadata，但不能在同 process 生命周期中使旧 handle 命中新对象。
- cap quota 必须限制实际 OCCUPIED entries；retired-slot accumulation 还应有诊断/防滥用策略。
- user-provided 64-bit handle 即使 slot/generation 数值合法，也必须执行完整 table lookup 和 rights validation。
- handle layout 是用户 ABI；修改需要显式 ABI version，不可随内部 table 实现变化。

### 专题影响

- `entry-abi.md` 可以把 handle 作为单一 64-bit syscall 参数。
- `ipc.md` 的 capability attachment 和 serialized local handle 使用明确 64-bit 表达，但跨 process transfer 必须安装新 handle。
- `debugging.md`、`device.md` 的 generation 仍可有各自 object generation，不能与 cap-slot generation 混为一谈。
- `testing.md` 需要覆盖 zero handle、slot 0、generation 0、close/reuse、near-wrap 和 retired slot。
- `observability.md` 可以显示 slot/generation，但不能把 handle 当全局 object identity。

### 未决问题

- retired-slot accumulation 的 process-level hard limit 和错误。
- cap table 稀疏层级是否按 slot 高位分配。
- kernel internal handles 是否复用相同编码，还是只使用 object references。
- optional capability 字段统一用 handle 0，还是 descriptor 中另设 present flag。

### Phase 2 编码补充

- 当前内部 table 只开放 `CAP_TABLE_MAX_SLOTS=1024`，默认 occupied quota 为 256；32-bit slot
  是当前实验handle编码，不表示已经建立稳定基线。替换内部radix层级可以保持当前编码而不改变用户可见行为；若改变编码，必须按当时有效的
  ABI生命周期规则审计和换代。
- process rights 命名空间中的 bit 18 和历史 `PROCESS_START` syscall 编号永久保留；前者不能作为
  process authority 授予，后者作为低位 tombstone 返回 `-ENOSYS`。rights 是 object-local，其他对象
  类型可在自身 epoch 中独立使用数值 bit 18。
- thread V1 control rights 是 START、SUSPEND/RESUME、TERMINATE 和 INSPECT。该划分已进入 syscall
  ABI 测试，不再是未决设计。
- 当前 table 不单独维护 retired-slot 计数器；slot 达到 generation 上限时会立即进入
  `CAP_SLOT_RETIRED`，reserve 永不复用。计数、告警和 process-level hard limit 仍属于未来
  observability/abuse-control，不影响 stale-handle 正确性。

## Capability 的事务化操作与 Rights Attenuation

状态：`CONFIRMED`

### 决定范围

本决策确定 capability close、duplicate、derive/copy、move 和 revoke 的基础语义，以及跨 process/table 安装的原子性要求，不决定：

- syscall 和 IPC attachment 的具体 descriptor。
- 每种 object type 的 rights bit。
- revoke 是只撤销单 entry 还是递归派生树；下一议题确认。
- target process capability 所需的安装 rights。
- capability inheritance/exec policy。

### 决策

基础 capability 操作包括：

```text
close
duplicate
derive/copy-to-target
move-to-target
revoke
```

#### Close

- close 使当前 process 的指定 cap entry 不再可用于新 operation。
- close摘除当前entry location；只有node满足prune条件时才释放node持有的object reference。
- close 不等于销毁 object；object 由所有 references 的总生命周期决定。
- close 与正在开始的 operation 竞争时，由 entry synchronization 决定 operation 获得稳定 reference 或返回 closed/stale。

#### Duplicate

- duplicate 在同一 process cap table 中创建新的 slot/incarnation。
- 新 entry 引用同一个 object。
- requested rights 必须是 source rights 的子集。
- requested entry flags 不能比 source 更宽，例如不可从 non-transferable duplicate 出 transferable。
- source entry 保持有效。

#### Derive / Copy to Target

- derive/copy 在目标 process cap table 中安装新的 capability。
- 新 capability 可以有更少 rights、更严格 flags、更短 lease/expiry 或更窄 object-specific范围。
- 新 capability 不能获得 source entry 没有的 authority。
- source entry 保持有效。
- 跨 process copy 必须验证 caller 同时拥有 source delegation authority 和 target cap-space installation authority。

#### Move to Target

- move 把 source capability 的 authority 原子转移到目标 process 新 entry。
- move成功后source slot保留本generation的stale终止语义，target获得自己的slot generation；
  derivation node identity和`authority_incarnation`保持不变，旧source handle失效。
- move 失败时 source capability 必须保持原样有效。
- move 不能通过失败/重试产生两个成功 target entries。
- move 可以同时 attenuation；目标 rights/flags 不得比 source 更宽。

#### Revoke

- revoke 使指定授权及其确认范围内的派生授权失效。
- revoke 与 close 不同：close 只放弃当前 entry；revoke 是 authority owner 主动收回已发放权限。
- revoke 必须影响内核可信 entry/derivation state，不能依赖持有者自愿关闭。
- revoke 具体递归范围和 parent-child derivation model 下一议题确定。

### Rights Attenuation

所有 duplicate、derive 和 move 都遵守：

```text
new_rights subset_of source_rights
new_scope subset_of source_scope
new_expiry <= source_expiry
new_flags no_more_permissive_than source_flags
```

对于 object-specific authority：

- PIO/MMIO resource range 只能缩小。
- process/thread control rights 只能减少。
- debug target 和 generation 不能替换为其他目标。
- memory object slice/execute/seal authority 不能凭 transfer 扩大。
- device member capability 不能脱离 parent claim group/generation。

内核不能相信用户 descriptor 中声明的 source rights；必须从 source cap entry 读取真实 rights，再计算 requested subset。

### 跨 Table 事务

跨 process copy/move 的推荐提交顺序：

```text
validate source handle/type/rights/state
validate target process/cap-space install authority
validate requested attenuation
reserve target quota
reserve target slot/generation
acquire object and parent/lease references
prepare target entry, not yet visible

atomic commit:
    publish target entry
    if move, invalidate/close source entry

release locks/references
return target handle through trusted result path
```

任何 commit 前失败：

- 释放目标 reservation。
- 释放临时 references。
- 不改变 source entry。
- 不留下半可见 target entry。

commit 后即使用户 output buffer 无法写回，也不能简单撤销已完成 transfer。具体 syscall 应使用返回寄存器、
completion/immutable result、预留接收slot，或在commit前prepare有界非失败output transaction，使用户可观察
结果与commit对齐。普通`copy_to_user`不能位于不可逆commit之后。

对于Endpoint/Call这类同时返回future handle和payload的有界receive，当前确认模式为：

```text
build complete kernel result
    -> reserve lookup-invisible target entries
    -> prepare fallible accounting relocation tickets
    -> prepare stabilized RAM output transaction
    -> enter capability/message commit exclusion
         finish all fallible validation
         publish complete output through non-failing precommit callback
         install entries and dequeue without failure
    -> release exclusion
    -> release output stabilization
    -> return success
```

Future handle bytes可以被shared alias提前观察，但在state commit前仍不可lookup。Kernel不承诺user memory和
kernel state具有单一全局原子瞬间；它保证所有可恢复错误发生在output publish前，publish后state commit不可失败。
Fitting receive任意错误返回保持descriptor不变。更大、可重复读取、跨caller恢复或不能接受锁内有界copy的
结果使用immutable result/completion object，不扩大普通用户buffer事务承诺。精确内部契约见
`doc/implementation/user-output-transaction.md`。

MOVE authority跨resource account时，现有`resource_account_transfer()`不能直接留在publish后的commit路径。
Capability receive必须在precommit前准备有界transfer ticket：只reserve target-exclusive hierarchy delta，
不临时双计共享ancestor；abort释放reservation，commit消费ticket并执行不可失败source-exclusive debit。COPY
继续使用target slot charge。Ticket ownership、account references和depth必须由capability transaction持有。

IPC capability attachment 使用同一事务原则，但与 message enqueue 作为一个更大的原子提交：不能出现 capability 已移动而 message 未入队，或 message 入队但 attachment 未安装。

### Phase 3 Message Escrow 补充

状态：`CONFIRMED`

Phase 3 endpoint attachment 需要内核内部 batch prepare/reserve/commit/abort，并允许 capability
lineage node 位于 message escrow。一个 node 任意时刻只有一个有效 location：

```text
NOWHERE
TABLE(table, slot)
ESCROW(message, attachment index)
```

- COPY 在 source 下创建 attenuated child，并在 send commit 时放入 escrow。
- MOVE 不创建平行 authority，在 send commit 时从 source TABLE 原子迁移到 ESCROW。
- send commit 前失败不改变 source；source invalidation 和完整 message publish 是同一线性化点。
- receive 先预留不可 lookup 的 target slots并确定 future handles；ESCROW 到 receiver TABLE、全部
  target entry publish 和 message dequeue 是同一线性化点。
- receive output fault或 target quota failure发生在 commit 前时，message 保持在 queue head。
- endpoint shutdown/discard 关闭 escrow authority；已成功 MOVE 的 authority不退回 sender。
- blocking wait 不跨 sleep保留 cap reservation、escrow half-state或 user descriptor。
- blocking operation 需要稳定 authority guard；revoke 必须能结束依赖该 lineage 的无限 wait。

精确内部 API 名称和数据结构不属于用户 ABI，但必须证明 prepared entry不可 lookup、abort资源
闭合和 multi-attachment all-or-nothing。历史阶段 API 设计见 `doc/abi/checkpoints/phase3-v1.md`。

### Escrow Ownership 收敛 Gate

状态：`IMPLEMENTED`

当前Endpoint attachment已经迁移到capability层拥有的opaque、引用计数`cap_escrow`。Transport不再内嵌
capability record，lineage node和target reservation也不再反向指向Endpoint message或caller receive storage。

当前实现满足：

- transport只保存`cap_escrow`引用，不暴露或内嵌capability record布局。
- derivation node不得反向保存指向endpoint/message storage的裸指针。
- revoke、discard、reserve-receive和install通过单向escrow API完成。
- transport publication callback不得在全局derivation lock下执行可能失败或获取未知锁的操作。
- accounting provenance和MOVE transfer reservation由escrow/accounting ticket拥有，不扩散到transport。

该重构没有改变Experimental Endpoint epoch 1 descriptor。它只关闭ownership前置Gate；第二种transport、
attachment类型扩展、异步receive reservation或多跳转发仍需各自的语义、cycle和ABI评审。

### Owner-Death Lifetime Anchor

状态：`IMPLEMENTED`

通用`lifetime_anchor`/`lifetime_subscription`已经实现并由Endpoint和Experimental Device claim共同使用：

- process只发布anchor death，不认识每一种被绑定对象类型。
- concrete object通过subscription定义shutdown/detach policy。
- capability transfer与lifetime binding保持正交，转移handle不自动改变owner。
- process teardown不得重新增长`owned_endpoints/owned_notifications/owned_*`式类型列表。
- death callback可返回cleanup debt；process finalization等待subscription显式完成并drain。

#### KARCH-005所有者生命周期同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- 所有者关闭中与所有者已退出是两个事件：前者关闭新绑定和新作用入口，后者要求执行已隔离且死亡结果不可变。每个
  `lifetime_subscription`必须声明绑定哪一事件，不能用一个`death`位同时表达。
- 生命周期事件提交只以固定工作发布共享不可变事实并冻结订阅世代；逐订阅唤醒、回调和脱离由准入时预留的根信用分片推进。
  订阅排空可以阻塞进程已回收或对象最终释放，不能阻塞进程已退出结果发布。
- 回调只关闭入口并把有类型清理债务转交给独立执行所有者，不得依赖死亡进程、旧线程栈、普通IPC或未知析构继续推进。
- 能力位置关闭、授权撤销、对象生命周期关闭和作用结算继续保持正交。已取得且不再依赖授权的操作引用不因位置关闭而失效；
  只有显式绑定精确授权实例/撤销域的等待或操作才接受撤销参与竞争。
- 所有延迟订阅和清理动作携带精确源、订阅、债务、作用与资源实例；过期动作只能结算自身参与关系，不能触碰复用后的实例。

### 采用原因

- duplicate 支持同 process 的 fd/runtime alias 和独立 close。
- derive 支持服务向 client 分发 attenuated send/read/session authority。
- move 能表达唯一 authority 转交，避免 copy 后 close 两步之间存在双重授权窗口。
- rights-only-decrease 保持 capability delegation 的单调安全性。
- 目标预留和原子 commit 使 quota/slot failure 不会破坏 source。
- close 与 revoke 分离，明确“我放弃权限”和“我收回已派生权限”是不同操作。

### 不采用的方案

不采用用 copy 成功后由用户再 close 模拟 move。

主要原因：

- 两个 syscall 之间 source 和 target 同时有效。
- caller crash 后 source 可能永远未关闭。
- 并发线程可以在中间窗口继续使用或再次复制 source。
- 无法与 IPC enqueue 形成单一事务。

不采用所有 transfer 默认 move。

主要原因：

- endpoint send authority、read-only memory 和 service listener 常需分发给多个 client。
- 强制 move 会让 caller 为每次分发先 duplicate，增加操作和失败点。
- copy/move 应由协议显式选择。

### 实现不变量

- duplicate/derive/move 的新 rights 永远不能超过 source rights。
- object-specific scope、generation 和 parent claim/lease 不能因 transfer 改为更宽或不同目标。
- 跨 table failure 在 commit 前不得改变 source。
- target entry 在 commit 前不得被任何 lookup 看见。
- move commit 后 source handle 必须失效且不能继续 operation。
- close/move/revoke 与 concurrent lookup 必须使用稳定 reference/entry state，不能 use-after-free。
- target quota 和 slot 必须在 commit 前预留。
- process DYING 后不得作为普通 target 接收新 capability。
- non-transferable entry 不得通过 duplicate flags 或 IPC attachment 绕过。
- lease-bound/expiry-bound capability 的派生授权不能比 parent 活得更久。
- IPC attachment 的 capability transfer 必须与完整 message admission 原子提交。
- syscall 输出失败不能造成用户不知道 authority 已移动的模糊状态；接口设计必须在 commit 前解决结果交付。

### 专题影响

- `ipc.md` 需要把 message admission、target slot reservation 和 attachment move/copy 组成一个事务。
- `execution.md` 的 inert process construction 可以通过 target install authority 接收 bootstrap capabilities。
- `memory.md`、`device.md`、`debugging.md` 的 range/lease/generation 都需要随 derive 单调收窄。
- `services.md` 的 service connect/publish 使用 derive 而不是共享全权 root capability。
- `testing.md` 需要覆盖 target quota failure、move rollback、concurrent close/lookup、double move 和 IPC enqueue failure。

### 未决问题

- target install authority 由 target process capability right 还是专用 cap-space capability 表达。
- syscall 直接跨 process transfer 与仅通过 IPC attachment transfer 是否都开放。
- target slot 由内核选择，还是允许 receiver 预留指定 slot。

当前实现中duplicate/derive/move均由caller显式请求flags并验证为source flags子集；lookup在
entry/derivation锁内取得临时object strong reference后才释放同步，不使用长期entry pin。

## Capability Derivation Tree 与 Recursive Revoke

状态：`CONFIRMED`

### 决定范围

本决策确定 duplicate/derive 后的授权 lineage、close 与 revoke 的范围差异，以及大规模递归撤销的逻辑失效和延迟析构边界，不决定：

- derivation node 的具体内存结构。
- 最大深度、fanout 和 descendant 数量的默认值。
- revoke syscall 是否同步等待全部物理析构。
- object-specific revoke callback 的详细接口。
- service lease 与通用 capability lineage 是否完全复用同一 kobject type。

### 决策

capability delegation 建立显式 parent-child derivation tree：

- root/initial authority 是某棵 derivation tree 的根或受控节点。
- duplicate 创建 source capability 的 child node，即使新 entry 位于同一 process。
- derive/copy-to-target 创建 source capability 的 child node，并记录 attenuation 后的 rights/scope/flags/expiry。
- move-to-target 不创建平行的额外 authority；它把当前 capability node 的 entry location 从 source table 原子迁移到 target table，并保持其 parent/children lineage。
- 每个 derivation node 最多有一个 parent，可以有多个 children。
- child authority 永远不超过 parent 在派生时允许的 authority，且仍受后续 parent/subtree revoke 约束。

#### Close

`close` 只放弃当前 cap entry/location：

- 当前 handle 失效。
- 当前 entry 释放对 derivation node 的 location/reference。
- 已存在 children 不因 parent entry close 自动失效。
- lineage node 在仍有 children、revoke owner/reference 或 object-specific dependency 时可以继续存在。
- close 不能作为收回已发放权限的替代品。

这允许服务在成功派生 client capability 后关闭自己的临时发送 entry，而不破坏 client authority。

#### Revoke

`revoke(node)` 撤销：

```text
the selected node
    + all transitive descendants
```

revoke 不影响该 node 的 ancestors 或 siblings。

逻辑 revoke 必须先形成统一失效边界：

```text
validate revoke authority
    -> atomically mark subtree/revocation epoch inactive
    -> all new lookups in subtree fail
    -> prevent new children/moves/operations
    -> detach cap-table entries and object-specific resources
    -> release references, possibly through deferred reaper
```

如果 subtree 很大，内核可以把 entry removal、object callback 和 reference release 分批交给 bounded deferred reaper，但 revoke 对调用者报告成功前必须至少保证：

- subtree 内不能开始新的普通 operation。
- 不能继续派生或 move capability。
- active hardware/resource authority 已进入对应同步 revoke path。
- 后续 lookup 稳定返回 revoked/stale。

对于直接硬件权限，逻辑 entry revoke 还不代表硬件撤销已经完成：

- PIO 必须同步 per-CPU IOPB。
- MMIO 必须更新 page table 并完成 TLB shootdown。
- IRQ 必须 mask/disable delivery。
- DMA/IOMMU 必须 quiesce device并撤销 domain mapping。

相应 revoke operation 必须定义何时等待这些 object-specific barrier 完成，不能仅清 capability bits 后立即宣称资源安全回收。

### Revocation Authority

- 持有普通使用 rights 不自动允许 revoke siblings/children。
- 创建派生 capability 时，source lineage 保留对 descendants 的 revoke relationship。
- 用户可调用revoke需要`CAP_RIGHT_REVOKE`和`CAP_ENTRY_REVOCABLE`同时成立。
- lease owner、device claim owner、debug manager 等可以通过其 root/parent authority revoke 派生 subtree。
- child 不能 revoke ancestor 或 sibling，除非另有独立 capability 授权。

### Complexity 与 Quota

derivation tree 必须有界：

- 每 process capability quota 限制 occupied entries。
- 每 authority tree 可以限制 depth、fanout 或 total live descendants。
- 派生前预留 lineage metadata quota。
- 超过限制时稳定失败，不能在 revoke 时才发现无法遍历。
- tree traversal 不在持有全局 scheduler/device lock 时执行无界工作。
- 大 subtree 的物理清理使用 bounded batches/deferred reaper。

### 采用原因

- device claim、debug lease、service publication 和 resource delegation 都需要收回已派生权限。
- close 与 revoke 分离，避免普通 reference management 意外破坏 downstream client。
- parent-child lineage 让 rights attenuation 和撤销范围可审计。
- move 保持 node identity，能够表达真正的 location transfer 而不是额外派生。
- 先逻辑失效、后延迟清理兼顾立即安全边界和有界内核锁持有时间。

### 不采用的方案

不采用 close 父 entry 自动递归撤销 children。

主要原因：

- 服务关闭临时 source handle 会意外杀死已交付 client capability。
- fd/runtime duplicate 的任一 alias close 不应影响其他 alias。
- reference lifetime 和 authority revocation 是不同语义。

不采用不记录派生关系、revoke 只影响当前 entry。

主要原因：

- debug manager、device manager 和 service provider 无法收回已发放权限。
- driver death/reset 后 remote process 中的 resource capability 会继续存在。
- lease/restart 模型无法建立可靠 generation/revocation boundary。

### 实现不变量

- duplicate/derive 成功前必须建立有效 parent-child lineage metadata。
- child rights/scope/expiry/flags 不得超过 parent。
- move 不得复制 node；成功后同一 node 只有新的有效 entry location。
- close 当前 entry 不自动 revoke descendants。
- revoke 当前 node 必须覆盖全部 transitive descendants，不能遗漏跨 process child。
- revoke 不得影响 ancestor/sibling，除非它们也在选定 subtree 内。
- subtree 标记 revoked 后不得开始新的 lookup、derive、move 或普通 operation。
- concurrent derive/revoke 必须由原子状态决定 child 是否成功加入有效 subtree。
- revoke metadata 和 object references 在 deferred cleanup 完成前不得提前释放。
- process teardown 的 cap close 不自动等同于 revoke 它曾派生到其他 process 的独立长期 authority，除非该 authority还绑定 process/lease parent，协议必须明确。
- object-specific hardware revoke barrier 必须在资源可重分配前完成。
- traversal work 必须受 quota/budget 限制，不能在单个 spinlock critical section 递归无界执行。

### 专题影响

- `debugging.md` 的 authorization lease 是 target debug capability subtree 的 parent，可一次 revoke 全部 sessions/rights。
- `syscall-interception.md` 的 target session使用独立可撤销lease；该lease可以来自debug attach
  authority，也可以来自仅能绑定新child的spawn-time ABI authority，不能因共同使用target identity
  和expiry模型而互相隐式升级rights。
- `device.md` 的 group claim 是 member resource capabilities 的 parent，group revoke 覆盖全部 descendants。
- `services.md` 的 publication lease 和 client authority 是否绑定同一 subtree 需要协议明确。
- `ipc.md` 的 capability attachments 必须在 message transaction 中建立 lineage。
- `execution.md` 的 process teardown 需要区分关闭本 table entries与撤销由 process-owned lease/root 管理的 descendants。
- `testing.md` 需要覆盖 cross-process descendants、close-parent-survival、subtree revoke、derive/revoke race 和 large-tree batching。

### 未决问题

- process-owned root authority 在 process death 时哪些 descendants自动 revoke，哪些作为独立 transferred authority 保留；这必须与 process lifetime scope 的默认父死子死、显式 detach/adopt 和 scope 转移原子性对齐，不能把 capability transfer 默认为 process detach。
- descendant quota 记在 source process、target process、tree owner 还是组合账户。

当前实现使用parent pointer、child list和全局derivation lock；revoke同步摘除subtree全部entry/
escrow location，锁外释放node reference。最后一个node/reference经`kobject_put()`进入deferred
reaper。未来未决项是大subtree的bounded batching和object-specific hardware barrier接口。

## Kobject 公共生命周期与强引用

状态：`CONFIRMED`

### 决定范围

本决策确定 capability-visible kernel object 的公共 identity、生命周期、强引用来源、operation reference、最终析构和 DEAD object 的可观察性，不决定：

- 原子 refcount 的具体实现和 memory ordering。
- 每种 concrete object 的锁和详细状态机。
- deferred reaper 的执行 context 和 queue 实现。
- process/thread exit record 的最终 ABI。
- 通用 weak reference 的首个实施阶段；其长期边界见下一节。

### 公共 Kobject Identity

所有可通过 capability 引用的对象具有以下最小公共 identity。这里是语义投影，不是
`include/kernel/kobject.h` 的完整 C 布局，也不承诺字段 offset 或 `sizeof(kobject_t)`：

```c
typedef struct kobject {
    object_type_t type;
    volatile uint32_t strong_refs;
    volatile uint32_t lifecycle;
    uint64_t debug_id;
} kobject_t;
```

上面是公共头部的语义结构。当前 C 实现使用 fixed-width `volatile uint32_t` 字段，并且
只通过 `utils/atomic.h` 的显式 memory-order API访问；原子性来自该封装使用的编译器
`__atomic_*` builtin，不依赖 C `atomic_uint` 的布局或 typedef。公共 object type 的当前
枚举来源是 `include/kernel/kobject.h` 的 `kobject_type_t`。当前完整实现还内嵌：

- `kobject_release_t release`：最后 strong reference retire 后的 concrete 析构入口。
- `retire_next`：全局 typed retire queue 的 intrusive 链接。
- `retire_queued`：防止重复进入 retire queue 的调试/所有权标志。

这些字段属于 deferred reaper 实现，不扩大公共 identity，也不提供通用对象锁。完整布局以
公共头文件为唯一事实源。

上述公共语义字段只承担：

- object type identity。
- object memory lifetime 的 strong reference accounting。
- 是否还能开始普通操作的公共 lifecycle gate。
- 只用于观察和日志的 debug ID。

公共 `kobject_t` 不强制包含通用 spinlock。concrete object 根据自身状态拥有适当同步：

```text
process
    lifecycle/thread-list/cap-space/address-space synchronization

thread
    scheduler/wait/context synchronization

endpoint
    queue/waiter synchronization

memory object
    page-index/mapping/seal synchronization

device claim
    group/resource/revoke synchronization
```

不能把一个 `kobject.lock` 扩张成所有子系统状态的全能锁。

### 公共生命周期

kobject 公共 lifecycle 为：

```text
LIVE -> CLOSING -> DEAD
```

`LIVE`：

- object 可以按 concrete state 和 capability rights 接受新普通操作。
- 可以创建合法派生 capability。
- object memory 由 strong references 保持存在。

`CLOSING`：

- object 已进入不可逆 shutdown。
- 禁止开始新的普通业务操作和新 authority 派生。
- 允许 concrete object 明确定义的 cleanup、inspect、wait、cancel 或状态查询。
- 已经取得 operation reference 的 in-flight operation 可以完成、取消或进入 settle path。
- 不允许恢复为 LIVE。

`DEAD`：

- object 已完成语义 shutdown，不再拥有可恢复活动资源。
- 普通业务操作稳定失败。
- concrete object 可以继续允许 inspect final state、exit/fault record 或 wait result。
- object memory 仍可因 capability、observer 或其他 strong reference 存在而保留。

公共 lifecycle 不替代具体状态机：

```text
process INERT/ACTIVE  -> kobject LIVE
process DYING         -> kobject CLOSING
process DEAD          -> kobject DEAD

thread INERT/READY/RUNNING/BLOCKED/SUSPENDED
                      -> kobject LIVE
thread DYING          -> kobject CLOSING
thread DEAD           -> kobject DEAD
```

device reset/quiesce 是否意味着 claim object CLOSING，由 device claim 的具体生命周期决定；公共状态不自行猜测业务语义。

### Strong Reference 来源

只要任意内核路径仍可能解引用 object memory，就必须持有 strong reference。来源可以包括：

```text
capability reference
    occupied cap entry

ownership reference
    process owns thread/address space
    device group owns member resource

queued reference
    IPC attachment, pending completion, timer/wait record

operation reference
    syscall/IRQ/deferred work currently using object

mapping reference
    address-space mapping holds memory object

hardware reference
    IRQ binding, DMA pin, IOMMU/device activity metadata

observer reference
    supervisor/debugger retains DEAD object final state
```

底层可以共用 strong refcount，但 concrete metadata 必须区分资源语义，不能认为所有 reference 都能用同一种 close path 清理。

### Capability Entry 与 Object Reference

- 每个live derivation node持有一个strong object reference；occupied entry只是node的当前位置。
- capability 存在保证 object memory 仍存在，不保证 object 仍为 LIVE。
- close entry 释放该 entry 的 object reference，但不自动 shutdown 或 destroy object。
- DEAD process/thread 可以由 supervisor 持有 inspect/wait capability，继续读取稳定 exit/fault record。

示例：

```text
process lifecycle = DEAD
strong_refs > 0 because supervisor holds process capability

process_create_thread
    -> fails

process_inspect_exit
    -> succeeds

supervisor closes final capability
    -> final reference may schedule destruction
```

这避免建立另一个通过全局 PID/TID 查找 zombie/exit record 的授权系统。

### Operation Reference

capability lookup 不能在只取得裸 object pointer 后释放 cap-table synchronization。

正确流程：

```text
stabilize cap entry
    -> validate slot/generation/type/rights/revoke state
    -> acquire temporary strong operation reference
    -> release cap-table synchronization
    -> concrete object validates lifecycle/state for operation
    -> execute or fail
    -> release operation reference
```

close/revoke 与 operation start 竞争时只允许两种结果：

```text
operation wins
    -> stable operation ref acquired
    -> in-flight operation follows complete/cancel/settle semantics

close/revoke wins
    -> lookup cannot acquire usable operation ref
    -> operation fails
```

禁止出现 object pointer 已取出、reference 尚未取得、另一 CPU 已释放 object 的窗口。

公共 cap lookup 负责稳定 object memory 和 capability authority。concrete operation 仍需检查自己的 lifecycle/state：

```text
process_create_thread on DEAD process
    -> fail

process_inspect on DEAD process
    -> allowed with inspect right

endpoint_send on DEAD endpoint
    -> fail with peer-closed error

thread_get_exit on DEAD thread
    -> allowed with inspect/wait right
```

### Close、Revoke、Shutdown 与 Destroy

四个概念严格分离：

```text
close
    holder 放弃一个 cap entry

revoke
    authority owner 使 derivation subtree 失效

shutdown
    concrete object 进入 CLOSING，停止活动并最终进入 DEAD

destroy/free
    DEAD object 在最后 reference 和 deferred work 消失后释放内存
```

最后 capability close 不自动对所有 object 触发统一 shutdown。shutdown trigger 由 concrete object 定义：

- process：self-exit、fault、last-thread exit、external terminate。
- thread：thread exit、process teardown、external terminate。
- endpoint：receive side close、explicit shutdown 或 owner death，具体 IPC 专题确认。
- device claim：release、driver death、reset/remove/revoke。
- debug authorization：manager death、lease revoke、expiry。
- memory object：通常随最后有效 ownership/reference 进入最终 teardown，不需要 peer-facing shutdown。

### 两阶段析构

复杂对象使用 shutdown 与 destruction 分离：

```text
shutdown
    prevent new activity
    disconnect external relationships
    complete/cancel peer-visible operations
    finish hardware/TLB barriers
    mark DEAD

destruction
    wait for final strong reference
    release passive metadata and backing memory
    free object storage
```

例如 device claim 在 DEAD 前必须完成 IRQ mask、bus-master disable、IOMMU detach、reset 和 resource revoke；最后 destructor 只释放 claim metadata，不能在最后 refcount 路径中才开始不确定硬件操作。

### 最终释放条件

object storage 只有同时满足以下条件才能释放：

```text
object lifecycle == DEAD
&& strong_refs == 0
&& no object-specific deferred cleanup remains
```

如果 object 从未进入外部可见活动状态且最后 reference 消失，concrete destructor 可以先完成受控 shutdown/mark DEAD，再进入最终释放；不能释放仍为 LIVE 且可能有隐含活动关系的 object。

`kobject_put()` 发生在 IRQ、spinlock critical section、revoke traversal 或 TLB completion 时，不一定适合直接运行复杂 destructor。因此公共模型允许：

```text
last strong reference released
    -> mark finalization scheduled
    -> enqueue typed bounded reaper item
    -> safe reaper context runs final destructor
    -> assert DEAD/no active resources/no remaining cleanup
    -> free storage
```

### Deferred Reaper 边界

deferred reaper 是内核机制清理设施，不是通用 ring 0 service worker。

适合处理：

- final kobject destructor。
- 分批释放 revoked capability subtree。
- CPUs 离开 address space 后释放 page-table hierarchy。
- 释放 queued IPC attachments/completions。
- process/thread passive metadata free。
- TLB barrier 后释放 debug overlay/backing page。

不适合处理：

- filesystem 或 network request。
- driver state machine 和 device matching policy。
- service restart policy。
- 用户 callback。
- 未知阻塞 IPC。

reaper work item 必须 typed、bounded、single-owner 或幂等，并容忍 object 已完成部分 shutdown。

### Debug Identity

- 每个 kobject 具有稳定 64-bit `debug_id`，用于日志、trace 和诊断。
- debug ID 不是 capability，不授予任何 authority。
- syscall 不接受 debug ID 作为 object operation handle。
- debug ID 不得直接反查并升级为 object reference。
- debug ID 可以在 object DEAD 后随 exit/audit record 保留，但重用规则必须避免诊断混淆。

### 采用原因

- object 语义死亡与 object memory 释放分离，支持稳定退出记录和异步清理。
- operation reference 关闭 cap lookup/use-after-free 窗口。
- close/revoke/shutdown/destroy 分离避免 reference management 与业务生命周期互相触发错误副作用。
- concrete object 保留自己的锁和状态机，公共 kobject 不成为全能同步层。
- deferred reaper 允许在安全 context 中执行复杂被动析构，而不引入 ring 0 业务 worker。

### 实现不变量

- 所有可能解引用 object memory 的路径必须持有 strong reference或受等价生命周期同步保护。
- cap lookup 释放 entry synchronization 前必须取得 operation-safe reference。
- capability 存在不代表 object LIVE；operation 必须检查 concrete lifecycle/state。
- CLOSING/DEAD object 不得开始未明确允许的新普通业务操作。
- DEAD object 可以在 rights 允许时提供稳定 final-state inspect/wait。
- close 不自动 revoke descendants，也不自动 shutdown任意 object。
- revoke 不等于 concrete object 已完成 hardware/resource shutdown。
- object storage 在 DEAD、strong_refs 为零和 deferred cleanup 完成前不得释放。
- final destructor 不得重新发布 object、创建新 user authority 或调用未知用户服务。
- debug ID 永远不能作为授权或通用 weak upgrade key。
- concrete object shutdown 必须单 owner 或使用原子状态保证只开始一次。

### 专题影响

- `execution.md` 的 DEAD process/thread 可由 capability 保留 exit record。
- `ipc.md` 的 queued message、call 和 completion attachment 持有 strong references。
- `memory.md` 的 mapping 持有 memory object reference，page pin 使用独立资源 reference。
- `device.md` 的硬件 revoke barrier 必须在 claim DEAD 和资源重分配前完成。
- `debugging.md` 的 lease、overlay 和 target operation 都持有明确 references。
- `observability.md` 使用 debug ID，不建立 debug-ID object lookup authority。
- `phases.md` 需要在 capability transfer 前建立 operation reference 和 deferred finalization 基础。
- `testing.md` 需要覆盖 close-vs-operation、DEAD inspect、last-ref-in-IRQ、double shutdown 和 deferred destructor。

### 未决问题

- strong refcount 是否需要 saturation 和 overflow panic/retire policy。
- object lifecycle 与 refcount 打包到单个 atomic word，还是分离字段。
- operation reference 是否统一为 object ref，或 cap entry pin + object ref 的组合。
- finalization scheduled 状态存放在 lifecycle 还是单独 flags。
- deferred reaper 的 per-CPU/global queue、budget 和安全执行 context。
- 哪些简单 object 允许同步 fast destruction。

## 通用 Weak Reference 的远期统一机制

状态：`CONFIRMED`

实施阶段：`DEFERRED`

### 目标

Zero 长期提供清晰统一的 kernel-internal weak reference 机制，但当前 capability/ring3 基础阶段不实现。远期机制用于：

- 记录对象关系而不延长对象语义生命周期。
- 在对象仍存活时尝试取得临时 strong reference。
- 避免各子系统自行保存可能悬空的裸 pointer。
- 为 cache、observer registry、diagnostic correlation 和非拥有关系提供统一模式。

weak reference 是内核内部生命周期机制，不是默认用户 capability，也不替代 IPC peer-death/event notification。

### 决策

通用 weak reference 不能直接保存裸 object pointer 并在以后检查字段，也不能使用 debug ID、PID/TID 或 cap handle 作为升级凭据。

长期模型使用独立 weak control block 或等价稳定 identity cell：

```text
weak control block
    object identity
    object generation
    weak reference count
    upgrade/lifecycle state
    current object pointer while upgradeable
```

object 与 control block 生命周期分离：

```text
kobject storage
    protected by strong refs

weak control block
    survives object storage while weak refs remain
```

weak reference 概念内容：

```text
control-block reference
expected object generation
optional expected object type
```

upgrade 操作：

```text
weak_try_upgrade
    -> validate control block generation/type
    -> atomically verify object is upgradeable
    -> acquire strong object reference before object storage can disappear
    -> return strong reference or fail
```

upgrade success 后，调用方只使用返回的 strong reference，不继续依赖 weak pointer。

### Upgradeable 生命周期边界

默认规则：

- `LIVE` object 可以 weak-upgrade。
- `CLOSING` object 默认不能通过通用 weak reference 开始新的普通拥有关系。
- 某些 inspect-only场景若确需升级 CLOSING/DEAD object，应使用明确 observer/capability reference，而不是放宽通用 weak upgrade。
- object 进入 CLOSING 的原子转换与 weak upgrade 竞争，必须只有一个获胜结果。
- object storage free 前，control block 的 object pointer 必须先原子清除并禁止新 upgrade。
- weak control block 在 object storage free 后仍可存在，所有 upgrade 稳定失败。
- 最后 weak reference 释放后才能回收 control block。

### 为什么不使用 Debug ID

debug ID 只用于观察：

- 可能出现在日志、trace、crash record 和用户可见诊断中。
- 不持有 control block reference。
- 不保证可升级。
- 不接受为 syscall authority。
- 不允许通过全局 registry 直接反查 object pointer。

如果 debug ID 可以升级，它会成为第二套未受 capability rights 控制的全局 handle，因此明确禁止。

### 为什么当前阶段 Deferred

- 正确 weak upgrade 需要 control block 生命周期、generation 和 strong-ref acquisition 原子协调。
- 当前大多数关系可以更清晰地使用 strong ownership、capability、notification 或 event record。
- 过早提供 weak pointer 容易让子系统逃避明确 ownership，制造隐蔽 use-after-free。
- capability、process/thread、IPC 和 device teardown 必须先稳定，才能判断真正需要 weak relation 的位置。

当前阶段规则：

```text
需要对象保证存在
    -> 持有 strong reference

需要用户态权限
    -> 持有 capability

只需要异步得知对象消失
    -> notification/completion/peer-death event

只需要日志关联
    -> 保存 debug_id，不可升级
```

禁止各子系统在通用 weak mechanism 实现前自行发明可升级裸 pointer/ID registry。

### 预期内部 API

远期 API 可以类似：

```c
void kobject_weak_get(kobject_weak_t *weak);
void kobject_weak_put(kobject_weak_t *weak);

bool kobject_weak_try_upgrade(
    kobject_weak_t *weak,
    object_type_t expected_type,
    kobject_ref_t *out_strong
);
```

具体结构不作为当前 ABI，但必须满足 control block 和原子 upgrade 语义。

### 可能适用场景

- 不拥有对象的 kernel cache entry。
- object graph 中的 parent/observer link，且 ownership 由其他结构保证。
- tracing/diagnostic registry 内部关联。
- future namespace lookup cache。
- 需要避免 reference cycle 的内部 callback registration。

不适用：

- capability authorization。
- queued IPC attachment。
- active mapping 或 DMA pin。
- scheduler current thread。
- device claim ownership。
- 用户态通过 PID/TID/debug ID 查找对象。

这些场景需要 strong reference、capability 或专用生命周期机制。

### 实现不变量

- weak reference 不延长 kobject storage 的 strong lifetime。
- weak control block 必须在最后 weak ref 前保持存在。
- successful upgrade 在返回 object pointer 前必须已取得 strong reference。
- failed upgrade 不得返回可解引用 pointer。
- object generation mismatch 必须使 upgrade 失败，防止 control block/identity ABA。
- object进入 non-upgradeable state 后不得重新允许通用 weak upgrade。
- object storage free 前必须禁止并同步所有新 upgrade。
- debug ID、PID/TID、cap handle 和 raw pointer 不能冒充 weak reference。
- weak mechanism 不能绕过 capability rights 或 concrete object lifecycle checks。
- weak reference cycle 不能阻止 object strong lifetime结束。
- control block allocation/failure必须有明确策略，不能在 object 已发布后才发现无法建立基本 weak identity。

## KARCH-006内存与硬件作用绑定同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- 普通RAM映射提交后由目标地址空间持有；来源内存对象/切片能力位置关闭或授权撤销不追溯拆除既有映射。MMIO、直接PIO、中断
  和DMA仍绑定资源/声明撤销域及精确目标实例。
- 映射作用、固定页、DMA对象、普通操作引用和对象强引用是不同关系。固定页不能只表示为内存对象强引用，DMA解除固定必须晚于
  请求者、设备转换、历史写入和故障世代结算。
- 操作身份、映射定位符、物理地址、IOVA、端口和向量不是持有者授权。未知提交查询授权在提交前建立，来源授权撤销不能删除已
  承诺的查询和终态恢复路径。
- 资源只有在KARCH-003终态明确为`RELEASED`时才能重新签发；`RETAINED`和`QUARANTINED`保持原费用与实例隔离，后续回收使用
  新操作，不能改写原终态。

### 专题影响

- `observability.md` 继续把 debug ID 定义为 non-upgradeable identity。
- `services.md` 和 `vfs.md` 的用户态发现仍返回 capability/session，不暴露 kernel weak reference。
- `ipc.md` 的 peer-death 使用 event/revocation，不依赖调用方轮询 weak pointer。
- `testing.md` 远期需要覆盖 upgrade-vs-closing、object-free-with-weak-refs、generation ABA 和 control-block final release。

### 未决问题

- control block 是每个 kobject 固有分配，还是首次 weak_get 时 lazy 创建。
- strong/weak refcount 是否采用类似 shared/weak control block 的单一 allocation。
- DEAD inspect object 是否允许专用 observer weak upgrade，默认不允许。
- weak reference 是否需要 timeout/lease，通常不应与 authority lease 混用。
- 哪些首批 concrete subsystem 真正需要通用 weak reference。

## KARCH-009 IPC授权同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- Message附件COPY/MOVE使用opaque escrow；MOVE source失效与完整enqueue同一提交，discard不返还Sender。Session多能力结果包全有或全无
  安装，不逐handle补偿。
- 用户Call的Completion是公共对象和提交前查询锚；一次性reply authority只能派生并引用该Completion，不把内部Call事务变成公共对象。
- Connect租约是绑定Publication、Provider Process和Service-scope撤销域的衰减授权，不是Session。Final bundle commit、Client取消/
  death、unpublish、Provider exit和manager cutover共同竞争；Client和Provider都预装衰减查询授权，prepared state可幂等激活或结算。
- Operation identity、request/cookie、Publication name、Session ID和Cursor都不是bearer authority；查询授权在不可逆提交前建立。
- Completion认领及Connect到Session的结算信用只能原子转移/合并且总量不增加，不能为结果包或重试重新建立隔离预算。

## KARCH-010证据与调试授权同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- Debug/log/audit reader capability绑定精确producer/target、类别、字段投影、parent lease和期限；debug ID、PID/TID、sequence和record identity
  不可升级为authority。
- Evidence disclosure authority由root-policy授权的分域manager拥有policy，内核lease commit sink执行；reader grant/delegate/renew/revoke
  使用提交前operation identity、查询授权和唯一结果，manager replacement不接管旧lease。Reader grant同时预留最终revoke、
  descendant invalidation、结果/墓碑及mandatory-audit关闭容量；renew不得消费该关闭保留。
- Reader delegate创建子lease时承担与grant相同的关闭、descendant invalidation、结果/墓碑和audit预留，不能从parent复制出未计费授权。
- Debug grant/delegate/renew/revoke使用提交前operation identity、查询授权和不可变结果；grant/delegate预留新lease最终revoke/expire、
  descendant invalidation、结果/墓碑、settlement及audit容量，audit满载不能让既有authority逃逸撤销。
- Debug attach预留新session最终detach、结果/墓碑及mandatory-audit关闭容量；detach查询锚持续返回单调settlement/debt和最终处置。
- 显式detach、manager death、parent revoke/close、expiry和target death只能消费同一预建close operation/根；至少debugger和故障域外
  恢复主体的衰减查询授权不依赖manager继续存活。
- Disclosure复制提交与revoke/expiry共同线性化；撤销停止后续字节但不删除原规范记录。Debug write/control作用按KARCH-003提交/结算。
- 对持久/远端sink，全有或全无进入授权控制的有界sink queue是披露提交；已提交item可发送且无法收回，revoke胜出后禁止新enqueue。
- Debug session、overlay、suspend token、强制audit和cleanup共享不可放大结算根；子层不能为detach失败重新建立隔离预算。
