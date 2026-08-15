# Silent Boot Structured Diagnostics 契约

## 目标与边界

正常运行期间kernel不初始化或使用COM1。Silent boot诊断不能通过恢复kernel console、轮询普通串口marker或扩大
timeout解决。该机制只建立：

- 无分配、无锁、无clocksource依赖的结构化progress record；
- terminal owner在fatal或diagnostic终态中有界导出已commit record；
- Host把guest completion、organic fatal和host请求后的diagnostic snapshot严格分开；
- COM1失败、QMP失败、NMI未投递、CPU未ready和证据损坏时fail closed降级。

本契约不把diagnostic snapshot当健康证明，不允许fallback evidence制造PASS，也不声称guest能识别QMP来源。

## 结果分类

Terminal envelope分为：

```text
kind=completion reason=production-acceptance trigger=guest
kind=fatal reason=panic|exception|machine-check|nmi-unclassified trigger=guest
kind=diagnostic reason=nmi-snapshot entry=architectural-nmi origin=unknown
```

Guest收到vector 2只能证明architectural NMI entry发生，不能证明QMP、watchdog或具体硬件来源。只有host receipt可以记录：

```text
action=qmp-inject-nmi
qmp_outcome=accepted|rejected|unknown
correlation=associated|unproven
```

QMP `return`只证明QEMU control plane接受对应command ID，不证明vCPU收到NMI。

## PASS与诊断隔离

PASS只来自diagnostic intent发布前完成的显式guest completion transaction：

```text
WAITING
    -> COMPLETION_RECEIVED -> PASS
    -> ORGANIC_FATAL -> FAIL
    -> OBSERVATION_DEADLINE
         -> durable diagnostic intent
         -> inject NMI
         -> DIAGNOSTIC -> INCOMPLETE/FAIL with evidence
         -> NO_DUMP -> ERROR
```

Host一旦持久化`diagnostic_intent`，本次attempt永久禁止PASS。随后出现的completion分类为
`TAINTED_AFTER_DIAGNOSTIC`。Diagnostic、QMP stop、GDB、raw register和partial dump都只能解释失败或不完整状态。

短期production自动验收使用独立acceptance artifact/profile，在精确ready transaction后由guest主动进入terminal completion。
普通shipping production artifact不主动结束；长期由userspace observability/UART challenge-response验证exact artifact。

## Structured Record

第一阶段增加全局early-BSP sidecar；后续迁移为early-BSP ring加per-CPU rings。Record使用固定slot，不使用variable-length
payload，也不建立有限容量MPMC overwrite ring。

每条record至少包含：

```text
begin sequence
schema/event ID
source/CPU validity flags
status
four fixed arguments
integrity value
end sequence
```

不变量：

- slot大小和数量编译期固定；
- 不保存fatal reader需要跟随的pointer或外部length；
- writer先invalid slot，再写atomic payload，最后release commit；
- reader只执行一次bounded before/copy/after验证，不等待writer；
- 单个active或损坏slot不使其他record不可用；
- sequence只声明ring内顺序，跨CPU不声明严格总序；
- timestamp和CPU ID可显式unavailable，禁止用零伪装有效值；
- NMI/fatal路径只读，不向normal record ring追加；
- publication不调用allocator、spinlock、clocksource、formatter、`printk()`或serial。

第一阶段record用于事实型progress。自由文本继续留在现有byte ring；后续迁移为typed formatted-message record，但oracle
永远不依赖自由文本payload。

## Boot与VT-d事件

启动事件至少覆盖：

```text
BOOT_KERNEL_ENTER
BOOT_MEMORY_READY
BOOT_GUARDED_STACK
BOOT_ACPI_READY
BOOT_BSP_DIAGNOSTIC_READY
BOOT_RUNTIME_READY
PRODUCTION_INIT_BEGIN
PRODUCTION_READY
```

VT-d事件至少覆盖：

