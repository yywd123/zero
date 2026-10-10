# Integration Supervisor Manifest Spawn 契约

## 状态

本文记录现有integration-only Ring 3 supervisor复用production-shared `spawn_transaction`和
`supervisor_runtime`启动flat payload的机制。当前`common.thread_control_reclaim`消费runtime文件，
`common.ownership_reclaim`和`common.debug_write_reclaim`用各自guest复用同一机制。
交付链与production transport的共用边界见`integration-runtime-payload-audit.md`；本机制不是统一Root Bundle启动入口。

## 当前实现切片

当前实现已增加包内契约身份绑定：Spawn API epoch、Registry API/protocol epochs、非零issuer、32字节软件包摘要、
目标process identity和supervisor incarnation随`supervisor_runtime`、Spawn request/result及reconcile request传递。
Registry actor enrollment从Spawn result/request接收同一有效身份；Registry core在publish commit重新核对provider enrollment，
过期或错配一律fail closed。低层无身份enrollment helper仅供隔离legacy core/wire fixtures使用；Registry Wire V1布局和codec签名未改变。
Spawn完成只接受不可变字段一致、目标identity等于返回process identity且incarnation匹配的结果；迟到或不匹配结果进入
orphan reconcile并使当前spawn失败。该字段只属于包内C辅助面，不改变Registry/Spawn public wire layout。

## 目标

该机制把kernel harness直接创建payload process/thread的旧路径改为：

```text
validated manifest + runtime payload boot view
    -> kernel bootstrap一个固定integration-only smoke supervisor
    -> payload以R-only data mapping交给supervisor
    -> Ring 3 supervisor_runtime slot
    -> production-shared spawn_transaction
    -> child THREAD_START commit
    -> nonblocking PROCESS_WAIT
    -> reconcile/close
    -> supervisor退出并由kernel harness观察
```

Kernel只负责可信bootstrap、只读transport和最终观察，不再直接把runtime payload映射为可执行child code，也不再为
payload child调用`thread_create()`或`thread_start()`。

## 非目标

- 不允许manifest选择任意path、entry、virtual address、format、capability或restart policy；
- 不增加第二payload、payload catalog、Registry publication或service discovery；
- 不把flat payload改成Native Image Wire V1 artifact；
- 不开放production EFI/test payload加载；
- 不实现block/VFS、mount、namespace、fd、pager或零拷贝image sharing；
- 不承诺supervisor自身在child commit之后崩溃时自动回收child；该lifetime containment需要独立机制。

## Artifact边界

新增integration-only `ring3_smoke_supervisor` ELF/bin。它链接现有：

```text
user/runtime/runtime.c
user/service/supervisor_backend.c
user/service/core/supervisor/supervisor.c
user/service/core/supervisor/supervisor_runtime.c
user/service/core/spawn.c
```

Supervisor artifact可以由kernel `container.S`内嵌，因为它是固定可信bootstrap manager；runtime `ring3_smoke.bin`继续
完全外置，不能重新进入kernel link graph。Production artifact不得包含supervisor artifact、runtime payload、固定测试
payload ID或路径。

## Kernel Bootstrap

Kernel为每次smoke case创建三个resource domain层次：

```text
root test domain
    -> supervisor domain
    -> smoke child domain
```

Supervisor process记账到supervisor domain；smoke child domain保持原smoke约束，特别是`RESOURCE_CAP_ENTRIES = 32`。
Supervisor自身的capability、memory和thread消耗不得侵占child的32-entry quota，否则原smoke resource boundary语义会变化。
Child usage仍向supervisor/root祖先累计，因此supervisor/root每类quota必须覆盖自身bootstrap headroom与child最大用量之和，
不能只复制child的32-entry上限。

Kernel bootstrap顺序：

1. 创建supervisor process；
2. 第一个安装smoke child domain source capability，固定为handle `0x100000001`；source rights为
   `CREATE_PROCESS | DUPLICATE | REVOKE | CLOSE`，flags为`DELEGATABLE | REVOCABLE`；
