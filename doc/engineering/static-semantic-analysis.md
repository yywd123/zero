# Zero语义验证基础路线

状态：`PROPOSED; TARGETED CONTRACT REVIEW COMPLETE, WORKFLOW/TOOL EVIDENCE/MAINTAINER CONFIRMATION OPEN`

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

- Ubuntu Plucky `linux 6.14.0-37.37`源码包，基础version字段为`6.14.11`。本地树没有Git metadata，只作为Linux使用外部Sparse工具方式的
  支持性输入，不能作为commit级可复现证据。
- Linux源码commit `66498c75b4f8017f62d720d9b59675bdf3abce91`。目录名不能代替该commit identity；它用于观察较新的
  compiler context analysis边界。
- 外部研究样本Sparse `v0.6.5-rc1`，commit `37156835e3d725b6d750f000be33ba3814bb2310`；Zero不移植该工具、不沿用其
  工具名、命令面、annotation namespace或Gate identity。

研究得到的直接结论：

- Linux调用外部Sparse工具的成熟集成说明canonical input必须消费每个translation unit的真实flags，并区分增量检查与当前配置全量检查；`C=2`仍只覆盖所选
  architecture、configuration和build graph，不等于repository complete。
- `address_space`、`noderef`、`bitwise`和`force`适合表达用户地址、MMIO地址和受限整数域，但不能证明mapping、authority、
  hardware postcondition、generation或revoke完成。
- 较新Linux已把lock/context主检查从Sparse拆到Clang context analysis，并按translation unit渐进启用。该机制要求Clang 23；
  当前Zero环境是Clang 20.1.8，不能把它写成现有能力。
- 该外部研究工具当前只接受到C17 dialect。它拒绝Zero真实`-std=c23`，省略该flag后仍不能完整解析Zero使用的C23 `alignof`、标准attribute
  及部分声明。因此它只提供研究反例，不进入Zero toolchain、required Gate或命名表面，也不能通过静默宏替换伪造等价C视图。
- Clang 20能够按Zero真实C23参数解析目标源码并生成AST；当前系统没有LibTooling开发header或`clang-tidy`，已有匹配版本的
  `clang-check-20`/`clang-query-20`可用于只读feasibility，但不能替代自有standalone driver。正式driver需要受控工具依赖或独立
  tool bundle，不能依赖ambient开发机碰巧安装的组件。

## 证明边界

语义验证必须分层，不能让一种工具冒充全部证明：

| 层次 | 适用证明 | 不证明 |
|---|---|---|
| GCC/Clang compile | 语言、类型、普通attribute和两种compiler接受同一声明 | 调用闭包、hardware effect或并发线性化 |
| Zero Clang checker | AST、直接调用、有限CFG、source owner、返回值和局部escape | GCC等价、未知function pointer、assembly或真实hardware完成 |
| Host sanitizer | 可执行host路径中的memory、integer和部分thread错误 | target-only assembly、IRQ和hardware协议 |
| 有界模型 | 指定state machine在明确bound内的反例与终态组合 | 模型外路径、真实MMIO readback或无限状态证明 |
| Scaffold/QEMU | artifact、真实production transaction、QEMU hardware observation和terminal protocol | 真机、其他firmware或稳定ABI |

静态PASS不能替代runtime lockdep、fault injection、QEMU、KVM或真机Gate；运行PASS也不能覆盖`INCOMPLETE`静态闭包。

## Canonical Semantic Input

`compile_commands.json`是standalone工具的标准TU命令输入和开发视图，但单独存在时不是Gate事实源。Standalone required Build由BuildTransaction在任何
compiler、generator或analyzer effect前唯一建立只读、内容寻址的`RepositorySourceSnapshot`；任何ReleaseTransaction（包括partial `--only`）则在任何
Check/Build child前唯一建立同型snapshot并以readonly binding交付全部selected child，Release内BuildBackend不得发布第二份。Compiler、Make graph evaluation、generated-input owner和
analyzer只能从对应顶层事务的snapshot及其transaction-private generated root读取。重复观察live worktree的`commit + content identity`不能排除A->B->A，
不能替代snapshot。
在该机制实现前允许SHADOW observation，但不得promotion为required Gate或Release evidence。

Build graph owner从source snapshot中contract-identity-bound的正向`BuildGraph/SourceGroupSpec`预先生成并冻结`ExpectedSemanticView`。该view列出本次variant全部expected
compile actions，Make只消费该投影执行recipe，不再递归扫描source tree或用`filter-out`决定semantic view。Capture event必须逐项匹配前置expected entry；
最终manifest分别绑定expected-set和observed-set identity并要求精确相等。Generated TU由前置generation action声明expected output，生成后再绑定实际bytes，
不能在compile后扫描文件补集合。

对应顶层Build/Release transaction owner唯一拥有snapshot publication，BuildBackend唯一拥有capture adapter；Make只在实际compile recipe中调用adapter，
analyzer和Make都不得自行发布快照。Adapter按TU
写入transaction-private event，compiler成功且dependency stream封存后才原子接纳。BuildTransaction owner先按
`INTERRUPTED > TIMEOUT > ERROR > FAIL`锁存主终态：用户/host interruption为`INTERRUPTED`，budget timeout为`TIMEOUT`，compiler正常退出且以diagnostic
拒绝input为`FAIL`，launch failure、signal/crash或execution protocol/identity不可验证为`ERROR`。随后清理未accepted event且不把missing event二次报告为capture
错误；cleanup failure只作为secondary integrity condition保存，并且仅在没有更高
优先级主终态时提升为`ERROR`，不能掩盖`INTERRUPTED/TIMEOUT`。
只有compiler成功后event仍缺失、重复、损坏、dependency未封存、发布失败或残留temporary event才直接进入semantic capture `ERROR`。

Semantic-enabled Build使用transaction-private clean object root；只有完整前序BuildResult、source snapshot、ExpectedSemanticView、tool和input identity全部相同，
才能整体复用sealed result，禁止混合复用逐TU旧event。Manifest不得从当前Make变量、ambient/旧object root中的`.d`文件或事后worktree重新推导；adapter可以
消费并封存本次compiler invocation产生的transaction-private depfile或等价dependency stream。最低字段包括：

```text
repository observation and immutable source snapshot identity
expected and observed compile-action set identities
rule-set binary/config identity
resolved analyzer/compiler executable path, file hash and complete version output
target triple, driver mode, resource directory, sysroot and builtin-header closure
tool-bundle receipt and identity
architecture, compiler view, mode and personality
resolved feature macros
translation unit source and content identity
exact normalized compiler argv and identity
canonical working directory and controlled environment identity
response-file bytes/identity when present
module/source owner and positive compile-view source-group membership
artifact role
ordinary/generated header and complete per-TU dependency closure identity
```

每个compile action还必须引用KARCH-012已确认Action Request闭包的pre-effect identity，至少冻结allowlisted environment实际字段、stdin policy、execution
platform/namespace、declared outputs、前驱generation Action Result、clock/network/umask policy及禁止的plugin、wrapper、module/PCH隐式输入。仅保存environment
hash或事后depfile不足以建立同一action；当前`common.run_command()`继承ambient environment的实现不能用于required semantic action。

BuildBackend从accepted compile events先生成canonical CDB bytes及identity，再生成引用该identity的semantic manifest；两者在同一transaction-private
staging目录完成验证和fsync后，按完整snapshot content identity发布到no-replace CAS slot；同identity winner必须逐项重验后才可复用。BuildResult只在
snapshot durable后原子提交并引用exact snapshot schema/identity、manifest hash和CDB hash；orphan snapshot不是canonical Build result，consumer持共享锁或
稳定fd并重验hash，不能读取会被同identity Build覆盖的mutable result path。CDB使用`arguments`数组而不是shell`command`字符串，并为每项记录canonical
`directory`。手工调用可消费任意CDB并产生non-authoritative observation；Build Gate调用必须同时验证manifest、CDB、source snapshot、tool、rule descriptor
和required source-group identity，expected TU集合只来自manifest。Analyzer不得
从CDB条目数量猜测expected closure，也不得读取无manifest binding的ambient CDB冒充完整输入。

规则可以按TU执行frontend解析，但跨TU语义不得按文件孤立裁决。Standalone工具先索引全部required TU的canonical declaration、annotation、调用边、
address escape和可用CFG事实，再计算跨TU summary/fixed point，最后输出finding；任一required TU未进入该索引属于`ERROR`，未知callee或escape才属于
`INCOMPLETE`。

Semantic input只登记本次BuildTransaction实际可用的variant/source-group视图。每条rule的required variants和适用范围只由contract-identity-bound内建
rule descriptor拥有；manifest、TOML和Release配置不得维护第二份required集合。

禁止把以下内容放入manifest并形成第二套policy：

- 任意AST matcher、call-path或allowlist表达式。
- 人工维护的完整调用图。
- ambient include path、environment或LSP daemon状态。
- hardware observation和runtime verdict。
- 由TOML解释的任意rule plugin、Python class或effect DSL。

源码module owner与compile-view membership必须分离。同一source可以在production、host或不同artifact view中形成多个compile action，但每个action恰好
属于一个正向source-group ID并拥有独立action identity。Production kernel、architecture production、kernel integration、architecture integration、
userspace guest、third-party和host adapter不能先递归合并再靠`filter-out`维持边界。Canonical input建立前必须让BuildGraph/Scaffold正向输出这些组的真实
action成员和逐TU flags。

Semantic input/result属于`validation-evidence`，只能进入BuildResult私有结果树和milestone evidence。System ArtifactSet原子迁移前它们不得成为当前
`ProductionArtifactSet`成员；迁移后仍不得成为`System ArtifactSet`、EFI、runtime payload、source package或shipping manifest member。Production artifact
zero-impact继续由最终ELF/EFI的source/object/symbol/section/string/relocation Gate独立证明。

## Transaction Owner与Release聚合

Repository Check不构建或消费BuildResult，只验证schema、rule登记、源码树边界及禁止的静态结构。每个variant的semantic analysis属于对应
Build validation，由同一BuildTransaction消费原子compile-event快照并发布variant result。Release在全部required Build步骤之后执行独立
semantic aggregation，按内建rule descriptor确定required result集合；不能让前置repository checker读取旧output、触发Make或猜测未来Build。
Repository checker、Build semantic rule和Release aggregate分别拥有不同condition ID；两个事务不得发布同一完整ID。

