# 测试、故障注入与自动验收历史迁移稿

状态：`ARCHIVED; NON-AUTHORITATIVE`

当前长期测试契约见`../roadmap/testing.md`，工程机制见`../engineering/build-test-framework.md`与
`../engineering/integration-test-authoring.md`，当前事实见`../status/current.md`。
下文所有`CONFIRMED`、“当前”“唯一入口”“必须”和命令列表只按归档时历史快照阅读，不建立现行Gate、profile inventory、实现或TODO owner。

并发测试的目的不是提高“碰巧复现”的概率，而是验证
`../roadmap/concurrency.md`定义的ownership、publication、grace period和progress不变量。
Concurrency Gate 关闭前，任何后续 Phase 的功能测试通过都不构成开工依据。

KARCH-010同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

## 自动退出 Runner

状态：`CONFIRMED`

Integration运行的正常完成和受控故障必须自行退出；host watchdog只作为有界运行owner的最后兜底：

```text
success
    -> guest writes isa-debug-exit success code

kernel panic
    -> bounded panic dump
    -> guest writes panic code

局部 guest deadline
    -> 对应等待检测自身 deadline
    -> 写入对应失败码

global guest watchdog
    -> DEFERRED：仅在真实失效窗口无法由局部deadline覆盖时引入target-side整体预算
```

- target runner通过`integration_test_backend_t`完成PASS/FAIL/panic；测试case和suite不得直接访问QEMU端口。
- QEMU backend使用`isa-debug-exit`；其他backend可以提供真机mailbox、simulator stop API或hosted完成通道。
- `QEMU_INTEGRATION_TEST=1` 只是构建开关（供 `[build.integration]` profile 以 `make all` 使用），Makefile 自动定义 guest 测试宏；integration 运行不属于 Make 面，`make build-run/run-only/copy-esp` 在 `QEMU_INTEGRATION_TEST=1` 下直接报错。运行由 Scaffold runner 负责：`debug.py` 在私有 ESP 中 stage `test.mf`/`ring3.bin`，`integration_runner.py` 自行追加 `-device isa-debug-exit,iobase=0xf4,iosize=0x04`。
- QEMU integration mode使用canonical variant目录，形如
  `output/obj/<mode>/<arch>-<toolchain>-qemu-integration/`。每次运行的seed、iterations和named `inject` selection写入私有ESP staging
  目录中的runtime manifest，避免共享运行输入或重复编译同一kernel。
- 模块case位于`src/integration/tests/<module>.c`并导出一个suite；profile只组合suite和可选显式顺序。
- 目标架构NASM guest位于`src/arch/<arch>/bin/integration/<module>/`；production构建排除整个integration目录。
- 每个可能阻塞的关键等待必须有absolute deadline；是否增加覆盖整个guest registry的global watchdog由真实失效窗口证明。
- 当前局部deadline覆盖尚未完成全量审计；该实现缺口由`doc/status/current_todo.md`跟踪。Global watchdog不能用于掩盖缺失的局部deadline。
- 超时输出 current CPU/thread、wait reason、scheduler state和最后 progress marker。

## Artifact与运行矩阵

状态：`CONFIRMED`

测试参数不应无限扩展kernel build matrix。seed、iterations、named injection selection和focused profile属于runtime manifest，
运行复用canonical kernel并写入不同ESP staging manifest，不应扩展为新的长期build variant。

长期测试运行使用：

```text
canonical integration kernel
    + bounded experimental runtime test manifest
    + userspace test payloads
    + per-run evidence
```

- architecture、production/integration personality、debug/release和compiler validation仍可形成独立artifact。
- seed、iterations、named injection selection和focused profile属于runtime manifest；userspace test program属于独立payload artifact。
- 同一runtime矩阵必须记录并校验相同kernel hash；userspace payload hash和manifest hash单独记录。
- production artifact不得因为测试运行时配置而开启integration capability或fault injection。
- Manifest只能选择catalog登记的active/focused profile，不得按测试参数生成新的kernel variant。

VFS迁移的最小验收顺序是只读文件读取、有界manifest解析、userspace test payload加载、supervisor按manifest启动、
Scaffold校验canonical kernel hash。完整mount、namespace、fd和file-backed pager不阻塞这个测试纵切。

## 测试层级