3. 加载内嵌supervisor code并seal RX；
4. 建立supervisor stack；
5. 将validated runtime payload复制到`rounded_length`大小的独立memory object，清零页尾，对完整页对齐范围seal
   `NO_WRITE`并只以R映射到`0x600000`；
6. 不向supervisor安装payload memory capability；mapping自身持有object reference；
7. 创建supervisor初始thread，将`rdi=0x600000`、`rsi=payload_length`；
8. `thread_start()`只启动supervisor；
9. kernel释放临时object/thread/domain refs并等待supervisor process稳定退出。

Supervisor code仍映射到`0x400000`，stack保持现有integration test stack位置。Payload data mapping不能带EXEC或WRITE，
也不能与supervisor loader staging、child bootstrap或stack重叠。

## Ring 3 Flat Image Adapter

Runtime payload仍是flat binary，不伪装成Wire V1。Supervisor在内存构造一个单段parsed descriptor：

```c
entry_point = 0x400000
segment_count = 1
segment[0] = {
    virtual_address = 0x400000,
    memory_size = page_round_up(payload_length),
    data_offset = 0,
    data_size = payload_length,
    protection = RX,
}
```

Supervisor必须验证payload非NULL、长度非零且不超过64 KiB、page roundup不溢出。该adapter仅服务固定ID；它不是通用
flat image API，也不进入public header。

Child地址固定为：

```text
code             0x400000
bootstrap        0x680000
loader staging   0x700000
stack            USER_VADDR_MAX - 4 pages
```

不得使用`0x500000`作为bootstrap/staging，因为smoke payload将该地址作为必须未映射的负向探针。

## Capability安装

Supervisor固定持有smoke child domain source handle `0x100000001`。Spawn request只有一个install：

```text
source_handle        = 0x100000001
source               = HANDLE
operation            = DERIVE
expected_object_type = RESOURCE_DOMAIN
rights               = CREATE_PROCESS | CLOSE
bootstrap_tag        = 8
```

Child bootstrap为16字节，offset 8由spawn transaction写入实际child-table handle；runtime payload从入口参数指向的该字段读取domain，
不要求child slot编号等于supervisor source handle。Spawn core现有MOVE拒绝保持不变。
Branch在start前失败时revoke+close，start成功后commit close；不得把supervisor raw handle数值误当成child-table handle。
Source capability必须保留到branch commit/rollback结束；child获得的是衰减后的`CREATE_PROCESS | CLOSE`，不是source的
duplicate/revoke authority。

## Spawn事务

Supervisor spawn callback使用`zero_spawn_syscall_ops`同步运行完整`spawn_transaction`：

```text
PROCESS_CREATE
 -> SEGMENT_CREATE
 -> STACK_CREATE
 -> BOOTSTRAP_CREATE
 -> THREAD_CREATE
 -> PROCESS_INSPECT
 -> CAP_PREPARE/PATCH
 -> BOOTSTRAP_FINALIZE
 -> THREAD_START       // 唯一commit point
 -> LOCAL_CLEANUP
```

成功只在`started=true`、process handle非零、process identity非零且cleanup debt有界时交给`supervisor_runtime`。

固定`zero_spawn_context`：

```text
resource_domain          = 0x100000001
process_rights           = CREATE_THREAD | MAP_MEMORY | INSTALL_CAPABILITY |
                           TERMINATE | INSPECT | WAIT | BIND_LIFETIME |
                           DUPLICATE | REVOKE | CLOSE
process_capability_flags = DELEGATABLE | REVOCABLE
thread_rights            = START | INSPECT | TERMINATE |
                           DUPLICATE | TRANSFER | REVOKE | CLOSE
thread_capability_flags  = DELEGATABLE | REVOCABLE
abi_identity             = ZERO_NATIVE
loader_staging_address   = 0x700000
loader debt fields       = 0
```

Spawn callback context持久保存`spawn_transaction_t`，不能使用返回后丢弃的临时事务。Start前失败由spawn transaction执行
local cleanup、terminate、blocking wait和process close，child不得执行；若返回`SPAWN_ROLLBACK_ERROR`，callback必须持续调用
`spawn_transaction_cleanup_local()`直到`SPAWN_OK`后才报告spawn失败，持续失败由kernel watchdog判定fail-stop。Start后local
cleanup失败返回有效started process及cleanup handles，supervisor runtime进入terminate/wait/reconcile。Stale completion携带
process时由orphan reconcile取得全部ownership并完成terminate、wait、cleanup handles和process close。

