# Scaffold 工作区准备事务契约

状态：`CONFIRMED; SUPERSEDED IN PART BY SCAFFOLD-PREP-002/003; OWNER SYNC COMPLETE`

决策编号：`SCAFFOLD-PREP-001`

维护者于2026-08-27完成第一阶段确认：接受问题定义、单OVMF首包、第四`PrepareTransaction`、identity/source separation、名称明确的自动profile及本文明确
非目标。该确认不包含第二阶段policy/authority/recovery确认，不授权实现。

维护者于2026-08-27另行完成第二阶段确认：接受本文policy class、project-local Prepare-owned persistent-write boundary、`--add-source` source election、
authority closure、publication/recovery、consumer snapshot及Release边界。该确认触发四视角formal fresh-context review，但在review findings闭合和最终原子package
确认前仍不授权实现。

维护者于2026-08-27完成最终原子package确认：采用本文完整契约及其owner同步要求。该确认不等于Git commit/push授权，也不表示当前CLI、network、workspace effect或
Auto Debug/Release edge已经实现；真实OVMF ResourceIdentity、ordered source descriptor和network policy bytes冻结并review前，代码不得执行取得。

维护者于2026-08-29确认`SCAFFOLD-PREP-003`。本文的phase-zero/host attestation、AttemptPlan/16-slot result、Auto attachment、完整sealed
execution proof、旧Local Source/Make CAS handoff及Release Prepare条款按该文取代矩阵退役；其他未取代职责继续有效。

本文确认第四种标准`PrepareTransaction`，用于取得并发布不属于仓库tracked closure的精确工作区输入，并取代
`build-test-framework.md`原“三种标准事务”和`distribution.md`原“provisioning不是第四种事务”的规则。当前实现已按PREP-003完成首个OVMF切片；
本文被PREP-002/003取代的机制不得作为兼容入口恢复。

## 问题与首包范围

许可证切换后，OVMF只允许作为ignored workspace输入存在。当前QEMU路径在文件缺失时明确失败，但用户需要自行猜测来源、版本、hash和放置步骤。
后续Clang环境和uACPI gitlink也需要准备机制，但它们拥有执行第三方代码或修改source tree的不同authority，不能与OVMF首片共同确认。

首个确认包只允许：

- 一个prepare profile：`ovmf`。
- 一个action kind：`external-artifact`。
- 一个`file` ResourceIdentity、一个exact size、一个SHA-256和一个content-addressed final object。
- Ordered configured source list、repeatable CLI `--add-source` prepended local candidate、HTTPS取得、offline reuse和两个名称明确的Auto Debug profile。

首包明确不允许：

- 多action transaction、跨action rollback、通用provider/plugin registry或任意shell command。
- Archive展开、Python environment、package manager、git clone/submodule checkout或source-tree mutation。
- 系统package安装、root权限、凭据、proxy、私有registry或认证源。
- Release期间取得、把PrepareResult当作provenance、或把OVMF自动提升为release member。
- 跨主机cache、长期cache eviction、mutable convenience projection或Make自动调用Prepare。

首包冻结的是Prepare-owned persistent filesystem state边界，不是对调用者已建立输出通道的“零写字节”承诺。Prepare不得通过path、namespace、configuration、
package或installation接口，在项目目录外主动创建、打开以供写入、修改、替换、删除或管理持久filesystem state。全部Prepare-owned managed directory、temporary
file、lock、CAS、quarantine、result和未来tool environment只能位于`output/scaffold-workspace/`；不得修改`.git`、tracked source、parent index、home cache、
系统目录或全局package database。唯一bootstrap例外是项目内parent-scoped `output/.scaffold-workspace-init.lock`，只用于串行化managed root首次创建/恢复，
不得由Make或其他transaction复用。

进程入口fd `0..2`是调用者对本次invocation显式建立的I/O delegation；它们可以是terminal、pipe、socket或调用者已打开的regular file，因此经typed encoder写入
这些fd不属于Prepare-owned filesystem state claim，也不授予source、destination、policy或额外path-open authority。Launcher必须在读取配置、输出plan或产生effect前
无条件关闭全部继承的fd `>=3`，然后才自行打开closed bootstrap role集合：anchored repository root、anchored `.git` object store、verified project blob/sealed loader及
HostRuntimeManifest列出的read-only executable/config。每个bootstrap fd必须逐项验证role、type、owner/target、`F_GETFL`无write/append access及`FD_CLOEXEC`；目录只允许
`O_PATH|O_RDONLY`语义、普通文件只允许`O_RDONLY`、project code只允许sealed private memfd，任何write-capable、unknown-role或外部调用者fd均拒绝。Supervisor不得把fd
`0..2`或其他调用者fd传给broker、source worker、DNS/TLS/HTTP
runtime或QEMU；每个child只继承本协议逐项声明的fd。权威输出写入失败必须阻止后继consumer，能安全发布顶层terminal result时准确记录该失败，不能当作成功。

读取显式source、host runtime、DNS/TLS配置可能由host filesystem按mount policy更新`atime`；该read-side metadata不是Prepare主动建立的namespace/configuration
state，因此不在Prepare-owned persistent filesystem state claim内。需要连atime也不变的部署必须提供verified read-only/noatime closure；外部`file:`仍须满足
本文更严格的read-only/noatime admission。memfd、pipe、socket和process等非持久kernel object不属于该claim，但仍受identity、policy、fd closure和observation约束。

## 事务与依赖

Scaffold标准事务为：

```text
PrepareTransaction  取得、验证并发布exact workspace input
BuildTransaction    产生并验证Zero artifact
CheckTransaction    执行repository/checker验证
DebugTransaction    建立运行环境并保存证据
```

Prepare与其余事务平级，不是backend helper。自动准备只由顶层resolver可见地编排：

```text
top-level invocation
    -> immutable ResolvedPreparePlan
    -> PrepareTransaction
    -> PrepareResult + exact output identity
    -> consumer-owned readback snapshot
    -> consumer transaction
```

Build backend、checker、manual Debug runner、Image、Release child/backend及QEMU helper不得在输入缺失时调用网络、Prepare、下载helper、`pip`或Git。首包只有顶层
resolver可为两个named Auto Debug profile编排Prepare，或为Release selected QEMU step构造只读Release consumer edge。PrepareResult只证明取得、验证和发布；
consumer必须重新观察实际消费snapshot，Distribution仍只接受KARCH-012规定的role-matched provenance owner。

## ResourceIdentity与source election

首包将资源名称`ovmf`解析为identity-only canonical locator：

```text
zero+resource:v1/file/v1?sha256=<64-lowercase-hex>&size=<canonical-decimal>
```

Locator只描述expected content，不包含source URL、local path、destination、profile、license或provenance。第一个`v1`是envelope schema version，第二个`v1`是
`file` kind identity version。Canonical bytes固定为ASCII、上述path/query字段顺序、无userinfo/authority/fragment、无percent encoding、无重复/unknown field；
`size`是`1..2^63-1`且无前导零的十进制，`sha256`是64个lowercase hex。Parser必须parse后按规范重编码并逐byte相等。Unknown kind/version/field fail
closed，历史locator不得由新版本重解释。

`ResourceSpec`在committed配置中把资源名称、ResourceIdentity、ordered configured sources、允许动态追加的source kind及materialization role绑定起来。身份分层固定为：

```toml
[prepare.resources.ovmf]
identity = "zero+resource:v1/file/v1?sha256=<64-lowercase-hex>&size=<canonical-decimal>"
dynamic_source_kinds = ["project", "file"]
materialization_role = "ovmf-cas-object"

[[prepare.resources.ovmf.sources]]
locator = "project:output/local-sources/OVMF_CODE_4M.fd"

[[prepare.resources.ovmf.sources]]
locator = "https://committed.example.invalid/OVMF_CODE_4M.fd"
```

Source element的locator可以使用首包closed scheme或未来经确认的typed scheme，但不能改变上方identity。List顺序是authority事实，不按文件存在性、网络环境或
source kind重新排序。

```text
ResourceIdentity             exact expected content
SourceListIdentity           ordered configured + authorized CLI candidate descriptors
ResolvedPreparePlanIdentity  resource + sources + policy + destination + implementation closure
AdmissionIdentity            plan + 256-bit operation nonce, frozen before first persistent effect
AttemptRequestIdentity       admission + workspace incarnation + durable sequence, frozen before worker start
AttemptPlanIdentity          full resolved plan + AttemptRequest envelope persisted in one slot
PrepareResultIdentity        AttemptPlan identity + complete terminal source observations/result
```

相同bytes经不同source取得仍产生同一ResourceIdentity和OutputIdentity；source增删、顺序或policy变化必须改变SourceList/Plan identity。

每层使用独立domain-separated canonical JSON record。`SourceDescriptor/v1`含origin=`CLI|CONFIG`、kind和exact canonical locator。`SourceList/v1`是本次invocation
唯一可执行的source election authority，完整保存按实际尝试顺序排列的全部descriptor record/identity；executor、plan摘要、source event、PrepareResult和recovery
只能按该record的index与顺序消费source，不得从其他字段重建、补充或重新排序。

`ActionSpec/v1`只含ResourceIdentity、committed ResourceSpec identity、dynamic source ceiling、materialization role、network/limit identity及
`SourceListIdentity`，不得再次内嵌configured source descriptor。`ResolvedPreparePlan/v1`含repository/profile/class、ActionSpec、唯一完整SourceList record、
effective policy、destination、project implementation closure、host runtime manifest和resource limits。Resolver必须验证唯一派生等式
`effective SourceList == authorized CLI descriptors in argv order || committed ResourceSpec descriptors in configured order`。CLI descriptor必须逐项满足dynamic ceiling；
configured descriptor必须逐byte来自同一ProjectImplementationClosure中的ResourceSpec。任何缺失、额外、重复投影、origin错配、顺序错配或
ActionSpec/SourceList identity不一致均在effect前fail closed。每层identity均为`SHA-256("Zero <Record Name> v1\0" || canonical-json)`；child canonical record
随parent plan以mode `0600`持久发布，verifier必须从leaf逐层重算并验证上述派生边。
首包`OutputIdentity`规范等于已验证`file/v1` ResourceIdentity；CAS path/mode属于materialization observation，不建立第二content identity。

