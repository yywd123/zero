# Syscall Interception 与多 ABI 模拟

本文记录目标绑定的 syscall interception capability、架构 frame 投递、调试/过滤/模拟边界，
以及只运行 64 位用户态时模拟 32 位 syscall ABI 的能力范围。Linux/Windows应用兼容服务、loader、
profile和prefix见`compatibility.md`，第三方实现与许可证边界见`distribution.md`。

## 目标绑定的 Syscall Interception

状态：`CONFIRMED USE CASE; KERNEL WORKFLOW RESET REQUIRED`

本节中已有的modifying session、同步target wait、frame action和failure-policy枚举仅保留为需求输入；
在`Kernel Boundary Reset`对应的opaque event/suspend/resume contract冻结前，它们不是可直接实现或promotion的
normative kernel workflow。

### 决定范围

本决策确定：

- 授权进程如何观察、过滤、改写或模拟指定 process/thread 的 syscall。
- interception 与普通 debug capability 的授权和对象边界。
- entry instruction、执行模式、syscall ABI identity 和 frame wire format 之间的关系。
- interceptor death、timeout、detach、target death 和递归调用的基础语义。

本决策不确定：

- capability object type、rights bit、syscall number 和 descriptor 的精确编码。
- Linux syscall 的具体实现、支持表和用户态 server protocol。
- `SYSCALL/SYSRET` fast path 的汇编实现。
- 直接执行 ELF32、x86 compatibility mode、32 位 signal frame 或 32 位动态链接器。

### 基本模型

syscall interception 是独立、目标绑定、可撤销的高敏感 capability mechanism。它复用普通调试的
target identity、authorization lease、expiry、audit 和 safe-detach 模型，但不合并成一个默认全能
debug right，也不要求所有用途都开启全局 debug mode。

授权有两条明确来源：

```text
DEBUG_ROOT
    -> debug authorization lease
        -> attach an existing authorized target
        -> target debug capability or syscall-intercept session

loader/supervisor spawn authority
    -> create a new child process
    -> bind child ABI identity and scoped ABI-server lease before first start
    -> target syscall-intercept session for that child only
```

- 普通 debug capability 用于 safe-stop、register/memory inspect、patch 和 resume。
- syscall-intercept session 在目标 thread 的 syscall entry/exit 自动取得一次有界处理机会。
- 获得普通 debug authority 不自动获得 syscall interception。
- 获得 syscall observe/filter authority 不自动获得任意 memory/register debug authority。
- session 绑定目标 process 或单个 thread 的 kobject identity/generation，而不是 PID/TID 数值。
- session 保存 interceptor endpoint/call target、attach generation、作用阶段、rights、deadline 和失败策略。
- production ABI兼容不依赖 `DEBUG_ROOT`；spawn authority只能为本次受控构造的新child绑定session，
  不能借此attach任意既有process。
- 对已运行进程进行临时trace/filter/rewrite仍必须来自debug authorization、目标主动同意的
  self-attach policy或其他显式上级authority。

首版语义 rights 至少区分：

```text
SYSCALL_INTERCEPT_OBSERVE_ENTRY
SYSCALL_INTERCEPT_OBSERVE_EXIT
SYSCALL_INTERCEPT_FILTER
SYSCALL_INTERCEPT_REWRITE
SYSCALL_INTERCEPT_EMULATE
SYSCALL_INTERCEPT_ATTACH_PROCESS
SYSCALL_INTERCEPT_ATTACH_THREAD
```

精确数值编码延后到实现阶段 review。首版同一目标只允许一个 modifying session；只读 trace fan-out
通过后续独立 trace mechanism 完成，不让多个 interceptor 竞争修改同一 frame。

### Entry、执行模式与 ABI Identity

以下概念必须分离：

