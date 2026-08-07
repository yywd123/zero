# Scaffold 构建、检查与调试框架

本文定义Zero工程入口Scaffold。目标不是建立通用CI平台，而是统一现有Make、静态检查和QEMU调试流程，首先解决
失败证据难以保留和问题定位依赖临时脚本的问题。

当前状态：**S1-S3已实现，S4为部分实现**。Scaffold已经提供构建、repository check、现有QEMU runner包装、失败目录持久化、runner receipt和serial离线分析；Scaffold尚未接管QEMU/QMP生命周期，因此不能提供host stop、all-vCPU寄存器baseline或同进程handler。

```text
CONFIRMED   已确认方向，后续实现默认遵守
PROPOSED    首次实现可以调整的细节
DEFERRED    当前纵切不实现，出现真实需求后重新设计
```

## 一、三种事务

Scaffold只定义三种标准事务：

```text
BuildTransaction   调用Make产生并验证artifact
CheckTransaction   检查repository内容
DebugTransaction   建立运行环境并观察、保存和分析现场
```

最终用户入口为：

```sh
./scaffold build [profile] [--mode debug|release] [--cc COMPILER]
./scaffold check
./scaffold debug <profile>
```

测试、production smoke、fault injection和普通QEMU运行都是`DebugTransaction`的不同profile，不再定义新的事务。
离线分析读取已有debug run，也属于调试流程，不形成第四种事务。

以下方向为`CONFIRMED`：

- `make`继续作为唯一底层构建系统。
- Scaffold使用Python实现，入口为`./scaffold`，代码位于`tools/scaffold/`。
- 默认build/check/debug路径不要求用户编写Python。
- Check/Debug统一run目录、原始日志、artifact identity、退出原因和复现命令；Build默认只输出摘要和artifact存在性结果。
- 失败run必须保留，cleanup不能删除唯一的serial或诊断证据。
- 成功Build默认不产生Scaffold result；Check/Debug的成功result清理策略已确认但尚未实现，当前仍保留其结果目录。
- QEMU失败处理采用capture-first；分析和用户handler不能发生在最低现场保存之前。
- Scaffold自身控制参数使用`SCAFFOLD_*`命名空间；QEMU runner和项目测试输入继续使用各自的`ZERO_QEMU_*`、`ZERO_TEST_*`或`ZERO_PRODUCTION_*`命名空间。
- `SCAFFOLD_TERM_COLOR=auto|always|never`控制编译器诊断颜色；默认只在TTY中启用，日志不注入ANSI控制符。
- S5计划允许Python handler追加特定调查，但当前CLI尚未开放handler；未来handler不属于DebugProfile，也不替换内建失败检测和fallback。

## 二、BuildTransaction

```text
BuildTransaction
    input  = BuildProfile
    action = controlled Make invocation
    output = terminal summary + artifact existence result
```

`BuildProfile`描述compiler、mode、architecture、personality、Make target和受控Make变量。Make继续负责源码依赖、
增量编译、链接、userspace/guest image和EFI生成。

BuildProfile当前控制：

- profile、mode和compiler。
- Make变量和artifact目录。
- 构建退出码及关键artifact存在性。

Build默认不写manifest、build log或Scaffold result；后续如需审计某次Build，可增加显式record能力。

### 2.1 Artifact与运行参数边界

当前Make已从`OBJ_VARIANT`移除seed、iterations、injection mask和focused profile，并由runtime manifest提供这些值。
唯一保留的integration build variant是`ZERO_DEVICE_V1_REGRESSION`。Scaffold为每次integration debug创建私有ESP
staging目录，不应继续为运行输入增加新的build profile。

长期目标是把测试矩阵拆成：

```text
canonical kernel artifact
    + runtime test manifest
    + userspace test payload
    + per-run evidence
```

architecture、production/integration personality、debug/release、compiler validation matrix和Device V1 supplementary
regression保持构建边界。seed、iterations、injection mask和focused profile选择已经迁移；test dataset和userspace test
program仍应迁移到运行时manifest。未迁移的Device V1 regression variant必须继续隔离，不能复用不同宏配置的object。

Build事务不启动QEMU、不解释测试结果。需要artifact的`check-lto`、release artifact和reproducibility验证仍由Make的
构建侧目标负责，不混入repository check。