Slot中的`plan.json`实际是sequence-bound `scaffold.prepare-attempt-plan.v1` envelope，closed字段为完整ResolvedPreparePlan record/identity、AdmissionIdentity、
workspace incarnation、attempt sequence和AttemptRequestIdentity；其domain-separated hash明确命名为`AttemptPlanIdentity`。Recovery必须验证
`slot == (sequence - 1) mod 16`、
同incarnation sequence在全部slot唯一、AttemptRequest可重算且result引用同一envelope。Plan-only slot只证明存在该exact plan record，不证明它是未完成attempt，也不证明
历史consumer未启动；retention删除中断可产生相同形态。

首包source kind闭集为`project`、`file`和`https`：`project`只能读取项目内canonical relative ordinary file，`file`可只读项目外显式ordinary file，`https`
只接受committed exact endpoint和network policy。OVMF首包的动态source ceiling只允许`project|file`；CLI不能动态新增HTTPS authority。Source descriptor不是
plugin URL handler；unknown/custom scheme拒绝。

Committed `dynamic_source_kinds`是对顶层用户的显式delegation：`project`授予项目root下满足grammar/path policy的read authority，`file`授予用户当前可读namespace中
任意满足grammar/type/no-write policy的absolute ordinary-file read authority。每个CLI exact locator是独立invocation authority input，必须在effect前完整展示、进入
SourceList/Plan identity并接受用户本次命令授权；CLI原argv本身是用户对exact locator的输入，plan/election output显示escaped canonical locator。它不是committed
blob，也不能被描述为不扩大实际path选择。该delegation只增加local read candidate，不授予write、
identity override、dynamic HTTPS、Release或后端取得authority。

Local locator byte grammar冻结为ASCII，其中`segment = 1*(ALPHA / DIGIT / "." / "_" / "-")`且segment不得恰为`.`或`..`：

```text
project-locator = "project:" segment *("/" segment)
file-locator    = "file:///" segment *("/" segment)
```

`file:///tmp/x`表示absolute `/tmp/x`，固定prefix中的三个slash不参与“重复separator”判断；`file:////tmp/x`、`file://host/tmp/x`、`project:/x`和
`project:a//b`均拒绝。总长不超过1024 bytes，并拒绝backslash、percent encoding、query、fragment、userinfo、control和非ASCII。Parser须canonical
re-encode后逐byte相等，并分别以anchored project fd或absolute root fd配合`openat2`解析；不得由通用URI库二次decode或normalize。

Election顺序固定为：先验证CAS reuse；需要取得时，按CLI出现顺序尝试全部prepended candidate，再按committed配置顺序尝试source。Source不存在、连接失败、
source-local timeout或candidate size/hash不匹配时记录typed attempt并在remaining deadline和policy允许时继续；malformed descriptor、unauthorized kind、path escape、
credential、source-count/length超限或其他authority violation拒绝整个invocation。首个验证为ResourceIdentity的candidate胜出；全部耗尽时按是否观察到错误content返回
`VERIFICATION_FAILED`或`ACQUISITION_FAILED`，不得选择“最接近”candidate。Aggregate safety优先级固定为`PUBLICATION_UNCERTAIN`、
`STAGING_CLEANUP_FAILED`、authority/protocol `REJECTED`、`INTERRUPTED`、`TIMEOUT`；这些都不存在时，只要
任一candidate产生bytes但identity不匹配即`FAIL/VERIFICATION_FAILED`，全部candidate都未产生可验证bytes才是`ERROR/ACQUISITION_FAILED`；逐source原因始终保留。

Extensibility只保留typed envelope，不授权通用provider registry。未来单文件library只能复用`file` blob identity形状，不能据此新增resource、consumer、
materialization或component/provenance authority；每个真实library仍须由其owner独立提案。Git submodule需要独立`git-commit` kind绑定object format、
commit OID和tree OID，并把remote、checkout destination和materialization policy留在identity之外。Archive member必须建模为container identity加bounded typed
extraction transform，不能藏在opaque `zip+https` handler中。Project-local venv/toolenv若未来写入上述managed root，Python interpreter、wheel set、lock、layout和
creation tool closure须另行提案；当前`scaffold-tool-environment.md`只授权候选层manual provisioning边界，不建立任何future Prepare kind/action。

## CLI与用户授权

显式入口为：

```sh
./scaffold prepare ovmf
./scaffold prepare ovmf --network-policy deny --add-source 'ovmf=file:///absolute/path/OVMF_CODE_4M.fd'
./scaffold prepare ovmf --add-source 'ovmf=project:output/local-sources/OVMF_CODE_4M.fd'
./scaffold plan prepare ovmf
```

依赖Prepare的顶层命令接受：

```text
--prepare-policy ensure|reuse|forbid
--network-policy allow-pinned|deny
--add-source <resource>=<typed-source-locator>   # repeatable, high-priority prepend
```

Normalized top-level invocation必须包含closed enum `invocation_policy_class`：

```text
explicit-prepare | interactive-auto | existing-manual | ci-offline | release
```

该class由唯一ProfileCatalog中的exact profile-to-class闭集拥有并进入plan identity，不从`CI`环境变量、TTY、名称模式或运行位置猜测。已确认package
冻结`qemu-integration=existing-manual`、`qemu-integration-auto-prepare=interactive-auto`、
`qemu-integration-auto-prepare-offline=ci-offline`和全部Release profile=`release`；CI需要OVMF consumer时必须显式选择该offline profile，
`prepare ovmf=explicit-prepare`。其余不声明Prepare依赖的现有Build/Check/Debug/Image/Matrix profile统一
`existing-manual`。Nested Image/Matrix/Debug节点不重新选择class或应用自身默认；整张执行图只使用top-level class，effective合法集合等于该class
集合与每个child显式降权约束的交集，空集时在plan阶段拒绝。Release作为top-level时全图只能使用`release`集合。

合法组合固定为：

| Class | 默认 | 合法显式组合 |
|---|---|---|
| `explicit-prepare` | `ensure+allow-pinned` | `ensure+allow-pinned`、`ensure+deny`、`reuse+deny` |
| `interactive-auto` | `ensure+allow-pinned` | `ensure+allow-pinned`、`ensure+deny`、`reuse+deny` |
| `existing-manual` | 不声明Prepare依赖 | 只允许`forbid+deny`；其他Prepare参数直接拒绝 |
| `ci-offline` | `reuse+deny` | `reuse+deny`、`ensure+deny`、`forbid+deny` |
| `release` | `reuse+deny` | `reuse+deny`、`forbid+deny` |

`--add-source`只在`ensure`下合法，并按ResourceSpec dynamic source ceiling验证。Resolver固定构造
`effective_sources = cli_candidates_in_argv_order || configured_sources_in_committed_order`；每次重复`--add-source`只按出现顺序追加到CLI segment，不得按“再次插到
索引0”反转顺序。它绝不设置或替换整个list，不覆盖identity，也不删除、遮蔽、重排或改写configured sources。首包没有`--source`或`--set-source`入口。
`reuse/forbid+--add-source`、`reuse/forbid+allow-pinned`和表外组合均在首个effect前拒绝。只给一个policy flag时，另一维先取class默认再验证。
`--add-source file|project`不会自动把network
policy降为`deny`：它只是优先candidate；后续configured HTTPS是否可尝试仍由effective network policy决定。

直接执行现有`qemu-integration`及其派生Debug profile时，只消费`scaffold.toml`声明的manual workspace path，不声明Prepare依赖，也不接受CAS或PrepareResult
fallback。`qemu-integration-auto-prepare`及`qemu-integration-auto-prepare-offline`只消费Prepare CAS output，不读取manual path；后者只改变top-level class，
不改变consumer edge或OutputIdentity。manual与Auto Debug input owner互斥，不能按文件存在性选择。

Release顶层resolver为每个实际消费OVMF的selected QEMU step构造唯一`ReleaseOvmfConsumerEdge/v1` projection；它不是nested Debug profile的manual edge。
该closed record绑定release profile identity、step ID、nested consumer profile identity、ResourceIdentity、materialization role、
`input_owner=release-readonly-cas`及effective `reuse+deny` policy，并以
`SHA-256("Zero Release OVMF Consumer Edge v1\0" || canonical-json)`形成identity，进入Release plan、nested RunSpec和result identity。形成该projection后必须移除
nested consumer的manual `ovmf_path` binding；同一resolved graph中出现manual与Release CAS owner、按存在性选择或任一fallback均在plan阶段拒绝。相同Debug profile
被直接执行时仍保持manual contract，不继承Release projection。

CI/Release class不能由CLI提升。Release resolver在任何step前拒绝`ensure`、`allow-pinned`、任意`--add-source`和nested policy提升；`--only`不绕过该规则。
普通`make`和`make build-run`不调用Scaffold。缺失OVMF时只能说明manual path要求，并可建议改用
`./scaffold debug qemu-integration-auto-prepare`；不得声称`./scaffold prepare ovmf`会填充Make使用的manual path。显式Prepare成功后摘要还可给出
`make build-run OVMF_PATH='<verified-project-relative-CAS-path>'`，作为用户主动选择的非权威manual handoff；Make不拥有PrepareResult、sealed snapshot或Release证据。

## Plan与结果

`plan prepare`和`plan <consumer>`与真实命令共享同一typed参数schema和resolver，接受全部会改变identity、依赖或effect的参数；纯view参数不进入
identity。单独运行的plan只是stdout preview，不授权后续执行。任何包含Prepare edge且含exact local locator的plan preview不得由Scaffold主动创建或更新
`output/scaffold-plans/`、managed workspace或其他持久文件，也不得重开调用者输出path；exact locator只作为escaped bytes写入调用者委托的fd `1|2`。调用者可将该
fd指向持久文件、日志代理或CI collector，因此本契约不声称locator只存在于process lifetime，也不承诺调用者侧保密。实际执行重新resolve并在首个
effect前打印本次plan摘要；随后executor只消费该immutable `ResolvedPreparePlan`，不重新读取配置。

摘要至少展示：

- top-level class和effective prepare/network policy。
- committed authority snapshot、profile/action identity和canonical ResourceIdentity locator。
- CAS reuse position、按实际election顺序编号的CLI/configured source kind、escaped canonical locator与descriptor identity、DNS/TLS policy identity。
- managed root、fixed staging slot和final CAS object。
- local candidate显示escaped canonical locator；ResolvedPreparePlan/result record file以`0600`私有保存且所在目录不宽于`0700`，用户必须把其中absolute path视为
  sensitive workspace evidence。
- consumer edge、是否会联网、当前reuse判断和资源上限。

结果schema固定为`scaffold.prepare-result.v1`：