- host unit：handle编码、range overflow、rights attenuation、descriptor parser、state helper。
- single-CPU integration：entry、syscall、fault、mapping、seal、IPC、futex。
- SMP integration：ownership、TLB shootdown、revoke、close/lookup race。
- CPU matrix：xAPIC/x2APIC，1/2/4/8 CPU，以及关键可选 CPU feature 组合。
- destructive VM：guard overflow、`#DF`、panic stop、driver death、forced teardown。
- fault injection：allocator/quota failure、target death、timeout和rollback。
- long stress：cap churn、map/unmap、waiters、thread exit和service restart。

## 必测不变量

```text
execution
    no double-CPU thread ownership
    DYING never returns LIVE
    final thread exits process

entry
    reject bad selector/RIP/RSP/RFLAGS/IOPL
    unknown syscall -> -ENOSYS

memory
    zero-fill
    commit rollback
    RWX and W/X alias rejection
    seal irreversibility
    user-copy fault fixup
    fitting output failure leaves descriptor unchanged
    authority is not visible before bounded output publication

capability
    stale generation
    move rollback
    recursive revoke
    close-vs-operation
    future handle remains invisible until complete result publication

IPC/futex
    no lost wake
    complete attachment transaction
    timeout/cancel/peer-death race
    futex mismatch does not sleep

device
    claim conflict/group expansion
    stale generation
    driver death revoke

lifecycle
    last ref in IRQ
    bounded deferred destructor
    double shutdown prevention
```

## 测试规则

- 并发/fault injection测试记录 deterministic seed，可复现。
- SMP 测试必须支持在状态发布、锁释放、IPI publish/ack、retire/reclaim 边界注入
  preemption、yield 和延迟；仅循环运行同一路径不算充分竞态测试。
- debug build在关键状态转换执行 invariant assertions。
- CPU feature缺失导致 skip必须明确显示，不能静默跳过。
- 每个 Phase有独立自动验收集合，不能只以“能启动”作为完成。
- 每次架构优化必须运行基础路径和fast path等价测试。
- `git diff --check`、强制全量构建和现有 unit tests继续作为每步最低门槛。

### 有界用户输出事务Gate

状态：`CONFIRMED`

状态改变型receive新增或迁移future-handle输出时必须确定性覆盖：

- prepare前、backing解析中、capability reservation后和final commit中的失败。
- fitting receive所有非零返回保持完整descriptor逐字节不变。Endpoint `-EMSGSIZE`回写fixed prefix并验证
  `inline_length/attachment_count/result_flags/required_size`，Call验证`inline_length/required_size`；其他
  fixed-prefix bytes必须等于input snapshot。
- 失败后FIFO/request、escrow、server binding、slot/quota和stabilization回到基线，合法buffer重试同一消息成功。
- Endpoint MOVE accounting覆盖target-exclusive quota reservation、shared ancestor不双计、source不足、abort释放和
  publish后不可失败ticket commit。
- success返回后attachment/reply handle立即可用，queue只dequeue一次；shared alias提前看到的future handle在
  state commit前lookup仍失败。
- Call binding prepare失败可回滚重试；`PREPARED` death在publish前失败并允许其他server重试，`COMMITTING`
  death只pending且在dequeue后terminal。
- Device scan按discovery rank 28 -> capability ranks 60/70持锁，cursor mutation不在capability callback中重取锁。
- 至少一个真实ring3 descriptor跨两个普通RAM页面；只读输出失败后可重试。
- host backend证明事务顺序，QEMU路径证明真实PTE验证、RAM backing和direct-map publish；二者不能互相替代。

Stabilized descriptor span最大4096 bytes，但锁内实际copy预算按operation限制：Endpoint最多536 bytes、Call最多
320 bytes、Device scan 16 bytes，并在Gate中记录实际最大值。扩大copy bytes、span、页面数或支持非RAM backing前
必须重新审查IRQ-off预算、capability全局锁竞争和immutable result object替代方案。

当前运行结果和未覆盖范围由`doc/status/current.md`及Scaffold result维护；本节不镜像host/QEMU测试数量、轮数或page baseline。

## 测试流程、作用与证据边界

状态：`CONFIRMED`

