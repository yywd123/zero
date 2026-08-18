# Debug Authority 与用户态调试

本文记录 Zero 的 debug boot policy、debug capability、ring 3 debug manager、目标发现、调试数据路径和 sealed code patch 原则。自动 syscall entry/exit 拦截使用独立 session capability，详见 `syscall-interception.md`。

KARCH-007同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-010同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

## Debug Root 与目标绑定的调试授权

状态：`CONFIRMED`

### 决定范围

本决策确定 debug authority 的启动来源、授权控制平面和实际调试操作责任边界，不决定：

- kernel command line 的最终参数语法。
- debug manager 的服务协议和界面。
- debug capability rights 的最终数值编码。
- GDB remote protocol 或其他 debugger frontend。
- software breakpoint overlay 的具体页表实现。
- audit log 的持久化格式。

### 决策

调试使用独立 capability authority，不通过放宽 seal、W^X、process mapping right 或 kernel memory protection 实现。

#### Boot Policy

- 内核只有在显式 debug boot mode 下创建初始 `DEBUG_ROOT` capability。
- release/production mode 不创建 `DEBUG_ROOT`。
- `DEBUG_ROOT` 只通过 bootstrap 传给指定的 ring 3 debug manager service。
- debug manager 是普通 ring 3 process，不是 ring 0 kernel worker。
- 普通应用、系统服务和 driver 不会仅因系统以 debug mode 启动就自动获得调试能力。
- debug mode 不关闭 NX、W^X、SMEP、SMAP、capability validation 或 user/kernel isolation。

#### Control Plane

debugger 向 debug manager 请求调试目标：

```text
debugger
    -> debug manager: locate/attach PID or TID, requested rights
    -> debug manager: resolve identity and apply policy
    -> kernel: derive target-bound debug capability
    -> debugger receives attenuated debug capability
```

- PID/TID 只用于 discovery、UI 和日志，不是授权凭据。
- 最终权限必须是绑定具体 process/thread kobject 及 generation 的 capability。
- debug manager 负责调用者认证、授权策略和 rights attenuation。
- debug manager 不需要代理每次 memory/register operation。

#### Data Plane

debugger 获得目标绑定 capability 后，直接调用内核 debug mechanism：

```text
debugger
    -> debug_suspend(debug_cap)
    -> debug_read_memory(debug_cap, ...)
    -> debug_read_registers(debug_cap, thread_cap, ...)
    -> debug_patch_code(debug_cap, ...)
    -> debug_resume(debug_cap)
```

- 内核负责 capability validation、目标一致性、thread stop handshake、memory/register access、page-table update、TLB shootdown 和安全 resume。
- debug manager 不直接写目标页表、物理内存或 kernel object。
- thread-specific 操作同时提供 thread capability 时，该 thread 必须属于 debug capability 绑定的目标 process。

#### Rights 分离

debug authority 至少按语义拆分，不能只有一个默认全能调试位：

```text
DEBUG_INSPECT
DEBUG_READ_MEMORY
DEBUG_READ_REGISTERS
DEBUG_WRITE_REGISTERS
DEBUG_WRITE_DATA
DEBUG_CONTROL
DEBUG_PATCH_CODE
DEBUG_TERMINATE
```

约定：

- `DEBUG_PATCH_CODE`、`DEBUG_WRITE_REGISTERS` 和 `DEBUG_TERMINATE` 默认不授予。
- rights delegation 只能减少，不能超过 debug manager 持有的 authority。
- debug capability 默认不可通过普通 transfer 任意扩散；若需要转交，必须由明确 delegation policy 允许或由 debug manager 重新派生。
- debug manager 自身默认不可被其普通客户端调试，避免递归取得 `DEBUG_ROOT`；如需调试 debug manager，必须通过更高层启动/控制策略单独授权。
- syscall observe/filter/rewrite/emulate 不合并进上述普通 debug rights；它们使用同一 authorization
  lease 下独立派生的 target-bound syscall-intercept session，避免 register inspect 自动升级为持续
  syscall interception，或 observe-only session 自动获得目标 memory authority。
- debug authority用于对既有目标进行调试式attach；production ABI server还可以由loader/supervisor
  在child首次启动前通过受限spawn authority绑定，不要求release boot创建`DEBUG_ROOT`，但该路径不能
  attach任意既有process，详见`syscall-interception.md`。

#### Sealed Code Patch

调试 sealed executable code 不撤销普通 seal，也不创建用户可见 RWX mapping。

推荐长期流程：