```text
resolved_prepare_plan_identity
action_spec_identity
operation_nonce
admission_identity
workspace_incarnation
attempt_sequence
attempt_request_identity
attempt_plan_identity
prepare_result_identity
resource_identity
source_list_identity
status
resolution
output_identity or null
selected_source = CAS|source_index|null
source_attempts[]
final_disposition = ABSENT|VALID|UNCERTAIN
staging_disposition = ABSENT|RETAINED|UNCERTAIN
quarantine_disposition = ABSENT|RETAINED|UNCERTAIN
consumer_allowed
failed_stage / reason_code
network_attempted / bytes_received
safe_to_retry
suggestion_kind = RETRY|null
```

`Admission`使用独立domain绑定ResolvedPreparePlan identity和256-bit operation nonce。`AttemptRequest`使用`scaffold.prepare-attempt-request.v1` canonical JSON，
closed字段只有domain/schema、AdmissionIdentity、ResolvedPreparePlanIdentity、ActionSpecIdentity、workspace incarnation和canonical uint64 sequence；
`attempt_request_identity = SHA-256("Zero Prepare Attempt Request v1\0" || canonical-json)`。
AttemptPlanIdentity再绑定full ResolvedPreparePlan record与AttemptRequestIdentity。`prepare_result_identity`绑定AttemptPlanIdentity并对其余closed result字段
canonical JSON（完全省略该字段）计算SHA-256，使用独立domain separator。Verifier必须逐层重算ResolvedPreparePlan、Admission、AttemptRequest、AttemptPlan及
PrepareResult identity；插入result identity后的最终编码不递归参与自身hash。

首包合法终态为：

| Status | Resolution | 含义 |
|---|---|---|
| `PASS` | `REUSED` | 既有CAS object重新验证成功 |
| `PASS` | `PUBLISHED` | 本attempt取得并发布成功 |
| `FAIL` | `VERIFICATION_FAILED` | type/size/hash不匹配，确定无final object publication |
| `ERROR` | `UNSATISFIED` | `reuse`时final object缺失或无效 |
| `ERROR` | `REJECTED` | policy、authority、path、platform、space或protocol拒绝 |
| `ERROR` | `ACQUISITION_FAILED` | DNS/TLS/HTTP/local read失败且worker已停止、确定无final publication |
| `ERROR` | `STAGING_CLEANUP_FAILED` | staging close/unlink/directory fsync失败；停止election且禁止publication |
| `ERROR` | `PUBLICATION_UNCERTAIN` | rename后durability/readback或quarantine reconciliation失败，禁止consumer |
| `TIMEOUT` | `NO_PUBLICATION` | worker已kill/wait且final object不存在 |
| `INTERRUPTED` | `NO_PUBLICATION` | worker已kill/wait且final object不存在 |
| `TIMEOUT|INTERRUPTED` | `OBJECT_AVAILABLE` | worker已停止，final object经独立readback有效；本invocation不继续consumer |

Disposition是Supervisor在持锁terminal readback后的closed postcondition，不是由status猜测：`ABSENT`要求anchored absence加parent sync/readback，`VALID`要求完整
ResourceIdentity验证，`RETAINED`要求ordinary fixed-slot object及parent sync/readback，`UNCERTAIN`表示无法证明。合法terminal矩阵为：

| Resolution family | Final | Staging | Quarantine | `consumer_allowed` | `safe_to_retry` |
|---|---|---|---|---|---|
| `REUSED|PUBLISHED` | `VALID` | `ABSENT` | `ABSENT` | true | false |
| `VERIFICATION_FAILED|ACQUISITION_FAILED|NO_PUBLICATION` | `ABSENT` | `ABSENT` | `ABSENT|RETAINED` | false | 仅全部disposition非`UNCERTAIN` |
| `OBJECT_AVAILABLE` | `VALID` | `ABSENT` | `ABSENT` | false | true，仅建议新`reuse` |
| `STAGING_CLEANUP_FAILED` | `ABSENT|VALID` | `RETAINED|UNCERTAIN` | `ABSENT|RETAINED|UNCERTAIN` | false | false |
| `PUBLICATION_UNCERTAIN` | `ABSENT|VALID|UNCERTAIN` | `ABSENT|RETAINED|UNCERTAIN` | `ABSENT|RETAINED|UNCERTAIN` | false | false |
| `UNSATISFIED` | `ABSENT` | `ABSENT` | `ABSENT|RETAINED` | false | false |
| `REJECTED` | `ABSENT|VALID` | `ABSENT` | `ABSENT|RETAINED` | false | false |

`UNSATISFIED`只允许reason=`REUSE_OBJECT_MISSING|REUSE_OBJECT_INVALID`；`REJECTED`只允许closed
`POLICY|AUTHORITY|PATH|PLATFORM|LIMIT|SPACE|PROTOCOL` reason。若readback产生任一`UNCERTAIN`，必须提升为`PUBLICATION_UNCERTAIN`，不能保留这两类。
任何未列tuple非法；result encoder必须从disposition和closed reason机械导出`consumer_allowed/safe_to_retry`并拒绝调用者自报。

顶层command result使用独立top-level disposition，其中`UNOBSERVED`表示本命令没有authority安全观察该slot；另记录
`attempt_plan_record_disposition`和`prepare_result_record_disposition = ABSENT|PUBLISHED|UNCERTAIN`：

| Top-level reason | Final/Staging/Quarantine | Plan/Result record | `workspace_effect` | `safe_to_retry` |
|---|---|---|---|---|
| pre-plan rejection | `UNOBSERVED/UNOBSERVED/UNOBSERVED` | `ABSENT/ABSENT` | false | false |
| `LOCK_BUSY|NOT_STARTED` before managed effect | `UNOBSERVED/UNOBSERVED/UNOBSERVED` | `ABSENT/ABSENT` | false | true |
| init/state `NOT_STARTED` after effect | 每项`UNOBSERVED|UNCERTAIN`，能证明时可用Prepare enum | `ABSENT/ABSENT` | accurate bool | false |
| AttemptPlan definitely unpublished | 按已完成readback | `ABSENT/ABSENT` | true | false |
| AttemptPlan publication uncertain | 按已完成readback | `UNCERTAIN/ABSENT` | true | false |
| PrepareResult definitely unpublished | 必须复制intended result exact tuple | `PUBLISHED/ABSENT` | true | 仅`VALID/ABSENT/ABSENT`时true |
| PrepareResult publication uncertain | 必须复制intended result exact tuple | `PUBLISHED/UNCERTAIN` | true | false |

全部top-level terminal的`consumer_allowed=false`。Encoder机械验证该表；无法证明的字段必须是`UNOBSERVED|UNCERTAIN`，不得猜成`ABSENT`，且record
disposition为`UNCERTAIN`时只能在下一invocation持锁reconciliation后提升为`PUBLISHED|ABSENT`。

`suggestion_kind`是closed enum。只有`safe_to_retry=true`时记录`RETRY`，但persistent result不保存或生成argv；所有CLI `project|file` candidate都不能在
不保存locator时精确重建。`OBJECT_AVAILABLE`只表示新的`reuse` invocation可能成功。首包没有query CLI、unknown-commit result或第二恢复入口；无法安全建议时
字段为`null`。

Profile/class/policy/path拒绝若发生在`ResolvedPreparePlan`形成前，只进入顶层command result，不发布`PrepareResult`。其closed字段固定包含`status=ERROR`、
`reason_code`、requested transaction/profile/resource、requested prepare/network policy、resolved class、effective prepare/network policy、
`network_attempted=false`和`workspace_effect=false`。Requested optional policy未提供时为`null`；profile/resource尚未成功解析时，`resolved_class`及无法导出的
effective policy必须为`null`，不得猜测默认值。Pre-plan `reason_code`闭集为`MALFORMED_ARGUMENT|UNSUPPORTED_ARGUMENT|UNKNOWN_PROFILE|UNKNOWN_RESOURCE|POLICY_COMBINATION_REJECTED|SOURCE_DESCRIPTOR_REJECTED|LIMIT_EXCEEDED|AUTHORITY_INPUT_UNAVAILABLE`。
CLI parser、phase-zero launcher和resolver必须使用同一schema。它们先完成全量无effect structural scan，再从观察到的错误中只选择固定最高优先级reason：
`MALFORMED_ARGUMENT > UNSUPPORTED_ARGUMENT > LIMIT_EXCEEDED > UNKNOWN_PROFILE > UNKNOWN_RESOURCE > SOURCE_DESCRIPTOR_REJECTED > POLICY_COMBINATION_REJECTED > AUTHORITY_INPUT_UNAVAILABLE`；
同reason内选择argv中最早字段，非argv authority input按canonical field order选择。不得因组件调用顺序改变reason，也不得输出raw argv、exception或library error作为
权威错误。
Plan形成后即冻结`resolved_prepare_plan_identity`和`action_spec_identity`，随后在任何managed effect前冻结operation nonce/AdmissionIdentity；取得OFD lock并durable分配
sequence后、首个source worker启动前才冻结
`attempt_request_identity`，实际source observation只能进入terminal `PrepareResultIdentity`。未取得OFD lock的loser只返回绑定AdmissionIdentity的顶层typed
`LOCK_BUSY|NOT_STARTED` command result，不属于上表`PrepareResult`终态且不触碰attempt sequence/result temp/retention；取得lock并分配sequence后的admission
refusal才可发布字段完整的action result。Plan后但AttemptRequest冻结前的managed-root/state initialization、lock和state temp/write/fsync/readback失败只形成
绑定AdmissionIdentity的顶层`NOT_STARTED` result，并准确记录`workspace_effect`及reason；不得伪造不完整PrepareResult。

每个source attempt结束后打印一行bounded election event，固定包含resource、index、origin=`CLI|CONFIG`、kind、descriptor identity、terminal status、closed reason、
`verification=MATCH|SIZE_MISMATCH|HASH_MISMATCH|NOT_APPLICABLE`及`decision=SELECTED|CONTINUE|STOP`；产生candidate bytes时同时显示bounded observed size和完整固定
长度digest。Worker `CANDIDATE_COMPLETE/OK`不能替代Supervisor verification结果。选中后打印`selected_source`、selected origin/kind/index、
`REUSED|PUBLISHED`、network_attempted和PrepareResult identity。

