# Zero语义验证基础路线

状态：`PROPOSED; IMPLEMENTATION AND TOOL SELECTION NOT CONFIRMED`

本文定义在继续大规模Foundation、Device graph、VT-d和Storage迁移前，建立最小但可扩展的源码语义验证基础的候选方案。
它不改变kernel/userspace架构职责，不提升任何ABI成熟度，也不表示当前已经拥有对应Gate。精确实现、工具版本、attribute语法和
Gate promotion仍须经过独立复审和维护者确认。

## 问题与目标

当前部分Scaffold checker通过函数名、token、正则、固定表达式或文本顺序检查源码。这些机制适合证明退役symbol不存在、路径和
artifact布局正确、receipt/hash匹配或稳定字面量存在，但不能证明：

- 调用者是否属于允许的module、phase、source group或artifact闭包。
- 某个调用是否检查返回值、持有所需context或处于正确transaction阶段。
- borrowed、scoped、authority-bearing或address-space-qualified值是否逃逸。
- commit前失败、commit后terminal failure和cleanup debt是否沿全部CFG路径保持正确。
- token是否只存在于comment、dead function、错误variant或未被调用的wrapper中。

本路线的目标不是在实现前建成一个完整程序证明器，而是先建立完整的**证据外壳**：canonical input、tool identity、source-group
identity、structured finding、completeness和fail-closed Gate语义。具体规则按Zero真实不变量逐条加入；没有真实consumer和反例证明时
不增加plugin、DSL、attribute或通用effect框架。

## 外部研究输入

本方案只提取外部工程机制，不复制或近似改写GPL代码、注释、测试或可识别实现：

- Ubuntu Plucky `linux 6.14.0-37.37`源码包，基础version字段为`6.14.11`。本地树没有Git metadata，只作为成熟Sparse使用模式的
  支持性输入，不能作为commit级可复现证据。
- Linux源码commit `66498c75b4f8017f62d720d9b59675bdf3abce91`。目录名不能代替该commit identity；它用于观察较新的
  compiler context analysis边界。
- Sparse `v0.6.5-rc1`，commit `37156835e3d725b6d750f000be33ba3814bb2310`。

研究得到的直接结论：

- Linux Sparse成熟集成的核心是消费每个translation unit的真实flags，并区分增量检查与当前配置全量检查；`C=2`仍只覆盖所选
  architecture、configuration和build graph，不等于repository complete。
- `address_space`、`noderef`、`bitwise`和`force`适合表达用户地址、MMIO地址和受限整数域，但不能证明mapping、authority、
  hardware postcondition、generation或revoke完成。
- 较新Linux已把lock/context主检查从Sparse拆到Clang context analysis，并按translation unit渐进启用。该机制要求Clang 23；
  当前Zero环境是Clang 20.1.8，不能把它写成现有能力。
- 当前Sparse只接受到C17 dialect。它拒绝Zero真实`-std=c23`，省略该flag后仍不能完整解析Zero使用的C23 `alignof`、标准attribute
  及部分声明。因此Sparse当前只能是compatibility experiment，不能成为required Gate，也不能通过静默宏替换伪造等价C视图。
- Clang 20能够按Zero真实C23参数解析目标源码并生成AST；当前系统没有LibTooling开发header或`clang-tidy`，已有匹配版本的
  `clang-check-20`/`clang-query-20`可用于只读feasibility，但不能替代自有standalone driver。正式driver需要受控工具依赖或独立
  tool bundle，不能依赖ambient开发机碰巧安装的组件。

## 证明边界

语义验证必须分层，不能让一种工具冒充全部证明：

| 层次 | 适用证明 | 不证明 |
|---|---|---|
| GCC/Clang compile | 语言、类型、普通attribute和两种compiler接受同一声明 | 调用闭包、hardware effect或并发线性化 |
| Zero Clang checker | AST、直接调用、有限CFG、source owner、返回值和局部escape | GCC等价、未知function pointer、assembly或真实hardware完成 |
| Sparse | address space、bitwise domain和其支持的简单context | C23完整语义、可靠must-check、rank lockdep、authority或transaction postcondition |
| Host sanitizer | 可执行host路径中的memory、integer和部分thread错误 | target-only assembly、IRQ和hardware协议 |
| 有界模型 | 指定state machine在明确bound内的反例与终态组合 | 模型外路径、真实MMIO readback或无限状态证明 |
| Scaffold/QEMU | artifact、真实production transaction、QEMU hardware observation和terminal protocol | 真机、其他firmware或稳定ABI |

静态PASS不能替代runtime lockdep、fault injection、QEMU、KVM或真机Gate；运行PASS也不能覆盖`INCOMPLETE`静态闭包。