完整非partial Release中的Check、Build、semantic、Debug/Matrix result和当前`ProductionArtifactSet`都必须绑定Release建立的同一immutable source snapshot
identity。Snapshot决定child读取的输入闭包，但确认新的Release契约前，开始、每个子结果接收点、当前`ProductionArtifactSet`发布前（原子cutover后为唯一
`System ArtifactSet`发布前）、结束及receipt提交前的repository observation仍按现有required Gate fail closed；它们不能替代snapshot或声称全程live worktree未
发生ABA。未来若要允许live tree变化而只取消receipt，必须由Release owner另行确认，本文不原地
重解释。Partial `--only`的snapshot绑定实际repository observation及其真实clean/dirty状态，成功聚合最多为`PARTIAL_PASS`且不生成receipt；它不放宽selected
child必须使用同一snapshot的要求。
KARCH-012实现完成原子迁移后，该聚合引用只使用唯一`System ArtifactSet`，不得重新建立第二个`ProductionArtifactSet` owner。

首包对现有Repository Check保持zero-impact：`[check.repository].checks`的29个condition ID、顺序、owner和claim均不改变；Semantic schema/rule登记不加入该profile，
也不塞入现有condition扩大判定。`./scaffold plan/check repository`不得解析Semantic tool path、manual environment、LLVM或Prepare edge。Semantic/manual fixture在独立
Gate promotion前不得作为Semantic test/tool invocation进入`check-scaffold`或其他现有condition，只能由显式人工测试命令运行。Repository-wide的既有path inventory和
license分类按staged/tracked view工作，retired spelling按其现有claim观察适用worktree file；这不增加Semantic执行、tool dependency或新verdict语义。新tracked path与license inventory在同一staged index原子同步，
但不修改现有CheckResult schema、terminal或condition verdict解释。未来加入Repository Semantic condition属于独立Gate promotion。

## Experimental身份与schema冻结

Semantic全部Zero-owned内部身份在stable promotion前固定使用无编号`experimental`名称：

```text
zero.semantic.expected-view.experimental
zero.semantic.compile-action.experimental
zero.semantic.manifest.experimental
zero.semantic.helper-ir.experimental
zero.semantic.rule-result.experimental
zero.semantic.shadow-observation.experimental
```

上下文明确时文档可将`experimental`简写为`v0`，但schema literal、artifact和result中使用完整名称；讨论`base_revision`、`unstable_epoch`或完整revision
identity时不附加`v0`。未稳定期不创建`.v1/.v2`、rule/helper/schema顺序revision或双parser。Contract变化时同步迁移全部producer/consumer，删除旧output/cache，
并以source closure及contract content identity区分实验快照。

Canonical JSON record统一拒绝unknown/duplicate field、按key bytewise排序、禁止float。下列附录固定`ExpectedSemanticView`、compile action、manifest、helper IR、
`RuleViewResult`和SHADOW observation的exact closed字段、排序、nullable、容量和identity等式；实现不得自行增加字段、默认值或第二种wire格式。

### Canonical schema appendix

<!-- ZERO_SEMANTIC_EXPERIMENTAL_CONTRACT_BEGIN -->

本附录中的`identity`均为64个小写hex字符表示的SHA-256。`content_identity`证明exact bytes；`set_identity`证明按本附录排序后的identity数组。所有record使用UTF-8
canonical JSON：object key按UTF-8 bytewise升序；string必须是有效Unicode scalar value并使用最短JSON escape；integer只允许十进制无前导零的有符号64-bit值；只允许
object、array、string、integer、`true`、`false`和`null`，禁止float。Writer不得输出unknown field；reader拒绝unknown/duplicate/missing field、错误类型、非canonical
encoding和越界值。下表标记`nullable`的字段必须显式写`null`，其他字段不得为`null`。空集合写`[]`，不得省略。

Record identity统一为：

```text
record_identity = SHA-256(
    "Zero semantic experimental\0" ||
    UTF8(schema) || "\0" ||
    ASCII(contract_content_identity) || "\0" ||
    canonical_json(record with identity field omitted)
)

set_identity(tag, ordered_identities) = SHA-256(
    "Zero semantic set experimental\0" || UTF8(tag) || "\0" ||
    canonical_json(ordered_identities)
)
```

六类record共享一个package contract content identity：

```text
contract_content_identity = SHA-256(
    "Zero semantic contract experimental\0" ||
    exact UTF-8/LF bytes strictly between the BEGIN/END markers of this appendix
)
```

Marker本身不进入hash；CRLF、Unicode normalization、空白、表格、枚举或约束变化都会改变identity。实现必须从同一source snapshot生成一个只含该exact hash的constant并在
compile time绑定，运行时不得解析Markdown或接受operator覆盖。全部producer/consumer必须预先配置同一exact值；不匹配为`ERROR`。它不是顺序revision。
每个顶层record固定包含`schema`、`contract_content_identity`和`identity`，且`schema`必须等于本节列出的literal。

Set identity的tag literal和元素来源固定为：

| 字段 | exact tag | ordered元素 |
|---|---|---|
| `compile_action_set_identity`及expected/observed同型字段 | `zero.semantic.compile-action-set.experimental` | compile action `identity` |
| `required_source_group_set_identity` | `zero.semantic.source-group-set.experimental` | source group identity |
| `expected_source_group_set_identity` | `zero.semantic.source-group-set.experimental` | Expected view中的source group identity；必须等于同view的`required_source_group_set_identity` |
| `cdb_entry_set_identity` | `zero.semantic.cdb-entry-set.experimental` | 每项canonical CDB entry content identity |
| `dependency_closure_set_identity` | `zero.semantic.dependency-closure-set.experimental` | 每个compile event的dependency closure identity |
| `chunk_set_identity` | `zero.semantic.helper-chunk-set.experimental` | 按ordinal排列的chunk identity |
| `helper_chunk_set_identity` | `zero.semantic.helper-chunk-set.experimental` | 对应helper root的ordered chunk identity；必须等于该root的`chunk_set_identity` |
| `required_tu_set_identity`及observed同型字段 | `zero.semantic.translation-unit-set.experimental` | `SHA-256("Zero semantic TU experimental\0" || UTF8(path) || "\0" || source_content_identity)` |
| `finding_set_identity` | `zero.semantic.finding-set.experimental` | finding fingerprint |

除明确写“按ordinal/语义顺序”的集合外，元素先按identity ASCII排序；duplicate拒绝。相同字段名在全部record使用同一tag和元素定义，不得按producer另选tag。

通用值类型固定为：

| 类型 | closed字段与约束 |
|---|---|
| `SourceLocation` | `path`、`source_content_identity`、`byte_offset`、`line`、`column`、`macro_expansion`；path为snapshot-relative POSIX path，1..4096 bytes且禁止`.`/`..`/empty segment；offset从0开始，line/column从1开始；`macro_expansion`为nullable同型location且最多8层 |
| `NamedIdentity` | `name`、`identity`；name为1..128 bytes ASCII `[a-z0-9][a-z0-9._-]*` |
| `BudgetObservation` | `name`、`limit`、`used`、`exhausted`；name同`NamedIdentity.name`，`0 <= used <= limit <= 2^63-1`，数组按name排序且不得重复 |
| `Diagnostic` | `category`、`message_identity`、`primary_location`；category只允许`INPUT|TOOL|PROTOCOL|BUDGET|FINDING_SUMMARY|CLEANUP`，message正文不进入canonical result，location nullable |

Canonical argv是1..4096个string的数组，单项最多16384 bytes、合计最多1048576 bytes，保持exec顺序；不得存shell command string。Canonical environment是最多256个
`{name,value}`，按name bytewise排序，name匹配`[A-Z][A-Z0-9_]{0,127}`，value最多16384 bytes且不得重复。Source location数组按
`(path, byte_offset, line, column, source_content_identity)`排序。Identity集合按64-byte ASCII identity排序且不得重复。所有path都在所属snapshot或tool root中规范化，
不得记录operator absolute path。任一排序key完全相等时以元素canonical JSON bytes作为最终tie-break；仍相同的元素属于duplicate并拒绝。

除各schema明确标为nullable的字段外，所有`*_identity`字段必须是64个小写hex字符且非null。`*_path`及`working_directory`使用上述normalized path；其他名称/role/mode/
triple字段为1..128 bytes ASCII `[A-Za-z0-9][A-Za-z0-9._+:/-]*`，并由其referenced owner contract进一步限制值域。Boolean必须显式写true/false。`budgets`与
`budget_observations`都使用`BudgetObservation`数组，最多256项。所有未给出单独容量的嵌套数组最多65536项。

Canonical CDB bytes固定为按compile action identity排序的JSON array，每项closed字段为
`directory,file,arguments,output,compile_action_identity,entry_identity`；`output`可null，其余非null。`entry_identity`为
`SHA-256("Zero semantic CDB entry experimental\0" || canonical_json(entry without entry_identity))`。CDB不得包含`command`、environment或unknown field。Dependency closure identity固定为
`SHA-256("Zero semantic dependency closure experimental\0" || canonical_json(sorted dependency_entries))`；entry按`(path,content_identity,role)`排序。

#### `zero.semantic.compile-action.experimental`

Compile action顶层字段闭集为：

```text
schema, contract_content_identity, identity,
repository_source_snapshot_identity, build_graph_contract_identity,
authority, owner_transaction_identity,
variant_identity, source_group_identity, module_owner_identity, artifact_role,
translation_unit_path, translation_unit_content_identity, generated_input,
generation_action_result_identity, action_request_identity,
compiler_executable_identity, compiler_version_output_identity, driver_mode,
target_triple, resource_directory_identity, sysroot_identity,
builtin_header_closure_identity, argv, environment, working_directory,
stdin_policy, response_files, declared_outputs, dependency_stream_policy
```