首包非Release自动编排只适用于`qemu-integration-auto-prepare`和`qemu-integration-auto-prepare-offline`。顶层resolver必须在该Auto Debug consumer启动前打印并
持久化完整election result。PrepareResult仍在exclusive OVMF lock内完成directory `fsync`和anchored readback后，Supervisor必须将readback验证为本次
AttemptPlan/PrepareResult identity的exact canonical bytes复制到有界private immutable memory buffer，并由top-level接管该buffer的唯一生命周期；完成该接管后才可
释放OFD lock。Debug-owned immutable input-evidence attachment只能从这两个buffer写入，不得在unlock后按slot path重开或组合plan/result；完成file/parent `fsync`及
readback后才允许consumer启动。Buffer保留到attachment atomic publication及readback完成；此前崩溃时consumer尚未启动，后续slot轮转不得影响已接管bytes。
Consumer result引用该attachment identity、ResourceIdentity、OutputIdentity和sealed snapshot observation；attachment只是可逐层重算的证据副本，不重新解释source
election authority。Prepare 16-slot pair因此可独立轮转；若复制中断，consumer按不变量尚未启动，不存在长期引用。
CAS命中明确记录`selected_source=CAS`和`external_sources_attempted=0`。显式Prepare另打印上述Make handoff命令，但该纯view字段不进入
identity或权威result。

`--output live|on-failure|quiet`只控制consumer及受控tool的raw/live stream，不控制Prepare authority view。三种模式都必须立即显示bounded pre-effect plan摘要、
每条source election event、最终Prepare摘要和result path；`on-failure`不得把pre-effect摘要延迟到effect之后，`quiet`不得隐藏它们。Exact local locator只出现在
escaped pre-effect plan摘要和private ResolvedPreparePlan中；terminal election event只用index和descriptor identity引用该source。

Attachment schema固定为`scaffold.prepare-input-evidence.v1`目录，成员恰为`attempt-plan.json`和`prepare-result.json`及一个manifest；manifest含schema、两个
member length/SHA-256、AttemptRequest/PrepareResult identity，attachment identity为
`SHA-256("Zero Prepare Input Evidence v1\0" || canonical-manifest)`。Attachment写入前，top-level必须先以本文durable mkdir协议发布并readback consumer result root
及全部新建祖先；当前`make_result_dir`式裸`mkdir`不构成该前置条件。随后在该durable result root内使用fixed temp directory写入成员、逐file `fsync`、manifest
write/`fsync`、atomic rename、result root `fsync`并anchored readback。Result root或attachment任一步durability/readback失败都禁止consumer；attachment内部parent
`fsync`不得替代result root自身目录项在其parent中的durable publication。Attachment与consumer result由其现有retention owner成对保留，不能只删成员
或把半复制temp解释为evidence。Attachment一旦published，无论consumer是否产生terminal result都由现有consumer run retention owner保留，Prepare slot轮转不得
删除它。Attachment readback完成后，top-level只调用对应named Auto Debug transaction；该调用边界之后的process launch、generation、pidfd、terminal、
restart和crash recovery继续由对应现行transaction owner负责，本契约不创建第二套launch state machine或提升现有`DebugSession`成熟度。首包auto profile不提供
Prepare-owned restart；top-level/consumer崩溃后的旧process风险保持`status/current.md`已记录的现有边界，必须由独立DebugSession lifecycle工作闭合。

## Authority输入与网络闭包

Authority closure明确分为三个互不冒充的层次：

1. `ProjectImplementationClosure/v1`是唯一受审项目实现owner，绑定当前顶层invocation冻结的committed commit/tree，以及ProfileCatalog class映射、consumer edge、
   ResourceSpec、source descriptor、destination role、HTTP/DNS/TLS policy、资源上限、resolver/executor/schema/validator和受控项目native helper的exact blob identity。
   这些对象必须逐blob来自该commit，不得存在staged/unstaged差异、untracked shadow input、replace-ref解释或验证后worktree path reopen。
2. `HostRuntimeManifest/v1`是本次invocation对显式host TCB的唯一canonical observation，绑定phase-zero launcher、persistent system-Git object reader、Python
   interpreter、lock-free broker及source-specific worker template中已经实际映射/初始化的标准库、extension、dynamic loader、transitive shared-library closure、
   TLS provider、DNS/TLS runtime和受控native runtime的absolute path、file identity、SHA-256、executable/build identity、mapping protection及适用只读配置snapshot。
   它不是项目policy owner，也不能把host bytes描述为来自selected commit。
3. Host kernel、filesystem、process/descriptor语义、system call实现和用户选择执行的phase-zero launcher属于明确host TCB。该信任不允许省略
   `HostRuntimeManifest`，也不允许host runtime产生新的profile、source、destination或network policy。

`ResolvedPreparePlan/v1`必须同时绑定`ProjectImplementationClosureIdentity`和`HostRuntimeManifestIdentity`。Committed host-runtime policy拥有允许的runtime kind、
最低版本、required feature和closure grammar；actual manifest只提供本次观测。顺序固定为：phase-zero先启动isolated persistent Git batch reader读取并验证project blobs；
resolver据此确定closed runtime policy；随后在没有managed/network/source effect时创建最终会复用的broker及`project|file`、DNS transport、TLS/HTTP worker template，加载并
初始化全部允许module/library/provider；Supervisor通过pidfd、anchored `/proc/<pid>/maps`/fd inventory或等价机制观察各persistent process的实际mapping/identity，冻结
HostRuntimeManifest后才形成ResolvedPreparePlan。后续worker只能由对应template无`exec`派生，禁止新增dynamic import、`dlopen`、executable file-backed `mmap`或
未列配置open；Git object读取只能继续使用已观察的同一persistent reader。任一required executable/library/config缺失、identity无法取得、mapping变化、template派生后
新增runtime byte或closure不完整时，在managed effect前或attempt继续前fail closed。普通CLI参数只是committed ceiling内selector；`--add-source`只是ResourceSpec明确
delegation内的exact invocation-owned local-read authority。

完整Release/receipt继续要求tracked index/worktree clean。其他class允许无关dirty源码，但ProjectImplementationClosure中的path必须逐blob匹配冻结commit，顶层result
另绑定实际repository/content dirty identity。该snapshot在本invocation内不可撤回；同步撤销需要未来独立generation/fence，不能靠connect前重读live `HEAD`。

首个实现必须替换当前直接import worktree module的入口。Phase-zero launcher以`python -I -B -S`或更小的等价bootstrap运行，使用environment allowlist，禁止bytecode、
site customization、preload、runtime tracing、credential/proxy和能够触发外部write/import/link的ambient变量。它使用绑定absolute executable identity的persistent
system Git batch reader从anchored repository/`.git` fd读取selected commit中的closed project bytes，验证后通过private fd或sealed memfd loader执行，禁止按worktree
path重开；全部后续runtime mapping按上款template/manifest顺序冻结。

Git bootstrap必须清空`GIT_DIR`、`GIT_WORK_TREE`、`GIT_OBJECT_DIRECTORY`、alternate object、replace、config、hooks、credential、trace及discovery相关environment，
禁用system/global config并拒绝repository alternates、partial clone和promisor配置；设置并验证`GIT_NO_LAZY_FETCH=1`，缺失object直接fail closed，禁止object读取触发
network或写`.git/objects`。每次读取绑定预先冻结的repository identity、exact commit/tree/blob OID和`--no-replace-objects`。验证managed root前不得创建
Prepare-owned temp/cache/log；之后全部Prepare-owned temp/cache/result写入managed root。

本契约不抵抗恶意同UID进程替换launcher、修改运行进程或执行`ptrace`/process injection；需要该隔离时必须使用仓外认证bootstrap和独立OS principal。

Resolver一次性读取anchored committed blobs并构造`ResolvedPreparePlan`。Network policy使用首包唯一committed owner
`scaffold.prepare-network-policy.v1`，固定：

- Canonical URL byte grammar：`https`、lowercase IDNA ASCII hostname、显式port、规范化absolute path、空query；拒绝userinfo、fragment、IP literal、
  control、反斜杠、encoded dot/path separator及歧义路径。
- Supervisor是network policy和connect authorization的唯一terminal owner；broker只执行Supervisor从immutable plan签发的typed socket request，不拥有source
  election、redirect、fallback或endpoint扩张policy。
- 每次DNS query前，Supervisor创建一个fixed bounded `MFD_ALLOW_SEALING` transcript memfd并保留owner fd；broker为DNS创建只连接committed resolver endpoint的
  UDP/TCP socket，再把connected socket和transcript的单一worker duplicate交给独立DNS transport worker。该worker不得调用`socket`、`connect`、`bind`、
  `listen`、`accept`或向带地址的`sendto`，也不解释address authority；它只能发送Supervisor提供的canonical query，把恰好一个bounded raw response从offset 0写入
  transcript，并返回绑定transcript length/SHA-256的closed terminal。
- DNS transport worker退出后，broker必须关闭全部socket/transcript duplicate并发送`DNS_TRANSCRIPT_FD_RELEASED`；Supervisor完成wait并证明无其他writer后，对
  transcript施加/readback `F_SEAL_WRITE|F_SEAL_GROW|F_SEAL_SHRINK|F_SEAL_SEAL`，再从同一memfd独立验证transaction ID、question、response framing、name
  compression、answer type/count和canonical sockaddr集合。Terminal digest只用于绑定raw transcript，不能代替Supervisor parse；不接受worker自报地址作为connect
  authority。只有该validator产生并通过public/private规则的exact sockaddr才可进入typed connect request。Transcript在本source terminal完成后关闭，不持久化。
- Broker连接Supervisor授权的exact sockaddr并核对connected peer，再把connected stream fd交给TLS/HTTP worker。TLS/HTTP worker不得创建、连接、重连或解析第二
  hostname，不得使用proxy、redirect、fallback resolver或ambient trust配置。
- `project|file` worker不接收network fd，seccomp必须拒绝全部network socket syscall；effective network policy为`deny`时整个broker不得创建DNS或HTTP socket。
- TLS固定最低版本、验证时间策略、SNI/hostname、cipher/profile、library/runtime identity和显式只读trust-root snapshot hash；禁止default trust fallback、
  session resumption、0-RTT、renegotiation和post-handshake authentication。
- HTTP固定无body `GET`、canonical Host、closed header集合、`Accept-Encoding: identity`、无auth/cookie/content decoding；首包拒绝全部redirect。
- 所有worker进入sandbox后禁止`fork`、`vfork`、`clone`、`clone3`、`execve`、`execveat`、fd passing及打开任意write-capable path。Worker只拥有本source明确列出的
  staging/source/connected-socket/DNS-transcript/status fd；unknown syscall、fd或protocol transition fail closed。

ResourceIdentity在effect前冻结exact size/SHA-256，不能从任一source响应、同源sidecar checksum或redirect metadata导出。Hash只证明bytes匹配reviewed
identity，不证明上游真实性、可重建性或许可证闭合。首片`source_provenance_status`固定为`UNPROVEN`，不接受裸
`VERIFIED_BY_SEPARATE_OWNER`投影。

