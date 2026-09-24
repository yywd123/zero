# Scaffold 构建、检查与调试框架

本文定义Zero的自动测试框架Scaffold。Scaffold不是日常开发入口，也不是项目所有构建、运行和调试工作的唯一入口；它负责
自动测试所需的复杂构建、运行编排、oracle判断、失败证据和测试结果记录。日常开发统一使用Make：Make负责基本项目构建、
简单构建变体、简单运行以及手动调试入口（例如QEMU和GDB）。Make不负责自动测试矩阵、复杂故障注入、自动PASS/FAIL判定、
测试证据归档或release验收。

Scaffold可以在自动测试内部调用Make产生测试artifact，但这不改变两者边界：Make是日常开发使用的基本构建与手动调试入口，
Scaffold是自动测试框架。Scaffold不得反向成为日常开发必须经过的包装层。

Scaffold Python代码不得把固件位置、hypervisor executable、设备节点或外部工具路径作为隐藏常量。自动运行所需的
环境相关路径必须由`scaffold.toml`声明，profile可以覆盖全局runtime默认值；执行argv、tool identity和receipt必须使用
同一个resolved配置值。Manual Debug继续由typed manual slot声明ignored workspace输入
`output/scaffold-inputs/ovmf/OVMF_CODE_4M.fd`，缺失时明确失败且禁止runner回退。Auto Debug和Release不解析该pathname，
而是消费exact ResourceIdentity对应的Prepare CAS及sealed双fd输入。显式workspace Prepare已确认为
已确认的第四种标准`PrepareTransaction`，精确契约见`workspace-preparation.md`及后续已确认修订。全部Prepare-owned持久写入位于项目内
`output/scaffold-workspace/`，并以identity-only ResourceIdentity、ordered source list和可见source election描述输入取得。若
`SCAFFOLD-PREP-003`已确认；只有两个名称明确的Auto Debug profile可由顶层编排Prepare，它们必须在consumer启动前durable发布terminal
Prepare result，后续Debug result引用该result及简化后的sealed-input preparation receipt，不再要求16-slot AttemptPlan/PrepareResult attachment或
完整QEMU execution proof。Build、Image、Check、manual Debug和Make不得消费OVMF Prepare edge。Release不执行source election或发布PrepareResult，
Release resolver在首个child step前按distinct ResourceIdentity只读preflight selected firmware，每个QEMU step启动前再独立验证并建立sealed snapshot。
当前实现cutover完成前，OVMF不是`ProductionArtifactSet`的Zero software member。实现完成原子cutover后，由Release选择的firmware按role进入唯一
`System ArtifactSet`，Prepare result不拥有membership；这是本地Release/System identity分离机制，不由KARCH-012冻结其ArtifactSet格式。显式`prepare`、per-resource OFD/CAS、bounded HTTPS、两个固定Auto profile及Release readonly edge已进入
当前`HEAD`祖先提交`125e55f`；manual profile仍保持独立pathname owner。实现结论不建立clean milestone或provenance claim。

## 快速入门

先按任务选择入口，不需要先理解后文的事务模型和schema。

### 普通开发：Make

日常增量构建和简单QEMU运行直接使用Make：

```sh
make
make build-run
make BUILD_MODE=release
make CC=clang CXX=clang++
```

`make`生成production EFI；`make build-run`构建、复制ESP并以前台QEMU启动。Make适合快速编辑-编译-运行循环，不负责
自动PASS/FAIL、matrix、失败证据归档或release验收。`build-run`只带基础QEMU参数（OVMF、ESP、q35、SMP及常用调试
开关），不附加VT-d等设备参数；需要`intel-iommu`的capability/deny-all路径由Scaffold受控profile按需添加，避免普通
手工运行被专用硬件参数污染。`QEMU_INTEGRATION_TEST=1`只作为integration构建开关（`make all`），integration运行
不属于Make面：`make build-run/run-only/copy-esp`在`QEMU_INTEGRATION_TEST=1`下直接报错，ESP staging与QEMU完成
设备由Scaffold runner（`debug.py`/`integration_runner.py`）负责。

需要在完整terminal dump后检查guest内存和寄存器时，使用单实例Scaffold交互入口：

```sh
./scaffold debug qemu-integration --launch-gdb-on-fault
```

该参数隐含guest `terminal_policy=hang-on-fault`和QEMU GDB stub。PASS仍正常退出；Scaffold只在检测到完整的
`test-fail`、`panic`或其他fault `zero.dump.envelope.v1`后形成可解码的serial baseline，再使用对应BuildResult中的精确
`libzero.so`和envelope `image_base`启动GDB。GDB退出后Scaffold通过QMP关闭QEMU并运行正常oracle、retention和receipt流程。
人工GDB时间不计入guest watchdog；GDB缺失、端口占用或attach失败会记录`gdb_attach=skipped`及原因，并正常保存证据。
该现场已经位于`terminal_hang_loop`，用于post-mortem检查，不代表fault瞬间寄存器。Matrix和release不提供此参数。

### 已有故障日志：decode-dump

serial log中已经存在`zero.dump.envelope.v1`时，直接离线解码：

```sh
./scaffold decode-dump path/to/serial.log
./scaffold decode-dump path/to/serial.log --format json
./scaffold decode-dump path/to/serial.log \
  --symbols output/obj/debug/x86_64-gcc-production-generic/libzero.so
```

默认输出适合人工阅读；`--format json`供工具消费；`--symbols`使用对应构建的`libzero.so`解析image-relative地址。

### 单个自动测试：debug

需要自动构建依赖、运行QEMU、判断PASS/FAIL并保存失败现场时运行Debug profile：

```sh
./scaffold debug qemu-integration
./scaffold debug qemu-integration --output on-failure
```

失败证据位于`output/scaffold-runs/<run-id>/`，DebugResult位于`output/scaffold-results/debug/<run-id>/manifest.json`。
`-P/--build-policy ensure|reuse|never`控制artifact策略；通常保持默认`ensure`。

### 大规模自动测试：matrix

需要覆盖compiler、build mode、QEMU accelerator、CPU feature或SMP组合时运行声明式matrix：

```sh
./scaffold debug-matrix host-unittest
./scaffold debug-matrix topology --output live
./scaffold debug-matrix topology --filter qemu_accel=tcg --filter qemu_smp=1,4
```

Matrix默认`fail-fast`。需要收集所有失败组合时添加`--continue-on-error`。终端输出逐实例状态和最终摘要；完整结果写入
`output/scaffold-results/matrix/<identity>.json`，不会覆盖历史结果。

### Repository与计划

```sh
./scaffold check repository
./scaffold plan debug-matrix topology
./scaffold plan release milestone
```

`plan`只展开依赖和实例，不执行构建或QEMU。完成上述基础使用后，再阅读下面的事务、配置、identity、receipt、oracle、
capture和release章节。