`generated_input`为boolean；仅为`true`时`generation_action_result_identity`非null。`stdin_policy`固定为`CLOSED|EMPTY_BYTES|SEALED_FD`；canonical compile只允许前两者，
使用`SEALED_FD`时必须由`action_request_identity`绑定fd bytes。`response_files`元素为`{argv_index,path,content_identity}`，按`argv_index`排序且不得重叠；
`declared_outputs`元素为`{role,path}`，按`(role,path)`排序；`dependency_stream_policy`固定为`SEALED_DEPFILE|SEALED_COMPILER_STREAM`。最多64个response file、64个output。
`sysroot_identity`仅在compiler action明确没有sysroot时可null；其他identity非null。`working_directory`和所有path必须位于transaction snapshot/private root的symbolic
namespace，不记录host absolute path。
`authority`只允许`BUILD_TRANSACTION|SHADOW_OBSERVATION`；前者的owner是BuildTransaction或Release child Build identity，后者的owner是manual SHADOW invocation identity。

#### `zero.semantic.expected-view.experimental`

字段闭集为：

```text
schema, contract_content_identity, identity,
repository_source_snapshot_identity, build_graph_contract_identity,
authority, owner_transaction_identity,
variant_identity, architecture, compiler_view, mode, personality,
source_groups, generation_actions, compile_actions,
required_rule_descriptors, compile_action_set_identity,
required_source_group_set_identity, budgets
```

`source_groups`元素为`{source_group_identity,module_owner_identity,artifact_role}`，按`source_group_identity`排序，最多256项。`generation_actions`元素为
`{action_request_identity,expected_output_path,expected_output_role}`，按`action_request_identity`排序，最多65536项。`compile_actions`内嵌完整compile action record，按其
`identity`排序，最多65536项；每项snapshot/build graph/variant必须与view一致。`required_rule_descriptors`为`{rule_id,rule_contract_identity}`，按
`(rule_id,rule_contract_identity)`排序，最多1024项。两个set identity分别从ordered compile action identity和source group identity计算，不能由consumer重排。
View及其全部compile action的authority/owner必须一致。Required只能消费`BUILD_TRANSACTION`；手工CDB feasibility必须先由SHADOW owner建立
`SHADOW_OBSERVATION` view，不能省略expected closure或借用旧Build view。

#### `zero.semantic.manifest.experimental`

字段闭集为：

```text
schema, contract_content_identity, identity,
repository_source_snapshot_identity, expected_view_identity,
authority, owner_transaction_identity,
variant_identity, expected_compile_action_set_identity,
observed_compile_action_set_identity, expected_source_group_set_identity,
cdb_content_identity, cdb_entry_set_identity,
semantic_tool_request_identity, verified_helper_result_identity,
compile_events, dependency_closure_set_identity,
budgets
```

`compile_events`元素为`{compile_action_identity,compiler_result_identity,dependency_closure_identity,dependency_entries,event_identity}`，按
`compile_action_identity`排序且与expected action一一对应；`dependency_entries`为`{path,content_identity,role}`，按`(path,content_identity,role)`排序，每TU最多262144项。
Observed/expected action set必须相等，CDB恰有一项匹配每个compile action；否则manifest不得发布。Manifest的authority/owner必须与view一致。
Manifest/CDB先在transaction-private staging封存并计算identity；随后才建立publication Action Request，单向绑定exact manifest/CDB bytes、fsync、no-replace CAS slot及winner
复核计划，并使用KARCH-012已确认Action Request closed contract绑定resolved publication argv/owner、cwd、closed environment、declared CAS output、budget、fd及network/clock policy。
Publication request/result都不写回manifest。发布完成后由BuildResult单向引用manifest、CDB及publication request/result；orphan manifest不是canonical Build result，manifest不得
反向绑定最终BuildResult。

#### `zero.semantic.helper-ir.experimental`

Helper只输出一个有界record stream，首record必须为root。Root字段闭集为：

```text
schema, contract_content_identity, identity, record_kind,
helper_action_request_identity, compile_action_identity,
translation_unit_content_identity,
chunk_identities, chunk_set_identity, unsupported_constructs,
budget_observations
```

`record_kind`在root中固定为`ROOT`。每个chunk是同schema的独立record，字段固定为
`schema,contract_content_identity,identity,record_kind,helper_action_request_identity,compile_action_identity,chunk_ordinal,declarations,types,annotations,selectors,roots,
link_resolutions,blobs,constants,values,blocks,operations`，其中`record_kind=CHUNK`。
`chunk_identities`按`chunk_ordinal`对应顺序保存并用于`chunk_set_identity`；ordinal从0连续，最多65536个chunk。`blocks`元素为
`{block_id,predecessors,successors,terminator_operation_id}`，按block_id升序；predecessor/successor按数值升序且不重复。`operations`按
`(block_id,operation_ordinal,operation_id)`排序，每TU最多4194304项，每chunk最多65536项。
Block/operation ID在整个TU内唯一；只有无successor的synthetic exit block允许`terminator_operation_id=null`，其他block必须引用本block最后一个control operation。

Index表的closed元素为：

| 表 | 元素closed字段与约束 |
|---|---|
| `declarations` | `identity,content_identity,kind,name,location,semantic_context_identity,linkage,type_identity,type_loc_typedef_chain,parent_declaration_identity,ordinal,definition_owner_identity,redeclaration_locations`；kind为`FUNCTION|OBJECT|FIELD|PARAMETER|TYPEDEF|TAG`，linkage为`EXTERNAL|INTERNAL|NONE`，typedef chain按source外层到内层保持语义顺序，parent/ordinal/definition owner按kind nullable，redeclaration location排序 |
| `types` | `identity,content_identity,kind,qualifiers,integer_bit_width,integer_signedness,enum_declaration_identity,enum_underlying_type_identity,float_semantics,pointee_type_identity,element_type_identity,array_count,record_declaration_identity,typedef_declaration_identity,return_type_identity,parameter_type_identities,variadic,size_bytes,align_bytes`；kind为`VOID|BOOL|INTEGER|ENUM|FLOAT|POINTER|ARRAY|FUNCTION|RECORD|UNION|TYPEDEF|ATOMIC`，不适用字段为null；qualifier只允许`CONST|RESTRICT|VOLATILE|ATOMIC`并排序 |
| `annotations` | `identity,content_identity,target_identity,constructor_id,constructor_contract_identity,slot_key,cardinality,payload`；cardinality为`SINGLE|MULTI`，payload按key排序，元素为`{key,kind,string_value,integer_value,identity_value}`且kind为`STRING|INTEGER|IDENTITY`并恰有对应value非null |
| `selectors` | `identity,content_identity,kind,owner_identity,symbolic_identity`；kind为`LOADER_NAMESPACE|LOAD_INSTANCE|GENERATION|THREAD|ACQUISITION_SCOPE`，owner/symbolic identity非null，按identity排序 |
| `roots` | `identity,content_identity,kind,declaration_identity,parent_root_identity,byte_offset,storage_identity,link_unit_identity,loader_namespace_selector,load_instance_selector,generation_selector,thread_selector`；kind为`GLOBAL|FILE_STATIC|FUNCTION_STATIC|TLS|PARAMETER|LOCAL|ALLOCATION|SUBOBJECT`，subobject必须有parent/offset，static lifetime必须携带本文要求的symbolic image selector，非适用字段为null |
| `link_resolutions` | `identity,content_identity,symbol_identity,effective_owner_root_identity,target_root_identity,target_byte_offset,type_compatible,externally_replaceable`；按symbol identity排序，effective owner未知时仅允许externally replaceable且owner/target为null |
| `blobs` | `identity,size,bytes_hex`；identity为raw bytes SHA-256，size为byte数，hex恰为2*size个小写hex字符；按identity排序 |
| `constants` | `identity,content_identity,kind,type_identity,bit_width,signedness,canonical_bytes_identity,elements`；kind为`INTEGER|FLOAT|STRING|NULL_POINTER|AGGREGATE`，integer使用任意宽度two's-complement big-endian bytes，float使用target object representation bytes，string绑定含terminator的exact bytes，null pointer绑定target representation，aggregate按语义element顺序引用constant identity |
| `values` | `identity,content_identity,type_identity,defining_operation_id,root_identity,subobject_byte_offset`；root/offset只在已证明pointer/root relation时非null，按identity排序 |

Declaration的name只在anonymous TAG或unnamed PARAMETER时可null；FIELD/PARAMETER必须有parent/ordinal，definition owner只在存在definition时非null。Type中INTEGER恰有
bit width和`SIGNED|UNSIGNED`，ENUM恰有对应TAG declaration anchor及underlying type，FLOAT恰有`IEEE_BINARY16|IEEE_BINARY32|IEEE_BINARY64|X87_EXTENDED|TARGET_OTHER` semantics，POINTER/ATOMIC恰有
pointee，ARRAY恰有element/count，FUNCTION恰有return/parameter list/variadic，RECORD/UNION恰有record declaration，TYPEDEF恰有typedef declaration；其他结构字段均null。
`size_bytes/align_bytes`只在Clang本TU完整布局可得时同时非null，否则同时null并由使用该布局的rule产生`INCOMPLETE`。Root中TLS必须有loader/load/generation及
`THREAD` symbolic selector；非TLS的`thread_selector`必须null。GLOBAL/FILE_STATIC/FUNCTION_STATIC必须有link unit及loader/load selector；PARAMETER/LOCAL不得携带image selector。
Value的`defining_operation_id`只对PARAMETER/CONSTANT初始值可null。

`constructor_id`、`slot_key`、payload key和blocking rule class均使用1..128 bytes ASCII name grammar。Bit width、array count、size、align和byte offset为0..`2^63-1`；任何Clang值
超出该schema bound为`unsupported-language-construct` `ERROR`，算术必须checked。Selector字段必须引用`selectors`表中匹配kind的identity。Constant
`canonical_bytes_identity`引用`blobs`表，单blob最多1048576 bytes、每TU总计最多268435456 bytes。

Semantic anchor `identity`不得hash含反向边的完整record。`anchor_fields`逐表闭集为：