测试结果必须回答“验证了哪个不变量”，不能只记录命令成功。推荐从便宜、确定的层级逐步进入昂贵
压力层级；前一层失败时停止后续Gate，先保存seed、topology、named injection selection和guest完成行。

### 1. 静态与构建门槛

```text
git diff --check
make run-unittest
make all
make BUILD_MODE=release all
./scaffold build production-generic --mode release
```

- `git diff --check`只证明patch没有空白/冲突标记等机械问题，不证明代码正确。
- host unit tests用于纯状态机、parser、overflow、rights、transaction rollback和确定性并发helper；它们
  不经过真实ring3 entry、CR3、IPI或中断栈。
- Debug构建保留断言和低优化路径，适合尽早暴露状态机不变量。
- Release构建验证`-O2`/LTO下没有依赖未定义行为、调试时序或未优化布局。
- artifact Gate验证ELF/PE W^X、stack、relocation、build-id、未解析符号和测试代码隔离；它不启动VM。

### 2. 短Integration

短QEMU运行通常使用1到2 iterations，验证：

- EFI能够启动并进入完整guest test registry。
- ring3 entry/syscall/fault、scheduler、page table、IPC/futex和teardown真实路径可执行。
- 每项测试有明确PASS/FAIL，guest自行通过`isa-debug-exit`退出。
- 完成行的`pages=start/end`相等，证明本轮受监控的buddy page资源回到基线。

页数闭合不等于不存在所有泄漏：非buddy资源还要由对象计数、waiter count、resource account和artifact
检查覆盖。短运行也不能替代竞态压力。

### 3. Seed、Iteration 与随机顺序

- `ZERO_TEST_SEED`控制测试排列和软件注入决策，必须记录在失败报告中。
- 相同seed用于重放相同软件决策，但QEMU/KVM和SMP的真实指令交错仍可能不同。
- 未显式指定seed时，每次debug运行生成新的u32 seed，以避免默认Gate长期覆盖同一条测试排列；失败结果必须保存该seed，
  并通过rerun命令支持确定性重放。
- `ZERO_TEST_ITERATIONS`表示完整guest test registry重复次数，不是单个测试内部循环次数。
- `executed = 实际执行测试项总数`；`skipped`必须解释原因。正式多CPUGate设置
  `ZERO_QEMU_REQUIRE_NO_SKIPS=1`，单CPU允许明确标记的remote-only skip。
- 多seed用于改变测试顺序和注入选择；多iteration用于重复生命周期、回收和资源基线验证。两者不能
  相互替代。

### 4. Named Injection Selection

RunSpec的`inject`字符串数组在实现明确标记的test boundary、scheduler prepare/commit或fatal fault边界制造延迟/失败。
Manifest以`inject=[name,...]`保存精确选择，Guest一次解析为bounded typed set；数字布局不属于manifest ABI或receipt identity。

- `inject=[]`验证无主动扰动的基础路径。
- `inject=[boundary,sched-prepare,sched-commit]`验证wait publication、switch commit、terminate/cleanup、TLB progress
  等竞争。
- AHCI allocation/timeout/quiesce旧数字Gate已经退役；重建时必须登记唯一named injection和required typed evidence，不能用scheduler pause通过来声称driver fault injection已覆盖。
- 新增injection ID时必须登记唯一名称、typed domain、consumer、预期结果和required evidence；禁止alias、无consumer项目和raw bit判断。

### 5. CPU与APIC矩阵

- 1 CPU验证不依赖remote progress的基础语义，并允许明确的remote-only skip。
- 2 CPU是形成真正owner/waker、sender/receiver和TLB sender/target竞争的最小SMP配置。
- 默认发布拓扑为4 CPU；修改默认值必须更新profile、RunSpec identity和对应Gate。
- 8 CPU扩大同时sender、mailbox和scheduler ownership竞争，不代表无限扩展性证明。
- `max`验证x2APIC默认路径；`max,-x2apic`验证xAPIC fallback。二者通过都只属于QEMU CPU模型证据。

### 6. TCG 与 KVM

runner默认`ZERO_QEMU_ACCEL=tcg`。TCG较慢，但执行环境更可控，适合作为可移植自动Gate和固定
release evidence。开发者可显式设置：

```sh
./scaffold debug qemu-integration --accel kvm
```

