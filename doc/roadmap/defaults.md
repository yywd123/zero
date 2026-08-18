# 架构默认决策登记表

KARCH-011同步修订状态：`PROPOSED; EFFECTIVE ONLY WITH KARCH-011 FINAL CONFIRMATION`

条件边界：最终确认前，既有`CONFIRMED`默认值继续有效；只有显式写为“KARCH-011最终确认时”的原生syscall编号空间和Device稳定分叉替代句
不生效。
精确原子采用/取代集合见`doc/architecture/kernel-architecture.md`第11节矩阵。

本文集中记录已经授权按默认推荐直接拍板的剩余架构问题。专题文档负责解释完整模型；本文负责消除实现时的选择歧义。

默认取舍顺序：

1. 用户接口容易理解和正确使用。
2. 单人开发、调试和长期维护成本可控。
3. 正确性和安全边界明确。
4. 常用路径性能合理。
5. 只有实测或真实需求证明必要时才增加高级机制。

除明确标记 `DEFERRED` 的项目外，以下项目状态均为 `CONFIRMED`。

## 执行与调度

- Phase 1 采用 safe-point kernel preemption，不做任意指令位置的完全可抢占内核。
- syscall 可以阻塞；IRQ/NMI/IST、持有 spinlock、active user-copy region、kernel SIMD section 和显式 non-preemptible region 不得阻塞。
- preemption 与主动 yield 共享同一 `RUNNING -> READY` scheduler transition，只用 reason 区分 accounting/trace。
- thread suspend 使用多原因 token。只有全部 suspend tokens 释放后才允许恢复。
- BLOCKED thread 被 suspend 后保留 wait registration；等待完成只记录 pending result，不直接 enqueue，最后 suspend token 释放时再决定 READY/BLOCKED。
- external terminate 只设置 termination request；RUNNING thread 由 owning CPU 在 safe point 进入 DYING，禁止远端展开或丢弃 kernel stack。
- `process_exit` 不返回用户态；提交退出后进入 scheduler。
- 第一个成功触发 process `INERT/ACTIVE -> DYING` 的事件成为 primary exit reason，后续原因记录为 secondary flags/audit event。
- DEAD process/thread 的 exit record 随 kobject strong lifetime 保留，不设置独立 zombie timeout。
- INERT process 可以长期存在，但受普通 object、capability 和 committed-memory quota；构造超时属于 spawn service policy。

### Process Teardown 顺序

默认顺序：

```text
mark process DYING and close new-operation gates
    -> request all threads reach safe stop/exit
    -> cancel waits, futex, IPC and timers
    -> revoke owner-bound service/debug/device authorities
    -> complete PIO/MMIO/IRQ/DMA hardware barriers
    -> prevent any CPU from re-entering address space
    -> detach mappings and complete TLB shootdown
    -> reclaim page tables
    -> mark all threads/process DEAD
    -> release passive metadata through reaper
```

## Process 与 Thread Rights

process capability 语义至少拆分：

```text
PROCESS_INSPECT
PROCESS_WAIT
PROCESS_CREATE_THREAD
PROCESS_MAP
PROCESS_INSTALL_CAP
PROCESS_SET_POLICY
PROCESS_TERMINATE
```

process 不提供独立的首次启动 authority；首个 `THREAD_START` 在最终验证 thread context 后
原子完成 `PROCESS_INERT -> PROCESS_ACTIVE`。较早的`-ENOTSUP`迁移占位规则已被当前Capability/ABI规则取代：历史`PROCESS_START`
syscall/rights编号只作为分配墓碑保留，当前分派器不实现专用入口，调用历史系统调用编号统一经unknown-syscall路径返回`-ENOSYS`，不能
重新成为第二个提交点。

thread capability 语义至少拆分：

```text
THREAD_INSPECT
THREAD_WAIT
THREAD_SET_INITIAL_CONTEXT
THREAD_START
THREAD_SUSPEND_RESUME
THREAD_TERMINATE
```

- debug register/memory modification 不属于普通 process/thread rights。
- creator 获得新 process/thread 的完整 construction、start、inspect、wait 和 terminate authority，但不自动获得 debug、device 或突破 seal 的 authority。
- 内核 `process_create` 创建空 capability space；标准 spawn transaction 在 start 前显式安装 process-self、initial-thread-self、service 和 bootstrap capabilities。
- construction authority 可以通过 move/derive 转交另一 loader；是否保留原 creator authority 由显式 copy/move 决定。
- target cap-space installation 使用 `PROCESS_INSTALL_CAP`，不公开独立 cap-space capability。

## Deferred Reaper