- execution mode：CPU 实际运行 64 位还是 compatibility mode 用户代码。
- entry kind：DPL3 software interrupt 或未来 x86-64 `SYSCALL`。
- ABI identity：本次 frame 应按 Zero、Linux x86-64、模拟 i386 或其他约定解释。
- interception policy：是否投递、允许哪些动作以及失败时如何处理。

Zero 的实现目标仍是 64 位内核和 64 位用户执行环境。不加入 `SYSENTER` 或 x86 compatibility
mode，不因支持多 ABI 模拟而承诺运行 32 位机器码。entry kind 只描述进入 ring 0 的 transport，
不能单独决定 ABI identity。

process 的 ABI identity 由可信 loader/spawn policy 在首次运行前设置。普通目标进程不能自行把其他
process 的 syscall 重定向给任意 server，也不能通过切换 ABI identity 扩大 authority。ACTIVE
process 的ABI identity首版不可变；切换需要构造新process或未来单独设计的全线程停止事务。长期允许的
identity namespace 可以包括：

```text
ZERO_X86_64
LINUX_X86_64
EMULATED_LINUX_I386
CUSTOM_64_BASE + assigned identity
```

`CUSTOM` identity由userspace root policy/loader分配为opaque token；kernel只比较token、generation和绑定的
enforcement attributes，不维护CUSTOM语义registry，也不能让未经授权的process替换既有绑定。

### Kernel Boundary Reset

ABI identity、syscall table、argument schema、foreign errno/signal/SEH/fd/HANDLE semantics和compatibility
policy属于userspace ABI server。Kernel只保存opaque identity/session token及其generation-bound enforcement
attributes，不维护Linux、NT、i386或CUSTOM语义registry，也不按identity名称选择foreign dispatcher。

Kernel transport最多负责target/session binding、trusted frame capture、bounded suspend/resume、deadline/cancel/
revoke和canonical user-return validation。Userspace server负责解释syscall number、pointer graph、structure layout、
filter/emulate policy和错误映射；同步API只能是userspace runtime对nonblocking transport与waitset的组合。

当前同步“target syscall -> kernel wait -> userspace reply -> kernel rewrite/emulate”模型必须在正式实现前完成
独立contract review；在该review前不得把frame rewrite、foreign ABI registry或native hostcall class提升为稳定kernel ABI。

### Architectural Syscall Frame

内核不得把 kernel stack 上的原始 trap frame、kernel pointer、padding 或 entry-stub 私有布局直接
共享给 interceptor。投递对象是 kernel-owned、固定宽度、size/version 前缀的架构 frame snapshot。

语义字段至少包括：

```c
typedef struct syscall_intercept_frame_x86_64_v1 {
    uint32_t size;
    uint16_t version;
    uint16_t architecture;
    uint32_t abi_identity;
    uint32_t entry_kind;
    uint64_t valid_mask;
    uint64_t request_id;
    uint64_t attach_generation;
    uint64_t target_process_generation;
    uint64_t target_thread_generation;
    uint64_t gpr[16];
    uint64_t user_rip;
    uint64_t user_rsp;
    uint64_t user_rflags;
} syscall_intercept_frame_x86_64_v1_t;
```

这里的结构只冻结语义方向，不是当前公共 ABI 的精确 layout；具体寄存器顺序、常量和尺寸必须在
实现前进入独立 ABI review。frame 必须足以表达完整的用户可见 x86-64 GPR state，但不得包含
kernel CR3、kernel stack、kernel GS base、内核 selector 或其他 ring 0 状态。

完整 frame 可以被观察，但回写由显式 action 和 `write_mask` 控制：

```text
CONTINUE
REWRITE_AND_CONTINUE
RETURN
DENY
TERMINATE_THREAD
TERMINATE_PROCESS
```