## Local Source

`project:`和`file:` candidate都必须一次性安全打开并`fstat`确认为有界普通文件，拒绝FIFO/device/socket/procfs和动态伪文件。`project:`必须从anchored
project fd使用`openat2(RESOLVE_BENEATH|RESOLVE_NO_MAGICLINKS|RESOLVE_NO_SYMLINKS)`语义解析，全面拒绝中间/final symlink和escape；`file:`从absolute root fd使用
locator固定去掉`file:///`prefix后作为root-relative path，以`openat2(RESOLVE_IN_ROOT|RESOLVE_NO_MAGICLINKS|RESOLVE_NO_SYMLINKS)`解析并同样拒绝symlink。
`project:`另使用`RESOLVE_NO_XDEV`拒绝bind/submount escape；`file:`允许跨mount，但open后必须验证实际mount/filesystem满足source allowlist和no-write/noatime policy。
普通`open(..., O_NOFOLLOW)`不能作为等价fallback；平台缺少所需语义时fail closed。
`file:`可读取项目外路径，但不得在其filesystem主动写入任何状态。
为兑现该保证，外部`file:`必须在verified read-only/noatime mount或以`O_NOATIME`成功打开；权限、filesystem或mount observation无法证明不会更新atime时fail closed。
实现只从同一fd有界复制/hash到managed staging，禁止先`stat`再按路径重开。Plan持久保存exact locator及descriptor identity；terminal source observation绑定
source fd的device/inode/type/size，PrepareResult按source index引用plan record。Candidate验证失败不得修改、删除或quarantine原source，只处理managed staging。

## Publication与恢复

首包不建立通用cache manager。Managed root固定为项目内`output/scaffold-workspace/prepare/`；`ovmf` ActionSpec拥有固定且有界的：

```text
lock/ovmf.lock
state/ovmf-state
state/ovmf-state.init.tmp
state/ovmf-state.update.tmp
staging/ovmf.part
objects/sha256/<expected-hash>
quarantine/ovmf.corrupt
records/00..15/plan.json
records/00..15/result.json
records/plan.tmp
records/result.tmp
```

因此同一时刻只有一个OVMF attempt，崩溃最多遗留一个fixed staging file、两个职责分离的fixed state temp、一个fixed quarantine slot和两个fixed record temp，不需要多action journal、全局quota ledger、GC或
mutable projection。

Managed root从可信workspace boundary向下验证：root-owned只读祖先可以接受；第一个euid-owned可写边界及其下全部节点必须由expected euid拥有、
不得group/other writable或由ACL授予其他principal写权限、不得含symlink或跨mount逃逸。Managed目录mode不宽于`0700`，file/lock/result不宽于
`0600`并readback。只支持经过allowlist确认rename/fsync语义的本地filesystem。

任何managed directory不存在时必须使用同一anchored fd链执行durable mkdir：`mkdirat`成功或并发`EEXIST`后打开并验证新目录的owner、mode、type、mount和非symlink
事实；随后`fsync`新目录，并从其直接parent开始逐级`fsync`到首个执行前已证明durable的祖先，每一级都完成anchored readback后才可创建更深层持久对象。新建
`output/`、managed root、`prepare/`及其固定子目录均适用该协议。只同步新目录内部或最终file的直接parent，不足以发布新建祖先目录项。

ResolvedPreparePlan形成后、任何managed-root create/state/temp/quarantine/cleanup effect前，Supervisor以kernel `getrandom`生成256-bit operation nonce并冻结
AdmissionIdentity；所有request前顶层result都绑定它。若canonical project `output/` absent，Supervisor只允许以anchored `mkdir`创建该目录；并发`EEXIST`后
重新验证owner/mode/type。随后取得`output/.scaffold-workspace-init.lock` exclusive OFD lock，再创建/恢复root：root absent或empty
可初始化；state缺失时允许存在的内容仅为mode/owner正确且为空的canonical directory prefix，其他file/object/quarantine/record一律`STATE_LOST`；仅有canonical
`ovmf-state.init.tmp`时验证并完成rename/fsync；valid state存在时init owner不读取、删除或修复`ovmf-state.update.tmp`及records。Invalid init temp/state或
incarnation冲突为`STATE_LOST`。初始化生成256-bit workspace incarnation并以canonical `state/ovmf-state` record
`{schema, incarnation, next_sequence=1}`通过init temp + atomic replace + file/parent `fsync`发布。Init owner还必须创建或验证永久`lock/ovmf.lock` inode，
固定owner/mode/type并`fsync(lock parent)`、anchored readback；完成后才释放init lock。正常Prepare/Release只能无创建地open该exact inode。
Init lock和OVMF lock统一使用Linux OFD byte-range contract：`l_whence=SEEK_SET`、`l_start=0`、`l_len=0`。Init和Prepare使用`F_WRLCK`，Release使用
`F_RDLCK`；Prepare/Release必须打开并验证同一个永久`lock/ovmf.lock` inode，禁止按不同range、不同inode或POSIX process lock替代配对。Init lock在自己的inode上
使用相同range的exclusive OFD lock。

有界等待只使用`F_OFD_SETLK`非阻塞尝试和一次冻结的monotonic absolute deadline；`EACCES|EAGAIN`在deadline内按有界退避重试，signal/terminal latch立即停止，
禁止使用没有独立可证明上限的`F_OFD_SETLKW`。只有成功取得完整range后才建立lock ownership；deadline到达且从未取得lock时返回`TIMEOUT/NOT_STARTED`，显式
不等待或预算内确定busy时返回`ERROR/LOCK_BUSY`。Loser不得分配sequence、清理temp、轮转slot或执行任何managed write。
Init lock与OVMF lock永不同时持有，前者只拥有目录/首次state/lock初始化，正常state update及record recovery只由后者拥有。每次request在OVMF OFD lock内把当前`next_sequence`分配给AttemptRequest，并原子发布
incremented state；崩溃可跳号，同一incarnation内不复用。AttemptRequest同时绑定operation nonce，因此普通state rollback/copy不会仅凭重复sequence重用identity；
对连kernel RNG state一起复制的VM/filesystem snapshot clone不作跨clone全局唯一承诺，此类clone必须作为独立workspace authority domain记录。

除Release只读路径外，Supervisor只使用上述在ResolvedPreparePlan前已创建、已进入HostRuntimeManifest且尚未获得任何managed/network/source fd的lock-free
acquisition broker/template closure；在再次验证其pidfd、mapping/fd inventory及parent-death状态后，Supervisor才打开并取得唯一OFD lock，跨source worker lifetime、
timeout kill/wait、terminal readback和result publication持续持有同一
open-file-description。Broker及其worker从未继承这些fd，只能随后接收source/staging/control fd，且不得重开managed path。其他invocation有界等待，未启动source attempt时只返回`ERROR/LOCK_BUSY`或
`TIMEOUT/NOT_STARTED`。开始前在锁内：

全部managed lock fd从首次open起必须设置并readback `FD_CLOEXEC`；任何dup同样立即设置`FD_CLOEXEC`，且lock fd/open-file-description不得通过broker协议、
SCM_RIGHTS、`pass_fds`或其他handoff进入child。所有spawn使用closed exact pass-fd allowlist并关闭其余fd，lock fd永不属于该集合。非Release Prepare在
PrepareResult完成readback及immutable evidence buffer接管后，必须在启动任何post-Prepare helper或consumer前对同一open-file-description成功执行`F_UNLCK`并关闭
Supervisor持有的全部引用；任一步无法证明时禁止consumer。Release在sealed memfd完成验证和seal readback后、启动接收该memfd的helper前执行相同释放。正常释放
线性化于成功`F_UNLCK`；Supervisor异常死亡只依赖最后一个同description引用关闭，因此“Supervisor退出即释放lock authority”成立的前提是上述零继承、零泄漏不变量。

1. Reconcile normal state/record closure：`ovmf-state.update.tmp` absent时使用current state；若它是same-incarnation且`next_sequence`恰为state+1的valid record，
   完成rename/fsync，否则`STATE_LOST`。扫描16个slot并验证AttemptPlan incarnation、slot congruence及sequence唯一性；若state
   `next_sequence <= max_attempt_sequence`，原子推进到`max+1`，overflow/conflict拒绝。随后分配current sequence并通过update temp + atomic replace +
   file/parent `fsync`发布incremented state；成功后冻结AttemptRequestIdentity。任一state recovery/write/readback失败只形成绑定AdmissionIdentity的顶层
   `NOT_STARTED`，不发布PrepareResult。
2. Reconcile fixed record namespace：删除/`fsync`两个record temp；每个result必须与同slot plan共同存在、canonical parse并逐层重算identity。Valid plan-only slot
   可能是result尚未提交的incomplete attempt，也可能是旧terminal pair在retention期间已删除result、尚未删除plan时崩溃形成的residue；两者均不是PrepareResult，
   但不得据此推导旧consumer从未启动或已经terminal，也不得补启动consumer。非target slot可原样保留；target slot复用时幂等删除剩余plan并同步parent后才可发布
   新plan。Rename已完成但先前
   directory `fsync`失败的valid pair通过本次`fsync(records parent)`成为late-reconciled published pair，result-without-plan、invalid或conflicting entry为
   `PUBLICATION_UNCERTAIN`。Target slot固定为`(sequence - 1) mod 16`；复用前按result后plan顺序幂等删除旧pair并`fsync`；任一步失败停止当前attempt且不得发布
   本次plan。删除result后崩溃产生的plan-only residue按上款解释。随后才将本次不超过32768 bytes的
   AttemptPlan envelope通过global fixed temp atomic发布到slot并`fsync`。Rename前失败是AttemptPlan definitely unpublished；rename后parent `fsync`/readback失败是
   AttemptPlan publication uncertain。两者都形成对应top-level result且不继续其他effect。
3. 在reuse或acquisition前reconcile fixed-slot legal-state matrix；quarantine只能absent或expected-euid-owned ordinary evidence file，其他type直接
   `PUBLICATION_UNCERTAIN`。Final valid时同步/readback object parent并记录可选historical quarantine；final absent且quarantine absent时继续；final absent且
   quarantine为ordinary evidence file时分别同步/readback object/quarantine parent后继续；final corrupt且quarantine absent时以`RENAME_NOREPLACE`隔离并同步/readback
   两个parent；final corrupt且quarantine已占用时先同步/readback旧quarantine、unlink并`fsync`其parent，再隔离当前final。任一unknown type、tuple、同步或
   readback失败都是`PUBLICATION_UNCERTAIN`，不得启动source。