KVM用于本机长时间压力和更接近硬件速度的SMP交错，不写入默认Gate。使用KVM前runner验证
`/dev/kvm`可读写，并打印实际accelerator。KVM通过不能替代TCG：host CPU、KVM版本和真实调度会影响
交错，可重复性弱于固定TCG环境；反过来，TCG通过也不能替代KVM/真机并发证据。

`./scaffold debug-matrix topology`是显式topology Gate，覆盖TCG与KVM的CPU/SMP组合；KVM
xAPIC 2 CPU。它要求`boot_dump.v1 guest.topology`中的`described_cpus`和`started_cpus`都精确等于
runner请求的SMP数量，并保留`-no-reboot`，防止AP triple fault重启被误判为普通测试失败。该target在
`/dev/kvm`不可用时明确失败，但不进入默认release或milestone Gate。

### 7. Watchdog 与退出码

- guest局部关键等待使用absolute deadline发现对应单项无进展；global guest watchdog保持`DEFERRED`，只有出现无法由局部deadline覆盖的
  guest级失效窗口才重新打开，且不能替代这些局部deadline。
- host watchdog只限制整个VM，预算来自profile解析后的`RunSpec.qemu_timeout_seconds`；它不根据历史test count猜测，也不修改guest单项deadline。
  临时CLI override必须进入resolved RunSpec和result identity。超时先通过QMP请求退出，再有界终止本次runner创建的QEMU。
- 正常PASS要求QEMU debug-exit host status为`1`且terminal dump reason为`test-pass`；
  `test: complete ... PASS`必须存在于解码后的kernel ring中，而不是COM1 live output。
- 首个测试失败立即停止后进入`test-fail` terminal reason，QEMU debug-exit host status为`3`；
  后续测试不得继续执行，避免把前置故障造成的连锁错误混入证据。
- 受控panic/fatal-stop使用独立预期status和reason；它不计入普通integration PASS，但必须使用
  相同的terminal dump和ring解析路径。
- `qemu-fatal-owner-nmi`只有在self-NMI handler设置completion flag且`iretq`返回被中断的terminal owner后才可输出
  `test: fatal owner NMI returned`；APIC delivery完成本身不得作为handler返回证据。
- fatal oracle要求controlled panic的`capture.v1`为complete、local source为panic、vector为0、RIP非零，且target/ACK
  与targeted/committed计数一致；complete `cpus.v1`必须恰有一个local panic record，所有target必须是已ACK的NMI/IST
  committed record，并与capture/stop精确交叉校验。partial-AP需同时覆盖x2APIC和xAPIC，证明只定向`CPU_DIAG_READY`集合，
  未ready CPU保留missing/active而不得被target或ACK。
- `fatal-uart-busy`必须精确绑定同名manifest injection，在无完整envelope和无guest PASS evidence时以poll-exhaustion专用status 9于watchdog前退出；
  host receipt固定声明poll budget耗尽、watchdog未触发和`diagnostic_verdict=no-pass`。该profile的Host Gate PASS不得提升为guest PASS。
- host timeout、局部guest deadline、未来global guest watchdog、kernel panic和普通assert failure必须分别记录，不能统一写成“QEMU失败”。

以上serial completion是历史测试实现事实，不是长期kernel COM1契约。当前证据统一为：
terminal owner输出typed dump，Scaffold从COM1物理输入解析dump，再从ring和primary sections
判断结果；kernel records通过capability-protected reader或配置后的用户态日志服务观察；用户态
UART输出证明driver/service数据面。COM1只能在terminal owner路径初始化并接管，不提供正常运行期
kernel日志流。

### 8. 长压测与失败处理

长压测至少记录：

```text
commit/dirty state
compiler + Debug/Release
accelerator + QEMU version
CPU model + SMP count
seed + iterations + named injection selection
executed/skipped/failures
start/end pages
首个panic、局部deadline或watchdog marker
```

每次integration、production smoke和真机运行还必须在测试开始处输出统一的boot dump摘要，具体字段见下节。
失败日志不得只留下测试名和panic；必须能够区分运行在哪个虚拟机配置或实体机拓扑上。

失败后先用原参数重放，再缩小到单seed、单topology和最少iteration；不得通过删除测试、放宽断言、
增加timeout或无证明跳过target来制造PASS。修复后必须重跑原失败参数，并至少再运行一个更长或不同
seed的矩阵。