该处的`orphan reconcile`是supervisor对已提交spawn transaction的ownership recovery，不表示
普通process可以脱离父级生命周期继续运行。

## Process Scope Contract

除`production init`外，普通 process 创建的 child 默认加入创建者的 process lifetime scope。
scope 是生命周期/故障传播边界，与 capability derivation lineage 分开建模；不能用 capability
parent-child 关系替代 process scope。

固定默认语义：

- parent 的退出提交一旦成功，禁止继续创建 child，并启动有界的异步 descendant termination
  cascade。
- cascade 必须覆盖整个 scope subtree；不能因为 child 当前没有 wait handle、已经 orphaned
  或 parent capability 已关闭而放弃终止。
- cascade 由 kernel scheduler/process reaper 分批推进，不能持有 process lock 同步遍历并递归
  调用任意用户回调。
- 已经退出或正在退出的 descendant 合并到已有 terminal state；重复 terminate 必须幂等。
- child 只有在显式 detach/adopt 成功后才能脱离 parent scope。detach 必须同时指定新的
  supervisor/service scope；没有接收者的 detach 不得成为隐式 daemonize。
- scope 转移必须是原子提交：转移失败时 child 仍属于原 scope；parent 退出与转移并发时，只有
  已提交的转移可以阻止 cascade。
- scope 的终止、转移和 cleanup debt 必须能由 wait/reconcile 观察；超过固定预算或无法收敛时
  进入 kernel watchdog/fail-stop，而不是静默保留活跃 descendants。

`production init` 是系统 root supervisor。它退出时不走普通 process exit 语义，kernel 直接
panic 并通过统一 terminal dump 停止系统；其 descendants 不另行提供独立存活例外。

上述通用 scope/cascade/detach/adopt 仍是待实现 contract。本文件当前已实现的`supervisor_runtime`
cleanup/reconcile只覆盖显式spawn transaction ownership，不等价于kernel-wide process scope。

## One-shot Supervisor状态机

固定配置：

```text
slot_count = 1
restart_budget = 0
base_backoff_ns = 0
maximum_backoff_ns = 0
stable_after_ns = UINT64_MAX
```

正常路径：

```text
STOPPED -> SPAWNING -> RUNNING_UNPUBLISHED
    -> nonblocking PROCESS_WAIT returns child exit
    -> RECONCILING
    -> caller records child status and requests supervisor_runtime_stop(token)
    -> provider_dead(no-op)
    -> service_reconcile(no-op)
    -> unenroll(no-op)
    -> cleanup handles close
    -> process handle close
    -> STOPPED/unoccupied
```

Poll budget固定为1，caller在每次step后检查state，保证观察到`RECONCILING`并在下一reconcile step前调用stop。正常child
exit不得被默认restart/backoff逻辑解释为新incarnation。Supervisor最终以child exit status退出；非normal reason、identity
或spawn error在尚无cleanup debt时以非零状态退出。Wait syscall错误或exit-record identity失配按当前shared runtime会保留
process ownership并继续等待，本增量将其定义为kernel watchdog捕获的fail-stop，而不声称supervisor可自行无债退出。
Reconcile/close callbacks按当前shared runtime契约必须
最终成功；持续失败会保持`RECONCILING`并由外层kernel watchdog判定fail-stop，本增量不伪造强制close或声称无债退出。

Host helper必须用注入的`NORMAL,status=37` exit record证明最终supervisor status选择37，而不是固定0；non-normal record
必须选择独立非零错误码。

## Ownership

Kernel：

- supervisor process reference保留到wait完成；
- code、payload和stack object在mapping成功后释放初始ref；
- thread start后释放thread创建ref；
- kernel临时child-domain ref只能在supervisor source capability安装成功后释放；child的process
  lifetime scope必须在spawn commit时绑定，不能依赖parent hierarchy的隐式 strong reference；