VFS和用户空间loader是上述迁移的前置基础设施。第一阶段不要求完整POSIX filesystem；需要先提供有界的只读文件读取、
有界experimental boot/test manifest加载和userspace test payload加载，使同一个integration kernel可以接受不同seed、suite和
injection配置。完整namespace、mount、fd和file-backed pager仍按`doc/roadmap/vfs.md`推进。

当前实现中，Debug profile通过Make目标构建或复用Make已经选定的artifact，但尚未实现跨run的BuildResult查找、
source identity比较和自动stale判定。BuildResult复用、`STALE ARTIFACT`摘要和BuildResult索引属于后续实现；在这项能力
落地前，Debug manifest必须依赖runner receipt中的实际artifact和symbol hash，不能把旧BuildResult复用写成已实现事实。

## 三、CheckTransaction

```text
CheckTransaction
    input  = CheckProfile + RepositoryIdentity
    action = controlled repository checks
    output = CheckResult
```

第一阶段提供默认repository check profile，但不把`make check-repository-static`当作长期执行器。Scaffold维护一个显式、
有顺序的check注册表，每项只描述：

```text
id
argv
timeout
```

首批check直接调用现有单项Make target，例如`make check-abi-namespace`、`make check-integration-layout`和
`make check-production-includes`，避免复制底层脚本参数。Scaffold默认顺序执行全部check；一项`FAIL`或`ERROR`不短路
后续项，最终一次性汇总结果和完整finding。每项输出稳定的进度、退出码、持续时间、原始日志和单项重跑命令。

`make check-repository-static`继续作为底层兼容/维护入口，但不决定Scaffold的流程或输出。随着需求出现，注册项可以从
Make target迁移为直接调用检查器，稳定check ID保持不变。动态生成Makefile或反向让Make读取Scaffold注册表均不属于
第一阶段。

Check事务不读debug run目录、不构建artifact、不启动QEMU。需要artifact的`check-lto`、release artifact和
reproducibility验证属于Build侧Make目标。Milestone snapshot仍是Make中的复合release流程，不纳入三种日常事务，
避免Scaffold演变为CI编排器。

## 四、DebugTransaction

```text
DebugTransaction
    input  = DebugProfile + current build/runtime environment
    owner  = existing shell runner + Scaffold wrapper
    output = DebugResult + optional failure evidence directory
```

### 4.1 DebugProfile

Profile只描述运行环境和判定policy：

- artifact类型、firmware、QEMU machine、CPU、SMP、RAM和accelerator。
- kernel参数、设备和fault injection输入。
- timeout、target completion、受控fatal和独立host退出条件。
- 默认现场保存范围。Interactive仍为`DEFERRED`，第一版profile不增加对应字段。

Profile不绑定调查handler。Handler路径和hash属于单次run输入；该能力属于S5，当前CLI尚未开放`--handler`。

自动PASS继续采用现有可靠边界：target-side completion marker、独立completion/exit channel和artifact identity必须一致。
Handler不能提出PASS，也不能覆盖panic、timeout、protocol error或其他failure。

QEMU `isa-debug-exit`状态按设备编码解析，不把任意非零状态都视为相同failure。当前关键值为PASS=`1`、FAIL=`3`、
panic/fatal=`7`；profile记录期望类别，未知状态单独报告为backend/protocol finding。

### 4.2 DebugSession

当前实现中QEMU shell runner是QEMU生命周期owner，Scaffold负责外层事务、receipt接收和离线分析。未来DebugSession接管后才负责：

- QEMU进程组、实际argv和退出原因。
- 从byte 0开始的serial唯一reader和持续落盘。
- QMP request配对、stop/quit和超时。
- handler显式请求时才建立的可选GDB连接及pause/continue协调。
- watchdog、用户取消、run目录和最终cleanup。
- artifact、symbol和firmware identity。

默认路径必须比直接运行现有QEMU命令更容易：单条命令启动，成功时给出短摘要，失败时直接给出保留目录和关键证据。

## 五、默认调试流程

Scaffold内建default policy，不要求加载用户脚本。它复用现有`panic:`、`test: complete`、`boot_dump.v1`、
`isa-debug-exit`和QEMU退出状态；只在这些信息无法表达新事实时增加严格的`scaffold.event.v1`文本记录。

```text
PREPARE
    -> LAUNCH
    -> CAPTURE RAW SERIAL / OBSERVE
    -> COMPLETION
        -> FINALIZE SUCCESS
    -> FAILURE OR TIMEOUT
        -> RECORD FAILURE SIGNAL
        -> BASELINE PRESERVE
        -> OPTIONAL HANDLER on_failure
        -> FALLBACK
        -> TERMINATE
        -> FINALIZE FAILURE
```