- 使用 per-CPU typed bounded queues，并允许一个 bounded global overflow queue。
- scheduler return、idle 和受控 maintenance context 按 budget 处理。
- work item 必须 typed、single-owner 或幂等，禁止执行用户 callback、未知 IPC、服务策略或无界阻塞。
- last ref 在 IRQ/spinlock/TLB completion 等不安全上下文释放时只排队，不直接复杂析构。
- 简单、无阻塞、无硬件/TLB barrier 且不在 IRQ/NMI 的 object 可以同步 fast destroy。

具体 maintenance context 的汇编/调度实现留到 Phase 1 实现设计，但不能改变上述边界。

## Entry、Stack 与 Syscall

- per-thread kernel stack 使用固定 32 KiB usable size，两侧各一页 guard。
- `#DF`、NMI、`#MC` 每 CPU 各使用 16 KiB usable IST stack，两侧各一页 guard。
- thread 只在明确 scheduler point 迁移，不做任意 kernel instruction 间远程迁移。
- Phase 1 普通 IRQ 使用 thread/idle stack；禁止同优先级 IRQ 重入并限制嵌套深度。
- thread exit 时先切到 per-CPU scheduler/idle safe stack，清除 ownership，再由 reaper 回收原 stack。
- panic 优先使用 NMI stop 其他 CPU，带 acknowledgement 和 timeout；未响应 CPU 记录为 missing。
- syscall interrupt vector 固定保留 `0x80`，永久排除硬件 IRQ allocator。
- Phase 1 entry frame 内部保存全部 GPR，用户 ABI 只保证 `RBX/RBP/R12-R15` 和正常恢复的 `RSP`；caller-saved registers 可被破坏。
- 返回用户态只使用一个集中 validation helper：检查 lower-half canonical RIP/RSP、固定 CS/SS、允许 RFLAGS、IOPL=0、mapping permissions 和 committed state。
- syscall number 使用单一稳定 32-bit namespace，按 subsystem 预留连续区间，不在 number 中编码 ABI version。
- KARCH-011最终确认时，上句由以下规则取代：实验主线继续使用按区域分配的32位编号空间且不在编号中编码接口纪元；每个稳定分叉获得
  独立稳定身份和编号分配，不能把实验编号原地改名为稳定编号，也不能要求所有稳定基线共享单一编号命名空间。
- native Zero syscall namespace 与 process ABI identity 分离；未来 target-bound interception 可以解释
  Linux x86-64 或模拟 ILP32 frame，但 entry instruction 本身不选择 ABI，非 native ABI 也不得在
  interceptor失败后落入 Zero dispatcher。
- 公共 descriptor 头统一为 `size/version/flags/reserved`；未知 critical flags 拒绝，已知版本的较大尾部可忽略。
- 单 scalar/handle 用 `RAX` 返回；多结果使用 versioned output descriptor 或 completion object。
- Zero 为当前实验主线定义显式errno表，常见错误尽量采用POSIX/Linux通行数值；该表的当前精确性不自动建立稳定基线。

## FPU 与 SIMD

- 当前 CPU 最低能力采用通用 x86-64 标量基线，只支持 64 位内核和 64 位用户态；
  x86-64-v2 是未来可评估的提升项，必须与编译参数和启动 CPUID gate 同步。完整契约见
  `doc/implementation/x86-64-cpu-baseline.md`。
- Phase 1 先使用 FXSAVE/FXRSTOR-compatible 内部抽象和 eager thread context switching。
- XSAVE、AVX、PCID、x2APIC和1 GiB page是运行时探测的可选能力。LA57当前明确不支持：boot检测
  到已启用的五级分页会panic，未来实现必须重新设计真实PML5 root和kernel-entry传播。
- 若真实用户态需要 AVX/扩展 xstate，再把内部实现迁移到 XSAVE/XRSTOR；不支持
  XSAVE 的基线 CPU 保留 FXSAVE fallback，用户 ABI 不暴露内部 buffer layout。
- kernel SIMD 使用每 CPU clean kernel SIMD buffer。
- 首版不主动 SIMD 优化 memcpy/checksum/crypto；只有 profile 证明收益显著后开启。
- kernel SIMD section 长期默认 non-preemptible、non-migratable、non-blocking。

## 用户异常与 Fault Record

- process-wide pager capability 作为未来 page-fault delegation 模型；语言 runtime 的 thread-local exception 由用户态二次分发。
- `#BP/#DB` 先交已授权 debugger；否则交未来 process exception handler；仍未处理则结束 process。
- debugger 截获 fatal fault 必须有 deadline；debugger death/timeout 后继续默认 process teardown。
- Phase 1 arithmetic exception 未处理时结束 process；用户 handler 延后。
- fault record 使用 kernel-owned、size/version 前缀、固定基础头和 bounded extension，不在 Phase 1 附带新 capability。
- fault record 至少包含 reason、vector、error code、fault address、RIP、winning TID、timestamp 和 validity flags。