当前实现状态和剩余工作由`doc/status/current.md`及`current_todo.md`维护。Scaffold已经提供配置驱动的Build/Check/Image/Debug/Release纵切，
repository checker和test catalog均由registry动态发现；本文不固定checker数量、测试总数或某个迁移阶段的当前完成比例。

```text
CONFIRMED   已确认方向，后续实现默认遵守
PROPOSED    首次实现可以调整的细节
DEFERRED    当前纵切不实现，出现真实需求后重新设计
```

## 一、四种事务（进阶）

本节是当前有效契约。`PrepareTransaction`的ResourceIdentity、policy、authority、publication/recovery和consumer snapshot细节由
`workspace-preparation.md`拥有；实现状态仍以`status/current.md`为准。

Scaffold只定义标准事务；测试、production smoke和普通QEMU运行不是外部脚本类型，而是DebugTransaction的内置profile backend：

```text
    PrepareTransaction  取得、验证并发布exact workspace input
    BuildTransaction   为自动测试产生并验证artifact
    CheckTransaction   执行自动测试相关的repository检查
    DebugTransaction   建立测试运行环境并观察、保存和分析现场
```

核心自动测试事务入口为：

```sh
./scaffold prepare <resource> [--network-policy allow-https|deny] [--add-source RESOURCE=LOCATOR]
./scaffold build [profile] [--mode debug|release] [--cc COMPILER]
./scaffold check
./scaffold debug <profile> [--accel tcg|kvm] [--cpu MODEL] [--smp COUNT]
```

`PrepareTransaction`及PREP-003 CLI已实现。显式Prepare和两个固定Auto Debug profile只能使用已确认的typed policy/source；
Release只消费readonly CAS edge，所有路径均禁止fallback到下载helper或manual path mutation。

上述命令是自动测试和自动验收命令，不是日常开发命令。日常开发使用Make的基本构建、简单运行和手动调试目标。

Debug build policy同时提供`-P ensure|reuse|never`和`--build-policy`完整形式。Build、Check和Debug统一支持
`--output live|on-failure|quiet`；对现有事务该模式只控制终端view，raw log始终保存。Prepare的bounded pre-effect authority summary、source election event和result path
按`workspace-preparation.md`始终可见，不受该raw-stream view隐藏或延迟。

Integration Debug允许对`qemu_accel`、`qemu_cpu`、`qemu_smp`和`qemu_timeout_seconds`做typed CLI
override。Override只用于单变量调查：Scaffold在profile继承完成后应用、重新执行完整RunSpec校验，并把
显式字段记录到`run_overrides`、resolved `run_spec_identity`和rerun argv。Host/production runner拒绝QEMU
override；oracle expected count、skip policy和PASS合同不允许从CLI修改。

测试、production smoke、fault injection和普通QEMU运行都是`DebugTransaction`的不同profile，不再定义新的事务。
离线分析读取已有debug run，也属于调试流程，不形成额外标准事务。

以下方向为`CONFIRMED`：

- Make继续作为日常开发的基本构建系统，负责把明确的构建输入转换为编译、链接和打包artifact，并维护compiler/source增量依赖。
  Make保留简单构建变体、简单运行和手动调试入口。Make不得承担自动测试矩阵、复杂故障注入、自动PASS/FAIL判定、测试证据归档
  或release验收。
- Python Scaffold承担全部host侧事务判断：配置解析、依赖计划、BuildResult复用、RunSpec、manifest/staging、Session生命周期、
  host oracle聚合、日志、ArtifactSet复核、terminal result和receipt。自动测试的Check/Debug/Release/Image事务由Scaffold拥有；
  只有BuildTransaction内部的BuildBackend可以受控调用Make。Check、Debug、Release和Image不得直接或间接调用Make，
  也不得调用项目shell/Python脚本作为事务实现。Debug需要artifact时只能声明并解析BuildTransaction依赖，不能在Debug backend
  内自行触发Make。日常开发不需要经过Scaffold。
- TOML只能声明profile、输入、artifact role、Session类型、数据源和判断条件；不得包含外部命令argv、脚本路径或Make target。
- `tools/scaffold/`中的模块必须通过Scaffold内部API、registry或middleware调用；把独立Python脚本移动到该目录但仍以子进程执行，
  不构成迁移，必须杜绝这种伪迁移。外部系统基础工具（如编译器、QEMU、文件系统镜像工具和Git读取命令）可以由受控
  middleware调用，但项目脚本不得成为事务策略或生命周期owner。
- Guest内C/NASM测试仍负责target语义oracle和machine event；Python验证其结构化输出、退出类别和证据identity，不能用host文本近似
  替代kernel/userspace内部安全语义。
- Scaffold使用Python实现，入口为`./scaffold`，代码位于`tools/scaffold/`。
- 默认build/check/debug路径不要求用户编写Python。
- Check/Debug统一run目录、原始日志、artifact identity、退出原因和复现命令；Build默认只输出摘要和artifact存在性结果。
- 失败run必须保留，cleanup不能删除唯一的serial或诊断证据。
- Build、Check、Debug和Matrix均写入带identity或run ID的结构化result；成功Debug的临时运行现场可按retention policy清理，
  但结果记录仍保留。
- QEMU失败处理采用capture-first；分析和用户handler不能发生在最低现场保存之前。

### Root Bundle构建与工程证据模型

状态：`CONFIRMED`

本节的本地构建、CAS、平台观测、发行manifest和oracle机制用于实现或验证KARCH-012的Kernel closure隔离、opaque Root Bundle
candidate、mode-bound verified launch以及authority/identity分离高层边界；这些机制的格式、字段、事务和失败语义由本文及对应engineering、Gate和distribution
文档拥有，不由KARCH-012冻结。

- Build分别产生Kernel closure manifest、typed Kernel build record/artifact、Root Bundle Manifest/bundle及最终System ArtifactSet。Build record和
  bundle manifest分别验证closure->artifact及member projection->sealed bytes派生边；Whole-repository、Kernel closure、bundle和system identity
  不能合并成一个“image identity”。当前Production ArtifactSet是登记的实现偏差；实现原子cutover时System ArtifactSet唯一取代
  该owner，不允许并行过渡。
- Production和integration共用Root Bundle generator/envelope/transport及首验证器后launch transaction；Root Bundle Manifest与独立
  mode-applicability source record/root-policy binding共同进入System ArtifactSet，不把runtime authority归入bundle或release artifact。不同mode使用不同root policy、member
  set和capability plan；认证root policy与首验证器拒绝production中的test-only role/authority，Kernel只执行同一mode-bound launch authorization
  验证和消费算法，不解析member业务角色。
- Scaffold可以在private staging中组合test Root Bundle，但不能因此修改Kernel source selection、generated input、configuration或link；外部member
  mutation测试必须证明Kernel closure manifest和Kernel-owned artifact语义不变。