| table/kind | exact ordered anchor fields |
|---|---|
| declaration `FUNCTION|OBJECT|TAG|TYPEDEF` | `kind,semantic_context_identity,linkage,name,owner_location(path,source_content_identity,byte_offset),owning_tu_identity`；仅EXTERNAL令owning TU为null，anonymous TAG令name为null |
| declaration `FIELD` | `kind,parent_declaration_identity,ordinal,name` |
| declaration `PARAMETER` | `kind,parent_declaration_identity,ordinal,name` |
| type `VOID` | `kind,qualifiers` |
| type `BOOL|INTEGER` | `kind,qualifiers,integer_bit_width,integer_signedness` |
| type `ENUM` | `kind,qualifiers,enum_declaration_identity,enum_underlying_type_identity`；anonymous enum仍引用其name=null的唯一TAG declaration anchor |
| type `FLOAT` | `kind,qualifiers,float_semantics,size_bytes,align_bytes` |
| type `POINTER|ATOMIC` | `kind,qualifiers,pointee_type_identity` |
| type `ARRAY` | `kind,qualifiers,element_type_identity,array_count` |
| type `FUNCTION` | `kind,return_type_identity,parameter_type_identities in semantic order,variadic` |
| type `RECORD|UNION` | `kind,qualifiers,record_declaration_identity` |
| type `TYPEDEF` | `kind,qualifiers,typedef_declaration_identity` |
| annotation | `target_identity,constructor_id,constructor_contract_identity,slot_key,cardinality,payload canonical bytes` |
| selector | `kind,owner_identity,symbolic_identity` |
| root | `kind,declaration_identity,parent_root_identity,byte_offset,storage_identity,link_unit_identity,loader_namespace_selector,load_instance_selector,generation_selector,thread_selector` |
| link resolution | `symbol_identity,effective_owner_root_identity,target_root_identity,target_byte_offset,type_compatible,externally_replaceable` |
| constant | `kind,type_identity,bit_width,signedness,canonical_bytes_identity,elements in semantic order` |
| value | `type_identity,defining_operation_id,root_identity,subobject_byte_offset` |

Null使用各index表的同一nullable规则并显式进入anchor JSON。Declaration semantic-context parent、FIELD/PARAMETER parent及root parent必须各自形成有界无环DAG；parent必须在同stream有
唯一anchor，self-edge、cycle或超过65536层为协议`ERROR`。各anchor统一使用
`SHA-256("Zero semantic anchor experimental\0" || UTF8(table_name) || "\0" || canonical_json(anchor_fields))`。

每个非blob index record另有
`content_identity = SHA-256("Zero semantic helper index content experimental\0" || UTF8(table_name) || "\0" || canonical_json(element without content_identity))`；其中所有跨表边只
引用semantic anchor `identity`，因此declaration/type、typedef和root图不形成content-hash循环。Blob `identity=SHA-256(raw bytes)`是明确例外且没有`content_identity`。

每个index identity在整个TU stream唯一；跨chunk引用必须指向已列于任一chunk的元素。各表每TU最多1048576项、每chunk每表最多65536项，按元素`identity`排序；
`link_resolutions`按上表特殊key排序。缺表、dangling identity、duplicate或同identity不同内容为协议`ERROR`。这些表是Python取得declaration/type/annotation/root/link-resolution
内容的唯一helper owner，不能只交付opaque index hash。

每个operation统一使用closed字段
`operation_id,kind,block_id,operation_ordinal,location,result_value_identity,result_type_identity,operand_identities,target_identity,member_ordinal,constant_identity,
successor_block_ids,reason,flags`。
`operation_id`、`block_id`、`operation_ordinal`和`member_ordinal`是非负64-bit integer；value/type/target/constant identity为64个小写hex字符；operand identity数组保持C语义
operand顺序而不重排，successor block按数值升序且不得重复。除`operation_id,kind,block_id,operation_ordinal,location,operand_identities,successor_block_ids,flags`外均nullable。
`flags`按ASCII排序且只允许
`ATOMIC|IMPLICIT|INDIRECT|UNRESOLVED|VOLATILE`，未知flag为协议`ERROR`：

| `kind`闭集 | 必须非null字段 |
|---|---|
| `DECLARE|PARAMETER|CONSTANT|PHI` | `result_value_identity,result_type_identity`；`CONSTANT`还要求`constant_identity`，`PHI`要求operand_identities非空 |
| `LOAD|ADDRESS_OF|CAST|POINTER_DERIVE|ARRAY_OFFSET|MEMBER_OFFSET` | `result_value_identity,result_type_identity,operand_identities`；member操作还要求`target_identity,member_ordinal` |
| `STORE|ASSIGN|RETURN|OUT_WRITE|MEMBER_WRITE|ESCAPE` | `operand_identities`；member操作还要求`target_identity,member_ordinal` |
| `CALL` | 已解析调用要求`target_identity`；未知直接或间接target令其为null并分别带`UNRESOLVED`或`INDIRECT,UNRESOLVED` flag；`operand_identities`保持callee/argument lowering顺序 |
| `COMPARE|UNARY|BINARY|SELECT` | `result_value_identity,result_type_identity,operand_identities,target_identity`；target identity引用fixed Clang operator semantic identity，不用源码token代替 |
| `BRANCH|SWITCH|JOIN|LOOP_BACKEDGE|SUCCESS_EDGE` | `operand_identities,successor_block_ids`；控制边只引用已登记block，`SUCCESS_EDGE`的target identity引用callee/effect declaration |
| `GLOBAL_ROOT|FUNCTION_STATIC_ROOT|TLS_ROOT|INITIALIZER_EDGE` | `target_identity,result_type_identity`，可选`result_value_identity` |
| `EFFECT_COMMIT|TRANSFER_BINDING` | `target_identity,operand_identities,successor_block_ids`，success/failure/commit edge都必须显式列出 |
| `ANNOTATION|IMPLICIT_CFG` | `target_identity` |
| `UNSUPPORTED|BUDGET_TRUNCATION` | `target_identity,reason` |

不适用字段必须为`null`或`[]`，不得省略。`reason`只允许`inline-assembly|unknown-extension|unsupported-expression|unsupported-type|unsupported-initializer|
unsupported-linkage|cfg-unavailable|analysis-budget-exhausted`。`UNSUPPORTED`只能使用前七项，`BUDGET_TRUNCATION`只能使用最后一项。每个kind除表中明确可非null字段外，
其他nullable字段必须为null；`CALL`、load/cast/derive及expression kind可携带result，store/return/control kind禁止伪造result。
`unsupported_constructs`元素为`{category,location,blocking_rule_classes}`，category使用同一reason闭集前七项，blocking rule class按ASCII排序；元素最终按canonical JSON bytes排序，
最多65536项。

Frame wire固定为exact bytes：8-byte ASCII `ZSEMEXP!`、little-endian unsigned 64-bit record count，然后依次写root及按ordinal排序的全部chunk；每个record编码为
little-endian unsigned 64-bit JSON byte length、canonical JSON bytes、32-byte raw SHA-256(JSON bytes)，最后必须EOF。Record count必须等于`1 + chunk_identities.length`，root中
每个chunk identity必须逐项匹配后续record。单JSON最多536870912 bytes，stream最多2147483648 bytes；额外byte、短读、多余/缺失record、hash或identity不符均为`ERROR`。

#### `zero.semantic.rule-result.experimental`

字段闭集为：

```text
schema, contract_content_identity, identity,
authority, owner_transaction_identity,
rule_id, rule_contract_identity, variant_identity,
required_source_group_set_identity, required_tu_set_identity,
observed_tu_set_identity, repository_source_snapshot_identity,
expected_view_identity, manifest_identity, cdb_content_identity,
semantic_tool_request_identity, verified_helper_result_identity,
analyzer_action_request_identity, analyzer_execution_identity,
analyzer_action_result_identity, helper_runs,
completeness, completeness_reasons, verdict, findings,
finding_set_identity, budget_observations, candidate_result_identity
```

Authority/owner必须与manifest一致；Required只接受`BUILD_TRANSACTION`，SHADOW只接受`SHADOW_OBSERVATION`。`helper_runs`元素固定为
`{compile_action_identity,helper_action_request_identity,helper_execution_identity,helper_action_result_identity,helper_ir_root_identity,helper_chunk_set_identity}`，按
compile action identity排序且与observed TU一一对应。每项request/compile action/chunk set必须逐项等于对应helper root字段，execution/result由parent在root stream封存后建立并
单向引用该request及exact root/chunk bytes。`analyzer_execution_identity`就是正文`SemanticToolExecutionIdentity`；analyzer request在manifest durable后建立并单向绑定manifest、
全部helper Action Result/IR root和父owner transaction，execution/result再单向绑定该request及analyzer private candidate frame，禁止跨transaction复用stale result。

`completeness`只允许`COMPLETE|INCOMPLETE|ERROR|NOT_APPLICABLE`，`verdict`只允许`PASS|FAIL`。`completeness_reasons`按ASCII排序且不重复，闭集为：

```text
analysis-budget-exhausted
assembly-edge
external-body
unresolved-function-pointer
missing-translation-unit
missing-generated-input
missing-required-variant
parse-failure
unsupported-language-construct
tool-launch-failure
tool-crash
tool-timeout
identity-mismatch
protocol-failure
fixed-point-failure
result-cardinality-error
```

`COMPLETE|NOT_APPLICABLE`要求空reason；`INCOMPLETE`只允许前四项且至少一项；`ERROR`要求至少一个其余error reason，并可同时保留已观察到的前四项。若同时观察ERROR与
INCOMPLETE reason，result completeness为`ERROR`但保留全部reason。`verdict`只由blocking finding决定。
Finding字段固定为`rule_id,rule_contract_identity,severity,category,variant_identity,source_group_identity,primary_location,related_locations,declaration_identity,
tool_request_identity,input_identity,fingerprint`；severity为`BLOCKER|HIGH|MEDIUM|LOW`，related location最多16项并按SourceLocation排序。Fingerprint为
`SHA-256("Zero semantic finding experimental\0" || canonical_json(finding without fingerprint))`。Finding按fingerprint排序，最多65536项；`finding_set_identity`从该顺序
计算。Finding `category`必须是referenced rule descriptor内按ASCII排序的closed category literal之一；rule descriptor至少同时绑定category、severity、blocking属性和
适用source group，producer不能临时创造category。