- entry 阶段可以按 rights 修改 syscall number 和参数寄存器。
- exit 阶段可以按 rights 修改返回寄存器。
- `FILTER` 可以放行或拒绝，但不能任意改写。
- `EMULATE` 可以跳过 native dispatcher 并提供结果。
- RIP、RSP、RFLAGS 的修改需要额外高级 control authority，默认禁止。
- CS、SS、kernel GS、CR3 和 kernel-owned metadata 永远不能通过 reply 修改。
- 所有允许的用户返回状态仍必须经过集中的 canonical address、selector、RFLAGS、mapping 和
  committed-state validation。

reply 必须同时匹配 request ID、attach generation、目标 identity 和当前 interception generation。
late、重复或跨 generation reply 稳定返回 stale，不能命中新 thread 或下一次 syscall。

### Entry 与 Exit 处理

```text
user syscall entry
    -> normalize trusted architectural frame
    -> resolve target-bound intercept session
    -> optional entry interception
    -> continue native dispatch, rewrite, deny, or emulate
    -> optional exit interception
    -> validate final user return context
    -> return to the same target thread
```

- 目标 thread 在等待 reply 时使用正式 kernel wait/call mechanism 阻塞。
- 不跨 sleep 保留普通 capability table reservation、用户 descriptor pin 或半完成 native syscall
  transaction。
- interception winner、cancel、deadline、target exit、server death 和 revoke 必须只有一个 terminal
  result。
- 默认只阻塞触发 syscall 的 thread；其他 target threads 可以继续运行。
- frame 中的用户 pointer 不因投递而稳定，其内容可以被其他 thread 并发修改。
- 需要一致进程快照的高级 debugger 必须另行取得 safe-stop authority；普通 Linux ABI server 不应
  每次 syscall 都 stop-the-world。

frame rewrite 只修改寄存器值，不自动授予读取或写入这些 pointer 所指内存的权限。interceptor 若
需要访问目标用户数据，必须另持与同一 target/lease 绑定的 memory authority，并通过 fault-safe、
range-checked 的跨 process copy/map mechanism 操作；不能获得目标 PGD 或任意 physical page。

### 递归与可信 Native Control Path

interceptor process 不能因处理目标 syscall 而递归拦截自己。每个被模拟 ABI 的 process 还需要一条
明确、最小、不可被 guest ABI session 截获的 Zero native control path，用于 IPC、memory、wait、
reply 和自身 teardown。

该路径不能通过“保留几个碰巧不冲突的 syscall number”、秘密vector或难猜的trampoline地址隐式
实现，因为不同 ABI 的number namespace会冲突，guest也可能尝试跳入runtime代码。实现前必须在
独立native-hostcall contract中选择内核可验证的机制，例如绑定thread/session generation的native hostcall entry class、
独立runtime process，或由sealed runtime gate配合不可伪造token建立的等价边界。仅有用户虚拟地址
检查不构成授权。native control path：

- 只开放完成 broker/runtime 工作所需的最小 Zero mechanism 集合。
- 仍执行普通 capability、pointer 和 syscall validation。
- 不允许目标 guest code 借此绕过其 ABI/interception policy。
- 不允许 interceptor reply 路径再次进入同一 session。
- DBT/runtime必须证明guest control flow不能伪造hostcall授权；无法证明时，guest执行与ABI server
  应拆到不同process并只通过capability IPC通信。

### Failure Policy 与 Safe Detach

session attach 时必须明确 server death、deadline、lease revoke 和显式 detach 的失败策略。可表达的
策略方向包括：

```text
FAIL_OPEN_NATIVE
FAIL_CLOSED
RETURN_CONFIGURED_ERROR
TERMINATE_TARGET
DETACH_AND_NATIVE
```

安全默认值按用途区分：

- observe-only debug/trace：`DETACH_AND_NATIVE`。
- sandbox/filter：`FAIL_CLOSED`。
- 非 native ABI 完全模拟：`TERMINATE_TARGET` 或定义明确的 fatal ABI failure。