- Kernel build使用内容寻址、只读、无ambient fallback的hermetic execution root和唯一初始为空的private output root；复用仅来自完整action identity
  寻址的CAS。每个compile/generate/archive/link Action Request Identity绑定schema/generator/validator、argv、environment、canonical working directory、stdin、
  execution-platform/namespace policy、tool/input、声明output集合和前驱Action Result identity；clock、random、network、host identity/`uname`、`umask`等非文件输入必须固定并
  进入pre-execution identity或被禁止。Action Result Identity绑定request、exact output tree和validator result；CAS按request查询唯一immutable result并
  重验绑定、output tree及前驱边。Root外
  read/exec、跨transaction写入、orphan object、mutable overlap、cache key不完整或unknown/invalid schema直接失败。CAS命中重新验证record、hash、
  前驱边和validator成功结果，不能只比较key。
- System ArtifactSet只聚合runtime/boot closure并引用Platform Applicability Descriptor。Descriptor拥有封闭versioned measurement inventory。独立
  Platform Launch Challenge domain在measurement前签发并绑定Descriptor、System、外层认证配置、boot/launch、attempt、scope和expiry，Observation原子
  消费outstanding challenge；issuance还绑定observer issuer/key generation/scope/revocation revision，consume与cutover gate原子排序并重新验证revision，
  receipt只引用其terminal。独立Observer Authority/Revocation domain拥有issuer tuple；replacement/revocation关闭旧入口并默认撤销outstanding
  challenge，survivable类型必须预绑定exact successor revision和one-shot transfer。Required oracle覆盖issuance/consume-vs-cutover、outstanding撤销、
  successor transfer、revocation query unavailable、expiry/cancel竞态和并发consume唯一winner。当前平台实际状态由授权observer形成Observation并绑定完整
  firmware/`db`/`dbx`/TPM policy事实；stale/replay、unknown/已撤销issuer或scope不完整fail closed。Verdict从独立owner查询当前认证/revocation，并从
  Descriptor inventory、实际
  measurement、launch incarnation和challenge重新派生coverage/freshness；unknown只按Descriptor逐项规则接受。Observation到Descriptor、System、
  外层认证配置和attempt的全部派生边必须成立；实际观测状态不得复制进System ArtifactSet。
- Challenge issuance/consume各自遵循完整KARCH-003 operation identity、authority、capacity、query/replay/terminal/ACK/tombstone/retirement规则。Inventory
  每项声明immutable或提供challenge-bound post-issuance freshness proof；跨项可变事实必须共享typed snapshot/cut revision并验证mutation fence，混合时点失败。
- Distribution Release Manifest是唯一source/license compliance聚合owner；它引用且不得改写System ArtifactSet，并绑定每个runtime artifact对应的
  role-matched唯一typed provenance edge：Kernel build record、Component Build/Provenance Record、external binary provenance result或对应bundle/descriptor/
  config/boot/firmware来源record，并绑定deterministic source archive、NOTICE、SPDX SBOM、适用source offer及Platform Applicability Descriptor。
  每项record验证exact artifact及适用source/recipe/tool/action/来源事实；不可重建/外部binary不得伪装为source-derived。
  Root Bundle/System不直接绑定source/license identity。完整release receipt直接绑定
  manifest和descriptor；实际runtime/hardware receipt另绑定当前Platform Launch Observation。缺失、错配或第二聚合owner均fail closed。
- Manifest member closure不包含manifest自身或release receipt；manifest由独立构造record证明，闭包外receipt作为terminal attestation root绑定manifest/
  构造record/签发authority，且不进入自身证明的provenance集合。
- 当前integration manifest、runtime payload和embedded supervisor仍是过渡实现，不能改名冒充Root Bundle已经落地。
- Root-policy recovery domain是versioned launch-attempt record/retention/query的唯一canonical owner；固定launch surface只提交semantic result。
  Attempt创建按KARCH-003预留query/terminal/replay/completion/fence容量并具备幂等operation identity。Scaffold拥有独立parser/verdict，unknown/missing
  字段为`INCOMPLETE/ERROR`，不得从dump/log/completion补造。
- Required oracle覆盖attempt同identity异请求、容量不足确定未开始、detail/tombstone/ACK/expiry replay及identity retirement；completion覆盖deadline与
  publication/death/唯一结果选择竞态。Schema按stage拒绝错误target union variant。
- Parser/oracle完整覆盖candidate/envelope validation、member/policy rejection、image construct/seal、authorization issuance、atomic consume/first-thread
  launch commit和target running stage；attempt outcome `definitely-not-issued | issuance-unknown | definitely-not-consumed | atomic-commit-unknown |
  launch-committed`不可改写。Completion和Process lifecycle各自拥有独立terminal；attempt projection只关联immutable引用。
- Issuance negative oracle使用有效runtime fact替换member/package revision、capability plan、terminal policy及delegation issuer/revision，验证source
  record或其授权selector/proof的逐字段派生边。
- Authorization必须绑定同一attempt、terminal policy和retry contract；attempt admission先冻结participant slots/classes和全部settlement credit，issuance
  只能认领不可放大预留，consume拒绝跨attempt authorization。Source record未授权retry contract identity/selector时，即使reservation有效也必须拒绝。
- Atomic launch commit区分sealed pre-state、无authority staged reservations、plan delta和post-state，冻结全部入口并证明
  `post = authorized base union exact plan`；completion authority必须显式枚举。唯一commit同时消费MOVE、激活entry、提交thread/identity。失败逐位恢复
  pre-state，不得发布thread、消费authorization/MOVE source或留下
  部分plan/effect。
- Completion及故障域外canonical query绑定同一boot/root-policy、attempt、immutable launch-commit identity和exact Process incarnation；同operation/
  payload重放幂等、异payload冲突，Process death或transport丢失后仍可query，host不信任userspace自述identity。Launch committed后默认
  `INCOMPLETE_NO_RETRY`；只有authorization预声明、收费且全部participant quiesced的封闭retry effect set允许新attempt。
- Atomic commit unknown oracle只接受`definitely-not-committed`，或`committed + exact Process fenced/terminated`；后者默认`INCOMPLETE_NO_RETRY`，只有
  预声明retry effect set全部participant经query证明contained/quiesced时可重试。仅“已查询”或timeout不得推导未提交。Initial capability plan检查entry/bytes上限、source authority/incarnation或封闭bootstrap类别、
  object/type、rights、scope/range、target Process、transfer/delegate flags、expiry/generation、revoke lineage、quota/accounting，以及unknown/overlap entry和
  `CAP_ALL`/global install拒绝。四类process使用同一Kernel机制且名称/PID不产生authority；后续capability只允许attenuated delegation、service session
  或独立typed Kernel transaction。Capability/effect分别结算；`init`死亡只产生Process terminal，system terminal要求预授权独立fail-stop transaction。