## Canonical Semantic Input

`compile_commands.json`只是开发工具可消费的派生视图，不是事实源。BuildBackend唯一拥有capture adapter和快照发布；Make只在实际compile
recipe中调用该adapter，analyzer和Make都不得自行发布快照。Adapter按TU写入transaction-private event，compiler成功后才原子接纳该event；
BuildBackend在Make结束后验证expected TU集合、唯一event、argv和dependency closure，再原子封存并绑定BuildResult。Compiler非零退出保持
BuildTransaction `FAIL`，不发布semantic manifest，也不把该TU缺event二次报告为capture错误；只有compiler成功后event仍缺失、重复、损坏、发布
失败或残留临时event才进入`ERROR`。Semantic-enabled Build默认使用transaction-private clean object root；
只有完整前序BuildResult与repository/tool/input identity完全相同，才可把其sealed snapshot作为整体复用，禁止混合复用逐TU旧event。Manifest不得
从BuildSpec、当前Make变量、`.d`文件或事后工作树重新推导。最低字段包括：

```text
repository/worktree identity
rule-set binary/config identity
resolved analyzer/compiler executable path, file hash and complete version output
target triple, driver mode, resource directory, sysroot and builtin-header closure
tool-bundle receipt and identity
architecture, compiler view, mode and personality
resolved feature macros
translation unit source and content identity
exact normalized compiler argv and identity
positive source-group owner
artifact role
generated header/input identity
```

Semantic input只登记本次BuildTransaction实际可用的variant/source-group视图。每条rule的required variants和适用范围只由版本化内建
rule descriptor拥有；manifest、TOML和Release配置不得维护第二份required集合。

禁止把以下内容放入manifest并形成第二套policy：

- 任意AST matcher、call-path或allowlist表达式。
- 人工维护的完整调用图。
- ambient include path、environment或LSP daemon状态。
- hardware observation和runtime verdict。
- 由TOML解释的任意rule plugin、Python class或effect DSL。

每个translation unit必须由正向source group拥有。Production kernel、architecture production、kernel integration、architecture
integration、userspace guest和host adapter不能先递归合并再靠`filter-out`维持边界。Canonical input建立前必须先让Make/Scaffold能输出
这些组的真实成员和逐TU flags。

Semantic input/result属于`validation-evidence`，只能进入BuildResult私有结果树和milestone evidence。KARCH-012确认前它们不得成为当前
`ProductionArtifactSet`成员；确认后不得成为唯一`System ArtifactSet`、EFI、runtime payload、source package或shipping manifest成员。Production artifact zero-impact继续由最终
ELF/EFI的source/object/symbol/section/string/relocation Gate独立证明。

## Transaction Owner与Release聚合

Repository Check不构建或消费BuildResult，只验证schema、rule登记、源码树边界及禁止的静态结构。每个variant的semantic analysis属于对应
Build validation，由同一BuildTransaction消费原子compile-event快照并发布variant result。Release在全部required Build步骤之后执行独立
semantic aggregation，按内建rule descriptor确定required result集合；不能让前置repository checker读取旧output、触发Make或猜测未来Build。
Repository checker、Build semantic rule和Release aggregate分别拥有不同condition ID；两个事务不得发布同一完整ID。

完整非partial Release中的Check、Build、semantic、Debug/Matrix result和当前`ProductionArtifactSet`都必须绑定Release起始的完整repository
identity。Release在开始、每个子结果接收点、结束和milestone receipt发布前都重新验证相同`commit + content identity + dirty=false`；
仅再次检查clean或比较空tracked diff不能证明全程保持同一HEAD。Partial `--only`保持dirty candidate边界且不生成receipt。
KARCH-012确认并完成原子迁移后，该聚合引用只使用唯一`System ArtifactSet`，不得重新建立第二个`ProductionArtifactSet` owner。

## Result与Completeness

每个rule、variant和translation-unit闭包输出结构化finding和completeness。Finding最低包含：

```text
stable rule ID and rule revision
severity and finite category
variant and source group
primary and related source locations
canonical declaration/symbol identity
stable fingerprint
tool and input identity
```

Completeness和verdict是两个独立字段。Completeness状态固定为：

| 状态 | 含义 |
|---|---|
| `COMPLETE` | 规则声明范围内全部required input和edge已闭合 |
| `INCOMPLETE` | Required AST已建立，但存在未知edge、external body、assembly edge或预算截断 |
| `ERROR` | 缺输入/variant、解析失败、不支持语言、工具、identity或结果协议失败 |
| `NOT_APPLICABLE` | 由内建规则确定该variant不适用 |