- supervisor teardown释放payload只读mapping的最后transport ref。

Supervisor：

- payload mapping是borrowed immutable bytes，无memory handle ownership；
- source domain capability保活child domain直到branch commit/rollback；start commit后child capability及child process account
  独立保活domain，supervisor teardown不应成为最后引用；
- spawn transaction在成功后把process handle及cleanup debt移交runtime；
- runtime reconcile先处理callbacks，再关闭cleanup handles，最后关闭process handle；
- supervisor退出前slot必须STOPPED且unoccupied，不能遗留本地capability debt。

## ABI与信任边界

不修改：

```text
Experimental Construction epoch
Experimental Process Wait epoch
Native Image Wire V1
Endpoint/Call ABI
syscall numbers
manifest schema
```

Kernel到supervisor的`rdi/rsi`约定和固定domain slot是integration-private bootstrap contract，不进入`include/zero/`。
Payload SHA-256仍由host runner绑定；supervisor只消费kernel已经验证并只读映射的固定payload bytes/length，不新增guest-side
密码实现。

Spawn child使用固定integration audit cookie，但cookie只是请求标签，不是authority。Kernel bootstrap在supervisor process上
设置一个不可由syscall创建或继承的integration-only child-factory authority bit；仅`QEMU_INTEGRATION_TEST` process factory在
creator持有该bit且cookie匹配时授予child `bootstrap_debug_write_authorized`。Smoke child不继承factory bit，因此即使持有
`CREATE_PROCESS`也不能为后代伪造debug权限。该组合使现有smoke debug output和未映射pointer `-EFAULT`探针保持不变；
production、其他creator和其他audit cookie均不得获得该权限。该policy不进入public ABI。

## Gate

Host/core Gate保持现有spawn transaction和supervisor runtime完整测试，并新增supervisor artifact构造/helper测试，至少覆盖：

- flat adapter长度0、超限、roundup和单段RX descriptor；
- spawn result到runtime result的ownership转换；
- normal exit在RECONCILING时stop并最终STOPPED；
- spawn失败无started process，post-start error保留started process进入terminate/wait；
- rollback close/revoke/terminate/wait失败保留持久transaction，并重试cleanup到无债；
- cleanup debt有界且process handle最后关闭。
- `NORMAL,status=37`透传为supervisor status 37，non-normal exit映射为非零错误；
- child初始capability table只有slot 1 domain capability，smoke quota filler精确为27。

Static/artifact Gate必须证明：

```text
common::smoke调用supervised smoke helper
kernel不再存在integration_test_platform_run_smoke_guest
runtime payload不传给integration_test_load_flat_guest_image作为child executable
ring3_smoke仍不在container.S或kernel artifacts
smoke相关artifact中container只新增ring3_smoke_supervisor，仍不得内嵌ring3_smoke；其他既有integration artifacts不变
supervisor ELF链接production-shared spawn/supervisor/runtime backend
production ELF/EFI不含smoke supervisor symbol、marker或binary
```

QEMU active必须出现精确marker：

```text
test: supervisor spawned runtime smoke verified
```

并保持smoke输出、resource quota probe、thread-control probe、active/focused test counts和page equality。Payload mutation仍只能
改变payload/manifest/ESP identity，不能改变kernel ELF/EFI；supervisor artifact变化应改变integration kernel identity。

完整退出Gate：GCC/Clang Host、repository static、GCC/Clang integration artifact、Endpoint focused、Call focused、active
aggregate、production q35 acceptance和`git diff --check`。

## 停止条件

出现以下任一需求时停止并重新review：

- 需要第二payload、任意path/entry/format或manifest capability/restart配置；
- 需要修改public/experimental ABI、syscall或Native Image Wire；
- 需要Registry publication、dependency graph或restart服务语义；
- 需要production EFI读取test payload；
- 需要完整block/VFS/mount/namespace/fd；
- 需要supervisor crash后的强child lifetime containment；
- 需要并发spawn共享同一loader staging address；
- 需要放宽smoke quota、地址负向探针或page baseline来通过测试。