成功时不执行寄存器、memory或大型QMP dump。失败时首先保存廉价且易失的证据，再允许耗时分析。

### 5.1 Failure signal不是根因

Scaffold记录所有观察到的finding，不把第一个信号宣称为根因。展示优先级建议为：

```text
kernel fatal/panic event
    > QEMU crash或protocol failure
    > host timeout
    > investigation handler finding
```

每个finding保留自己的host时间、serial offset和来源。首个触发保存流程的记录称为`initial_signal`；摘要可以按优先级
突出更具体的finding，但必须列出全部secondary findings，不作未经证明的因果判断。

### 5.2 Kernel现场与host冻结

内核panic/fatal路径在错误点输出的信息是最接近故障点的primary forensic source。但当前证据面有限：普通panic只输出
单个`caller=[<...>] +0x...`帧；fatal-kernel输出register和绝对`rip=`，没有完整stack或统一offset格式；现有
`resolve_stacktrace.py`只能解析前一种形式。完整stack、统一fatal RIP解析和per-CPU错误点记录是后续改进，不能写成
Scaffold已经可以消费的事实。
Host读到serial后再发QMP `stop`存在不可消除的延迟；VM可能已经继续执行数千条指令。

因此host capture只能标记为：

```text
post-event-quiescent
partial
unavailable
```

不能称为“故障瞬间一致现场”。SMP环境在VM仍存活且暂停成功时应尽量保存所有vCPU状态，而不是只读取vCPU0。
Panic/fatal当前通过`isa-debug-exit`使QEMU立即退出，通常不存在可供QMP读取的vCPU；该路径只能依赖kernel-side serial。
TCG与KVM的暂停语义和证据范围分别记录，不能互相替代。

### 5.3 Baseline preserve

Failure handler运行前，Scaffold执行具有硬deadline的最低保存流程。预算从host检测到failure signal开始，不包含
QEMU退出后的serial settle；建议默认总预算约1秒，并为QMP stop、status和register读取设置单项子预算：

1. 确认raw serial、QEMU argv、artifact/symbol/firmware hash已持久化。
2. 保存initial signal、所有已知finding、serial offset和QEMU退出状态。
3. 仅当QEMU仍存活时（通常是timeout或early-kill）尝试QMP stop；超时立即降级，不阻塞后续cleanup。
4. 仅在暂停确认成功后保存所有vCPU基础寄存器；panic后QEMU已退出时跳过。

Baseline不默认保存memory、不执行大型QMP诊断、不做stacktrace符号解析。QEMU已经退出或QMP损坏时，保留kernel-side
serial并标记capture不完整。

## 六、可选InvestigationHandler

多数问题的主路径仍是查看证据、修改C代码或增加`printk`、重建并重跑。Python handler只在现成QMP/GDB/serial能力
能够验证某个假设时使用，不强迫每次调查编写样板。

Handler是本地受信任Python文件，在Scaffold进程内运行：

```python
def on_failure(context, failure):
    context.note("checking VT-d requester state")
    context.qmp("info pci")
    context.capture_physical("vtd-root-table")
```

可选hook为（`PROPOSED`）：

```text
on_start(context)
on_event(context, event)
on_failure(context, failure)
on_finish(context, result)
```

Handler可以运行任意Python、调用外部分析工具，并通过`DebugContext`操作QMP/GDB、pause/continue和受控输出目录。
它不是sandbox；运行第三方handler等同运行第三方程序。Scaffold记录handler绝对路径和hash。

Handler操作QMP/GDB时使用DebugSession提供的client和同一控制锁。Watchdog、baseline、handler和cleanup的QMP操作都
经过该client；failure capture的stop/status/register读取先于quit，避免socket关闭截断现场。Handler若绕过context
自行连接或修改VM，run标记为`user-modified`，不计作自动Gate证据。

Handler普通返回或抛出Python异常后执行fallback，异常traceback进入run目录。Handler若死循环、调用`os._exit()`或破坏
Scaffold进程，外部watchdog有界终止整个run；此时不承诺执行handler后的fallback，但handler前的baseline和raw serial
必须已经保存。这是单人本地调试的有意取舍，不为极端情况建设RPC、lease和generation协议。

Handler可以报告新的FAIL finding，但不能报告completion或PASS。新finding追加到现有列表，不替换kernel panic等更高
优先级信号。