Analyzer只输出private candidate frame，不输出canonical `RuleViewResult`。Candidate closed字段为
`rule_id,rule_contract_identity,variant_identity,required_source_group_set_identity,required_tu_set_identity,observed_tu_set_identity,repository_source_snapshot_identity,
expected_view_identity,manifest_identity,cdb_content_identity,semantic_tool_request_identity,verified_helper_result_identity,helper_runs,completeness,completeness_reasons,verdict,
findings,finding_set_identity,budget_observations`；其中helper run只含已经作为analyzer input的六个字段。`candidate_result_identity`为
`SHA-256("Zero semantic candidate experimental\0" || canonical_json(candidate fields))`。Analyzer Action Result先绑定exact candidate frame；BuildBackend随后验证candidate、
Action Result及execution identity，再构造包含post-effect identity的canonical `RuleViewResult`。因此final `identity`可以包含candidate/result/execution identity而不反向进入
analyzer output。

BuildBackend必须按以下closed equality matrix验证后才能发布final result：

| Final字段 | 必须相等的canonical来源 |
|---|---|
| Candidate共有的全部字段 | exact candidate frame逐字段byte-equal；BuildBackend不得重算、替换或重排finding/reason/budget |
| authority、owner、snapshot、variant、view、CDB、tool request、verified helper | exact manifest及其referenced Expected view中的同名字段 |
| manifest identity | analyzer Action Request绑定的exact durable manifest identity |
| rule ID/contract | 必须在Expected view的`required_rule_descriptors`中唯一存在 |
| required source-group set | 必须同时等于manifest `expected_source_group_set_identity`及Expected view `required_source_group_set_identity` |
| required TU set | Expected view中适用于该rule descriptor的compile action `(path,content)`集合 |
| observed TU set | `helper_runs`一一对应的compile action `(path,content)`集合 |
| helper run六字段 | exact helper root、parent Action Request/Result及sealed root/chunk stream逐项相等 |
| analyzer request/execution/result | Action Result绑定exact candidate bytes；execution identity按正文单向等式包含request/result/helper runs/manifest/owner |
| finding set、candidate identity | 分别按附录公式从exact candidate fields重算 |

任一不等、missing/duplicate helper run、TU set差异或candidate被修改均为`ERROR`，不得发布另一个“修正后”PASS/FAIL result。

#### `zero.semantic.shadow-observation.experimental`

字段闭集为：

```text
schema, contract_content_identity, identity,
authoritative, invocation_identity, repository_observation_identity,
manual_tool_observation_identity, semantic_tool_request_identity,
expected_view_identity, manifest_identity, rule_result_identities,
aggregate_terminal, diagnostics, started_monotonic_ns,
finished_monotonic_ns, termination_kind, host_exit_status,
termination_signal, cleanup_complete
```

`authoritative`必须为`false`。Expected view、manifest及全部rule result必须存在、使用`SHADOW_OBSERVATION` authority并由同一`invocation_identity`拥有；纯feasibility也不得省略
input closure，而是从operator显式CDB建立非权威view/manifest。`rule_result_identities`按identity排序，1..1024项。`aggregate_terminal`只允许
`PASS|FAIL|INCOMPLETE|ERROR`并按`ERROR > INCOMPLETE > FAIL > PASS`聚合。Diagnostic category闭集为
`INPUT|TOOL|PROTOCOL|BUDGET|FINDING_SUMMARY|CLEANUP`，按`(category,message_identity,primary_location canonical bytes)`排序，最多1024项。
`termination_kind`为`EXITED|SIGNALED|TIMEOUT|INTERRUPTED`；仅`EXITED`允许非null 0..255 `host_exit_status`，仅`SIGNALED`允许非null uppercase ASCII
`termination_signal`，其他组合拒绝。Monotonic时间只证明同一host invocation内`0 <= started <= finished`，不进入cache/reuse判定；非零exit、signal、timeout、interruption、
frame错误或`cleanup_complete=false`时terminal必须为`ERROR`。该observation不得写BuildResult、Release aggregate、Repository Check result或artifact set。

全局容量还固定为：单个非IR canonical JSON record最多16777216 bytes；单string最多1048576 bytes；identity数组最多262144项；超过容量若input/protocol无法完整表达为
`ERROR`，合法分析达到rule预算上限则为`INCOMPLETE`并保留已发现finding。Writer在effect前必须验证上界并使用checked arithmetic，不能截断后仍声称`COMPLETE`。

<!-- ZERO_SEMANTIC_EXPERIMENTAL_CONTRACT_END -->

## Result与Completeness

每个`(authority, owner_transaction_identity, rule_id, rule_contract_identity, variant_identity, required_source_group_set_identity)`恰好发布一个canonical
`RuleViewResult`，且该owner下snapshot/view/manifest必须唯一匹配。Per-TU记录只作为该result
引用的diagnostic detail，不独立拥有aggregate verdict。Finding最低包含：

```text
fixed experimental rule ID and exact rule contract content identity
severity and finite category
variant and source group
primary and related source locations
canonical declaration/symbol identity
deterministic finding fingerprint
tool and input identity
```

`RuleViewResult`最低绑定固定experimental schema identity、schema contract content identity、包含authority/owner transaction的唯一key、required/observed TU set identity、source
snapshot/CDB/manifest/tool identity、global completeness、
finite reason集合、finding集合、budget observation、candidate result identity和canonical result content identity。Missing、duplicate、identity mismatch、fixed-point协议失败或
不存在唯一global result均为`ERROR`。Required promotion后由最终统一transaction result以独立confirmed condition identity引用该唯一result；该result contract确认前，SHADOW只发布
独立非权威observation，不写当前canonical BuildResult或Release aggregate。

Completeness和verdict是两个独立字段。Completeness状态固定为：

| 状态 | 含义 |
|---|---|
| `COMPLETE` | 规则声明范围内全部required input和edge已闭合 |
| `INCOMPLETE` | Required AST已建立，但存在未知edge、external body、assembly edge或预算截断 |
| `ERROR` | 缺输入/variant、解析失败、不支持语言、工具、identity或结果协议失败 |
| `NOT_APPLICABLE` | 由内建规则确定该variant不适用 |

`ERROR`和`INCOMPLETE` reason只使用canonical schema appendix列出的closed枚举及状态联动矩阵；rule不得增加私有reason literal。Finding category由exact rule descriptor拥有，
不与completeness reason混用。

`verdict`固定为`PASS|FAIL`，仅表示已观察到的blocking finding；即使completeness为`INCOMPLETE`，已发现的finding也必须保留且verdict为`FAIL`，没有
已知finding时verdict为`PASS`也不代表Gate成功。Semantic aggregate terminal固定为`PASS|FAIL|INCOMPLETE|ERROR`，优先级为
`ERROR > INCOMPLETE > FAIL > PASS`；`INCOMPLETE`不能折叠成tool/protocol `ERROR`。当前统一Scaffold envelope若不能无损表达该terminal，Required Semantic
integration保持blocked；不得增加临时第二字段、把`INCOMPLETE`映射为`FAIL/ERROR`或随后再迁移格式。`NOT_APPLICABLE`只允许由内建rule对非required视图产生，
不能转换为`SKIP`。

Finding的severity不是review处置状态。`ACCEPTED`、`DEFERRED`、`REJECTED`和`DUPLICATE`继续由独立review记录拥有，不能修改原始finding。

## 工具结构

### Zero semantic tool

第一阶段使用Python standalone driver和tracked source closure内建rule table。Clang C API不完整暴露所需CFG，因此候选允许一个最小C++ frontend helper；
helper唯一拥有固定experimental、rule-neutral的AST/CFG lowering，Python唯一拥有rule transfer、跨TU summary/fixed point、finding和verdict。Helper IR最低冻结block/edge、
terminator、expression/lvalue identity、call target/arguments、assignment/store/load、def-use与join、address-of、cast/pointer derivation、array/member offset、
global/function-static/TLS root、initializer edge、C求值顺序、return/out/member write、memory escape、source mapping、implicit CFG element、macro annotation、unsupported
construct和预算截断；不能只输出已经带rule判断的“typed facts”，也不能在helper
和Python中各实现一份requirement policy。无法可靠lower的construct按rule需要产生`INCOMPLETE`或输入/协议`ERROR`，不能静默省略operation。

跨TU declaration identity不能直接使用单一`ASTContext`中的canonical `Decl *`。External linkage使用受控Clang USR、canonical type/signature和owner spelling
identity；internal linkage加入owning TU identity；field/member加入canonical record identity与field ordinal/name。Named tag type identity固定绑定tag kind、semantic
declaration context identity、owner spelling及linkage，internal/no-linkage tag再加入owning TU identity；typedef type identity固定绑定typedef declaration的semantic
context、owner spelling/source identity及owning TU/linkage，不能用名称或desugared C type替代。Header declaration、`.c` definition、inline definition和重复include按
固定experimental contract的merge规则归一；USR失败、collision或不兼容redeclaration进入`ERROR`。Merged type的annotation owner是canonical source snapshot中唯一annotation source
occurrence，不是Clang首次`canonical Decl`；同一header occurrence跨TU/include顺序只计一次，两个不同source owner为`ERROR`。其他redeclaration必须
contract-compatible且不得携带第二个source annotation。

Standalone tool的human CLI在`COMPLETE/PASS`时保持stdout安静，只报告finding、`INCOMPLETE`或`ERROR`。Canonical mode只向parent预先建立的result fd写入
一个有界experimental record stream；stdout关闭，stderr仅为有界非语义诊断。协议冻结最大bytes、record cardinality、EOF、exit status、signal、timeout、process-group cleanup和
“result完整但进程非零”仍为`ERROR`的优先级。Python/helper私有协议拥有固定experimental schema和exact contract content identity，不能复用最终result envelope。只有BuildBackend可以验证并
原子发布canonical semantic result，手工直接调用只产生observation；空stdout或exit 0单独都不能表示PASS。Tool不得使用`latest`输入、扫描repository、生成
事实源CDB、启动Make、取得tool dependency或自行写BuildResult。

Helper compile、helper link和canonical analyzer invocation分别拥有完整pre-effect Action Request identity，字段至少包括resolved argv、allowlisted
environment、cwd、stdin/result-fd policy、execution platform/namespace、tool/input closure、declared outputs、前驱Action Result、budget及clock/network/random/
umask/plugin/wrapper policy。`VerifiedSemanticHelperResultIdentity`必须逐项引用exact helper compile/link request及result；canonical semantic result必须引用exact
analyzer Action Request。仅以post-effect argv/receipt补记不能替代pre-effect request。