- Userspace Kernel ABI result与Kernel internal dump分别拥有schema、condition和verdict。Scaffold可以在同一run中捕获两者，但不得把dump marker、
  private symbol/source line、stack、layout或日志作为ABI oracle，也不得因缺少可选dump改变已验证completion。
- 这里的分离是schema owner、semantic-result owner、parser condition和verdict owner分离；共享terminal transport时，停止CPU、reason/profile
  仲裁和sink写入仍由KARCH-010唯一terminal owner负责。
- 只有durable diagnostic intent前完整接收、绑定当前attempt并验证canonical completion commit proof的completion可形成PASS；该proof表明Kernel已验证并
  消费publication authority，host不取得或解释authority。Intent后、dump引用或顺序不明的completion永久tainted。
- Required Root Bundle matrix覆盖mode混淆、sealed candidate mutation、member substitution、错配descriptor/首验证器、production test-member、未授权plan和
  external component mutation；pre-launch拒绝不得产生canonical target/launch/completion PASS，external mutation不得改变Kernel closure/artifact。
- BuildResult记录compiler、Debug/Release和artifact identity用于复现；同一ABI identity的测试预期不得按构建类型分叉。只有启动时认证的
  diagnostic profile控制字段allowlist和披露authority；构建差异只能影响已允许optional诊断的可用性、完整性或可符号化程度，不能改变
  public ABI结果。

### 结构化 `key=value` 值语法（CONFIRMED）

Receipt、oracle marker和typed dump使用同一套基础词法；具体schema可以复用词法解析器，但必须独立声明
字段语义和类型。基础记录只有一个等号分隔的key/value对：

```text
key=value
```

约定如下：

- 裸`value`默认为字符串字面量。通用parser不得因为内容看起来像十进制、十六进制、布尔值或identity而自动转换或重新解释。
- `key=`非法。空字符串必须显式写成`key=""`；空数组必须显式写成`key=[]`；无值必须显式写成`key=(null)`。
- 数组使用`[]`包裹，元素默认仍是字符串；例如无注入项写成`inject=[]`，不能写成`inject=`。非空数组例如
  `inject=[boundary,sched-prepare]`。
- 需要表达空白、逗号、括号、方括号、双引号或转义字符的字符串使用双引号；转义采用JSON风格的反斜杠规则。
- 括号包裹的特殊标记是保留语法；当前确认的无值标记只有`(null)`。普通状态枚举仍写成裸字符串，例如
  `status=unavailable`，不能把所有状态都编码成特殊标记。
- key不能为空、不能重复；缺少等号、未闭合引号/数组、非法转义和未定义的特殊标记都必须fail closed。

通用parser只负责记录边界、字符串转义、数组结构、显式`null`和重复key检查。schema validator负责决定字段是否必需、
允许scalar/array/null中的哪一种、整数进制和范围、枚举集合以及数组元素约束。例如：

```text
cpu=000000000000000a
qemu_smp=4
inject=[]
```

parser必须保留这三个原始字符串；只有对应schema明确声明`cpu`为hex整数、`qemu_smp`为十进制整数时，schema层才可以
进行解释。pretty decoder不得仅凭固定宽度或字符集把值自动显示成`0x...`，因为外部无法判断该字段是数值、固定宽度文本、
bit mask还是opaque identity。

该契约适用于runner receipt、integration oracle和terminal dump；它们可以拥有不同的required/allowed字段集合，但不应拥有
不同的基础value语法。CLI和环境变量仍可以接受便于人工输入的逗号分隔参数，但写入receipt、manifest或dump时必须转换为
结构化数组，不能把`key=`默认为兼容格式。

基础词法复用不建立schema、owner或verdict共享。尤其是userspace ABI typed completion与Kernel internal dump必须分别注册schema和condition；
通用parser不得把dump section投影成ABI result，也不得在completion缺失时使用日志或dump文本fallback。

Terminal dump decoder采用两层结构：通用层负责envelope、section边界和基础字段词法；schema decoder registry按
`zero.dump.<name>.v1`注册各section的语义解码器，例如`zero.dump.ring.v1`负责hex payload的校验和解码。输出层不重复解码：
机器输出和人类输出都消费同一个已解码语义对象。机器输出使用`--format json`，人类输出使用`--format human`；不再使用
含义宽泛的`pretty`名称。JSON中的`stacktrace`是结构化frame数组，每项显式携带整数`depth`、`address`和
`image_offset`，符号化成功时同时携带`symbol`，消费者不得依赖数组位置推断栈深。原始bytes在JSON中同时保留hex和
替换后的text表示，不能因为某一种输出格式方便而删除另一种语义。

`decode-dump`不是schema owner，而是该通用对象的一个展示/导出consumer。Debug条件、integration oracle、capture摘要和
其他host消费者应直接消费同一个schema registry产出的dict，不得各自重新扫描ring文本或复制ring decoder。TOML条件可以声明：

```toml
[debug.example.conditions.panic_reason]
source = "terminal.dump"
parser = "terminal-dump.v1"
field = "envelope.reason"
match_policy = "equals"
match_data = "panic"
```

其中`field`是解码后dict的点路径，`match_policy`描述匹配操作，`match_data`描述操作数据。内建策略包括`equals`、
`not-equals`、`one-of`、`none-of`、`greater-than`和`less-than`；因此白名单和黑名单分别可以用`one-of`和`none-of`
表达。条件不再使用自由格式`assert`字符串；通用key/value parser不负责数值进制或业务断言。
- Scaffold自身控制参数使用`SCAFFOLD_*`命名空间；QEMU runner和项目测试输入继续使用各自的`ZERO_QEMU_*`、`ZERO_TEST_*`或`ZERO_PRODUCTION_*`命名空间。
- `SCAFFOLD_TERM_COLOR=auto|always|never`控制编译器诊断颜色；默认只在TTY中启用，日志不注入ANSI控制符。
- 调试和检查输出以机器解析为第一目标，不以人类可读排版作为稳定接口。每条记录应使用有界、稳定、可分帧的键值或结构化记录；
  人类摘要只是派生view，不得成为规则唯一输入。
- S5计划允许Python handler追加特定调查，但当前CLI尚未开放handler；未来handler不属于DebugProfile，也不替换内建失败检测和fallback。

## 配置、计划与依赖

Scaffold定义四种标准事务：Prepare、Build、Check和Debug。事务之下使用统一的声明式plan层，不新增额外“测试”或“运行”事务。

```text
human-authored TOML
    -> profile/schema validation
    -> dependency resolver / plan generator
    -> optional top-level Prepare edge
    -> canonical plan.json
    -> transaction execution
```

人工配置源使用TOML，例如`scaffold.toml`或`tools/scaffold/profiles/*.toml`。TOML声明build profile、debug profile、Session类型、
BuildBackend参数、artifact、runtime manifest、matrix、timeout、数据源和独立判断条件；它是唯一人工配置源。TOML不声明runner argv、
shell/Python脚本、Make target或任意外部命令。