## 用户虚拟内存默认值

- null guard 固定 64 KiB。
- user top guard 固定 2 MiB。
- 用户 stack 向低地址增长，默认保留最多 8 MiB VA；Phase 1 只显式 commit 初始页，不自动增长。
- 不硬编码互斥 ELF/heap/mmap 大区；loader/runtime 使用 `ANYWHERE` 和有限 typed region hint。
- LA57 deferred且当前没有运行时分支；只有kernel direct-map/VA出现四级能力无法满足的真实需求时
  才重新设计，用户ABI仍保持48-bit。
- Phase 1 可使用确定地址便于调试；PIE loader 从一开始保持可重定位设计。ASLR 在可靠 CSPRNG 和可复现诊断就绪后默认启用。

### Memory Object

- Phase 1 使用连续 page-entry array，优先简单性；实测 metadata 开销成为问题后再迁移稀疏索引。
- logical size 固定，不支持 grow/shrink/decommit。
- commit 使用独立 `MEMORY_COMMIT` right。
- 普通 commit 不接受 DMA32 等物理约束；设备约束只由 DMA object 表达。
- 同 process 允许 alias mapping，但同一 backing range 全局执行 W^X：存在 executable/sealed alias 时禁止 writable alias。
- seal 使用 page-aligned object ranges，并以单调 bits 表达 `NO_WRITE/NO_RESIZE/EXEC_FINAL`。
- 多 range seal 使用 prepare/validate 后单次 commit，失败不留下部分 seal。
- dynamic loader 获得短期、目标绑定、范围受限的 finalize/seal authority，初始化后 revoke/close。
- instruction-cache synchronization 从现在起使用架构抽象；x86 实现可以是所需 barrier/no-op 组合。

### Mapping

- ANYWHERE 默认 page alignment；用户可请求的最大普通 alignment 为 2 MiB。
- 未启用 ASLR 时使用确定性 first-fit；启用后从随机化候选点开始搜索。
- guard 作为 address-space allocator reservation metadata，不伪装成 present mapping。
- 内核执行固定安全规则；runtime/loader 只提供有限 typed region hint。
- atomic replace 基础阶段只供内核内部和 debug mechanism 使用，后续可向 pager capability 开放。
- mapping identity/generation 使用 64-bit，address-space 生命周期内不复用。

### User Copy

- Phase 1 使用 address-space rwlock/read-side stabilization 配合集中 exception-table fixup。
- descriptor/control syscall copy 全有或全无；只有明确 stream/read/write API 可返回 partial bytes。
- 状态改变 syscall 必须在 commit 前保证结果可交付，或使用返回寄存器、预留 slot、completion 避免未知 commit。
- 内核 API 使用显式 `user_ptr` wrapper 或等价 annotation，禁止普通 pointer 直接解引用。

## Capability 默认值

- cap table 使用按需分配的两级稀疏表。
- lookup 错误默认：空/非法 slot `-EBADF`，generation mismatch `-ESTALE`，wrong type `-EINVAL`，rights 不足 `-EPERM`，revoked/expired `-EKEYREVOKED`，peer/object dead 使用 `-EPIPE` 或专用 peer-dead error。
- entry flags 为内核 typed flags，至少包括 transferable、delegatable、revocable、owner-bound、lease-bound；默认 deny。
- 长期默认要求 retired slot metadata 纳入 process abuse accounting；当前 Phase 2 table 只对
  OCCUPIED entry 执行 quota，RETIRED slot 永不复用但尚无独立计数/告警。
- kernel internal references 不复用用户 handle。
- optional capability 默认使用 handle `0` 表示 absent。
- duplicate 默认继承 source 的限制；caller 可主动清除 permissive flags，不能增加。
- 普通跨 process authority transfer 默认走 IPC attachment；construction/supervisor 接口可直接 transfer，并复用同一事务核心。
- target slot 默认由内核选择；固定 bootstrap slot 若将来需要，使用 receiver reservation token，不允许 sender 任意指定。
- lookup 时短暂 pin entry，之后取得 object strong operation ref；跨 operation 不持有 table pin。

### Derivation 与 Revoke