4. Close、unlink任何fixed staging residue并`fsync(staging parent)`；任一步失败返回`STAGING_CLEANUP_FAILED` PrepareResult。
5. 证明fixed worst-case bytes/inodes和terminal result emergency空间；失败返回`REJECTED/SPACE_UNAVAILABLE`。
6. Quarantine是bounded diagnostic evidence而非authority record：步骤3观察到的historical quarantine在记录observation后unlink并`fsync`其parent，才允许reuse或
   acquisition；本invocation刚隔离的corrupt final保留到replacement成功发布/readback后再清除。任一清除失败提升为`PUBLICATION_UNCERTAIN`。
7. 若步骤3已证明final valid，发布`REUSED` result；否则开始source election。

Supervisor按ResolvedPreparePlan中的immutable election顺序驱动broker。每项开始前，Supervisor先在本invocation内存状态线性化记录`SOURCE_STARTED(index)`，再向broker发送该source及
唯一staging fd；broker创建不持有publication authority的restricted source worker并返回一个closed `SOURCE_TERMINAL(index,status,reason,observation)`。
Broker把staging fd交给child后必须关闭自身及临时duplicate并发送`STAGING_FD_RELEASED(index, child_identity)`；未收到该ack时Supervisor不得接受terminal或
publication。只有matching child已exit/wait且broker确认不再持有该source任何staging fd，Supervisor才可验证/rename staging，保证CAS发布后没有存活writer。
Supervisor是terminal唯一接受/线性化owner：control send/read失败、malformed/duplicate/out-of-order terminal、worker异常退出或terminal后未按协议退出，都必须
stop/kill/wait/drain，并在没有恰好一个有效terminal时合成唯一`PROTOCOL_FAILED|WORKER_TERMINATED|TIMEOUT|INTERRUPTED` terminal。未started source没有attempt
record。每个candidate前确认并清空fixed staging；source-local失败后
close、unlink并`fsync`staging parent，任一步失败立即`STAGING_CLEANUP_FAILED`，不得fallback。Worker只写传入的staging fd，绝不拥有publication path authority或
修改source。Worker成功退出后由Supervisor独立验证type/size/hash；首个成功candidate由Supervisor进入publication，durability顺序固定为：

`SOURCE_TERMINAL` wire schema固定为4-byte big-endian length加canonical JSON，frame最大1024 bytes且control channel只能出现一个frame后EOF。Common closed字段为
schema、index、kind、outcome=`CANDIDATE_COMPLETE|UNAVAILABLE|SOURCE_TIMEOUT|SOURCE_ERROR`、reason、observation_stage和bytes_observed。Reason闭集为
`OK|NOT_FOUND|OPEN_DENIED|TYPE_REJECTED|READ_FAILED|DNS_FAILED|CONNECT_FAILED|TLS_FAILED|HTTP_STATUS|RESPONSE_LIMIT|SOURCE_DEADLINE`。
`project|file`在尚未open时stage=`NONE`且禁止local/network union；open后stage=`LOCAL`并必须含device/inode/type/observed_size、禁止network union。
`https` stage只能按`NONE->DNS->CONNECTED->TLS->HTTP->BODY`前进，并要求恰好包含截至该stage可用的DNS digest/count、peer class、TLS enum/cert hash、
HTTP status/header digest和delivered bytes，禁止未来stage字段。`CANDIDATE_COMPLETE`必须是`LOCAL|BODY`、reason=`OK`且worker exit 0；其他outcome与reason/stage
组合由closed表验证。Supervisor只在收到一个完整合法frame、EOF及matching child exit后接受terminal；截断、超长、额外frame、字段错配或terminal后挂起都走上述
`PROTOCOL_FAILED`收敛。Supervisor随后独立计算candidate size/hash和`MATCH|SIZE_MISMATCH|HASH_MISMATCH` verification observation。

Closed outcome decision table为：

| Outcome | 合法reason/stage | Cleanup后动作（无latched signal/global timeout） |
|---|---|---|
| `CANDIDATE_COMPLETE` | `OK` + `LOCAL|BODY` | Supervisor verification为`MATCH`则select；mismatch则记录并继续 |
| `UNAVAILABLE` | `NOT_FOUND/NONE`或HTTPS `HTTP_STATUS/HTTP`且status=`404|410` | 继续下一source |
| `SOURCE_TIMEOUT` | `SOURCE_DEADLINE` + 任一已验证stage | global deadline尚有预算则继续，否则aggregate `TIMEOUT` |
| `SOURCE_ERROR` | `OPEN_DENIED|TYPE_REJECTED|READ_FAILED|DNS_FAILED|CONNECT_FAILED|TLS_FAILED|HTTP_STATUS|RESPONSE_LIMIT`及对应已达到stage | 记录并继续 |

任一worker nonzero exit、reason/stage/union错配、broker ack缺失或protocol failure都不是source-local fallback，而是`ERROR/REJECTED`。若同一poll batch同时出现合法
terminal、signal和global deadline，先验证terminal用于事实记录，再由signal阻止select/publication并选择`INTERRUPTED`；无signal才由global deadline选择`TIMEOUT`。
任何路径都先执行staging cleanup，cleanup/postcondition failure按safety优先级覆盖该瞬态结果。

```text
fsync(staging fd)
-> RENAME_NOREPLACE(final CAS object)
-> fsync(staging parent)
-> fsync(object parent)
-> anchored reopen/fstat/hash final object
```

若final object已由并发或历史attempt存在，只在完整OutputIdentity一致时复用。CAS object没有“AVAILABLE record”；其规范事实就是anchored路径、type、
size和hash，因此损坏时可以在同一OFD lock内隔离并重新取得，不存在不可改写record矛盾。

`RENAME_NOREPLACE`成功后的任一directory `fsync`、anchored reopen、`fstat`或hash失败都不得报告`PUBLISHED`。Supervisor在同一lock下执行一次固定
reconciliation：重新同步两个相关目录并完整readback；全部成功才可报告`PUBLISHED`，否则返回`PUBLICATION_UNCERTAIN`且本invocation不继续consumer。
后续独立invocation只能在重新取得lock并完成相同验证/同步后把该object作为`REUSED`使用。

首包committed budget固定为：最多4个CLI source、4个configured source、总数8；locator最多1024 bytes；lock wait最多10 s、acquisition absolute deadline
160 s、每source最多30 s且不越过总acquisition deadline。Supervisor在AttemptRequestIdentity冻结后、首个`SOURCE_STARTED`前读取一次monotonic clock并冻结
`acquisition_deadline=start+160s`；所有source使用`min(source_start+30s, acquisition_deadline)`，不得按candidate重置总deadline。Request前reconciliation/retention/
sequence不消耗该acquisition budget。Network backend必须使用nonblocking socket和显式poll deadline；local backend使用bounded chunked
read并只支持受控filesystem allowlist。Deadline保证停止启动新source并触发broker/worker termination，不声称host kernel中的blocking `fsync`、durable publication、
reconciliation或result commit具有硬wall-clock上限；这些Supervisor-only操作可能延迟terminal result但不能扩大authority或继续consumer。Host kernel正确兑现
I/O cancellation、filesystem completion和`SIGKILL`属于显式TCB；不能满足acquisition backend条件的平台在effect前拒绝，不能以阻塞helper冒充有界acquisition。

首包进一步冻结以下untrusted-byte和worker hard limit；全部数值进入network/limit identity及ResolvedPreparePlan，不能由library default放宽：

| Domain | Hard limit |
|---|---|
| OVMF materialized size | `1..16777216` bytes；ResourceIdentity仍绑定本包exact size |
| DNS query | 最多512 bytes、一个question、hostname最多253 ASCII bytes |
| DNS UDP response | 最多4096 bytes、恰好一个response |
| DNS TCP response | 2-byte frame声明长度最多65535 bytes、恰好一个frame |
| DNS expansion | 最多8个CNAME hop、8个address answer、展开后name bytes总计不超过4096、每个name最多32次compression-pointer traversal |
| TLS handshake | 本source累计handshake wire bytes不超过262144 |
| TLS certificates | 最多8张；单张DER不超过65536 bytes；chain DER总计不超过196608 bytes |
| HTTP status+headers | 总计不超过16384 bytes；最多8个closed response header；name最多64 bytes、value最多1024 bytes；拒绝obs-fold和重复singleton |
| HTTP body | delivered bytes不得超过ResourceIdentity exact size；第`size+1` byte触发`RESPONSE_LIMIT`且不得写入staging |
| Total network wire | 每source不超过`ResourceIdentity size + 524288` bytes |
| Socket buffers | 每个socket申请的send/receive buffer各不超过65536 bytes并readback |
| Worker resources | `RLIMIT_AS=268435456`、`RLIMIT_STACK=8388608`、`RLIMIT_NOFILE=8`、`RLIMIT_CPU=35`、`RLIMIT_CORE=0`、`RLIMIT_FSIZE=ResourceIdentity exact size` |

所有长度必须在allocation、compression expansion、certificate decode、header decode或buffer growth前验证。Library API无法在上述边界内停止读取、分配或解析的平台在
首个effect前`REJECTED/PLATFORM`，不得只依赖deadline、最终kill或PrepareResult编码上限。数据量limit命中形成closed `RESPONSE_LIMIT` observation，protocol framing、
transition或transcript binding失败形成`PROTOCOL_FAILED` aggregate reason；两者都执行正常worker停止和staging cleanup。OOM、signal或library exception不得降级为
source-local unavailable。

Supervisor拥有absolute deadline和signal处理：

- Supervisor拥有单一terminal-trigger latch和单一terminal decision table。同一poll cycle先完整验证已到达的`SOURCE_TERMINAL+EOF+child exit`，再处理signal，最后
  处理deadline；合法terminal不消除已在此前cycle latch的signal/timeout。Safety/postcondition failure始终按上述aggregate顺序覆盖瞬态trigger，原trigger保留在
  source observation。Publication开始后到PrepareResult atomic commit前的新signal只阻止consumer，并在完成reconciliation后形成
  `INTERRUPTED/OBJECT_AVAILABLE|NO_PUBLICATION`，但reconciliation failure仍提升为`PUBLICATION_UNCERTAIN`；PrepareResult directory `fsync`完成后到达的signal
  属于后继consumer/top-level transaction，不改写已提交PrepareResult。