## 七、Fallback

Fallback是失败路径的内建安全网，在handler之后运行且保持便宜：

1. 验证serial、argv、artifact identity和exit reason已经落盘。
2. 若VM仍运行且未暂停，做一次有界stop尝试。
3. 仅在QEMU仍存活且暂停成功时，补充尚未保存的所有vCPU寄存器。
4. 使用本run的`libzero.so`解析已有panic caller帧；fatal `rip=`解析在resolver支持前标为unsupported。
5. 写一行summary、capture completeness和精确重跑命令。
6. QEMU仍存活时有界退出并保留失败run目录；优先QMP quit，必须kill时将serial标记为`partial`。

Memory dump、PCI/qtree/mtree和模块专用采集默认关闭，由DebugProfile或handler显式请求。每项扩展capture独立有超时，
失败不覆盖原始failure。

成功run可以按保留策略清理；当前实现仍保留`output/scaffold-results/debug/<run-id>/`，并只在runner失败时额外保留
`output/scaffold-runs/<run-id>/`证据。目标策略是失败、超时、中断或显式`--keep-result`时保留，普通成功run自动清理。
数量和容量上限仍待确认。Memory dump使用`0600`权限，不自动进入CI上传集合。

## 八、调查工作流

标准循环以default policy为中心：

```text
1. 默认debug run暴露问题并自动保存现场
2. 调试者阅读summary、raw serial、registers和源码
3. 提出一个范围明确、可证伪的假设
4. 优先修改C探针或使用现成QMP/GDB；需要时才写最小Python handler
5. 重建或复用artifact后重跑
6. 比较两次run的serial、finding和register差异
7. 修复后再次使用无自定义handler的默认路径验证
8. 反复有价值的观测才提升为正式event、可复用handler或Gate
```

调查run可记录`parent_run_id`和handler hash，但不建设run数据库或chain-root协议。run比较仍为Deferred：

当前暂不提供`./scaffold debug --compare`入口。未来实现时可比较manifest、artifact hash、serial、findings和寄存器；
复用旧artifact时再引入BuildResult匹配和source identity判定。增加内核探针必然产生新artifact，其hash自然说明它不是原始现场。

## 九、Interactive（DEFERRED）

第一阶段不实现第二套interactive shell。出现真实需求时，interactive只做：

1. 在失败baseline之后保留QEMU。
2. 把GDB endpoint和serial路径交给用户。
3. 允许continue、重新保存和terminate三种受记录语义。

Interactive不计作自动Gate证据，CI默认禁止。退出后仍执行最小fallback和cleanup。

## 十、Serial与内核通信

第一阶段保持plaintext。Scaffold先落盘raw bytes，再把副本交给parser和终端；parser必须容忍chunk边界、截断和多CPU
日志交错。

继续复用现有marker。只有经过文档审查确认现有marker无法表达一个确实需要机器消费的新事实时，才新增严格、有界的
ASCII记录：

```text
scaffold.event.v1 type=<type> key=value ...
```

Plaintext event可丢失、可截断且未经认证，不能单独构成PASS。自动成功仍需独立completion channel、退出状态和artifact
identity一致。Panic输出格式变化必须有parser回归测试。

最小fixture覆盖完整`test: complete`记录、panic caller、fatal `rip=`、`[SKIP]`/`[FAIL]`、CRLF、marker跨read chunk、
多CPU交错、零/重复terminal、debug-exit `1/3/7`和serial尾部截断。Parser必须先重组byte stream再匹配完整记录，不能
假设一次`read()`对应一行。

以下内容统一`DEFERRED`：

- 双向kernel debug channel和checkpoint hold/release。
- 普通日志framing、握手和串口控制授权。
- bulk kernel object、memory或core dump transport。

重新设计这些能力前，必须先有真实需求，并闭合fatal唯一writer、多CPU UART仲裁、host断连、backpressure和production
隔离。QMP、GDB和大块dump不应复用日志串口。

## 十一、证据语义

必须区分：

```text
forensic capture     用于离线分析，不承诺恢复执行
restorable snapshot  完整VM状态，需要独立QEMU snapshot/migration设计
rerun recipe         复用输入重跑，不保证相同SMP交错
```

第一阶段只承诺forensic capture和best-effort rerun。每个文件绑定run ID、artifact identity、capture类别、host时间和hash。
Host寄存器/memory还要记录`post-event-quiescent`、`partial`或`unavailable`。

## 十二、最小实现