- derivation 使用 parent pointer + bounded child linkage，并配合 subtree revoked epoch/token，避免每次 lookup 递归祖先链。
- revoke 返回前等待 logical revoke 和直接硬件 safety barriers；普通 entry detach/passive free 可异步。
- process death 自动 revoke owner-bound/lease-bound roots；已独立 transfer 且不再 owner-bound 的 authority 保留。
- target process承担 cap-entry quota，tree root/owner承担 lineage metadata和 descendant 总量 quota。
- refcount checked increment，禁止 wrap；接近饱和拒绝新 ref 并诊断。
- lifecycle 与 refcount 使用分离 atomics；finalization state 使用独立 flags。

## IPC 与 Futex 默认值

- IPC 无 WAIT flag 即 nonblocking；WAIT 使用 absolute monotonic deadline，`UINT64_MAX` 表示无限等待。
- 同优先级 waiter FIFO wake-one；scheduler 决定实际运行顺序。
- Experimental Wait/Endpoint epoch 1每thread同时只允许一个active blocking kernel wait registration。
- wake 后从头重新验证/重试，不跨 sleep 保存 capability reservation 或 user-copy descriptor。
- Experimental Wait epoch 1不实现signal interruption/`-EINTR`。
- WRITABLE readiness 必须针对完整请求的 message、attachment 和 quota admission，而不是仅有一个空 slot。
- Experimental Endpoint epoch 1使用单mailbox kobject，以SEND/RECEIVE/SHUTDOWN/INSPECT rights分权。
- capability close 不等于 endpoint shutdown；shutdown 是显式 peer-visible object operation。
- 显式 wait cancel 使用一次性 wait-token capability，支持 cancel-before-arm且不可复用。
- memory attachment 只接受 immutable memory-slice capability；slice 是内核强制 range/protection
  边界，receive 只安装 capability，不自动 mapping。
- 用户可见 waitset、notification、call 和 completion 不属于 Phase 3，保留到 Phase 6。
- futex 首版只支持 aligned 32-bit word。
- private futex key 使用不可复用 address-space internal identity + aligned VA。
- shared futex 要求显式 SHARED flag，并使用 memory object identity/generation + offset。
- futex waiter 初期 FIFO；PI/robust owner-death 延后。
- unmap 使用 mapping/address-space wait-range index 定位并 detach 重叠 futex waiters。

## Debugging 默认值

- Phase 1 只有一个 boot-time DEBUG_ROOT domain。
- debug manager 使用 service/session capability 认证 debugger，不使用 PID/用户名作为 authority。
- 普通应用 attach 默认需要目标/owner policy 同意；系统服务和 driver 由 supervisor policy决定；root override 单独授权并审计。
- 默认 stop-the-world consistent inspect；可选 `RACY_INSPECT` 只读模式。任何 write/register/patch 都必须 safe-stop。
- 内核生成有界不可伪造 audit events，ring 3 observability service负责持久化。
- shared lease 保存 active generation和 expiry 上限；cap entry 可带更短 expiry。
- renew 派生新 capability/lease generation并替换旧 handle，不原地延长。
- expiry/revoke 时已取得 operation ref 的有界只读 inspect可完成；write/control/patch进入 cancel/settle。
- safe detach 失败时保持 target suspended并通知 supervisor，不自动恢复或终止。
- Phase 1 只允许一个 modifying debug session；多个 read-only session可并存。
- syscall interception复用普通debug的authorization lease语义，但使用独立target-bound session和
  rights；lease可以由debug attach或spawn-time child binding派生。frame observe不自动授予memory
  access，rewrite/emulate也不暴露原始kernel trap frame。
- production ABI server可以由loader/supervisor在child首次启动前通过受限spawn authority绑定，不
  依赖`DEBUG_ROOT`；对任意既有target的attach仍要求debug、target consent或显式上级authority。
- 内核和用户执行环境保持x86-64-only。可选32位兼容只指64位runtime/interceptor翻译i386 syscall
  calling convention和ILP32数据，不包括compatibility mode、ELF32或直接执行32位机器码。

## Device 默认值

- Device V1 snapshot/index/token/逐资源derive workflow已被取代；Experimental Device epoch 1字段级
  契约和实现已完成当前review，但尚未promotion到stable namespace，不保留旧接口兼容层。
- KARCH-011最终确认时，上句中的“尚未promotion到stable namespace”精确替换为“未建立任何稳定分叉”，“不保留旧接口兼容层”继续有效；
  Device始终在实验主线演进，只有独立稳定分叉提案才能从精确实验修订
  建立新的稳定身份和带不可变目录版本标签的基线；新增可观察语义建立新身份，原实验身份不会原地改变状态。
- 内核保留operational graph、可信device/resource/generation facts、ownership/isolation验证和revoke safety；
  ring 3 device manager维护Catalog projection cache、driver matching和policy。