- Supervisor是唯一能发布object、接受terminal、验证DNS-derived sockaddr并签发network connect request的owner。Broker在Supervisor取得publication authority前
  完成inherited-fd收敛，只保留typed control/status及逐项验证的runtime fd；它只能执行closed spawn、connected-DNS-socket和exact-sockaddr-connect协议，不能选择
  source、改写endpoint或解释fallback policy。Source-specific worker只接收本文列出的fd，并应用对应syscall profile：`project|file`禁止全部network syscall，DNS
  transport worker只能使用connected resolver fd、单一transcript fd和status fd，TLS/HTTP worker只能使用broker已连接并核对peer的stream fd。任何额外fd、socket创建、重连、fd passing或write-capable
  path open均fail closed。
- Broker和source worker都设置Linux parent-death `SIGKILL`并闭合`getppid()`竞态；不支持时fail closed。Supervisor退出即释放其独占lock authority；
  parent-death随后终止只持有旧staging inode的broker/worker。下次invocation取得lock后先unlink旧路径，即使旧worker尚在host kernel终止窗口内也不能写入
  新staging inode或final namespace。
- Timeout/interrupt先TERM、bounded wait、KILL、最终wait并drain；broker/source worker死亡前Supervisor不得发布object或继续consumer。随后必须close、unlink
  staging并`fsync(staging parent)`才可形成正常terminal；cleanup失败时aggregate result为`ERROR/STAGING_CLEANUP_FAILED`，原timeout/interrupt保留在source attempt。
- Worker已停止后Supervisor在同一OFD lock下独立验证final object。有效则记录`OBJECT_AVAILABLE`，但本invocation不继续consumer；缺失则
  `NO_PUBLICATION`；损坏则隔离或`REJECTED`。
- Supervisor自身被SIGKILL时可能没有result；parent-death协议先终止worker并释放共享lock，下次invocation取得lock后按上述fixed-slot规则恢复，不补造
  旧attempt terminal。
- Result采用现有atomic file protocol。对非Release Prepare编排，成功发布result是本invocation继续consumer的必要条件；write/rename/directory `fsync`
  失败时非零退出、不得报告
  `PASS`或启动consumer。Temp/write/rename前失败形成顶层`RESULT_UNPUBLISHED`和result-record `ABSENT`；rename成功后parent `fsync`/readback失败形成
  `RESULT_PUBLICATION_UNCERTAIN`和record `UNCERTAIN`。两者都可引用intended PrepareResult identity但不得声称已发布PrepareResult。有效CAS object不撤销，
  下一独立invocation先执行上述paired record reconciliation：若slot中的plan/result pair完整有效，重新`fsync`目录后把它标为late-reconciled published历史pair，
  但不得补启动旧consumer；若只有global temp则删除。CAS可在新Attempt中重新验证为`REUSED`。
- 非Release Prepare持久result固定最多16条、每条canonical JSON编码不超过16 KiB，plan/result各允许一个global fixed atomic temp；Supervisor在同一lock内于source election前安全清理target slot旧pair，
  每条与同slot最多32 KiB plan成对保留；result只发布到本次sequence target slot的`result.json`，并引用同slot plan/AttemptRequest identity。Slot复用必须成对删除，
  为terminal pair预留固定bytes/inode，不存在按attempt无界增长的plan/result目录或临时文件。

`source_attempts`按election顺序闭合记录origin、index、source kind、descriptor identity、terminal status/reason、candidate size/digest observation；
HTTPS另含DNS answer count/digest、connected address family/class、TLS version/cipher enum、peer certificate DER hash、HTTP status、delivered byte count和closed
response-header digest；local candidate另含device/inode/type/size observation。每个string不超过256 bytes；首包最多8个source attempt、8个DNS answer、
8个closed response header，每attempt编码预算1400 bytes，base/result envelope预算4096 bytes，最大15296 bytes。
Identity/digest字段固定64 lowercase hex，enum/reason来自closed table且编码不超过64 bytes，source label不超过64 ASCII bytes，所有count/size/time是canonical
unsigned decimal；result没有除`source_attempts[8]`外的可变数组，也没有arbitrary message或argv字段。Schema测试必须用逐字段最大canonical vector证明上述预算。
ResolvedPreparePlan因保存最多8个1024-byte locator而拥有独立32768-byte hard cap。任一config/CLI/count/length在plan阶段超过上限即
`REJECTED/LIMIT_EXCEEDED`，不得开始effect；encoder仍以16384 bytes为PrepareResult最终hard cap。从phase-zero、CLI parser、
resolver、Supervisor、broker到worker的全部权威stdout/stderr/event/result都必须经过typed encoder，禁止raw exception/library text；DNS/TLS/HTTP library不得
继承权威输出fd。不保存body、credential或raw certificate。Exact local locator只允许出现在用户输入、escaped pre-effect plan output和private ResolvedPreparePlan，
不得复制到PrepareResult的source observation或retry字段。

## Consumer Snapshot

任何消费Prepare CAS OVMF的named Auto Debug或Release QEMU edge都打开CAS object，复制到`MFD_ALLOW_SEALING` memfd，在同一memfd上验证size/hash并施加及readback
`F_SEAL_WRITE|F_SEAL_GROW|F_SEAL_SHRINK|F_SEAL_SEAL`。成功交付形成closed `scaffold.sealed-execution-input.v1` record，至少绑定consumer-edge identity、
ResourceIdentity、OutputIdentity、memfd `fstat` device/inode/type/size、content SHA-256、exact seal mask、Scaffold->helper及helper->QEMU各级owner/process identity、
fd number、inherit/`FD_CLOEXEC`状态、exec-error channel结果、QEMU argv identity、QEMU process-start identity，以及exec后通过受控pidfd/fd observation对目标QEMU fd
执行的device/inode/type/size/seal readback。Proof identity为`SHA-256("Zero Sealed Execution Input v1\0" || canonical-json)`。

QEMU firmware argv只能引用本次继承fd的`/proc/self/fd/<exact-fd>`；argv、runner receipt和consumer result不得同时包含manual或CAS `ovmf_path` transport。目标fd
readback、argv绑定或exec handoff任一不成立时，consumer尚未获得有效启动证据并fail closed。QEMU持有该fd直到process terminal；上游只在证明下级handoff后释放
自己的副本。Auto Debug result和Release-owned result/receipt必须引用同一proof identity；该proof只证明实际execution input snapshot，不是provenance、artifact
membership或许可证证据。manual `qemu-integration`继续使用独立workspace-path contract，不能生成该proof。

该snapshot防止普通workspace inode在验证后变化；不承诺抵抗恶意同UID `ptrace`/process injection。需要该隔离时必须改用独立OS principal或namespace
并重新复审。

## Release与Provenance

- PrepareResult只证明workspace object完整性和本次取得观察，不是Component/external binary/Distribution provenance record。
- Prepare成功不能选择System ArtifactSet membership、release role或许可证结论。
- Top-level release resolver是Release dependency graph的唯一owner。它只从committed typed ReleaseSpec/profile edge构造dependency graph，不从step列表邻接、artifact
  是否存在或backend运行结果推断依赖；ReleaseSpec声明顺序只作为合法topological order的稳定tie-break。应用`--only`后，resolver先保存`requested_steps`，再计算
  完整transitive prerequisite closure并形成`expanded_steps`；`plan release`和真实执行必须消费同一resolver，并在任何Release、network或Prepare-owned workspace
  effect前按最终顺序显示两者及每条Prepare/OVMF edge。`--only`不得删除prerequisite，未选择OVMF consumer时不要求该object。
- 存在OVMF edge时，Release只可在`reuse+deny`下通过独立只读resolver验证预先存在的object，不取得OFD write lock、不创建或修改Prepare state、不删除staging、
  不隔离损坏object，也不发布PrepareResult。它必须取得与Prepare exclusive lock配对的shared OFD read lock，并持有到CAS复制、memfd size/hash验证和seal readback
  完成；随后在启动接收memfd的helper前按上述fd规则释放全部shared-lock引用。Lock/root/object缺失、busy、invalid或需要修复时，在首个selected child step和任何
  network或Prepare-owned namespace effect前fail closed。
- 本节“只读”和“无workspace effect”只约束`output/scaffold-workspace/`、source及acquisition namespace；ReleaseTransaction仍可在现有result/evidence owner下发布
  plan、typed failure、log、result和无receipt的`PARTIAL_PASS`证据。这些Release-owned写入不得初始化或修复Prepare namespace，也不得解释为PrepareResult。
- 只读validation及`sealed_execution_input` proof进入Release-owned result；完整clean Release receipt可引用该execution-input proof，但不得把它解释为provenance。
  只读验证后仍必须通过sealed memfd交付，禁止回退到CAS或manual path。
- OVMF当前继续只作为测试`execution_inputs`，不是Zero software artifact或预期release member。
- 相同bytes的不同network observation不改变artifact content identity；consumer result绑定自己的sealed snapshot observation。

Required negative Gate覆盖：Release `ensure`、任意`allow-pinned`/`--add-source`、不存在的`--source|--set-source`、nested policy提升、`--only` provenance绕过、`forbid`依赖、dynamic HTTPS、
unknown source/resource kind、CLI source覆盖identity/configured order、project path escape、全部source失败、Prepare edge冒充provenance、Prepare成功选择release
membership，以及consumer backend出现network acquisition入口。

## 首个实现包

开始任何真实取得前仍须先形成并review真实OVMF ResourceIdentity、ordered source descriptor和network policy bytes。实现包包括：

1. Isolated phase-zero bootstrap、anchored committed module closure和验证前零持久写入Gate。
2. Versioned ResourceIdentity、ResourceSpec、ordered source/election、profile/class/network schema与同resolver plan。
3. Durable attempt sequence、Supervisor-only OFD/publication authority、pre-lock broker/restricted source worker、fixed staging/quarantine/CAS publication及timeout recovery。
4. Repeatable CLI `--add-source` high-priority prepend、project/file candidate、configured HTTPS fallback、visible/persistent election result及offline reuse。
5. `qemu-integration-auto-prepare`、offline alias、Auto Debug/Release sealed memfd及两级fd handoff。
6. Make manual-path缺失诊断、exact CAS override命令及互斥auto-profile建议，不增加Make自动Prepare。
7. Policy、URL/DNS/TLS/HTTP、path、hash、source terminal、crash窗口、timeout、corruption、fd和Release反例，包括resolver验证后、QEMU取得前修改CAS path。