Effect前可计算的`SemanticToolRequestIdentity`绑定Python driver/import/rule/template source closure、interpreter/stdlib admission、helper source/build recipe、
helper protocol contract identity、LLVM header/library/resource-dir/runtime admission和rule-set contract identity，并进入Build request。Helper构建完成后，Build-owned
`VerifiedSemanticHelperResultIdentity`再绑定binary hash、source closure、exact compile/link Action Request/Result和helper自身runtime DSO observation；最终
`SemanticToolExecutionIdentity`单向引用request、exact analyzer Action Request/Result、逐TU helper Action Request/Result、helper IR root/chunk set与verified helper result。
这些post-effect identity只能进入BuildResult和semantic execution/result，不能反向参与产生它们的Build
identity。Resolver禁止把版本字符串相同但identity不同的driver、helper或LLVM member重新组合。

Rule descriptor只能包含small、typed、bounded事实：

```text
rule ID and exact rule contract identity
required variants/source groups
analysis kind
completeness policy
canonical entry declarations
canonical sink declarations
```

Entry和sink使用qualified declaration及精确signature，不使用源码token。Required variants只由该descriptor拥有。Rule不能自行启动Make、修改build flags、扫描ambient CDB或加载
动态plugin。Scaffold TOML只登记稳定checker ID，不表达rule内部policy。

当前Clang 20可用于C23 AST prototype，但ambient installation缺少LibTooling开发header。受控tool dependency候选见
`scaffold-tool-environment.md`：首包只允许operator手动取得Python/LLVM环境并显式传入SHADOW调用，不接入Prepare或现有Scaffold profile。
AST JSON只能用于一次性feasibility experiment，不得在未冻结experimental schema contract和CFG能力边界的情况下直接提升为长期Gate协议。

### 外部Linux checker研究边界

Linux使用Sparse的方式只提供canonical TU flags、配置闭包和address-space反例方面的研究输入。Zero不建立名为Sparse的tool、profile、condition、
result schema或annotation namespace，也不把Linux integration搬入本仓库。未来若用户地址、MMIO、endian或bitmask domain出现真实consumer，由Zero
semantic tool使用对应精确claim名称实现和验证；外部工具名不成为架构职责或Gate分类。

### Clang context analysis

较新Clang context analysis适合shared/exclusive context、guarded data、conditional acquire和requires/excludes规则，但当前Clang 20不满足
参考实现要求。Zero第一阶段继续以runtime ranked lockdep为锁序canonical verifier，Clang checker只做少量精确context规则。升级到支持
所需能力的Clang后，再用真实fixture评估是否替代对应自有规则；不能同时保留两个静态owner长期解释同一context事实。

### Coccinelle与模型检查

Coccinelle只在出现明确API换代和可枚举局部pattern时引入，不负责ownership、跨CPU或hardware postcondition。VT-d、capability escrow、
user-output transaction等高风险状态机只建立专用有界model harness，不建设通用model backend或插件registry。

## Annotation、Domain与Requirement候选模型

第一条Clang prototype不依赖新增annotation。Canonical input和completeness闭合后，后续真实lock、validation和lifecycle consumer使用有限内建template；
不建立一般template语言、effect bytecode或外部rule DSL。Template可以实现为tracked Python代码，但必须由固定rule closure静态登记，不能按TOML、环境变量、
任意module path或第三方plugin动态加载。

Analyzer内部模型分离domain、requirement和effect：

```text
Domain
    canonical record/type and optional resource group
    covered member set
    type-level annotation defaults for matching field uses
    structural propagation = LOCAL | CHAINED
    finite tagged access modes
    per-mode required context predicates = finite all-of set

Effect
    produces(predicate)
    consumes(predicate)
    invalidates(predicate)
    transfers(custody, destination)

ShareableFact
    predicate contract content identity
    symbolic rooted object/storage identity
    canonical resource selector/value
    acquisition scope/incarnation identity when used for stabilization
    applicable generation/incarnation selector and value
    finite dependency bindings for relational validation facts

OpaqueCarrierState
    void pointer storage/value identity
    finite candidate typed provenance alternatives
    discriminator root/member/value binding
    dominating CFG refinement scope
    per-alternative object/incarnation relation

LinearCustodyToken
    producer call instance and success edge
    subject allocation/incarnation
    exact output/carrier binding
    unique current custody owner
    permitted release/transfer operation
```

Domain拥有要求，lock、validator、reference和其他operation只声明它们产生、消费、失效或转移哪些fact/custody；不得反向维护“某个guard保护哪些group”的
第二份映射。Shareable context使用集合事实，linear reference/ownership使用不可合并的custody token；同一对象两次成功get必须产生两个不同token，一次put只能
消费其中一个。Token通过return、out parameter、精确struct member、queue、callback context或deferred work转移时必须更新唯一custody owner，不能退化为对象级布尔
fact。

访问某domain时先由entry/callback/constructor contract选择一个finite tagged access mode，再要求该mode及outer domain closure中的全部context predicates成立。
Mode不是任意`OR`表达式；首批生命周期候选闭集包括operation-live reference、inspect/closing-safe strong reference、release-callback custody、typed reaper/queue
custody和constructor-owned unpublished allocation。每个mode限制可调用operation和terminal point，不能用重叠domain并集要求这些互斥authority同时成立。

成员可同时被多个普通context domain覆盖，此时取同一selected mode下requirements并集且仍为all-of；真实consumer证明需要前不加入任意布尔表达式或policy
callback。Domain requirement使用相对domain root的canonical selector，operation effect使用实参或member path建立symbolic fact；只有must-alias和
generation/incarnation均可证明一致时才能满足。所有可replacement/reclaim root强制使用allocation incarnation；member、container、return和alias转换必须保留
同一incarnation，无法证明时为`INCOMPLETE`。Allocation incarnation不替代capability authority incarnation。持有`a->lock`不能满足`b`，旧generation validation
不能满足replacement后的对象。`validates`建立的关系fact还必须显式登记subject binding和
有限dependency binding集合，每项绑定root/storage、member/resource selector及适用generation/incarnation；任一dependency被写入、replacement、未知调用
修改或alias escape时同时kill该fact。Dependency集合只能由有限typed IR表达，不能使用任意表达式或callback。

结构传播和调用传播是两个独立维度：

- `LOCAL`只让requirement约束当前rooted domain及其成员；典型consumer是函数内部小范围acquire/release的lock区域。函数在访问前自行建立并在退出前
  撤销全部fact时，不形成caller precondition。
- `CHAINED`让当前tagged access authority覆盖同一allocation的关系沿contract-identity-bound descriptor登记的by-value embedding/明确container relation提升到外层domain并
  可继续传播；它不把某一种`live_ref`永久设为container全部成员的唯一requirement。普通pointer字段默认不传播。`container_of`宏或offset形状只能识别候选
  relation；还必须证明pointer源自同一incarnation的exact member或已登记return contract、member offset唯一且lifetime coupling成立。Release/reaper callback
  可以由typed custody直接取得container访问权，不要求在`container_of`前先持普通operation reference。
- 任一函数存在未在内部建立的requirement时，该requirement沿直接调用summary向上传播。`static`且地址不逃逸、caller closure完整的函数可以使用推导
  contract；external linkage、header-visible、address-taken或caller不完整的函数必须显式声明非空entry requirement，否则产生finding或`INCOMPLETE`。

Domain还形成显式outer-to-inner偏序DAG，不能按结构体大小、成员数量或源码顺序猜测“大/小”：

```text
lifecycle -> state -> local-region
```

产生归属于inner domain的fact前必须已满足当前access mode的全部outer domain requirement closure；不得先取得局部lock、之后再补outer authority或validation。同一
domain内多个requirements的先后不由列表顺序猜测，而由producer的显式precondition或独立typed fact-order edge决定；例如允许在outer lifecycle已满足后
先取得state lock、再在锁内建立state validation。撤销默认要求inner domain已无active fact后才能撤销outer requirement；同一domain内的精确consume/
invalidate顺序同样由operation contract决定。Inner仍active时释放outer lock或使outer validation失效均产生finding；last put可以在原子消费最后linear token时
产生release-callback或reaper custody，再由新mode完成合法finalization，不能简单视为“所有container访问禁止”。只有真实
operation证明需要时才加入精确atomic multi-effect，不预建通用escape hatch。Domain DAG和fact-order graph都必须无环且有fixture证明可满足；该偏序证明
对象职责层级，不取代runtime ranked lockdep对无关对象、兄弟lock和动态死锁顺序的canonical验证。

首批内建typed effect constructor候选闭集为`requires`、`acquires`、`releases`、`transfers`、`validates`和`invalidates`。`acquires`必须区分shareable
context与linear custody，并为linear结果声明success edge和destination；`releases`消费exact token，`transfers`只移动custody且原owner立即失效。Postcondition
binding闭集为direct return、out parameter、精确struct member、callee-retained、caller-retained和typed compound custody，并声明唯一release/transfer operation及
overwrite/clear invalidation。每个transfer还必须声明精确commit edge、source/destination carrier、非提交/失败边的owner和compound transfer是否atomic
all-or-none；提交前source继续拥有，提交成功后source立即失效，不能在失败边丢失custody或成功边形成双owner。Source carrier固定采用Zero-owned
annotation macro invocation：macro在普通GCC/Clang production compile中展开为空，Clang frontend helper使用preprocessor callback读取同一次真实编译视图中的
macro name、参数token、source range和所附canonical declaration/member/type。不得通过analysis-only `-D`改变macro展开，也不得要求production compiler加载
checker plugin。Python可以实现summary和CFG算法，但annotation decoder只能产生该固定experimental有限IR；descriptor不能携带callable、任意表达式、module
path或动态effect opcode。首批constructor闭集在实现前一次性冻结；未稳定期若真实consumer证明必须破坏性调整，须同步替换全部producer/consumer并删除旧
output/parser/cache，只改变exact contract content identity，不推进数字revision或保留双协议：

- Acquire/validate必须声明resource参数和成功条件；fact/token只在对应成功CFG分支建立。
- Release、generation replacement、last put、目标member写入、可能修改resource的未知调用或alias escape会消费或失效对应fact。
- Validation必须声明stabilization binding。依赖可变shared domain时自动依赖产生guard fact的exact acquisition scope/incarnation，并在匹配release上kill；
  重新取得同一guard产生新scope，不能复用旧validation。跨unlock保留只允许dependency immutable、持有独立pin/reference，或commit按version/generation
  重新验证。