- Catalog是graph的受权投影，不是第二份canonical database；任何scan/inspect/proposal/receipt记录都是userspace
  policy或audit state，不能成为kernel authority workflow object。
- 替代claim contract由userspace提交bounded selector/claim request；kernel原子验证identity、generation、safe group、
  ranges、rights和hardware postconditions并安装typed resource authority，不把accept、review、retry或bundle layout
  固化为kernel ABI。
- driver bootstrap原子获得claim-bound typed PIO/MMIO/IRQ authority和启动所需capability；不信任裸port、physical address、
  GSI、BDF、IOVA或resource index。
- shared controller 默认由专用代理 service拥有；只有硬件可证明隔离时才派生 subresource。
- hotplug/remove：event -> QUIESCING -> absolute deadline -> forced revoke -> generation update。
- topology变化使inspect/proposal失效；用户不可提交裸token作为authority lookup key。
- revoke是kernel-owned irreversible transaction；停止新operation、硬件neutralize、unmap、TLB ACK、lease释放
  和generation commit由kernel持有cleanup debt并最终推进。
- no-IOMMU unsafe group 标记 `TRUSTED_UNISOLATED`，默认拒绝普通不可信 driver。
- hotplug 改变 group topology 时强制 whole-group revoke/recompute。
- isolation group与 reset group内部独立保存，实际 claim group取所有不可分约束的安全闭包。
- PIO policy以 interval set为真相，并缓存 bitmap+generation。
- 先实现 mediated PIO。direct IOPB 等 active-CPU targeted IPI revoke测试稳定后再实现。
- direct PIO 首版只支持单次 8/16/32-bit访问，不开放 string/REP I/O。
- direct PIO revoke使用 targeted IPI safe point并等待 acknowledgement。

## 明确 Deferred 的高级机制

以下项目不作为当前实现依赖。默认方向和重评触发如下：

| 项目 | 默认方向 | 重评触发 |
|---|---|---|
| `fork` | spawn 优先；如需兼容采用用户态 manager + COW | 真实软件无法合理移植 |
| active `exec` | prepare new image + stop all threads + atomic commit | shell/热升级需求 |
| pager/file-backed mmap | process-wide pager capability | VFS/page cache稳定且有两个真实使用者 |
| robust thread-only fault recovery | 默认 process-wide terminate | runtime具备 robust locks/cleanup协议 |
| fully preemptible kernel | 保持 safe-point | 锁依赖成熟且延迟测试证明需要 |
| `SYSCALL/SYSRET` | per-CPU GS scratch + IRET fallback | int gate稳定且benchmark证明收益 |
| user ASLR | PIE + CSPRNG +可复现诊断 | loader稳定后启用 |
| JIT | 新 code object、互斥 W/X view、逐代 seal/replace | 真实 JIT runtime |
| execute-only memory | 先 RX | 工具链/架构稳定支持且有收益 |
| lazy commit/zero page | 建立 mapping时预留quota | 内存压力数据证明需要 |
| object resize/decommit | grow新增 uncommitted，shrink严格检查 | 动态共享缓冲区需求 |
| debug software overlay | page粒度 private RX overlay | inspect/safe-stop稳定且debugger需要 |
| hardware breakpoint/single-step | per-thread debug-register ownership | debugger frontend需求 |
| multiple modifying debuggers | session/token合并 | 真实并行调试需求 |
| syscall interception | target-bound session + Phase 6 call/reply | Linux兼容、sandbox或高级调试实现 |
| simulated i386 syscall ABI | 64位DBT/runtime +低4 GiB guest pointers | 存在真实legacy workload使用者 |
| direct TSS IOPB | interval+bitmap+targeted revoke | mediated PIO和SMP revoke稳定 |
| string/REP PIO | 明确资源宽度审计 | legacy driver真实需要 |
| DMA/IOMMU advanced features | 专用阶段逐项实现 | 第一个DMA driver |
| shared futex | memory object identity+offset | 跨进程锁需求 |
| PI/robust futex | futex扩展 | 实时/pthread需求 |
| general weak refs | stable control block + try-upgrade | 至少两个真实kernel使用者 |
| dedicated IRQ stack | per-CPU IRQ stack | stack pressure/fully preemptible需求 |
| extra IST | 只为无法安全使用普通stack的异常 | 明确异常需求 |

## 变更规则

- 默认值可因真实实现问题、benchmark 或用户 API 体验修改。
- 修改前必须记录触发证据和影响专题。
- 不为“以后可能有用”提前实现表中 DEFERRED 高级机制。
- 性能优化必须保持已确认语义，优先增加 fast path，而不是引入第二套行为。