Archive transform、Python/toolenv和Git resource/materialization仍须分别重新提案；`scaffold-tool-environment.md`当前只描述manual provisioning和未来准入条件，但
versioned ResourceIdentity envelope和该候选状态都不能从本契约推导授权。
首包consumer kind闭集为两个named Auto Debug edge和Release-owned QEMU execution-input projection。BuildTransaction、ImageTransaction、CheckTransaction、manual
Debug、Make及其backend不得声明或消费OVMF Prepare edge。新增resource kind、materialization role、consumer kind，或让Prepare output影响Build/Image、Kernel
closure、Root Bundle/System ArtifactSet membership或provenance，均须独立提案及相应KARCH-012/closure复审；`file/v1` envelope本身不授予该authority。

## 最终采用package

维护者已于2026-08-27确认完整package。Contract owner在本次原子文档同步中采用；实现owner只在许可证lane退出及真实OVMF输入冻结后修改：

| Owner | 采用状态 |
|---|---|
| `roadmap/distribution.md` | 本次同步第四Prepare事务；OVMF仍非仓内artifact/release member |
| `engineering/build-test-framework.md` | 本次同步四事务、Prepare plan/result和consumer readback契约；backend仍禁止取得 |
| `Makefile` | 随首个实现切片增加manual缺失诊断和可用Auto profile建议；不得调用Prepare |
| `status/current.md`、`current_todo.md` | 本次记录确认及实现blocker；实现完成后才记录实际network/workspace能力 |
| `doc/README.md` | 本次同步已确认契约导航 |
| `compliance/license-inventory.toml` | 本次刷新同一index supporting evidence；未来descriptor、代码和测试继续进入相同分类 |

本次采用同步闭集搜索“三种事务”“不是第四事务”“不得取得/下载”和旧OVMF provisioning陈述。Prepare若未来成为KARCH-012 provenance、System
ArtifactSet owner或hermetic Build Action tool owner，必须先提出KARCH-012 amendment；当前无需新增KARCH登记。

## Pre-confirmation finding处置

以下记录确认前质量复核，不是第二阶段后的正式独立复审：

| ID | Severity | Status | 修订证据 | 定向复核 |
|---|---|---|---|---|
| `PREP-PRE-001` identity/observation freeze | HIGH | `ACCEPTED` | `ResourceIdentity与source election`、`Plan与结果`拆分Admission/AttemptRequest/PrepareResult | `CLOSED` |
| `PREP-PRE-002` interactive dirty vs Release | HIGH | `ACCEPTED` | `Authority输入与网络闭包`保留无关dirty开发和dirty `release --only`边界 | `CLOSED` |
| `PREP-PRE-003` canonical locator/version | HIGH | `ACCEPTED` | envelope/kind双版本及local locator byte grammar | `CLOSED` |
| `PREP-PRE-004` CLI source authority/election UX | HIGH | `ACCEPTED` | ResourceSpec delegation、ordered election、visible/private plan record、Make handoff | `CLOSED` |
| `PREP-PRE-005` phase-zero/Git ambient authority | HIGH | `ACCEPTED` | isolated bootstrap、anchored object closure、no lazy fetch | `CLOSED` |
| `PREP-PRE-006` project-local persistent writes | HIGH | `ACCEPTED` | managed-root boundary、init-lock exception、atime claim qualification | `CLOSED` |
| `PREP-PRE-007` worker OFD/descendant leakage | BLOCKER | `ACCEPTED` | pre-lock broker、Supervisor-only publication、staging-fd release handshake | `CLOSED` |
| `PREP-PRE-008` source terminal/deadline ambiguity | HIGH | `ACCEPTED` | bounded wire schema、closed outcome table、terminal latch和acquisition deadline | `CLOSED` |
| `PREP-PRE-009` staging/publication crash recovery | HIGH | `ACCEPTED` | fixed-slot legal-state matrix、cleanup precedence、quarantine lifecycle | `CLOSED` |
| `PREP-PRE-010` result bounds/publication recovery | HIGH | `ACCEPTED` | exact field budgets、paired 16-slot plan/result namespace、late reconciliation | `CLOSED` |
| `PREP-PRE-011` state sequence rollback/identity | HIGH | `ACCEPTED` | atomic incarnation/sequence state、operation nonce、Admission identity | `CLOSED` |
| `PREP-PRE-012` Release CAS TOCTOU | HIGH | `ACCEPTED` | shared OFD lock、sealed memfd、no path fallback | `CLOSED` |
| `PREP-PRE-013` future kind implicit authorization | MEDIUM | `ACCEPTED` | typed envelope only；library/Git/archive/toolenv均保留独立提案要求 | closed by extensibility review |
| `PREP-PRE-014` sequence-bound plan recovery | HIGH | `ACCEPTED` | AttemptPlan envelope、slot congruence和sequence uniqueness check | `CLOSED` |
| `PREP-PRE-015` downstream evidence retention | HIGH | `ACCEPTED` | canonical consumer input-evidence attachment及atomic copy-before-launch | `CLOSED` |
| `PREP-PRE-016` terminal resource disposition | HIGH | `ACCEPTED` | closed final/staging/quarantine tuple和reason/retry matrix | `CLOSED` |
| `PREP-PRE-017` init/OVMF lock ownership | HIGH | `ACCEPTED` | init-only temp与OVMF-lock state/record recovery分离 | `CLOSED` |
| `PREP-PRE-018` attachment/start crash state | HIGH | `ACCEPTED` | attachment在handoff前durable并由现有consumer retention owner保留 | `CLOSED` |
| `PREP-PRE-019` top-level disposition | HIGH | `ACCEPTED` | `UNOBSERVED` top-level matrix及record disposition | `CLOSED` |
| `PREP-PRE-020` permanent lock inode owner | HIGH | `ACCEPTED` | init owner durable创建，Prepare/Release只open | `CLOSED` |
| `PREP-PRE-021` consumer launch generation | HIGH | `ACCEPTED` | 删除Prepare-owned launch模型，保留现有consumer transaction唯一owner和已记录风险 | `CLOSED` |
| `PREP-PRE-022` result publication unknown | HIGH | `ACCEPTED` | definite-unpublished与publication-uncertain record disposition拆分 | `CLOSED` |
| `PREP-PRE-023` AttemptPlan identity naming | HIGH | `ACCEPTED` | ResolvedPreparePlan/AttemptPlan/PrepareResult identity分层去环 | `CLOSED` |

## Formal review finding处置

第二阶段确认后的四视角fresh-context formal review findings均已接受并完成契约修订；受影响视角已由原独立context完成定向复审，未留BLOCKER/HIGH/MEDIUM且未发现
新的同级finding：

| ID | Severity | Status | 修订证据 | 定向复审 |
|---|---|---|---|---|
| `UX-FR-001` pre-plan unresolved schema | HIGH | `ACCEPTED` | nullable resolved字段、closed reason及固定全量scan/precedence | `CLOSED` |
| `UX-FR-002` private locator plan persistence | HIGH | `ACCEPTED` | 含local locator的plan仅stdout preview、不持久化 | `CLOSED` |
| `UX-FR-003` Release prerequisite owner | HIGH | `ACCEPTED` | typed ReleaseSpec graph owner、requested/expanded steps | `CLOSED` |
| `UX-FR-004` candidate verification visibility | MEDIUM | `ACCEPTED` | Supervisor verification/decision进入bounded event | `CLOSED` |
| `UX-FR-005` output mode authority view | MEDIUM | `ACCEPTED` | authority view不受raw-stream mode隐藏或延迟 | `CLOSED` |
| `UX-FR-006` caller-owned plan output persistence | MEDIUM | `ACCEPTED` | stdout-only限定为Scaffold-owned持久化边界并承认fd delegation | `CLOSED` |
| `SEC-FR-001` inherited writable fd boundary | HIGH | `ACCEPTED` | fd 0..2 delegation、继承fd>=3无条件关闭及closed read-only bootstrap roles | `CLOSED` |
| `SEC-FR-002` host runtime closure | HIGH | `ACCEPTED` | pre-plan persistent Git/broker/template实际mapping manifest | `CLOSED` |
| `SEC-FR-003` worker network authority | HIGH | `ACCEPTED` | Supervisor-owned sealed raw DNS transcript及broker exact connect | `CLOSED` |
| `SEC-FR-004` duplicate source authority | MEDIUM | `ACCEPTED` | SourceList成为唯一 executable election authority | `CLOSED` |
| `SEC-FR-005` protocol/resource bounds | MEDIUM | `ACCEPTED` | DNS/TLS/HTTP及worker hard limit表 | `CLOSED` |
| `CON-FR-001` ancestor directory durability | HIGH | `ACCEPTED` | bottom-up durable mkdir及ancestor readback | `CLOSED` |
| `CON-FR-002` evidence result-root durability | HIGH | `ACCEPTED` | result root先durable publication再提交attachment | `CLOSED` |
| `CON-FR-003` OFD inheritance/release | HIGH | `ACCEPTED` | CLOEXEC、closed pass-fd及F_UNLCK/last-close线性化 | `CLOSED` |
| `CON-FR-004` plan-only retention ambiguity | MEDIUM | `ACCEPTED` | plan-only不再推导consumer历史 | `CLOSED` |
| `CON-FR-005` slot rollover evidence race | MEDIUM | `ACCEPTED` | unlock前接管immutable canonical bytes | `CLOSED` |
| `CON-FR-006` OFD range/wait mismatch | MEDIUM | `ACCEPTED` | exact byte range、lock kind及bounded nonblocking wait | `CLOSED` |
| `ART-FR-001` Release input owner | HIGH | `ACCEPTED` | unique ReleaseOvmfConsumerEdge projection并移除manual binding | `CLOSED` |
| `ART-FR-002` actual QEMU snapshot proof | HIGH | `ACCEPTED` | sealed_execution_input record、argv/fd/process readback | `CLOSED` |
| `ART-FR-003` Release workspace-effect scope | MEDIUM | `ACCEPTED` | Prepare namespace只读与Release-owned evidence分离 | `CLOSED` |
| `ART-FR-004` unauthorized Build/Image consumer | MEDIUM | `ACCEPTED` | 首包consumer kind闭集及新增consumer独立提案 | `CLOSED` |

## 确认记录

1. 维护者第一阶段确认已于2026-08-27完成。
2. 维护者第二阶段确认已于2026-08-27独立完成。
3. UX、安全、并发恢复及artifact/release四视角formal fresh-context review和受影响视角定向复审已完成，全部finding均`CLOSED`。
4. 维护者最终原子package确认已于2026-08-27完成。
5. 现行owner和license inventory已原子同步；`./scaffold check repository`于2026-08-27对同步后的实际staged/dirty tree取得29/29 PASS。许可证lane退出及真实
   OVMF输入冻结/review后才进入实现。