```text
VTD_ACTIVATION_BEGIN
VTD_PREFLIGHT_COMPLETE
VTD_TABLES_PUBLISHED
VTD_FAULT_READY
VTD_ROOT_COMMITTED
VTD_POLL_BEGIN
VTD_POLL_COMPLETE
VTD_TRANSLATION_COMMAND
VTD_ACTIVE
VTD_FAILED
```

可能卡死的MMIO poll在第一次read之前commit `POLL_BEGIN`，记录unit、offset、mask和expected。成功时发布observed值和
iteration count。只有`POLL_BEGIN`时必须解释为“可能卡在第一次MMIO read”，不能称为timeout。

所有硬件poll同时使用monotonic deadline和独立固定iteration/read budget。Clock不前进时iteration budget仍保证返回。

## NMI Capture与CPU Readiness

后续NMI阶段固定顺序：

```text
save raw GPRs before clobber
normalize kernel GS
fail-stop recursion guard
copy raw frame to fixed per-CPU crash slot
release commit local slot
classify fatal-stop target / diagnostic / unclassified NMI
owner election
non-owner halt
owner bounded terminal dump
```

分类规则：fatal-stop target/owner沿用既有ACK/返回路径；diag-ready（`CPU_DIAG_READY`）且不在fatal-stop中的
vector 2分类为diagnostic，输出`kind=diagnostic reason=nmi-snapshot`；未diag-ready或无法安全snapshot的NMI
（以及#DF/#MC）落回`reason=ist` fatal路径，host按organic fatal处理。结果分类中的`nmi-unclassified`是
该fatal路径的抽象枚举名，guest当前以`ist` reason提交同一envelope语义。

每个CPU先保存自身context再参与owner election。新增`CPU_DIAG_READY`，不能以`CPU_STARTED`代替。Owner优先BSP；BSP未响应时
其他已capture CPU经过固定instruction budget后才可成为fallback owner。已有terminal owner被NMI打断时必须返回原dump路径，
不能因owner CAS失败而halt。

第一批per-CPU crash slot采用one-shot publication，不覆盖首条capture。固定record包含source、validity flags、APIC ID、vector、
error、完整GPR block、RIP/CS/RFLAGS/RSP/SS及可用的CR2/CR3；panic只声明实际可取得的RIP/RSP/RBP/CR3，禁止伪造完整GPR。
Assembly必须在`rdmsr`、`swapgs`判断、guard和C参数构造前保存全部GPR。Slot commit发生在fatal-stop ACK和owner election之前；
因此ACK只可代表已commit capture。`CPU_DIAG_READY`只在GS、三组IST及正式IDT全部可用后release发布，fatal stop只定向该集合。
`capture.v1`继续提供bounded summary；`cpus.v1`以canonical lowercase hex完整导出最多256个CPU的slot与寄存器证据。

`capture.v1`固定字段为`status`、`ready_cpus`、`committed_cpus`、`targeted_cpus`、`targeted_committed`、
`local_status`、`local_source`、`local_vector`和`local_rip`。`local_source`只允许IST=1、exception=2、panic=3；
`local_status=missing`时后三个local evidence字段必须全零。`status=complete`只表示local已commit且所有target均有commit，
不表示已完整串行化所有CPU寄存器。ready前panic不得读取GS-relative per-CPU状态，summary降级为local missing。

`cpus.v1` begin固定包含`status=complete|truncated`、`encoding=hex`、`total_cpus`、`serialized_cpus`和
`payload_bytes`。Entry按APIC ID严格递增；前缀为little-endian `u32 apic_id`、`u8 slot_state`和`u8 cpu_flags`。
Slot state 0/1/2分别表示missing/active/committed；CPU flags记录diagnostic-ready、targeted、acknowledged和local。
Committed entry随后携带source、validity、vector、error、15个GPR及RIP/CS/RFLAGS/RSP/SS/CR2/CR3，总长193 bytes；
missing/active entry仅有6-byte前缀。ACK必须蕴含targeted和committed，targeted必须蕴含diagnostic-ready。
`capture.v1`与`cpus.v1`由同一次slot snapshot生成；完整section必须与capture及stop计数严格一致。超过256个CPU时
明确输出`status=truncated`，不得冒充完整per-CPU证据。