```text
debug_patch_code
    -> validate DEBUG_PATCH_CODE and target generation
    -> suspend all target threads that may execute the range
    -> wait until target process is not executing the affected page
    -> validate sealed executable mapping and expected bytes
    -> create private copy-on-write debug overlay page
    -> apply breakpoint/patch in kernel-controlled writable view
    -> map private page RX into only the target process
    -> synchronous TLB shootdown
    -> perform architecture instruction synchronization
    -> resume according to debugger request
```

- 不修改共享 executable backing object。
- patch 默认只影响目标 process。
- target process 不获得 overlay 的 writable mapping。
- detach/remove breakpoint 时恢复原始 sealed RX page 或重建对应 overlay。
- debug overlay 是调试机制的临时状态，不改变原 backing object 的 seal。

Phase 1 可以只实现 inspect、safe stop、register/memory read 和 fault record。software breakpoint overlay、single-step 和 code patch 可以后续实现；Phase 1 不为调试方便破坏 seal。

### 采用原因

- debug authority 与普通 process/memory authority 分离，seal 和 W^X 仍是稳定系统不变量。
- ring 3 debug manager 负责策略，符合内核提供机制、用户态提供策略的边界。
- debugger 获得受限 capability 后直连内核数据面，避免 debug manager 成为所有读写操作的性能瓶颈。
- capability 绑定实际 kobject/generation，避免 PID/TID 重用攻击。
- private RX overlay 允许软件断点而不影响其他共享同一 executable image 的 process。
- production boot 不创建 root authority，减少意外调试入口。

### 不采用的方案

不采用 debug mode 下全局关闭 seal 或 W^X。

主要原因：

- 所有 process 都会失去代码完整性保护，而不是只授权具体 debugger/target。
- debug-only bug 会掩盖 production permission 问题。
- 任意 compromised process 都可能利用放宽后的 RWX 行为。

不采用把 `DEBUG_ROOT` 发给每个 debugger 或普通 process。

主要原因：

- 无法实施目标、调用者和 rights policy。
- 任意 debugger compromise 会获得全系统控制权。
- capability delegation 和审计失去意义。

不采用 debug manager 代理所有调试数据操作。

主要原因：

- manager 成为高频 memory/register access 的瓶颈。
- manager 被迫长期持有每个目标的全部敏感状态。
- 内核仍必须完成安全 stop、页表修改和 TLB shootdown，额外代理没有安全收益。

### 实现不变量

- 没有 `DEBUG_ROOT` 或其合法派生 capability 时，不能创建目标 debug capability。
- PID/TID lookup 的结果必须在 capability derivation 时重新验证 kobject identity 和 generation。
- debug capability 只能作用于其绑定目标及明确允许的 child thread。
- target process DEAD 后，绑定的 debug capability 必须返回 peer-dead/stale，不得命中新 process。
- 修改 registers 前必须安全停止目标 thread。
- 修改 executable mapping 前必须停止所有可能执行该 mapping 的目标 threads。
- debug API 不得读取或修改 kernel virtual address、kernel stack、page table、capability table backing memory 或任意 kernel object bytes。
- debug memory access仍必须检查目标用户 mapping 和 operation right。
- debug patch 不得产生目标用户可见 RWX mapping。
- debug patch 不得修改共享 sealed backing page。
- debug attach、rights grant、register write、memory write、code patch、resume 和 terminate 必须产生可审计事件。
- debug mode 不改变普通用户异常、syscall validation 和 process teardown 规则。
- syscall interception reply 不能绕过集中 user-return validation；原始 kernel trap frame 不得通过
  debug capability 暴露给 ring 3。
- driver debug capability 不自动授予 MMIO、PIO、IRQ、DMA 或 device reset authority。

### 专题影响

- `capability.md` 需要定义 root authority、target-bound derivation、non-transferable/controlled-transfer flags 和 rights attenuation。
- `execution.md` 需要提供安全 thread/process stop handshake，不能由远端直接改 RUNNING 状态。
- `memory.md` 的 executable seal 和 private debug overlay 必须保持正交。
- `services.md` 需要定义 debug manager 的 bootstrap 顺序和 caller policy。
- `observability.md` 需要记录 debug audit event，同时避免泄漏敏感 memory content。
- `testing.md` 需要覆盖 PID reuse、target death、rights attenuation、sealed code patch isolation 和 production-mode denial。

### 未决问题

- `DEBUG_ROOT` 是否只存在一个，还是按 namespace/tenant 派生多个 debug authority domain。
- debug manager 如何认证本地 debugger caller。
- attach 是否需要目标 process 同意，及系统服务/driver 的额外 policy。
- read/write memory 是否需要 snapshot、stop-the-world 或允许 racy inspect 模式。
- hardware breakpoint 和 single-step 的 per-thread debug-register ownership。
- software breakpoint overlay 的 page granularity、共享和 detach 事务。
- audit event 由内核直接记录还是发送给 ring 3 audit service。