Scaffold自动生成的plan、BuildResult、CheckResult、DebugResult、receipt和evidence使用规范化JSON，并带有独立schema identity，
例如`scaffold.plan.v1`和`scaffold.build-result.v1`。JSON是机器交换和identity计算格式，不与TOML并列成为配置源。

`dependency_resolver`只处理Scaffold事务间的依赖，不复制Make的C/header依赖扫描：

```text
ResourceSpec -> ResolvedPreparePlan -> PrepareResult
                                   -> named Auto Debug input-evidence edge
BuildProfile
    -> BuildResult / artifact set
    -> runtime manifest and private staging
    -> DebugTransaction
    -> evidence analysis
```

Debug profile必须显式声明依赖的build profile。执行时默认`ensure`：按完整Build identity匹配的BuildResult可复用，不匹配或过期时先构建；
`reuse`和`never`可作为显式调试策略。Debug不得仅因某个旧artifact文件存在就运行，也不得静默使用stale artifact。

Scaffold可以生成受限的`build.mk`或其他Make include fragment，供BuildBackend消费；RunSpec由Scaffold直接生成私有runtime manifest，
由Scaffold的Session staging并在启动前readback校验：

```text
Scaffold plan -> generated build.mk -> static Makefile -> BuildBackend -> make
RunSpec -> private manifest prepare -> Scaffold Session staging -> Session readback
```

生成fragment只包含解析后的变量、源/模块清单、artifact路径和必要的generated constants，不生成完整Makefile、不复制
增量依赖逻辑、不生成任意shell规则。generated fragment是临时派生产物，必须纳入plan identity和清理策略。

Build Variant与Run Variant分离：architecture、personality、compiler、debug/release和编译feature影响Build；seed、iterations、
named injection selection、focused profile、runtime manifest和QEMU参数属于Run。一个canonical artifact应能承载多个runtime manifest和独立证据。

Python generator只用于受控的动态矩阵、runtime manifest、profile expansion和artifact metadata生成。generator输入输出必须明确、
有界、可hash且可复现，不得成为隐式Make或任意shell执行入口。

跨语言常量使用Scaffold registry作为唯一登记源：registry TOML定义经过review的syscall、rights、object type、wire/profile和
artifact常量，受控generator生成C header、NASM include、Make fragment和canonical JSON mirror。生成文件属于派生产物，不进入
源码树，也不得被手工维护；现有手写owner header在foundation cleanup中迁移后，不能与registry并列定义同一数值。registry identity
和generator identity必须进入BuildResult与plan identity，生成结果必须确定性排序并通过C/NASM exact-value交叉检查。

## Shell Runner迁移原则

现有shell runner保存了有价值的oracle、artifact复核和故障证据，但它们不是长期事务backend。审计确认当前脚本在日志可见性、
process cleanup、timeout、默认值、临时目录、receipt和artifact identity上存在多套不一致语义。迁移时保留业务oracle，删除重复的
shell生命周期和策略实现。

Scaffold必须拥有完整process group，而不是只记录主QEMU PID。所有Build/Check/Debug子进程使用独立session/PGID，统一执行
TERM、bounded wait、KILL、最终wait和输出drain；Ctrl-C、host signal、timeout和runner failure分别形成明确terminal reason。

日志通道固定为：

```text
host.log          Scaffold、Make和host tool输出
qemu.stdout.log   QEMU stdout原始流
qemu.stderr.log   QEMU stderr原始流
serial.log        guest serial原始字节
qmp.log           QMP请求、响应和连接错误
events.jsonl      Scaffold结构化事件
result.json       terminal transaction result
```

终端`live/on-failure/quiet`模式只决定这些权威日志的显示方式，不决定日志是否捕获或保留。默认Debug为live tee；runner不得在内部
缓存全部serial后统一打印，也不得自行重定向并隐藏Scaffold无法观察的输出。

配置authority固定为单向链：

```text
ProfileCatalog -> normalized BuildSpec/RunSpec -> manifest -> runner readback
```

默认值只在TOML解析阶段应用一次。Make、shell、runner和ambient environment不得为同一字段补第二套默认值或静默覆盖；显式override
必须进入normalized spec和identity，冲突时fail closed。

常用运行组合优先登记为profile，避免每次调查重新拼接参数。当前KVM预实机基线为：

```text
matrix topology
```

只有profile catalog没有覆盖的单变量实验才使用CLI override。例如：

```sh
./scaffold debug qemu-topology \
  --accel kvm --cpu host --smp 4 --qemu-timeout 60
```

内置profile产生空`run_overrides`；CLI运行保留非空覆盖记录。两者都以最终resolved RunSpec计算identity，
因此相同数值但不同来源仍能从manifest判断是否为临时实验。

KVM运行的Debug manifest额外记录host kernel、machine、首个CPU的vendor/family/model/stepping/microcode
以及当前加载的`kvm`、`kvm_intel`或`kvm_amd`模块参数。Host identity不进入RunSpec identity，因为它不是
请求配置；它作为运行provenance与结果一起保存。

持久化`scaffold image`只为已登记Image profile的固定RunSpec生成ImageResult，不消费Debug CLI override。带override的运行必须记录
实际ESP hash，但不承诺重新生成相同FAT image hash；需要exact boot-media重放时，应新增对应固定Image/Debug profile，而不是把临时override
冒充可复现介质。

每个runner profile必须声明输入能力和oracle requirements，例如`requires_efi`、`requires_manifest`、
`requires_runtime_payload`、`requires_qmp`、`requires_com2`和`requires_readonly_esp`。不得让不同Gate调用带有未声明隐式前置条件的
通用脚本。

运行前由Scaffold构造带角色的immutable `ArtifactSet`，至少覆盖本profile实际使用的EFI、payload、manifest、OVMF、symbol、disk/ESP；
集合identity进入RunSpec和receipt，运行后按profile要求复核同一快照。不得通过文件后缀猜artifact角色。

Scaffold可以从ArtifactSet生成带`ImageSpec/ImageResult`的测试boot media，供QEMU、硬件Gate或失败证据复用。当前FAT32 ESP明确标记为
`purpose=test-boot-media`、`publication=not-release`和`reproducible=false`；它不是发行版镜像。最终分区布局、安装目标、升级/回滚策略、
发布签名和distribution metadata由独立上层profile或外部发行工具决定，内核默认profile不替其补策略。

当前`scaffold image qemu-integration`会按Image profile、BuildResult和RunSpec identity发布持久化ESP与ImageResult；其中Image profile通过
`debug_profile`明确绑定提供Build/RunSpec输入的Debug profile，`capacity_bytes`明确表示固定ESP介质总容量，而不是成员占用量。相同输入默认验证并复用
既有image，只有显式`-f`才允许为同一输入重新构造非可复现FAT介质。`scaffold debug qemu-integration --image-result <path>`会在启动前
复核ImageResult、ImageSpec、artifact和source member identity，并拒绝与当前BuildResult/RunSpec binding不一致的介质。