### 8.1 Production EFI Ready Smoke

Silent boot的completion、diagnostic NMI、structured record、QMP correlation及降级矩阵以
`../implementation/silent-boot-diagnostics.md`为权威。尤其禁止把host注入NMI后取得的healthy snapshot判为PASS；
diagnostic intent一经发布，本次attempt永久禁止PASS。

Production EFI ready smoke使用独立acceptance-completion artifact。Shipping `production_init`必须常驻；只有隔离变体能在最后ready
assertion后正常零状态退出，并由kernel提交typed terminal completion。Host不得轮询COM1 live marker，QMP quit只负责完整dump后的普通收尾。

Debug/Release transaction必须生成attempt identity并绑定build、artifact、RunSpec、QEMU process、serial终点和QMP socket identity。
有副作用的QMP命令使用唯一command ID和matching response，不自动重放；journal与runner receipt通过content identity绑定。Diagnostic NMI
必须先持久化one-shot intent，且intent一旦发布，本次attempt永久禁止PASS。

Terminal-finish authority只在隔离构建创建production root时授予，并在首次正常零状态退出中一次性消费；shipping、nonzero和process-death
路径不能取得PASS。`zero.dump.production.v1`表达acceptance personality、profile和最后断言结果，不依赖单个字符串marker。

Production证据断言使用描述性配置：debug profile的`[debug.<profile>.conditions.*]`表在`scaffold.toml`
中声明terminal reason、production/panic section字段、ring marker计数和VT-d receipt token等验收规则，
由Scaffold统一conditions registry评估（现名`terminal-dump.v1`字段匹配、`dump-text.v1` section文本记录计数），
runner不再单独维护平行oracle副本。runner仍负责运行时判定（terminal类型识别、QMP quit时序、bounded
diagnostic等待与exit code），但证据内容断言以toml conditions为权威；负向数据面校验（COM2 payload）与
QMP行为校验（unknown/no-replay）因不进入decoded dump，继续由runner执行并写入receipt。

判断归属按性质分层，不是全部进toml：

```text
证据断言（验收final evidence内容）   -> toml conditions（现名terminal-dump.v1/dump-text.v1）
数据面断言（独立data-plane输出）     -> runner（期望payload可声明为profile配置）
控制流断言（QMP outcome/进程/时序）  -> runner（有副作用，toml无法表达）
身份/设置断言（artifact hash/ESP）   -> runner（前置不变式，非测试判断）
```

控制流断言（如"QMP应拒绝但接受了"、"期望timeout却见dump"、"进程提前退出"）依赖运行时执行，
是命令式行为而非静态证据，永远不进toml；强行声明会要求conditions有副作用。`expected_outcome`
表达"期望的控制流类型"，runner据此分支并写入`exit_reason`，capture以`PRODUCTION_TERMINAL_REASONS`
验收该映射。当时的Repository checker `check-production-oracle-conditions`强制：runner内出现的证据token（ring marker、
VT-d receipt、panic文本、profile字符串）必须同时在某production profile的conditions中声明，防止新增
写死断言而不同步描述性规则；正向`production-smoke` release路径不评估conditions，runner保留
`_validate_completion`作为该路径唯一证据校验。

该checker后来已经退役；本段只保留迁移时的历史设计与实现状态，不能作为当前Repository Gate或当前覆盖声明。

Gate必须覆盖pass/fail/fatal/timeout，证明普通运行期间kernel不初始化或访问COM1，QMP quit不是成功路径终止owner，且Scaffold只通过
完整typed terminal dump得出production result。当前实现范围与验证结果只在`doc/status/current.md`及Scaffold result中登记。

### 9. Milestone Release

- Dirty-tree压力通过只说明当前工作目录的软件证据，不能生成clean milestone。
- 当前唯一自动化入口是`./scaffold release milestone`。ReleaseTransaction必须在开始和结束验证同一clean HEAD，串行解析并执行
  当前catalog声明的build、check、host、QEMU、production和artifact步骤。
- Receipt绑定commit、工具链、firmware、BuildResult、RunSpec、ArtifactSet、oracle identity及实际guest-observed machine evidence；
  运行前后artifact identity不一致、required evidence缺失或配置/观测冲突时fail closed。