`ERROR`原因至少包括`missing-translation-unit`、`missing-generated-input`、`missing-required-variant`、`parse-failure`、
`unsupported-language-construct`和tool/identity/protocol failure。`INCOMPLETE`原因至少包括`unresolved-function-pointer`、
`external-body`、`assembly-edge`和`analysis-budget-exhausted`。

`verdict`固定为`PASS|FAIL`，仅表示已观察到的blocking finding；即使completeness为`INCOMPLETE`，已发现的finding也必须保留且verdict为
`FAIL`，没有已知finding时verdict为`PASS`也不代表Gate成功。Release先按completeness处理：任一required view为`ERROR`或`INCOMPLETE`均使
semantic aggregation进入非成功`ERROR`并保留原始字段；全部required view为`COMPLETE`后，任一`verdict=FAIL`才映射为`FAIL`，否则为
`PASS`。`NOT_APPLICABLE`只允许由内建rule对非required视图产生，不能转换为`SKIP`。

Finding的severity不是review处置状态。`ACCEPTED`、`DEFERRED`、`REJECTED`和`DUPLICATE`继续由独立review记录拥有，不能修改原始finding。

## 工具结构

### Zero Clang checker

第一阶段使用一个受控standalone driver和编译期内建rule table。第一条规则实现时保持单一binary即可；只有第二个真实规则证明需要时，
才抽取公共AST traversal、有限call-edge或result helper。

Rule descriptor只能包含small、typed、bounded事实：

```text
rule ID and revision
required variants/source groups
analysis kind
completeness policy
canonical entry declarations
canonical sink declarations
```

Entry和sink使用qualified declaration及精确signature，不使用源码token。Required variants只由该descriptor拥有。Rule不能自行启动Make、修改build flags、扫描ambient CDB或加载
动态plugin。Scaffold TOML只登记稳定checker ID，不表达rule内部policy。

当前Clang 20可用于C23 AST prototype，但本机缺少LibTooling开发header。实现前必须选择并固定一种受控依赖方式：安装并记录匹配版本的
LibTooling开发包、使用项目外可复取tool bundle，或先用固定Clang版本的AST JSON做一次性feasibility experiment。AST JSON不得在未冻结
schema/版本的情况下直接提升为长期Gate协议。

### Sparse

Sparse只在它能够按受控方式解析真实Zero translation unit时接入。候选职责：

- 用户地址与kernel pointer隔离。
- MMIO address space与普通RAM pointer隔离。
- 明确互斥的wire/device endian或typed bitmask domain。
- Sparse正负fixture已证明可靠的简单context。

接入条件：

- 支持Zero采用的C23语言表面，或存在经逐项证明语义等价且不隐藏C23 construct的受控frontend view。
- 记录Sparse binary、commit/version、完整flags和required variant。
- Positive/negative fixture覆盖`force`逃生口、整数地址往返、zero特殊值和第三方opaque boundary。
- 缺失或版本不兼容使required semantic transaction进入`ERROR`，不能像开发便利入口一样warning后跳过。

当前不为等待Sparse阻塞Clang规则和canonical input建设，也不复制Linux的annotation namespace。

### Clang context analysis

较新Clang context analysis适合shared/exclusive context、guarded data、conditional acquire和requires/excludes规则，但当前Clang 20不满足
参考实现要求。Zero第一阶段继续以runtime ranked lockdep为锁序canonical verifier，Clang checker只做少量精确context规则。升级到支持
所需能力的Clang后，再用真实fixture评估是否替代对应自有规则；不能同时保留两个静态owner长期解释同一context事实。

### Coccinelle与模型检查

Coccinelle只在出现明确API换代和可枚举局部pattern时引入，不负责ownership、跨CPU或hardware postcondition。VT-d、capability escrow、
user-output transaction等高风险状态机只建立专用有界model harness，不建设通用model backend或插件registry。

## Attribute最小集合

第一条Clang prototype不依赖新增attribute。只有工具输入和completeness闭合后，才按真实consumer评审最小内部namespace：

| 候选 | 精确职责 |
|---|---|
| `ZERO_ANALYSIS_USER` | 用户地址pointer domain |
| `ZERO_ANALYSIS_MMIO` | MMIO pointer domain |
| `ZERO_ANALYSIS_MUST_CHECK` | 不允许丢弃结果 |
| `ZERO_ANALYSIS_REQUIRES_CONTEXT(expr)` | callee要求已建立指定context |

约束：