- Public function可以声明`requires(domain, rooted parameter/member selector)`而不是泄漏当前guard；analyzer按domain canonical contract identity展开全部
  requirements。Static closed helper可以推导，并把未满足要求传播到caller。缺少本应显式声明的public contract固定产生finding；只有caller/target closure
  无法证明时才产生`INCOMPLETE`。
- Type annotation属于canonical type contract。Named tag annotation对canonical object type匹配的全部field use生效：去除top-level
  `const/volatile/_Atomic`和array层后，遇到pointer边界即停止。Typedef annotation只在该typedef identity位于field或array element的outer TypeLoc typedef chain、且在
  遇到外部pointer边界前时传播；如果pointer本身封装在被annotation的typedef定义内，则field确实直接使用该annotated typedef并继承。经另一个named typedef继续
  引用时仍传播。直接by-value field及array element type继承；普通pointer-to-annotated-tag或`annotated_value_typedef *`不继承，除非未来真实
  consumer另行增加typed pointer-carrier constructor。首包只向record/union field use传播，不自动作用于local、parameter、return或任意expression。
- Field use的effective annotation是全部匹配type annotation与该field自身annotation的规范化并集；annotation identity包含constructor contract identity及完整规范化payload，
  只有payload逐项相等才去重。每个constructor descriptor必须声明semantic slot key及`SINGLE|MULTI` cardinality：`MULTI` clause按完整identity排序后全部追加，
  `SINGLE` slot出现不同payload即为`ERROR`。Field annotation首包只能追加clause，不能替换、取消、泛化“收窄”或削弱type contract；不能按源码顺序选择winner。
- 同一canonical declaration或type owner的annotation必须一致。Wrapper不能重解释callee canonical contract，但可以通过真实CFG在内部discharge requirement并拥有
  更窄的推导或显式entry contract。

类型声明传播与对象访问验证是两个不同步骤。Pointer field本身不因`T`的type annotation自动取得fact，但任何`p->member`、`(*p).member`、array/member offset或
等价lowered lvalue只要以annotated `T`作为被访问object type，就必须验证`T`的domain/access contract及目标member的effective annotation。C cast只改变静态表达
type，不产生root、incarnation、authority、validation或custody fact；特别是`void * -> T *`、integer -> pointer、union重解释和不透明callback context不能凭cast
满足类型要求。Analyzer必须沿address-of、assignment、parameter/return/out binding、global load、container/member derivation和显式typed transfer追溯pointer provenance；
只有证明它仍指向同一`T` object/subobject incarnation，或由contract-identity-bound typed constructor/validator在成功edge建立该事实，才允许内部member access。来源只证明为
`void *`、unknown external、整数或escaped alias时，required view中访问产生blocking finding；caller/source closure不完整时为`INCOMPLETE`，绝不把目标cast当证明。

`void *`经常是有限多种对象的opaque carrier，首包允许沿真实控制流跟踪，但不从cast猜测variant。Producer/constructor/validator必须以contract-identity-bound descriptor声明
`(discriminator value -> typed pointee provenance)`有限映射，以及tag和pointer写入的同一commit edge；直接把已知`T *`赋给`void *`则保留该单一provenance而无需
额外tag。Analyzer在`if`、`switch`、成功条件和dominating validator edge上细化candidate set，在CFG join处取provenance union并保留共同dependency；loop使用有界
fixed point，超预算为`INCOMPLETE`。只有当前path的candidate恰好收敛到目标`T`、root/subobject/incarnation一致且discriminator dependency仍有效时，`(T *)opaque`
后的member access才能满足typed provenance。多个可达variant仍存在却直接按其中一个类型访问是blocking finding；candidate未知源于caller/CFG缺失时为
`INCOMPLETE`。

Tag、opaque pointer、承载它们的global/member或variant mapping任一被写入，unknown call可能修改，alias escape或generation replacement时，必须kill对应
refinement。Cast不会向candidate set添加目标类型；同一路径连续cast为不同类型也不能构造union。跨函数summary可以传递return/out/member/global上的有限variant
relation，但必须同时传递discriminator dependency和commit edge；rich protocol解释仍留在typed descriptor/rule中，analyzer不从enum名称、field邻近或惯用
`switch`形状猜测tag/payload关系。

跨函数summary还必须携带参数、return/out、member和global上的有限rooted `read/write/escape/replacement` effect，不能只传成功relation。Call-site按
must-alias root/subobject relation实例化effect；callee经参数、container、non-zero-offset alias或target root对任一重叠dependency产生mutating effect
（`write/escape/replacement`）时，都对alias与target两侧的variant/provenance fact执行同一kill，不能只为write执行。Callee/body/effect closure
无法解析为`INCOMPLETE`，summary identity/protocol损坏为`ERROR`；完整闭包中kill后继续使用旧
refinement产生blocking finding并使verdict为`FAIL`。

Global storage使用独立canonical root模型，不能用变量名或地址数值代替identity：

- External-linkage object由canonical declaration/definition identity、linkage name、object type和唯一defining source owner绑定。`extern`/header redeclaration可以跨TU按C
  linkage规则合并；tentative definition只在所属TU内归并，同TU存在完整external definition时全部tentative declaration由该definition吸收，只有不存在完整
  definition时才在TU结束形成一个definition candidate。Required link closure最终必须解析出唯一effective definition owner；多个candidate/definition、不兼容
  类型或无法解析唯一owner为`ERROR`。GNU/common等扩展不按名称自动合并；未来若接纳，必须绑定exact
  compiler/linker mode和最终resolution identity。
- Internal-linkage file static加入owning TU identity；function static再加入canonical function/declaration identity。TLS root必须额外绑定thread/incarnation selector；首包
  rule若不能表达TLS实例则为`INCOMPLETE`，不能把全部thread合成一个global object。
- Global object storage与global pointer变量所指对象是两个root。`T global`可直接建立固定storage root；`T *global_ptr`或`void *global_ptr`的load只能取得当前stored
  pointer provenance，不能把pointer variable的静态类型、global lifetime或地址稳定性转移给pointee。任何可能写入该global pointer的store、unknown call或alias escape会
  kill旧points-to/provenance fact，跨TU summary必须列出global read/write/escape effect。
- Constant initializer中的`&object`、member address和受支持constant offset可以建立初始relation；runtime initializer、constructor、lazy publication或generation
  replacement必须由真实CFG/effect建立并在覆盖时失效。`volatile`、section、linker symbol或MMIO-looking address不自动建立authority或typed provenance。
- 每个static-lifetime root绑定
  `ImageIncarnationSelector = (LinkUnitIdentity, LoaderNamespaceIdentity, load-instance generation)`：`LinkUnitIdentity`由exact expected/final link action、
  object/source closure和resolution policy派生；`LoaderNamespaceIdentity`由launch/runtime transaction的canonical address-space/loader namespace owner建立，
  load-instance generation在该namespace内唯一。相同link unit在不同process/address space/loader namespace或不同load instance中不得合并；静态Gate缺runtime值时
  必须保留这两个typed symbolic selector，不能默认generation 1。可reset/reinitialize对象还必须使用显式generation。
- Symbol alias、asm name、weak/common resolution、interposition或跨artifact可替换global使用固定分类：声明/definition冲突、多个effective owner、缺失required
  link-closure/resolution input或identity损坏为`ERROR`；输入合法完整但契约本身允许外部/runtime替换occupant，导致root/pointee未知为`INCOMPLETE`；closure完整且已证明
  来源是unknown `void *`/integer cast、或已被global store失效的provenance仍用于member access，则产生blocking finding并使verdict为`FAIL`。任何情况都不能按当前
  链接器偶然选择猜测owner。
- 完整link resolution证明symbol alias时，alias不是第二个storage root：exact zero-offset compatible alias与target共享唯一effective storage owner/root；非零offset只
  能建立到target exact subobject的relation，不能创建独立allocation。Alias target、offset或type compatibility因合法外部替换而未知时为`INCOMPLETE`，输入冲突、
  malformed resolution或多个不兼容target为`ERROR`。通过alias name发生的store/escape必须失效target root上的同一fact。

Macro placement grammar固定要求annotation macro与唯一target位于同一physical file和conditional stack，macro结束到target spelling起点之间只允许
whitespace/comment。Value/member/function target必须是唯一single declarator；type target必须是唯一named tag declaration/definition或single-declarator typedef。
禁止anonymous type target、multi-declarator、declaration-generating macro、expansion-location target和按最近文本附着。Helper只解释当前active preprocessing path；
declaration和annotation同时不适用由rule view处理，声明存在但contract缺失/变化才产生finding，绝不解析inactive branch参数。0个或多于1个target、`#line`歧义、
system/macro-generated declaration或重复include无法唯一归一均为`ERROR`。

普通compiler只观察空展开。Carrier parity fixture对同一TU的annotation invocation存在/删除版本比较规范化preprocessed tokens/AST及GCC/Clang object；production
Gate另证明没有analysis-owned member、symbol、section、metadata、string或relocation。仅检查最终artifact存在不能声称control-flow/layout parity。首包不使用
`annotate`、custom compiler attribute或checker plugin；未来若真实consumer要求compiler原生diagnostic，须另行提案，不能静默改变本carrier。

## 分阶段纵切与解锁Gate

### SVF-0：Pre-Pivot Baseline

先闭合当前dirty tree、early paging/PAT契约、OVMF artifact、公共头技术包、KARCH/status同步和旧snapshot删除，形成clean committed checkpoint。
可信milestone receipt需要的immutable source snapshot属于随后共享Release/SVF-1 foundation，不能反向作为Pre-Pivot退出条件。其余Semantic implementation不得
混入该checkpoint closure。

但当前confirmed `phase-workflow.md`仍要求进入下一阶段前先生成完整milestone receipt，因此上述checkpoint不能自行解锁SVF-1。维护者必须先确认一个精确workflow
修订：将SVF-1定义为只为前一checkpoint补建immutable snapshot/receipt基础设施的bounded recovery package，入口只接受clean committed checkpoint，出口必须补交
可信receipt；该package不得夹带其他Foundation、Device或ABI迁移。确认前`SVF-PHASE-001`保持OPEN，SVF-1不得实施。