- QEMU/q35/OVMF结果仍不是非OVMF、真实硬件、真实设备异常或完整DMA containment证明。
- Release规则防止误用和旧产物复用，不构成对恶意本机进程、被替换工具链或归档内容的密码学证明。

## Machine Evidence 与实体机辨识

状态：`CONFIRMED`

测试启动时由backend和guest各输出一次有版本的boot dump record。目标是让失败、压力结果和硬件promotion证据可以
追溯到具体执行环境，而不是建立安全身份或远程认证。字段缺失必须打印`unknown`/`unsupported`和原因，不能静默省略。

Backend/runner记录：

```text
boot dump schema version
backend kind: qemu-tcg/qemu-kvm/hardware/simulator/hosted
runner host OS/kernel/architecture when applicable
QEMU or simulator version, machine type and accelerator
firmware kind/version and firmware artifact hash when available
requested CPU model/features, SMP sockets/cores/threads and RAM size
test commit/dirty state, build ID, artifact hash, compiler and build mode
seed, iterations, named injection selection and profile
```

Guest实际枚举记录：

```text
architecture and boot protocol
CPUID vendor/family/model/stepping and enabled architectural feature summary
online/logical CPU count, BSP APIC ID and observed APIC mode
usable RAM total and physical address width
firmware vendor/version, SMBIOS version and system/product/board names when available
ACPI revision plus RSDP/XSDT, MADT, FADT, MCFG, DMAR/IVRS table presence and OEM IDs
IOAPIC count/IDs/address/GSI ranges and interrupt source overrides
PCI segment/root-bus ranges and a bounded device inventory sufficient to identify tested devices
IOMMU kind, enabled mode, requester/group summary and interrupt-remapping state when available
tested device stable identity, resources, selected profile and driver/service generation
```

输出和归档规则：

- record使用稳定ASCII key/value或其他明确versioned格式，字段顺序固定，便于脚本提取和不同运行diff；不要只输出自由文本banner。
- QEMU Gate同时保留requested configuration和guest-observed configuration，以发现参数未生效、固件差异或枚举回归。
- 真机每次运行生成独立run ID，并将boot dump、测试结果、首个失败、启动介质artifact hash和时间戳绑定到同一receipt。
- SMBIOS UUID、主板/机箱序列号、MAC地址等稳定唯一标识默认不写公开日志。需要区分同型号实体机时，在本地证据中保存
  带项目salt的hash或人工分配的machine label；不得把这些标识当作capability、授权或可信attestation。
- firmware/ACPI字符串是不可信输入，打印时必须限长、过滤控制字符并保证日志record不越界；解析失败本身要成为可见证据。
- PCI inventory必须有界。默认记录segment:BDF、vendor/device、class/revision、BAR/IRQ摘要和与当前测试相关的IOMMU group，
  不无界dump配置空间。
- 机器信息只说明“在哪个环境运行”，不证明结果真实、平台可信或隔离正确；正式attestation若需要必须另行设计。

真机promotion至少按machine label分别保存历史结果，不能把两台同型号机器或同一机器不同firmware版本的结果合并成一个
笼统的“hardware PASS”。BIOS/UEFI、CPU microcode、内存拓扑、PCI设备或IOMMU配置变化后，应视为新的evidence configuration，
至少重跑受影响的启动、SMP、IRQ、DMA/IOMMU和driver lifecycle Gate。

Machine evidence schema应覆盖runner backend、host、QEMU、firmware identity、build/artifact、测试参数，以及guest的CPUID、CPU/APIC、
allocator可用内存、物理地址宽度、关键firmware facts、有界PCI清单和IOMMU状态。仅记录raw `VER`/`CAP`/`ECAP`及`GSTS.TES=0`
只证明寄存器可读且translation disabled，不证明domain、requester attach、invalidation、fault或DMA containment。

## Integration Harness 拆分 Gate

状态：`CONFIRMED`

通用runner拥有deterministic shuffle/order hash、progress accounting和page baseline。Guest loader、architecture test syscall transport、
platform adapter和completion backend必须是独立integration-only modules；production syscall seam与dispatch顺序不得改变。Case按production
responsibility分布于`src/integration/tests/<module>.c`，模块各自导出suite；catalog只组合suite/profile，并用显式ordered test names支持seed重放。
Fault hook由stateless dispatcher路由到模块私有状态，production userspace场景复用共享runtime/service组件。