配置字段使用所属命名空间的完整名称：`debug_profile`引用Scaffold Debug profile，`run.test_profile`选择guest integration
测试集合，`release.steps[].build_mode`选择编译模式。它们分别不同于Image profile、guest manifest中的`profile`和Debug CLI
的`--mode`参数。Debug profile顶层`timeout_seconds`是整个Scaffold事务的wall-clock上限；RunSpec中的
`qemu_timeout_seconds`只限制QEMU guest运行，两者不是重复配置。

Receipt parser必须严格拒绝unknown key、duplicate key、缺失schema、缺失required field、非法值和RunSpec/ArtifactSet identity不匹配。
现有milestone archive中的严格receipt、hash和原子发布规则应迁入Python实现。

Receipt验证必须拒绝malformed、duplicate、unknown和missing字段，按integration/production schema校验required keys，并从TOML规范化
RunSpec、构造带角色的ArtifactSet identity，要求runner在receipt中原样回显并强制匹配。尚未闭合的identity和值域工作只在
`doc/status/current_todo.md`登记，不在本文维护迁移进度。

Transaction owner创建唯一私有root；runner不自行创建可预测`/tmp/foo.$$`、决定保留路径或安装不完整trap。Terminal顺序固定为：

```text
latch original reason
-> stop/wait process group
-> preserve raw evidence
-> best-effort cleanup
-> atomically publish result
```

cleanup或证据追加失败必须进入result，但不能阻止进程回收和剩余原始证据保存。`Makefile run-only`和无watchdog的自动化QEMU入口
必须删除、迁移或明确隔离为interactive-only。当前`make run-only`只保留为无oracle、无归档的人工逃生入口；确定性的
fault dump attach由`scaffold debug ... --launch-gdb-on-fault`承担。

## 条件命名空间与判定结果

一个profile的成功规则不得写成单个不可分解的oracle大块。每个独立成功条件必须位于自己的命名空间，并拥有稳定的条件ID：

```toml
[debug.qemu-integration.conditions.payload_identity]
source = "artifact.runtime-payload"
parser = "file-identity.v1"
match_policy = "fields-equal"
match_data = ["declared_sha256", "observed_sha256"]
```

`conditions`的直接子命名空间就是条件ID；条件ID不能重复、不能由脚本路径代替，也不能把多个互不相关的判断隐藏在一个
自定义runner中。测试目录完整性、运行迭代数和kernel根据当前CPU拓扑自动跳过不适用测试的行为由integration oracle
统一验证，不再在profile中维护test inventory、required log或skip名单。profile的最终状态由所有条件结果汇总得到：

```text
PASS       所有条件PASS
FAIL       至少一个条件FAIL，且完成了可用的观测
ERROR      条件或checker无法执行、tool/identity不可用、数据源缺失或解析协议错误
TIMEOUT    Session、条件数据源、checker或其受控tool超过本次invocation的wall-clock budget
INTERRUPTED 用户或host信号中断
```

失败时必须逐条件报告，而不是只报告一个总oracle错误。每个条件结果至少包含：

```text
condition_id
status = PASS|FAIL|ERROR|TIMEOUT|SKIP
source
parser
match_policy
match_data
observed
expected
failure_reason
```

`observed`必须保留规则实际解析出的值；`failure_reason`必须说明是数据缺失、解析失败、值域不满足、派生计算失败还是
identity不匹配。若多个条件失败，全部条件都必须出现在CheckResult或DebugResult中，并按配置顺序稳定输出。

`SKIP`不能静默等同于`PASS`。每个条件必须声明`required = true|false`，未声明时默认为`true`。非必需条件可以产生
`SKIP`而不使事务失败；必需条件被跳过时，事务状态为`ERROR`并使用`required condition skipped`原因。终态聚合优先级为
`INTERRUPTED`、`TIMEOUT`、`ERROR`、`FAIL`、`PASS`；仅当所有必需条件为`PASS`且没有更高优先级事务错误时才是`PASS`。
条件结果仍可包含`SKIP`，但事务结果必须记录skip policy和被跳过的条件ID。

条件命名空间可以被不同profile复用，但复用的是Scaffold内置condition middleware和parser，不是外部脚本。TOML只组合
预制条件类型及其声明式参数；不提供任意Python、shell或Make表达式执行能力。

内建condition evaluator必须提供：`test-catalog.v1`从BuildResult的本次源码catalog读取`discovered_count`，
`text-records.v1`对稳定serial记录执行有限计数断言，`file-identity.v1`对runner receipt中的payload identity执行一致性断言。
Debug会把所有条件结果写入最终manifest；一个条件失败不会短路其他条件。必需条件的`TIMEOUT`使事务进入`TIMEOUT`，`ERROR`或`SKIP`
使事务进入`ERROR`，条件`FAIL`使事务进入`FAIL`，并保留每条条件的实际观测值和失败原因。

Conditions属于profile的可继承声明。`extends`解析完成后，父profile的条件默认全部保留；子profile可以：

- 用同名条件表覆盖父条件中的单个字段，未覆盖字段继续继承。
- 增加新的条件ID。
- 将同名条件设为只包含`remove = true`的表，显式删除该条件。

条件合并在profile解析阶段完成，并参与resolved profile identity。继承后的条件按父条件顺序、再按子profile新增顺序稳定
输出；同名覆盖不改变条件ID顺序。条件删除必须进入profile identity和plan/result，不能被视为未配置。这样一个基础profile可以
声明通用payload identity、test inventory和lifecycle条件，派生profile只补充自身marker或调整typed参数，而无需复制整个
判断规则。

条件删除使用标准TOML可表达的显式形式：

```toml
[debug.child.conditions.inherited]
remove = true
```

删除表不得包含其他字段。Debug matrix保持有限边界：只接受已声明的integration Debug profile和typed
参数值，按笛卡尔积顺序执行，不接受任意argv，也不能修改conditions、skip policy或PASS合同。matrix默认在首个错误时
`fail-fast`；诊断时可用`--continue-on-error`运行剩余实例，配置也可显式声明`failure_policy = "continue"`。例如：

```toml
[matrix.topology]
schema = "scaffold.debug-matrix.v1"
profile = "qemu-topology"
execution = "sequential"
exclude = [
  { qemu_accel = "tcg", qemu_cpu = "max,-vmx" },
]

[matrix.topology.parameters.qemu_accel]
type = "string"
values = ["tcg", "kvm"]

[matrix.topology.parameters.qemu_cpu]
type = "string"
values = ["max", "max,-x2apic", "max,-vmx"]

[matrix.topology.parameters.qemu_smp]
type = "u16"
values = [1, 2, 4, 8]
```