Recursion guard只能在CPU已经压入硬件frame后检测重入，不能使同一IST栈的嵌套frame可恢复。因此正常单次terminal-owner NMI
允许返回原dump路径；检测到nested fatal IST时一律fail-stop，不尝试`iretq`。#DF和#MC仍是不可恢复fatal。

若多个ready CPU同时进入fatal，CAS落选CPU必须在owner的`PREPARING/STOPPING`阶段等待target publication；被定向后先ACK
再halt，owner已进入`TERMINAL`时才可直接结束等待。

在`DIAG_BSP_LOCAL_READY`前，host只能依赖QMP/GDB/raw QEMU evidence，kernel不承诺NMI terminal。

## Terminal Output Budget

Terminal sink使用一次dump-wide budget，而不是每次write重新取得预算：

```text
maximum output bytes
maximum UART polls
maximum records
maximum stack frames
latched UART failure
```

输出优先级：envelope、kind/reason、primary RIP/RSP/CR3、latest progress、capture/stop masks、VT-d phase、optional records、
optional stack、end marker。第一次UART budget耗尽后所有后续write变为no-op并halt。

当前固定上限为384 KiB实际wire bytes（换行插入的CR也计数）、2,097,152次UART line-status read、256条
structured diagnostic record和32个stack frame。每次LSR read都扣减poll budget；byte或poll耗尽会latch failure，
后续write不再访问UART。Primary顺序为envelope/reason、stop、capture、完整`cpus.v1`，随后才是stack、sidecar和ring。

Integration profile `fatal-uart-busy`在terminal seize时将TX readiness固定为false，必须通过同一2,097,152-poll路径耗尽，
不能用立即返回的synthetic shortcut替代。成功验收要求guest读取真实poll-budget exhaustion latch，QEMU经独立debug-exit以专用status 9在watchdog前退出，serial中不存在guest diagnostic envelope或PASS；Host必须在清理前保留raw serial哈希与active manifest副本。
完整envelope且不得包含guest PASS evidence。Host写入`scaffold.uart-transport.v1` receipt，固定声明manifest injection、
`transport_outcome=poll-budget-exhausted`、`terminal_envelope=not-complete`、`watchdog=not-fired`和
`diagnostic_verdict=no-pass`。Host Gate可据此PASS，但该PASS只证明故障路径有界，绝不构成guest completion。

Remote CPU stop不完整时发布`terminal_ownership=unproven`。该stream可用于诊断，但不能证明唯一writer、严格顺序或PASS。

## Scaffold状态机

Host使用独立deadline：

```text
completion_deadline
diagnostic_dump_deadline
qmp_operation_timeout
shutdown_deadline
host_watchdog_deadline
```

QMP session必须使用bounded connect retry、capability negotiation、unique command ID、matching response、event journal、
`query-status`、`inject-nmi`、`stop`、`quit`和bounded reconnect。QMP/HMP fallback不得静默改变CPU targeting语义。

QEMU在x86启用local APIC时，`inject-nmi`（QMP与HMP `nmi`一致）通过**LINT1 LVT entry**投递（`apic_local_deliver(s, LINT1)`），
该entry被mask时NMI静默丢弃。因此guest在BSP和AP的APIC初始化中把LINT1固定编程为`APIC_LVT_DELIVERY_NMI`（unmasked NMI delivery），
使host注入的diagnostic NMI能到达vector-2 IST handler；handler仍只声明`architectural-nmi/origin=unknown`，不假设具体host来源。
该配置不改变guest内建ICR-based NMI IPI（fatal-stop target/owner）语义，integration的self-NMI路径不受影响。

Attempt evidence绑定：

```text
attempt UUID
boot nonce
diagnostic token
artifact/build/symbol identity
QEMU process start identity
QMP socket identity
serial byte offsets
```