`FAIL_OPEN_NATIVE` 只允许目标 ABI 本来就是可由内核 native dispatcher 正确解释的场景。Linux或
自定义 ABI 不能在 server death 后把同一个 number/frame 静默交给 Zero dispatcher。

detach/revoke 流程必须先禁止新 request，再对每个 pending request 选择唯一 terminal result，释放
session-owned wait/control state，最后发布 audit event。撤销 interception authority不能复活 DYING/
DEAD target，也不能覆盖其他 debug session 持有的 suspend reason。

## 只在 64 位执行环境中模拟 32 位 Syscall ABI

状态：`CONFIRMED`

### 决策

Zero 不把 x86 compatibility mode、ELF32 或 32 位机器码执行作为内核目标，但允许 64 位用户态
interceptor 模拟一个具有 32 位数据模型和 syscall calling convention 的 ABI。这个能力称为
“32 位 syscall ABI 模拟”，不能称为“内核支持运行 32 位程序”。

合法来源至少可以有两类：

1. 一个 64 位兼容 runtime/JIT 把 guest 32 位程序翻译为 64 位执行，并在 guest syscall 点提交
   `EMULATED_LINUX_I386` frame。
2. 一个 64 位测试/兼容程序显式构造受控 guest ABI invocation，用于协议测试或运行受限 legacy
   component。

内核不接受普通目标进程伪造任意 thread identity 的 frame。模拟 invocation 必须来自该 process
被 loader 授权的 ABI/runtime path，并绑定当前 thread 和 interception generation。

### 32 位 Frame 语义

模拟 i386 frame 可以使用固定宽度字段表达：

```text
EAX    syscall number / return value
EBX    argument 0
ECX    argument 1
EDX    argument 2
ESI    argument 3
EDI    argument 4
EBP    argument 5
EIP    guest instruction pointer metadata
ESP    guest stack pointer metadata
EFLAGS guest flags metadata
```

wire format 仍使用明确的 `uint32_t`/`uint64_t` 字段和 version，不使用宿主编译器 `long`、`size_t`
或指针类型。64 位 interceptor 负责：

- syscall number translation。
- ILP32 structure layout、alignment、time width 和 sign-extension rules。
- 32 位 fd、pid、offset、signal set 及其他 ABI-visible scalar 的转换。
- guest errno 和返回值截断/溢出检查。
- 把需要的操作映射到 Zero mechanism、VFS/service protocol 或纯用户态模拟。

所有 guest pointer 都是 32 位地址值。首版规定：

- pointer 转为目标地址时只做零扩展，不接受带非零高位的隐藏地址。
- guest 可寻址范围限制在目标 process 的低 4 GiB 用户区，并继续服从 null guard、mapping rights、
  W^X 和 user-copy validation。
- 32 位长度/offset 转换到 64 位时必须显式检查加法、乘法、range end 和 narrowing overflow。
- 不能直接把 host 64 位 struct 视为 guest struct，也不能原地 reinterpret nested pointer graph。

### 能力边界

该机制可以提供：

- i386 syscall number/calling convention 到 64 位 service calls 的翻译。
- ILP32 data structure marshalling。
- 在 64 位 runtime/JIT 管理的 guest address space 中运行 legacy userspace logic。
- 用同一 interception mechanism 做调试、过滤、记录和故障注入。

该机制本身不能提供：

- CPU 直接执行 32 位 x86 machine code。
- ELF32 load/relocation、32 位动态链接器和 TLS execution ABI。
- x86 segmentation、compat-mode selectors、32 位 exception/signal return frame。
- `SYSENTER`、32 位 `int 0x80` 硬件入口或从 ring 3 compatibility mode 返回。
- 对任意现有 32 位 Linux binary 的透明兼容承诺。

若未来真的要求直接执行未修改的 ELF32 binary，必须作为新的 execution-mode 项目单独 review，覆盖
CPU mode switch、loader、address-space layout、signal/exception、TLS、debugger、vDSO 和安全返回；
不能把本节的 ABI 模拟偷偷扩展成半套 compat mode。