使用`./scaffold plan debug-matrix topology`查看展开结果，使用`./scaffold debug-matrix topology`执行。每个实例复用现有
Debug transaction，并保留独立的run结果。重复的`--filter factor=value1,value2`可在因素内部选择已声明值，例如
`--filter qemu_smp=1,8`；filter不能引入matrix未声明的值，多个因素filter在笛卡尔积展开前同时生效。
`exclude`是部分匹配规则，只要组合包含规则声明的全部字段就会被移除；它用于表达跨因素无效组合。Release可以在matrix step
中声明`filters`，例如只运行不依赖host KVM的`qemu_accel=tcg`子集。MatrixResult按内容identity写入
`output/scaffold-results/matrix/<identity>.json`，终端只输出人类摘要和结果路径，不回放完整JSON。

## 机器输出与动态断言

调试输出不以人类可读为目标。稳定接口必须是机器容易解析的、有界、可分帧的ASCII记录或JSONL事件；人类摘要只能从
结构化结果派生。输出记录应优先表达字段和值，而不是要求消费者匹配整行字符串。例如：

```text
zero_dump.v1 module_aaa.bbb=ccc count=17
```

消费者应解析为结构化字段：

```text
record.kind = zero_dump.v1
record.fields["module_aaa.bbb"] = "ccc"
record.fields["count"] = 17
```

规则尽量不得只匹配字符串字面量。Scaffold parser应先完成record type识别、key/value字段解析和类型转换、重复/未知/越界
字段拒绝，以及规范化字段集合和identity，然后在规范化数据上执行声明式断言。

预制断言包括但不限于：

- `count == 1`、`count >= 1`、`count == discovered`。
- 字段之间的关系，例如`end >= begin`、`used <= capacity`。
- 集合完整性，例如`observed_set == expected_set`或`observed_set subset_of topology_set`。
- 聚合关系，例如每CPU记录数之和等于总记录数。
- 范围和单调性，例如计数非负、epoch单调递增、offset不重叠。
- artifact、payload、manifest、EFI、OVMF和ESP的跨文件identity一致性。

动态数字不得默认与固定常数比较。规则应优先从本次Build、当前RunSpec、测试catalog、artifact metadata或guest输出中
发现基准，再验证实际关系。例如新增一个unittest后，Scaffold不能继续比较旧的固定成功总数；它必须从本次Build产生的
unittest catalog、测试注册表或可验证的测试发现阶段得到`discovered_count`，再断言：

```text
executed_count == discovered_count
passed_count == discovered_count
failed_count == 0
```

如果无法可靠发现基准，条件必须报告`ERROR: reference unavailable`，不能静默退回旧固定数字。任何派生计算都必须记录
输入字段、运算名称、结果和版本化parser/condition identity，保证失败结果可以复现。

统一事务结果schema仍是`PROPOSED`目标：Build、Check、Image、Debug和Release最终应共用可互操作的condition字段，并写出包含`schema`、
`transaction_id`、`profile_id`、`status`、`conditions`、`artifacts`、`evidence`和`identity`的版本化`result.json`。该迁移在第十四节确认前
不得被描述成当前BuildResult能力。`events.jsonl`追加式生命周期格式同属该候选；stdout/stderr始终只是raw evidence和diagnostic view。

## 二、BuildTransaction

```text
BuildTransaction
    input  = BuildProfile
    action = controlled Make invocation
    output = terminal summary + artifact existence result
```

`BuildProfile`描述compiler、mode、architecture、personality、逻辑构建输入和artifact roles；它不暴露Make target。具体的
Make映射和受控变量由Scaffold内部`BuildBackend`决定。Make继续负责源码依赖、增量编译、链接、userspace/guest image和EFI生成。

BuildProfile当前控制：

- profile、mode和compiler。
- Make变量和artifact目录。
- 构建退出码及关键artifact存在性。

当前Build始终写`scaffold.build-result.v1` `result.json`，字段包括`transaction`、`profile`、`build_identity`、`status`、`repository`、
`profile_identity`、`inputs`、`artifacts`、`validations`、`test_catalog`、`exit_code`、`duration_seconds`、`command`和`finished_at`。当前terminal
status只有`PASS/FAIL`，validation timeout折叠为`FAIL`；统一`conditions/evidence/identity`及`ERROR/TIMEOUT`迁移仍待第十四节候选确认。

### 2.1 Artifact与运行参数边界

当前Make已从`OBJ_VARIANT`移除seed、iterations、named injection selection和focused profile，并由runtime manifest提供这些值。
Device V1 regression build variant也已退役。Scaffold为每次integration debug创建私有ESP staging目录，不应继续为
运行输入增加新的build profile。

长期目标是把测试矩阵拆成：

```text
canonical kernel artifact
    + runtime test manifest
    + userspace test payload
    + per-run evidence
```

architecture、production/integration personality、debug/release和compiler validation matrix保持构建边界。seed、
iterations、named injection selection和focused profile选择已经迁移；test dataset和userspace test program仍应迁移到运行时manifest。

Build事务不启动QEMU、不解释测试结果。需要artifact的LTO、release artifact、integration artifact和reproducibility
验证由Scaffold Build validation registry编排；Make只负责产生声明的构建产物和依赖，不再提供validation target。

VFS和用户空间loader是上述迁移的前置基础设施。第一阶段不要求完整POSIX filesystem；需要先提供有界的只读文件读取、
有界experimental boot/test manifest加载和userspace test payload加载，使同一个integration kernel可以接受不同seed、suite和
injection配置。完整namespace、mount、fd和file-backed pager仍按`doc/roadmap/vfs.md`推进。

当前BuildResult按profile、配置、compiler、mode、Git commit、tracked diff、untracked内容和artifact hash形成完整identity；
Debug的`ensure/reuse/never`会自动拒绝stale或内容不匹配的结果。按identity的长期索引和更明确的`STALE ARTIFACT`摘要仍可继续完善。

## 三、CheckTransaction

```text
CheckTransaction
    input  = CheckProfile + RepositoryIdentity
    action = controlled repository checks
    output = CheckResult
```

当前默认repository CheckSpec登记在`scaffold.toml`，Scaffold维护一个显式、有顺序的checker ID注册表。TOML每项只描述：

```text
id
checker
conditions
```

目标CheckTransaction要求`CheckProfile.timeout_seconds`成为每次checker invocation的唯一wall-clock budget，覆盖tool identity resolution及
全部受控subprocess；各子调用只能消费剩余预算。预算耗尽、tool启动/identity失败和规则不满足必须分别产生typed terminal。

这部分尚未闭合。当前部分checker的subprocess没有共享剩余deadline，`check-public-headers`仍按C compiler basename选择ambient
`g++`/`clang++`，没有证明同目录、同family和同version/prefix。闭合前，现有PASS不能证明配对tool identity或完整timeout终态。
Include-domain判断继续使用规范化后的真实目标；绝对路径、`..`或symlink只有在最终越出允许公共头根时拒绝，不额外建立canonical
include spelling要求。