注入前durable记录command ID、diagnostic token和serial offset。Terminal关联依赖identity及byte-stream order，不依赖host/guest
wall-clock建立因果关系。

## 降级矩阵

```text
completion before diagnostic    PASS
organic fatal before diagnostic FAIL
diagnostic snapshot complete    INCOMPLETE with evidence
NMI accepted, no guest dump     FAIL: NO_DUMP
QMP rejected NMI                ERROR: UNSUPPORTED
QMP outcome unknown             ERROR: QMP_UNKNOWN
QEMU exited before completion   FAIL: EXITED
QMP stop/GDB captured state     INCOMPLETE with live evidence
QMP and QEMU unresponsive       TIMEOUT
identity mismatch               EVIDENCE_INVALID
runner interrupted              INTERRUPTED
```

## 分阶段实施

1. 增加structured sidecar、boot/VT-d progress及poll iteration budget；保留旧byte ring。
2. Fatal dump增加sidecar section并在QEMU中shadow比较，不改变NMI owner或runner verdict。
3. 增加per-CPU crash slot、recursion guard、`CPU_DIAG_READY`和capture-before-owner election。
4. 增加dump-wide UART budget及partial evidence salvage。
5. Scaffold实现可靠QMP session、diagnostic intent journal和atomic evidence publication。
   - 5a已完成：可靠session、明确outcome、side-effect no-replay、durable QMP JSONL journal、hash binding和atomic receipt publication。
   - 5b已完成：attempt UUID、build/artifact/RunSpec、QEMU process、QMP socket及serial offset/hash已由durable attempt journal绑定；
     attempt-bound `inject-nmi`会先发布one-shot diagnostic token、QMP command ID和pre-command serial observation，capture验证QMP及
     terminal serial relation但不声称精确因果ordering，literal及HMP NMI路径均不能绕过intent，
     intent发布后Debug永久禁止PASS。Guest boot nonce在kernel entry一次性使用bounded `RDSEED`生成128 bit，失败后完整回退bounded
     `RDRAND`，两者不可用时提交显式`unavailable`；strict `zero.dump.boot.v1`由retained serial绑定attempt UUID。
6. 独立production acceptance completion artifact已完成：shipping init继续常驻，只有
    `PRODUCTION_ACCEPTANCE_COMPLETION=1`变体在最后ready assertion后正常零状态退出；kernel在首次退出
    线性化中一次性提交authority，停止其他CPU并输出`reason=production-acceptance`、strict
    `zero.dump.production.v1`、stop及retained ring。Scaffold只从完整decoded envelope得出PASS，QMP仅做
    dump后的普通收尾。隔离Debug/Release profiles已验证init fail、kernel fatal、COM2 payload mismatch、
    QMP quit unknown/no-replay和shipping timeout；strict production receipt使用`expected_outcome`绑定对应
    typed terminal evidence。
7. Production deadline NMI diagnostic fallback已启用：guest把非fatal-stop、diag-ready的vector 2分类为diagnostic，
    输出`kind=diagnostic reason=nmi-snapshot entry=architectural-nmi origin=unknown`及`zero.dump.diagnostic.v1` section后halt；
    runner在`completion_deadline`先durable发布diagnostic intent再`inject-nmi`，在`diagnostic_dump_deadline`内有界等待snapshot，
    并按降级矩阵分类（`expected-deadline-nmi`/`no-dump`/`qmp-rejected`/`qmp-unknown-diagnostic`/`exited`）。isolated
    Debug/Release `production-deadline-nmi-smoke` profiles通过；receipt固定声明`diagnostic_verdict=no-pass`，
    Host Gate的PASS只证明故障路径有界，intent发布后Debug永久禁止guest PASS。
8. 增加QMP stop和noninteractive GDB batch；最后逐步迁移全部普通日志到structured records。

每阶段独立验证，不把record migration、fatal owner重构、decoder替换和QMP注入合并为一个不可定位的大改动。