## Debug Authorization Lease 与 Expiry

状态：`CONFIRMED`

### 决定范围

本决策确定 target-bound debug capability 的授权父节点、manager death/revoke 语义和可选时间上限，不决定：

- lease object 的通用 capability ABI。
- renew syscall 或 debug-manager protocol 的具体参数。
- 默认 debug session timeout 数值。
- suspend、patch 和 detach 的完整状态机。
- 系统 suspend/resume 对通用 monotonic clock 的实现细节。

### 决策

每个 target-bound debug capability 必须依附一个由 debug manager 控制的 authorization lease：

- debug manager 从 `DEBUG_ROOT` 或合法上级 authority 创建 debug authorization lease。
- 目标 debug capability 是该 lease 的派生授权，不能脱离 lease 独立延长寿命。
- debug manager process death、lease close 或显式 revoke 会立即使全部派生 target debug capabilities 失效。
- target process death 同样使对应 capability 进入 peer-dead/stale 状态。
- manager 重启后不能静默接管旧 session；debugger 必须重新 attach 并获得新的 lease/capability。

debug authorization 可以附加 absolute monotonic expiry：

```text
expiry = UINT64_MAX
    no additional time limit

expiry <= now
    authorization expired

otherwise
    valid only while parent lease is valid and now < expiry
```

- expiry 只能缩短 parent lease 提供的授权，不能替代 parent lease。
- debugger 不能自行延长 expiry。
- renew 必须由 debug manager 明确批准，通过更新受控 lease state 或派生新的 capability 完成。
- renew 不得在 parent lease 已 revoke、closed 或 manager authority 已失效后恢复授权。
- 所有 deadline 使用 absolute monotonic time，避免相对 timeout 在多层转发中漂移。

有效性条件：

```text
debug capability valid =
    target generation matches
    && parent authorization lease is active
    && capability not explicitly revoked
    && monotonic_now < expiry
    && requested operation is within rights
```

#### Revocation 与 Safe Detach

lease revoke、manager death、expiry 或 target death 触发 debug session teardown：

```text
mark authorization inactive
    -> reject new debug operations
    -> prevent new suspend/patch acquisition
    -> settle or cancel in-flight debug operations
    -> remove temporary debug overlays/breakpoints when safe
    -> restore original sealed RX mappings
    -> perform required TLB shootdown/instruction synchronization
    -> release debugger-owned suspend tokens
    -> resume target only if policy and target state permit
    -> publish detach/audit event
```

撤销 debug authority 不得复活 DYING/DEAD process，也不得自动 resume 因其他合法原因保持 SUSPENDED 的 thread。debug suspend 必须由可追踪 token/owner 表达，detach 只释放该 debug session 自己持有的暂停原因。

### 采用原因

- manager death 时立即收回高敏感权限，不需要等待时间到期。
- optional expiry 支持临时调试授权和周期续期，而不削弱 parent authority。
- lease 提供显式 revoke，适合策略变化、用户退出 debugger 或安全事件。
- absolute monotonic expiry 不受 wall-clock 调整影响。
- manager 重启必须重新 attach，避免新实例不透明继承旧调试会话。

### 不采用的方案

不采用仅依赖 `expired_ts` 的时间租约。

主要原因：

- manager 崩溃或 authority 被撤销后，debugger 在超时前仍可继续控制目标。
- expiry 检查不能表达显式立即 revoke。
- debug manager 重启和 policy change 需要等待时间自然流逝。
- 较长 session 需要频繁续期，较短 session 又容易在合法长操作期间过期。

不采用 target debug capability 一经发放就完全独立存续。

主要原因：

- debug manager 无法收回错误授予或响应安全事件。
- manager death 后敏感 write/control/patch authority 无上级 owner。
- 与服务 lease、provider death 和 capability revocation 的总体模型不一致。

### 实现不变量

- 派生 debug capability 的有效期不得超过 parent authorization lease。
- manager death/lease revoke 必须在内核可信状态中使派生 capability 失效，不能依赖 manager 自己发送清理消息。
- expiry 使用 monotonic clock，不能使用可调整 wall clock。
- 每次开始 debug operation 前必须验证 target generation、lease、expiry 和 rights。
- 长操作开始后发生 revoke/expiry 时，必须进入定义明确的 cancel/settle path，不能继续无界执行。
- revoke 与 capability lookup/operation start 的竞争必须由原子状态决定唯一结果。
- detach 只释放该 session 自己持有的 suspend token、overlay 和 breakpoint state。
- detach 不得覆盖 target 同时发生的 process exit、fault 或其他 debugger session 状态。
- overlay 恢复和 mapping replacement 必须完成 TLB shootdown 后才能恢复目标执行。
- expired/revoked capability 必须稳定返回明确错误，例如 `-ESTALE`、`-EKEYREVOKED` 或最终确定的 Zero 错误码。
- renew 只能由具有对应 lease-management authority 的主体执行。