每个checker由Scaffold内部注册表解析并执行，不能通过Make target、shell脚本或Python子进程间接执行。checker可以使用
受控的source parser、ArtifactResolver、BuildGraph和ConditionEvaluator middleware。Scaffold默认顺序
执行全部check；一项`FAIL`、`ERROR`或`TIMEOUT`不短路后续项，最终一次性汇总结果和完整finding。每项输出稳定的checker ID、条件结果、
持续时间和结构化重跑描述。

`./scaffold check repository`和`./scaffold plan check repository`是自动测试框架的repository检查聚合入口，旧
`make check-repository-static`target已删除；这不是日常开发入口。
稳定check ID必须在迁移前后保持不变，但其实现只能是Scaffold内部checker callable；迁移完成后Makefile不再提供对应check规则。
当前部分source checker仍依赖token、正则或完整表达式字符串，只能证明受限结构事实，不能描述为已经完成AST、类型、调用关系或完整语义证明。外部Analyzer存在或形成release
不会自动改变现有checker ID、claim、tool dependency或verdict；任何消费都须独立提案。

Check事务不读debug run目录、不构建artifact、不启动QEMU。需要artifact的LTO、release artifact和
reproducibility验证属于Build步骤。`scaffold release milestone`按TOML ReleaseSpec顺序执行Host Debug、Build、QEMU Debug、
ProductionArtifactSet和production smoke；ReleaseSpec禁止raw command节点。完整非partial运行在开始冻结
`commit + content identity + dirty=false`，每个Check/Build/Debug/Matrix结果接收点、ProductionArtifactSet、事务结束及receipt发布前都必须
重新匹配同一起始identity；receipt前仅重新检查clean不足以证明same HEAD。`--only`继续允许dirty candidate，只生成`PARTIAL_PASS`且永不
生成receipt。generic/q35 production归档与milestone receipt由ReleaseTransaction生成；旧Make release composites、
shell matrix、archive脚本和`milestone-snapshot`target已删除。

## 四、DebugTransaction

```text
DebugTransaction
    input  = DebugProfile + current build/runtime environment
    owner  = Scaffold DebugSession + registered backend/middleware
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

DebugSession拥有FAT32 ESP staging、QEMU进程组、timeout/QMP、TERM/KILL fallback、serial settle、completion/fatal-stop协议、
业务oracle和artifact复核。过渡shell/helper只能作为`doc/status/current.md`中的显式偏差存在，不改变最终owner，也不允许新增依赖。
DebugSession必须直接接管：

- QEMU进程组、实际argv和退出原因。
- 从byte 0开始的serial唯一reader和持续落盘。
- QMP request配对、stop/quit和超时。
- handler显式请求时才建立的可选GDB连接及pause/continue协调。
- watchdog、用户取消、run目录和最终cleanup。
- artifact、symbol和firmware identity。

默认路径必须比直接运行现有QEMU命令更容易：单条命令启动，成功时给出短摘要，失败时直接给出保留目录和关键证据。

## 五、默认调试流程

Scaffold内建default policy，不要求加载用户脚本。它复用通用terminal dump、`panic:`、
`test: complete`、`boot_dump.v1`、`isa-debug-exit`和QEMU退出状态；只在这些信息无法表达新事实时
增加严格的`scaffold.event.v1`文本记录。COM1是terminal dump的物理输入，不是正常kernel日志流。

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

成功、首个测试失败和kernel fatal都先由terminal owner尽可能导出当前ring及primary sections；
Scaffold统一解析这些dump。失败后不继续运行剩余测试，不为了某个marker在两侧增加专用处理。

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
Scaffold capture只解析前一种形式。完整stack、统一fatal RIP解析和per-CPU错误点记录是后续改进，不能写成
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

保留策略必须让失败、超时、中断或显式`--keep-result`的run可追责；普通成功run可以按配置清理。保留目录必须进入result manifest，
数量和容量上限由typed retention policy决定。Memory dump使用`0600`权限，不自动进入CI上传集合。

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

## 十二、最小实现边界

实现按真实纵切演进，不在本文维护S0-S5完成表。当前可用能力、过渡owner和未完成动作只在status入口维护；本节只固定最小结构和依赖方向。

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

不预建通用plugin、RPC、cache或生成系统。只实现少量受控、内建、类型化的registry和middleware：BuildBackend、checker、
Session、parser和condition evaluator；它们不能执行任意命令，也不能成为TOML可编程扩展点。

依赖顺序：

```text
inventory -> BuildTransaction -> CheckTransaction -> DebugSession -> forensic capture -> optional handler/compare
```

任何兼容环境变量、shell runner或直接启动项目脚本的路径都只允许作为显式登记的迁移偏差，不属于最终Scaffold契约，也不得扩展到新profile。
最终owner必须是Scaffold transaction、DebugSession和受控middleware；当前偏差及删除顺序见`doc/status/current_todo.md`。

## 十三、审查不变量

- Make和Scaffold不重复决定同一build结果。
- Check事务按显式注册顺序执行全部repository checks；单项失败不短路，不构建、不运行artifact，也不读取debug run。
- QEMU生命周期必须最终由DebugSession唯一拥有；任何过渡shell owner都必须在status登记且不得扩张。
- 默认路径不要求用户提供Python handler。
- raw serial由runner从启动起持续落盘；失败cleanup不删除runner failure evidence；成功result只按typed retention policy清理。
- kernel panic/fatal现有有限输出是故障点主证据；host freeze只标记post-event状态，panic退出后不假设QMP仍可用。
- Baseline有硬deadline，失败后降级为partial而不是阻塞。
- Handler执行前已经保存最低现场；handler异常后fallback继续，handler进程级损坏由外部watchdog有界终止。
- Handler不能提出PASS或覆盖已有failure。
- Fallback默认不做memory和大型QMP dump。
- 所有finding均保留；突出显示不等于宣称根因。
- Plaintext event不能单独构成PASS。
- Memory dump不冒充restorable snapshot。
- 任何高级调试操作都会进入run记录，并可使Gate证据降级。

## 十四、待确认的扩展契约

以下细节仍为`PROPOSED`：

1. 最低Python版本和profile文件格式。当前实现使用Python 3.9以上语法和标准库。
2. BuildResult、CheckResult和DebugResult的最小manifest字段。
3. Baseline总deadline及QMP stop/status/all-vCPU register的单项预算。
4. Handler hook签名、DebugContext API和简单QMP/GDB互斥规则。
5. run目录保留数量和容量上限。
6. 现有panic caller、fatal `rip=`、complete、skip/fail、CRLF、跨chunk、多CPU交错和零/重复terminal的parser fixture。

这些细节不阻塞当前基础纵切。扩展capture前必须确认capture completeness、QEMU debug-exit状态解码（PASS=1、FAIL=3、panic=7）、
all-vCPU寄存器格式和resolver支持范围。