- 普通GCC/Clang production构建不得改变layout、ABI、calling convention、symbol、section或control flow。
- Attribute参数使用C expression或有界整数，不使用自由字符串policy。
- Attribute只声明约束，不保存owner、generation、authority或current state。
- Attribute只能出现在API canonical owner declaration；analyzer必须拒绝同一canonical symbol的重复声明不一致。Rule descriptor只定位该声明，
  不重复登记其must-check/context policy；wrapper不能自行提升或改写底层contract。
- `ZERO_ANALYSIS_REQUIRES_CONTEXT`只绑定已确认lock contract及其revision，作为runtime lockdep的静态前置筛选；`USER/MMIO`只证明pointer
  domain，永不证明authority、generation、mapping或revoke。
- `force`/unsafe escape hatch只允许在少数lowering owner中出现，并由独立rule检查位置和调用者。
- `borrowed`、`acquires/releases`、`boot-only`、`fallible`和`nosleep`等词汇只有出现第二个真实consumer后才评审，不预建effect language。

## 分阶段纵切与解锁Gate

### SVF-0：Pre-Pivot Baseline

先闭合当前dirty tree、early paging/PAT契约、OVMF artifact、公共头技术包、KARCH/status同步和旧snapshot删除，在同一clean HEAD生成完整
milestone receipt。Semantic implementation不得混入该closure。

### SVF-1：Semantic Input Closure

输出canonical semantic manifest和正向source-group manifest。首纵切只要求manifest机制及首条rule descriptor声明的variant/source group；
integration、host和其他personality在首个真实consumer出现时增量纳入。缺TU、generated input或required variant产生`ERROR`，未知edge才产生
`INCOMPLETE`。

退出Gate：`semantic-input-closure`。它关闭前，任何AST结果只能是实验观察，不能替换现有checker。

### SVF-2：首个Clang规则

首选prototype为VT-d discovery canonical-write-API reachability：从DMAR/capability discovery entry的可见C闭包出发，禁止到达已登记的
MMIO/PCI config write API。它不需要新增attribute，先验证真实AST input、call edge和completeness；在typed MMIO lowering owner闭合前不得
称为完整`write-free`证明。Dead code、wrapper、macro、同名非调用、缺TU、已知callback、未知function pointer、raw volatile store、
`uintptr_t`往返、inline assembly和未知lowering owner必须有反例；无法排除旁路写时产生`INCOMPLETE`。

现有repository condition `check-vtd-capability-source`保持唯一owner和稳定ID。首条Build semantic rule使用独立稳定ID
`semantic-vtd-discovery-no-write-api`，Release再以独立aggregate condition同时消费二者；不能让repository Check和Build发布同名结果。
Typed MMIO owner和全部旁路反例闭合前不删除现有直接write token检查；之后只删除已由semantic rule达到claim parity的token子句，literal、
ABI、artifact和退役路径继续由原repository condition直接检查。

### SVF-3：Lifecycle Reference Closure

在`DEV-003`、reaper/account和新的revoke/lifetime路径前，先建立窄的operation-reference/last-reference规则，至少覆盖：lookup成功后全部
CFG路径release、`capability_consume()`后的`capability_detach_release()`、`1 -> 0`前建立deferred-work ownership、last put后禁止对象访问，
以及borrowed pointer写入global、heap、长期field、queue、callback context或deferred work。该Gate不追求通用ownership系统。

### SVF-4：Production Closure与Device Owner

建立production调用闭包不得到达integration/host/analyzer declaration的规则，并保留最终ELF/EFI artifact isolation作为独立证据。
在改变Device graph core/adapter依赖方向、公共边界或owner前，再加入唯一adapter owner和禁止provider反向依赖规则。

解锁：机械目录移动、正向source-group登记和行为不变的单入口迁移可以独立验证；只有改变core/adapter依赖和owner的步骤才要求
`device-owner-dependency` required variants完整。不得用模糊“大规模”冻结无关迁移。

### SVF-5：Uaccess与Fallible Result

先让`copy_from_user()`和`copy_to_user()`结果必须被消费，再评审用户地址domain。随后按真实失败语义将cleanup结果分成must-propagate、
cleanup-debt handoff、terminal-on-failure和explicit best-effort；禁止用统一`(void)`禁令制造机械绕过。

结果消费只产生`uaccess-result-consumed`或类似窄Gate，不自动解锁transaction/lifecycle/revoke。Cleanup必须另有
`cleanup-disposition-closed`证明结果被传播、重试、转交cleanup debt、进入terminal failure或被精确分类为best-effort；publish后失败另由
`transaction-postpublish-nonfallible`证明。只有对应postcondition rule关闭后才解锁相应API类别。

### SVF-6：MMIO与Context