当前实现状态：

|阶段|状态|已提供能力|未提供能力|
|---|---|---|---|
|S0|完成|Make profile、check target、runner输入和artifact路径inventory|新profile仍需显式更新注册表|
|S1|完成|`./scaffold build [profile]`、Make构建、关键artifact存在性验证和编译器颜色控制|Build manifest、持久build log、完整compiler matrix尚未包装|
|S2|完成|25项有序repository check、单项日志、非短路汇总和重跑命令|全部未跟踪文件的内容语义检查仍受现有Gate限制|
|S3|完成|两个QEMU runner的失败保留、原子发布、runner receipt、统一debug manifest和private ESP staging|QEMU/QMP/serial仍由shell runner拥有；成功result清理和显式keep参数尚未实现|
|S4|部分完成|serial parser、panic caller符号解析、fatal RIP识别、runner timeout和debug-exit分类|host QMP stop、all-vCPU寄存器、硬baseline deadline和唯一serial reader|
|S5|未开始|无|handler、run compare和interactive|

建议文件：

```text
scaffold
tools/scaffold/
    cli.py
    build.py
    check.py
    debug.py
    session.py
    handler.py
    capture.py
    serial.py
    qmp.py
```

不预建DAG、plugin、middleware、RPC、cache或生成系统。

实施顺序：

```text
S0  inventory现有Make profile、runner、marker和输出
S1  scaffold build production-generic
S2  scaffold check：显式注册、顺序执行所有现有单项check
S3  scaffold debug：先为两个现有QEMU runner增加失败保留开关，Scaffold包装并持久化run目录
S4  panic/timeout baseline：硬deadline；VM存活时all-vCPU registers；panic caller帧解析
S5  可选同进程handler和两次run比较
```

S3当前通过`ZERO_QEMU_PRESERVE_DIR`和`ZERO_QEMU_RECEIPT_DIR`让shell runner原子发布失败证据和runner receipt；这两个
变量属于QEMU runner契约，不属于Scaffold自身命名空间。后续DebugSession接管QEMU唯一reader后再删除wrapper，不要求S3
立即重写成熟runner的全部oracle。

S0-S3构成当前可用纵切，S4的离线解析能力可用于分析但不等同于host forensic baseline。Interactive、双向内核协议、framed LOG和高级snapshot均不阻塞当前Scaffold投入使用；进入S4剩余实现前必须先把QEMU/QMP owner从shell runner迁移到`DebugSession`。

## 十三、审查不变量

- Make和Scaffold不重复决定同一build结果。
- Check事务按显式注册顺序执行全部repository checks；单项失败不短路，不构建、不运行artifact，也不读取debug run。
- 当前shell runner是QEMU生命周期owner；未来迁移到DebugSession后才由DebugSession成为唯一owner。
- 默认路径不要求用户提供Python handler。
- raw serial由runner从启动起持续落盘；失败cleanup不删除runner failure evidence。Scaffold成功result清理策略尚未实现。
- kernel panic/fatal现有有限输出是故障点主证据；host freeze只标记post-event状态，panic退出后不假设QMP仍可用。
- Baseline有硬deadline，失败后降级为partial而不是阻塞。
- Handler执行前已经保存最低现场；handler异常后fallback继续，handler进程级损坏由外部watchdog有界终止。
- Handler不能提出PASS或覆盖已有failure。
- Fallback默认不做memory和大型QMP dump。
- 所有finding均保留；突出显示不等于宣称根因。
- Plaintext event不能单独构成PASS。
- Memory dump不冒充restorable snapshot。
- 任何高级调试操作都会进入run记录，并可使Gate证据降级。

## 十四、实现前待确认项

以下细节仍为`PROPOSED`：

1. 最低Python版本和profile文件格式。当前实现使用Python 3.9以上语法和标准库。
2. BuildResult、CheckResult和DebugResult的最小manifest字段。
3. Baseline总deadline及QMP stop/status/all-vCPU register的单项预算。
4. Handler hook签名、DebugContext API和简单QMP/GDB互斥规则。
5. run目录保留数量和容量上限。
6. 现有panic caller、fatal `rip=`、complete、skip/fail、CRLF、跨chunk、多CPU交错和零/重复terminal的parser fixture。

这些细节不阻塞S1-S3。实现S4前必须确认capture completeness、QEMU debug-exit状态解码（PASS=1、FAIL=3、panic=7）、
all-vCPU寄存器格式和resolver支持范围。