### SVF-1：Semantic Input Closure

输出immutable source snapshot、前置`ExpectedSemanticView`、canonical semantic manifest和正向source-group manifest。首纵切只要求manifest机制及首条
rule descriptor声明的variant/source group；integration、host和其他personality在首个真实consumer出现时增量纳入。缺TU、generated input或required variant
产生`ERROR`，未知edge才产生`INCOMPLETE`。

退出Gate：`semantic-input-closure`。它关闭前，任何AST结果只能是实验观察，不能替换现有checker。

### SVF-2：首个Clang规则

首选prototype为VT-d discovery canonical-write-API reachability：精确入口为`dmar_discover_capabilities()`，required production view必须解析
`dmar_register_read_t`到`dmar_read_register_windows()`，并禁止该窄capability reader闭包到达已登记的MMIO/PCI config write API。它不覆盖
`dmar_runtime_pci_ready()`的UC mapping/TLB shootdown闭包，也不宣称所有DMAR runtime hardware effect均write-free。该rule不需要新增attribute，先验证
真实AST input、call edge和completeness；在typed MMIO lowering owner闭合前不得
称为完整`write-free`证明。Dead code、wrapper、macro、同名非调用、缺TU、已知callback、未知function pointer、raw volatile store、
`uintptr_t`往返、inline assembly和未知lowering owner必须有反例；无法排除旁路写时产生`INCOMPLETE`。

现有repository condition `check-vtd-capability-source`保持唯一owner和当前已确认ID。首条Build semantic rule在SHADOW期使用独立experimental rule ID
`semantic-vtd-discovery-no-write-api`；promotion时为Build condition和Release aggregate分别建立独立已确认ID并同时消费原repository condition，不能让Repository Check、
Build和Release发布同名结果。
Typed MMIO owner和全部旁路反例闭合前不删除现有直接write token检查；之后只删除已由semantic rule达到claim parity的token子句，literal、
ABI、artifact和退役路径继续由原repository condition直接检查。

### SVF-3：Lifecycle Reference Closure

在`DEV-003`、reaper/account和新的revoke/lifetime路径前，先建立窄的linear custody和tagged access-mode规则，至少覆盖：lookup成功后每个独立acquisition
token沿全部CFG路径exactly-once release/transfer、`capability_consume()`产生的compound detach custody只能由`capability_detach_release()`结算、`1 -> 0`原子产生
release/reaper custody、operation-live/inspect/release-callback/reaper/constructor mode的合法访问差异，以及borrowed pointer写入global、heap、长期field、queue、
callback context或deferred work。普通last put后禁止operation mode访问，但typed release/reaper custody仍可按精确contract访问container并终止。该Gate不追求
通用ownership系统，也不得在linear token/mode闭合前把布尔`live_ref` rule promotion。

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
    -> PROMOTION UNDER CONFIRMED CONDITION/AGGREGATE IDS
    -> DELETE ONLY REPLACED TOKEN SUBCLAIM
```

Repository condition ID不因semantic promotion转移owner；Build condition和Release aggregate只在promotion时建立各自独立confirmed identity。不得长期保留两套owner解释同一
子语义。Hash、TOML schema、receipt、路径、retired symbol、artifact symbol/string/relocation和公开header layout继续使用更直接的检查，
不机械迁入AST。

Lifecycle/cleanup/borrowed规则的最低反例矩阵必须覆盖部分CFG遗漏release、两次get一次put、一次get两次put、同对象两个独立owner、out/member/queue/deferred
custody handoff、alias/container/return escape、consume后遗漏或重复detach release、operation/inspect/release/reaper mode混淆、last put后的非法operation访问与合法
release callback访问、`1 -> 0`后才建立handoff、跨unlock/sleep/revoke/generation replacement的borrow、lock内validation跨unlock误保留、同地址新incarnation ABA、
结果被形式消费但错误归类为success，以及handoff后原owner重复释放。缺任一适用类别时rule保持`SHADOW`且fixture Gate为`FAIL`，缺必需fixture输入时为`ERROR`；
不得修改该次AST completeness，也不能promotion。

Annotation carrier fixture还必须覆盖named tag直接字段、typedef及typedef-chain字段、include/TU顺序置换、同名不同scope/TU、qualified type、array element传播、
pointer-to-tag不传播、pointer-to-annotated-value-typedef不传播、annotated pointer typedef传播、array-of-pointer及pointer-to-array、field追加clause、完整payload重复
去重、`SINGLE` slot冲突、恰好0/1/2个target、anonymous/multi-declarator拒绝及GCC/Clang artifact parity；provenance fixture还必须覆盖typed address经`void *`
round-trip后恢复、来源不明`void *`强转后直接member access、integer/pointer重解释、callback context typed binding、global `void *` publication后读取、global pointer覆盖使旧fact
失效、tag/payload同commit、`if/switch`单分支细化、join后多variant误用、tag或payload改写kill、loop fixed-point预算、跨函数variant summary、无descriptor时不按enum
命名猜测、已知跨TU callee经参数改写carrier、callee经subobject alias/target root反向write/escape/replacement kill、`extern`跨TU唯一definition、file/function static区分、同TU
tentative归并与跨TU多candidate拒绝、common mode未授权、zero-offset alias共享root、subobject
alias relation、alias写入共同失效、symbol alias/interposition未知、不同link-unit/loader namespace/load-instance隔离及TLS实例隔离。缺任一当前rule使用的传播/追溯类别时保持
`SHADOW`。

## 非目标

- 不建立动态checker plugin、任意第三方规则加载、Python反射registry或一般template语言。
- 不建立TOML AST matcher、call graph allowlist、effect bytecode或自由字符串attribute policy；内建Python template是tracked rule实现，不是用户DSL。
- 不试图一次重写全部repository checker。
- 不让LSP、clangd index、IDE cache或人工xref产生Gate结论。
- 不用静态分析声称证明SMP线性化、hardware readback、TLB/IOTLB completion或revoke postcondition。
- 不给第三方uACPI等源码批量添加Zero annotation；只验证Zero拥有的typed boundary。
- 不为分析方便向production增加runtime registration、callback、branch、payload、symbol或section。

## 确认前输出

2026-08-30维护者讨论记录了本轮方向；随后从Build/reproducibility、domain/lifecycle、compiler/tooling和Prepare/supply-chain四个fresh context完成正式
复审。Semantic侧finding处置如下，均为`ACCEPTED; CONTRACT UPDATED, TARGETED REVIEW REQUIRED`：

| Finding | 处置证据 |
|---|---|
| `SVF-BUILD-001..008` source ABA、expected closure、publication、replay closure、result cardinality、`INCOMPLETE`、source group和compiler terminal | 增加immutable source snapshot、前置ExpectedSemanticView、CAS/BuildResult commit、完整TU replay字段、唯一RuleViewResult和typed aggregate terminal |
| `SVF-DOMAIN-001..005` linear reference、access mode、validation stabilization、incarnation和postcondition carrier | 分离shareable fact/linear custody，增加tagged mode、guard-bound validation、mandatory reclaimable incarnation和有限transfer/postcondition binding |
| `SVF-TOOL-001..008` macro附着、CFG边界、conditional、跨TU identity、result协议、tool closure、parity和status | 冻结placement grammar、Python/C++ lowering owner、declaration identity、result fd、tool request/execution identity和carrier parity边界 |
| `SVF-BUILD-R1-001..002` Action Request闭包与terminal优先级 | 将完整pre-effect action closure加入compile action，并冻结`INTERRUPTED > TIMEOUT > ERROR > FAIL`及cleanup secondary语义 |
| `SVF-DOMAIN-006..007` transfer commit与guard acquisition scope | 增加commit edge/失败owner/atomic compound transfer，并以exact acquisition scope/incarnation绑定validation |
| `SVF-TOOL-009..010` helper identity cycle与dataflow lowering | 分离effect前tool request、post-build verified helper result和execution identity，并补齐store/load、def-use、pointer derivation及escape IR |
| `SVF-PHASE-001` SVF-0/SVF-1阶段循环 | `ACCEPTED; WORKFLOW CONFIRMATION OPEN`：候选将Pre-Pivot出口收敛为clean committed checkpoint，并要求confirmed workflow先授权bounded recovery package |
| `SVF-GLOBAL-SNAPSHOT-001` snapshot双owner | 按顶层事务分型：standalone Build由BuildTransaction发布，Release由ReleaseTransaction在全部child前唯一发布 |
| `SVF-GLOBAL-RELEASE-001` live observation被降为diagnostic | 保留现有required fail-closed Gate；snapshot只决定child输入，未来terminal变化由Release owner另行确认 |
| `SVF-GLOBAL-SNAPSHOT-R2-001` partial Release无snapshot owner | 所有Release（含partial）均在首个child前唯一发布同型snapshot；partial绑定实际clean/dirty observation，成功最多`PARTIAL_PASS`且无receipt |
| `SVF-GLOBAL-RELEASE-R3-001` ArtifactSet publication检查点遗漏 | 保留当前`ProductionArtifactSet`发布前检查，原子cutover后同一职责转为唯一`System ArtifactSet`发布前检查 |
| `SVF-GLOBAL-SNAPSHOT-R3-001` partial被误写为必然dirty | Snapshot绑定实际observation及真实clean/dirty值，不论clean与否都最多`PARTIAL_PASS`且无receipt |

2026-08-30已对exact experimental schema/identity、transaction terminal/DAG及manual toolenv/Repository zero-impact完成三条独立fresh-context定向复审；接受的finding修正后各lane
最终均为`NO FINDINGS`，未留`BLOCKER/HIGH/MEDIUM`。这不等于维护者最终确认、tool evidence关闭或implementation Gate。实现前还需：

1. LLVM实取inventory、expanded budget、required member、license/NOTICE和actual runtime evidence继续保持OPEN。
2. 用fixture验证空展开macro carrier、bounded CFG IR、linear custody/access mode、runtime mapping closure和artifact parity。
3. 确认Foundation、Device和VT-d各自被哪些required Gate解锁，避免将无关局部bug fix全部冻结。
4. 先确认统一transaction result和bounded recovery workflow，再由维护者显式确认实现及phase进入/退出条件；此前只作为候选路线。