### 采用原因

- 保持内核、scheduler、entry/return 和工具链只有一个 64 位执行模型。
- 多 ABI translation 放在可重启、可隔离、可审计的 ring 3 server/runtime 中。
- 完整但受控的 frame 足以支持 Linux兼容、sandbox、trace 和高级调试，而不固化 Linux 语义到内核。
- 允许将来运行经过 DBT/JIT 的 legacy workload，同时不承担直接执行 32 位代码的长期复杂度。
- 明确低 4 GiB pointer 和 ILP32 marshalling 规则，避免“寄存器看起来能装下”造成虚假兼容。

### 不采用的方案

不采用在当前内核加入 x86 compatibility mode、`SYSENTER` 和直接 ELF32 execution。

主要原因：

- 它不仅是 syscall 参数翻译，还会扩大 entry、return、selector、signal、TLS、loader、debug 和安全
  验证矩阵。
- 当前没有必须直接运行未修改 32 位 binary 的需求。
- 32 位 legacy 支持会长期进入所有异常、调度和返回路径，成本远高于用户态 DBT/ABI translation。

不采用把 32 位 frame 填进通用 64 位 frame 后不标 ABI identity。

主要原因：

- pointer extension、signed scalar、structure layout 和返回值 narrowing 会产生歧义。
- 同一 syscall number 在 Zero、Linux x86-64 和 i386 中没有共同语义。
- audit、debug 和 failure policy 无法判断应该由哪个 interpreter 处理。

## 实现阶段

- Phase 3 只提供 formal wait、deadline、cancel、endpoint 和 private futex 基础，不实现 interception。
- Phase 4 的spawn/bootstrap descriptor只保留opaque process ABI/personality token；未实现interception时只接受
  native Zero identity。Native hostcall不预留kernel ABI字段，等待独立contract。
- debug safe-stop、target memory/register authority 和 authorization lease 成熟后，interception session
  才能进入实现 review。
- Phase 6 的 call/reply/completion、deadline、cancel 和 server-death terminal semantics 是 syscall
  interception 的直接前置条件。
- Phase 6 后设置独立的ABI/interception子阶段，先冻结opaque event/suspend/resume、target memory authority和失败竞态；
  observe/filter/emulate为userspace server policy，不自动形成对应kernel action集合。
- VFS 与基础系统服务稳定后再按`compatibility.md`实现有实用价值的Linux x86-64 profile；Windows
  x64 runtime/server不以内核NT syscall table为主要兼容接口。
- `EMULATED_LINUX_I386` 只有在存在 64 位 DBT/runtime 使用者时实现，不作为 Linux x86-64兼容的
  前置条件。

## 实现不变量

- 没有合法debug attach authority、spawn-time child binding authority或目标明确self-attach authority
  时，不能创建目标 interception session。
- process/thread target、lease、session、request 和 reply 都必须使用不可复用 identity/generation。
- 原始 kernel trap frame 和 kernel pointer 永不出现在用户 ABI。
- entry instruction 不决定 ABI identity，ABI identity 也不授予 interception authority。
- reply 只能修改 rights、阶段和 write mask 允许的字段，最终 user context 必须重新验证。
- interceptor不能通过 observe/filter authority隐式读取目标全部用户内存。
- server death、deadline、cancel、revoke、detach和target death只有一个 terminal winner。
- 非 native ABI 不得 fail-open 到 Zero dispatcher。
- guest 32 位 pointer 永远不能绕过低 4 GiB、mapping permission或user-copy检查。
- 模拟 32 位 ABI 不得在文档、feature flag或用户接口中宣称支持直接执行 32 位程序。
- attach、rights grant、frame rewrite、emulate、deny、timeout、server death和detach必须产生有界audit
  event；默认日志不得记录完整敏感参数或用户内存内容。
