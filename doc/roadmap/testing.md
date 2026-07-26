# 测试、故障注入与自动验收

并发测试的目的不是提高“碰巧复现”的概率，而是验证
`concurrency.md` 定义的 ownership、publication、grace period 和 progress 不变量。
Concurrency Gate 关闭前，任何后续 Phase 的功能测试通过都不构成开工依据。

## 自动退出 Runner

状态：`CONFIRMED`

QEMU integration 的正常完成和受控故障必须自行退出；全局卡死当前由 host watchdog 兜底：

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
    -> 尚未实现
```

- runner必须配置 `isa-debug-exit`。
- 构建/运行开关使用 `QEMU_INTEGRATION_TEST=1`；Makefile 自动定义 guest 测试宏，并向 `QEMU_EXTRA_ARGS` 追加 `-device isa-debug-exit,iobase=0xf4,iosize=0x04`。
- QEMU integration mode 使用独立 `output/obj/<mode>/<arch>-qemu-integration/` 构建目录，避免与普通构建共享带不同预处理宏的对象文件。
- 当前只有部分关键等待使用 absolute deadline；覆盖整个 guest registry 的 global guest watchdog 尚未实现。
- 超时输出 current CPU/thread、wait reason、scheduler state和最后 progress marker。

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

capability
    stale generation
    move rollback
    recursive revoke
    close-vs-operation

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

## 测试流程、作用与证据边界

状态：`CONFIRMED`

测试结果必须回答“验证了哪个不变量”，不能只记录命令成功。推荐从便宜、确定的层级逐步进入昂贵
压力层级；前一层失败时停止后续Gate，先保存seed、topology、inject mask和guest完成行。

### 1. 静态与构建门槛

```text
git diff --check
make run-unittest
make all
make BUILD_MODE=release all
make BUILD_MODE=release check-release-artifacts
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
- `ZERO_TEST_ITERATIONS`表示完整guest test registry重复次数，不是单个测试内部循环次数。
- `executed = 实际执行测试项总数`；`skipped`必须解释原因。正式多CPUGate设置
  `ZERO_QEMU_REQUIRE_NO_SKIPS=1`，单CPU允许明确标记的remote-only skip。
- 多seed用于改变测试顺序和注入选择；多iteration用于重复生命周期、回收和资源基线验证。两者不能
  相互替代。

### 4. Injection Mask

`ZERO_TEST_INJECT_MASK`在实现明确标记的publication、scheduler prepare/commit、blocked cancel或
driver failure边界制造延迟/失败。它的作用是把低概率窗口变成可重复状态，不是模拟任意硬件故障。

- mask `0`验证无主动扰动的基础路径。
- scheduler/interleaving mask `7`验证wait publication、switch commit、terminate/cleanup、TLB progress
  等竞争。
- AHCI allocation/timeout/quiesce使用独立mask和required marker；不能用scheduler pause通过来声称
  driver fault injection已覆盖。
- 新增inject bit时必须记录命中位置、预期结果和required log marker。

### 5. CPU与APIC矩阵

- 1 CPU验证不依赖remote progress的基础语义，并允许明确的remote-only skip。
- 2 CPU是形成真正owner/waker、sender/receiver和TLB sender/target竞争的最小SMP配置。
- 4 CPU是当前默认发布拓扑。
- 8 CPU扩大同时sender、mailbox和scheduler ownership竞争，不代表无限扩展性证明。
- `max`验证x2APIC默认路径；`max,-x2apic`验证xAPIC fallback。二者通过都只属于QEMU CPU模型证据。

### 6. TCG 与 KVM

runner默认`ZERO_QEMU_ACCEL=tcg`。TCG较慢，但执行环境更可控，适合作为可移植自动Gate和固定
release evidence。开发者可显式设置：

```sh
ZERO_QEMU_ACCEL=kvm make run-qemu-integration
```

KVM用于本机长时间压力和更接近硬件速度的SMP交错，不写入默认Gate。使用KVM前runner验证
`/dev/kvm`可读写，并打印实际accelerator。KVM通过不能替代TCG：host CPU、KVM版本和真实调度会影响
交错，可重复性弱于固定TCG环境；反过来，TCG通过也不能替代KVM/真机并发证据。

### 7. Watchdog 与退出码

- guest当前只有局部关键等待使用absolute deadline，负责发现对应单项无进展；global guest watchdog仍为pending。
- host watchdog只限制整个VM，超时先通过QMP请求退出，再有界终止本次runner创建的QEMU。
- 正常PASS要求QEMU debug-exit host status为`1`且serial包含`test: complete ... PASS`。
- 受控panic/fatal-stop使用独立预期status和marker；它不能计入普通integration PASS。
- host timeout、局部guest deadline、未来global guest watchdog、kernel panic和普通assert failure必须分别记录，不能统一写成“QEMU失败”。