### 专题影响

- `capability.md` 需要支持 parent lease、派生对象撤销和可选 absolute expiry metadata。
- `execution.md` 的 SUSPENDED 状态需要多原因/token 模型，debug detach 不能错误恢复其他原因暂停的 thread。
- `memory.md` 的 debug overlay 生命周期绑定 debug authorization lease。
- `services.md` 的 debug manager restart 不继承旧 attach session。
- `testing.md` 需要覆盖 manager crash、explicit revoke、expiry/renew race、target death 和 detach overlay restore。
- `observability.md` 需要记录 grant、renew、expire、revoke 和 safe-detach 结果。

### 未决问题

- expiry 存储在每个 capability entry、共享 lease object，还是二者组合。
- renew 是原地更新共享 lease generation，还是派生新 capability 并替换旧 handle。
- in-flight read-only inspect 在 expiry 时允许完成，还是与 write/control 一样取消。
- safe detach 失败时是保持 target suspended、终止 target process，还是升级给 supervisor。
- 多个 debugger session 对同一 target 的 suspend token 和 overlay 合并规则。

## KARCH-007认证调试启动同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- “显式debug boot mode”必须由外部认证链绑定的根策略描述选择；普通命令行、测试清单、包profile或运行时服务不能启用调试或
  创建`DEBUG_ROOT`。Production始终建立普通根策略域，但不创建调试根授权。
- 若debug manager是首验证器，`DEBUG_ROOT`在其首线程前直接绑定；若为后续独立进程，根提交只建立绑定精确debug-manager身份和
  能力计划的一次性启动授权，内核在该进程首线程前直接安装实际调试根。
- 普通init、module manager和service registry不临时持有可转移的`DEBUG_ROOT`。身份不符、启动授权消费失败或能力安装失败时
  关闭式失败，不回退给其他进程。
- Debug和integration模式都不能关闭NX、W^X、能力验证、处理器隔离或IOMMU安全；测试配置不授予调试根或故障注入根。

## KARCH-010调试使用与脱离同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- KARCH-007只决定认证模式和`DEBUG_ROOT`安装；KARCH-010从该根开始固定ring 3 manager policy、目标实例绑定、rights衰减和内核数据面。
  PID/TID/debug ID仅用于发现，授权绑定精确Process/Thread及parent lease。
- Grant/delegate/renew/revoke在提交前建立operation identity、规范请求、查询授权和结果/墓碑；kernel lease commit sink发布唯一结果。
  Revoke结果原子关闭lease/descendant准入，audit不是授权操作的查询锚。Grant/delegate为每个新lease预留最终revoke/expire、descendant
  invalidation、结果和audit容量。
- Attach/detach使用同一operation/result规则；attach原子建立target-bound session/lease并预留最终detach、结果/墓碑及mandatory-audit
  关闭容量，未知返回不得按PID/TID重试。
  Detach发布唯一关闭结果后再按安全脱离规则结算overlay、暂停token和in-flight作用；同一查询锚返回单调settlement/debt状态及最终
  removed、`RETAINED/QUARANTINED`或target terminal，不能只通知Supervisor。
- Attach预建唯一close operation及debugger/manager/故障域外恢复查询授权；显式detach、manager death、parent revoke/close、expiry和
  target death竞争一个close-cause闸门并共享同一结算根。迟到触发不能发布第二关闭结果或删除剩余查询路径。
- Read disclosure提交与revoke/expiry竞争，revoke胜出后不复制新字节；racy inspect必须标记不一致。Write/register/control/patch/terminate
  服从作用提交，commit胜出后即使撤销也继续结算并可查询，不能把已提交作用改写为取消。
- 每个session、suspend token、overlay、breakpoint和in-flight operation共享不可放大结算根。多个session的overlay只在expected bytes和
  合并作用可证明兼容时组合，否则拒绝冲突操作。
- Detach只释放本session的暂停原因和作用。若overlay移除、TLB/指令同步或作用结算无法证明，目标保持安全暂停并进入
  `RETAINED/QUARANTINED`后通知Supervisor；只有预先授权和policy允许时才terminate，不能盲目resume。
- 所有grant/delegate/renew/revoke、attach、敏感read、write/patch/control/terminate和detach结果进入KARCH-010强制audit准入；audit delivery失败
  不复活授权或回滚已提交debug作用。