新增和迁移测试的authoring contract由`../engineering/integration-test-authoring.md`定义：每个被测模块一个
`src/integration/tests/<module>.c`，目标架构NASM位于
`src/arch/<arch>/bin/integration/<module>/`，suite由模块文件导出并在集中catalog组合为profile。新增case必须继续遵守该
authoring contract，不得恢复集中式架构总表；当前源码映射和验证结果由status及Scaffold result记录。

目标边界：

```text
integration_main / integration_harness
guest_process loader
test syscall transport
subsystem-local fault hooks
tests/process, scheduler, memory, endpoint, registry, device
```

- 保留单一runner、seed、order hash和page baseline；completion通过backend contract，debug-exit只属于QEMU backend。
- environment/profile/case契约保持platform-neutral；QEMU `isa-debug-exit`是当前唯一具体completion backend。
  KVM复用QEMU backend并改变accelerator；真机、simulator和hosted backend是待实现扩展点，接入后必须复用同一
  case语义并分别记录能力缺口和证据边界。
- 每个被测模块只有一个integration C文件；架构执行image只放在
  `src/arch/<arch>/bin/integration/<module>/`。Suite归属和focused profile选择由catalog中的runtime
  profile表完成；manifest的profile id从列表选出执行profile。新增focused profile不得把条件链扩回模块case。
- fixture明确拥有测试创建的对象、handle、thread、mapping、wait registration和test-only硬件资源；每项case
  检查适用的resource account、buddy page和pending wait-operation baseline，runner继续检查整轮baseline。
- production代码只引用subsystem-local、语义化、production构建为空的test seam。
- `QEMU_INTEGRATION_TEST`仍是当前QEMU integration构建开关，但case/suite不直接依赖QEMU completion机制；若后续接入
  hosted、simulator或真机backend，再按实际构建需求拆分更细config capability。
- 测试不得维护production transaction的平行近似实现；fault injection必须进入真实transaction边界。
- production userspace service出现后，integration guest应复用同一runtime/service组件，kernel harness不再
  充当registry或supervisor actor。

## 当前验收证据入口

当前可执行profile、动态test catalog、iterations、topology和required result由`scaffold.toml`及Scaffold registry唯一拥有；本文不镜像
易腐测试数量或dirty-tree PASS。现行实现、未覆盖范围和下一次Gate应从`../status/current.md`及`../status/current_todo.md`读取。

退役Device V1、旧Phase里程碑和历史长跑结果只用于解释对应旧提交，不能与当前catalog相加或替代当前验收。精确历史证据从ABI checkpoint、
Git或正式receipt恢复。

## KARCH-010证据与Verdict同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- 测试记录中的`driver/service generation`改为显式typed issuer字段；旧schema字段保持legacy composite语义，parser不得静默重命名或
  与新逻辑服务、Deployment、Process/Provider、READY、Publication、Session或Registry namespace incarnation比较。
- Guest PASS只来自host在durable diagnostic intent前已完整接收、绑定attempt并验证的typed completion；不能证明的guest内部commit顺序
  采用保守tainted结果。QMP/GDB、partial/损坏dump、日志marker和“未见失败”只能产生FAIL/INCOMPLETE/ERROR。
- Receipt分别绑定guest evidence、host action、transport、parser identity/version和parser verdict。Required未知/缺失降级整体结果，unknown
  optional只限制对应附加声明。QMP accepted不证明NMI delivered，Gate PASS不提升ABI或架构状态。
- Gate覆盖reader/debug grant/delegate/renew/revoke和attach/detach丢失回复、revoke-vs-disclosure/effect、grant/delegate关闭预留、audit
  journal/collector耗尽、descendant invalidation、multiple overlay冲突/兼容移除、safe-detach quarantine及结算根信用守恒。
- 具体覆盖attach成功后audit journal耗尽仍使用预留audit/result完成detach；显式detach与manager death、parent revoke/close、expiry、
  target death竞态只产生一个close结果/根；丢失detach回复后重复查询单调经过settlement/debt到removed、`RETAINED/QUARANTINED`或
  target terminal；兼容共享overlay按任意session detach顺序均保留另一session作用且信用不放大。