### 8. 长压测与失败处理

长压测至少记录：

```text
commit/dirty state
compiler + Debug/Release
accelerator + QEMU version
CPU model + SMP count
seed + iterations + inject mask
executed/skipped/failures
start/end pages
首个panic、局部deadline或watchdog marker
```

失败后先用原参数重放，再缩小到单seed、单topology和最少iteration；不得通过删除测试、放宽断言、
增加timeout或无证明跳过target来制造PASS。修复后必须重跑原失败参数，并至少再运行一个更长或不同
seed的矩阵。

### 9. Milestone Snapshot

- dirty-tree压力通过只说明当前工作目录的软件证据，不能生成milestone snapshot。
- `make milestone-snapshot`必须在开始和结束检查同一HEAD及clean tree，固定
  `ZERO_QEMU_ACCEL=tcg`，并串行执行完整Gate；同时执行`git diff --check`和所有Git跟踪shell脚本的
  `sh -n`。
- QEMU aggregate包含Release 1/2/4/8 CPU topology；1 CPU必须明确记录remote-only skip，2/4/8 CPU
  必须`skipped=0`。integration矩阵完成后，以full commit `BUILD_ID`构建最终production variant，先执行
  production init、test marker隔离、ELF/PE契约和包含`.production_init`的可复现性静态检查，再对将要
  归档的同一EFI hash运行production ready smoke；不得用更早或不同`BUILD_ID`的production构建代替。
- snapshot manifest绑定commit、工具链、OVMF hash、production ELF build-id、artifact hash、生成的
  production init hash和production smoke hash，并记录`archived_artifact_qemu_tested=true`。receipt只在
  aggregate shell内联生成，不提供可直接传入profile的公共make target。
- QEMU/q35/OVMF snapshot仍不是非OVMF、真机APIC/IOAPIC、真实设备异常或IOMMU隔离证明。
- Milestone Gate的命令、receipt、私有构建目录与精确skip校验用于防止诚实维护者误用或复用旧产物；
  它们不是对恶意本机进程、被替换工具链或归档内容的密码学证明。

## Integration Harness 拆分 Gate

状态：`REQUIRED BEFORE PHASE 5/6 TEST GROWTH`

当前x86_64 integration translation unit同时承载runner、guest loader、test syscall transport、fault hooks、
registry test backend和多领域测试。现有覆盖和输出格式继续作为权威证据，但在加入Phase 5 device
service或Phase 6 waitset/call测试前必须机械拆分职责，不能继续扩大单一translation unit。

目标边界：

```text
integration_main / integration_harness
guest_process loader
test syscall transport
subsystem-local fault hooks
tests/process, scheduler, memory, endpoint, registry, device
```

- 保留单一runner、seed、order hash、page baseline和debug-exit协议。
- production代码只引用subsystem-local、语义化、production构建为空的test seam。
- `QEMU_INTEGRATION_TEST`不再同时表示image personality、fault injection、syscall override和panic backend；
  后续拆为独立config capability。
- 测试不得维护production transaction的平行近似实现；fault injection必须进入真实transaction边界。
- production userspace service出现后，integration guest应复用同一runtime/service组件，kernel harness不再
  充当registry或supervisor actor。

## 当前 Phase 4.1 Dirty 实现证据

- host unit表为`28/28`；QEMU integration永久表为`52 tests`。
- Phase 4 userspace integration与production init共同链接freestanding runtime、native image、spawn、
  registry actor和supervisor runtime；kernel harness只提供启动/transport、fault injection和invariant观察。
- `scripts/check-kernel-service-isolation.py`检查kernel service与production userspace边界，防止integration
  harness实现被误链接为production registry/supervisor路径。
- production ready smoke覆盖真实spawn、每enrollment双单向control endpoint、descriptor token/snapshot、
  publish/connect、provider death、nonblocking process wait、generation 2 restart和旧session不重定向。
- watch/overflow/rescan core、wire和host backend transaction已有host覆盖，但当前production ready smoke
  没有发出真实`WATCH_CREATE`或`RESCAN`；不得把host/core覆盖升级描述为production端到端smoke。
- 当前dirty工作树证据不是milestone snapshot，也不构成非OVMF或真机硬件证据。
- 无waitset时固定同步调度和worker上限仍是明确限制；扩大production并发watch/lease处理是Phase 6 gate。