在新的Device/MMIO primitive调用前建立typed MMIO boundary；普通pointer不能进入MMIO primitive，MMIO pointer不能作为RAM普通访问。
该规则只解锁typed primitive，不解锁MMIO/DMA authority；后者继续受graph identity/generation、claim/revoke、hardware containment和VT-d
Stage 1B约束。按已确认lock contract增加窄context规则，并以runtime lockdep保持lock rank事实源。

### SVF-7：VT-d有界模型

进入Stage 1B前，专用model至少覆盖：

- `FAULT_COMMITTED`先于unmask。
- `ROOT_COMMITTED`先于root install。
- Commit后失败只能进入fatal terminal closure，不能释放retained hardware resources。
- Commit前hardware-exposed fault MSI窗口包含`handler_registered`、`msi_program_attempted`、`source_mask_verified`、`handler_quiesced`和
  `vector_retired`；只有全部attempted source完成mask readback、handler不可dispatch且vector cancel/retire闭合，才能进入可释放的pre-root失败。
- 任一pre-commit hardware postcondition未知也进入sticky quarantine/fatal closure，不能因尚未`FAULT_COMMITTED`而普通回滚。
- Fault record persist-before-ack，overflow后不能恢复READY。
- Stable drain、final drain和APIC quiet的有界状态组合。
- 双epoch使用独立fault epoch identity，不复用topology generation。推进epoch前必须完成integration contract中的AHCI
  producer-quiescent cut：command engine stop/readback、controller reset完成、`PxCMD.ST/PxCI/PxSACT`归零、Bus Master disable/readback及
  AHCI status/BAR posted-write UC readback；fault source保持unmasked直到handler completion、dispatcher EOI、`FECTL.IP=0`、APIC quiet，之后
  才mask/readback并完成stable final drain。无法归属的late record使Gate失败。

模型不能替代真实QEMU双epochfault delivery、register readback、timeout或真机证据。

## Rule Promotion纪律

每条semantic rule从shadow到required依次经过：

```text
SHADOW
    -> RULE-CLASS MINIMUM COUNTEREXAMPLE FIXTURES
    -> CLAIM PARITY
    -> REQUIRED VARIANT COMPLETENESS
    -> GCC/Clang AND ARTIFACT ZERO-IMPACT
    -> PROMOTION UNDER STABLE RULE/AGGREGATE IDS
    -> DELETE ONLY REPLACED TOKEN SUBCLAIM
```

Repository condition ID不因semantic promotion转移owner，Build rule和Release aggregate继续使用各自稳定ID。不得长期保留两套owner解释同一
子语义。Hash、TOML schema、receipt、路径、retired symbol、artifact symbol/string/relocation和公开header layout继续使用更直接的检查，
不机械迁入AST。

Lifecycle/cleanup/borrowed规则的最低反例矩阵必须覆盖部分CFG遗漏release、alias/container/return escape、consume后遗漏或重复detach release、
last put后的log/callback/cleanup访问、`1 -> 0`后才建立handoff、跨unlock/sleep/revoke/generation replacement的borrow、结果被形式消费但错误
归类为success，以及handoff后调用者重复释放。缺任一适用类别时rule保持`SHADOW`且fixture Gate为`FAIL`，缺必需fixture输入时为`ERROR`；
不得修改该次AST completeness，也不能promotion。

## 非目标

- 不建立动态checker plugin、任意第三方规则加载或Python反射registry。
- 不建立TOML AST matcher、call graph allowlist、effect bytecode或自由字符串attribute policy。
- 不试图一次重写全部repository checker。
- 不让LSP、clangd index、IDE cache或人工xref产生Gate结论。
- 不用静态分析声称证明SMP线性化、hardware readback、TLB/IOTLB completion或revoke postcondition。
- 不给第三方uACPI等源码批量添加Zero annotation；只验证Zero拥有的typed boundary。
- 不为分析方便向production增加runtime registration、callback、branch、payload、symbol或section。

## 确认前输出

2026-08-26已从build/reproducibility、compiler/tooling、ownership/lifecycle和hardware transaction四个fresh context完成复审；接受的finding修正后，
四个定向复审均为`NO FINDINGS`。该结果只关闭提案review，不等于维护者确认或implementation Gate。实现前还需：

1. 确认首个Clang rule、canonical manifest最小schema、finding/completeness schema和tool dependency获取方式。
2. 确认Foundation、Device和VT-d各自被哪些required Gate解锁，避免将无关局部bug fix全部冻结。
3. 维护者显式确认后再将精确进入/退出条件提升到phase workflow和Scaffold实现；此前只作为候选路线。
