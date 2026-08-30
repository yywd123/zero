# Scaffold Prepare与Build输入隔离修订

状态：`CONFIRMED; SUPERSEDED IN PART BY SCAFFOLD-PREP-003; RETAINED BUILDOUTPUT CONTRACT IMPLEMENTED`

决策编号：`SCAFFOLD-PREP-002`

本文是对`SCAFFOLD-PREP-001`的已确认定向修订。Prepare不理解OVMF，资源不拥有
consumer/materialization role，每个资源拥有独立Prepare目录，Debug从profile允许集合选择资源并可使用默认值，
HTTPS取得保持精确内容验证但不建立专用DNS/TLS broker，Scaffold Build/consumer必须协调共享输出目录。

维护者于2026-08-28确认本文完整修订package。本文按下述取代范围修改`SCAFFOLD-PREP-001`，并授权不依赖真实镜像输入的
BuildOutputNamespace与consumer snapshot实现。确认当时尚无`prepare` CLI、CAS、network effect或Auto Debug profile；后续由已确认
`SCAFFOLD-PREP-003`完成并进入提交`125e55f`，本文不得用于恢复确认当时的缺失状态。

维护者于2026-08-29确认`SCAFFOLD-PREP-003`。本文的HTTPS/store、`allowed_resources/default_resource`、`--prepare-resource`及完整
consumer binding/proof图按该文取代矩阵退役；ResourceIdentity/ResourceSpec分离、typed slot、slot整体继承和BuildOutputNamespace继续有效。

## 目标与非目标

目标：

- 将首个Prepare切片实现为通用、精确的外部`file/v1`资源取得机制，而不是OVMF helper。
- 为每个资源建立独立、Prepare-owned managed directory，保留未来资源拥有更多已验证输出的命名空间。
- 让Debug profile以typed execution-input binding选择已声明资源；同一资源可被多个consumer按各自语义使用。
- 将网络取得收敛到与“取得一份已知SHA-256的公开镜像文件”相称的闭集。
- 使同一Build输出目录的Build writer与Scaffold consumer不会并发读写同一artifact。

非目标：

- 不把`file/v1`扩展为目录树、archive解包、Git checkout、tool environment或通用provider registry。
- 不把Prepare输出变成provenance、license、reproducibility、Release member或System ArtifactSet authority。
- 不让Build、Image、Check、manual Debug或Make隐式取得外部资源。
- 不承诺防御同UID恶意进程、手工`make`或其他不参加Scaffold lock protocol的写入者。
- 不建立多资源下载并发、跨主机cache、长期GC、mutable convenience projection或资源选择的“最新版本”策略。

## 取代范围

确认后，本文只取代`SCAFFOLD-PREP-001`中以下规则：

- `ResourceSpec`拥有`materialization_role`，及该字段在`ActionSpec`、Release QEMU edge和consumer evidence中的投影。
- 首包managed namespace、lock/state/staging/quarantine/records以单一`ovmf`名字固定的布局。
- 仅有OVMF-specific Auto Debug input表达的consumer binding。
- 需要project-owned DNS resolver、DNS transcript、network broker、TLS runtime/trust-root snapshot和逐次TLS observation identity的HTTPS取得闭包。

`SCAFFOLD-PREP-001`中第四事务、identity/source separation、exact size/SHA-256验证、有序source election、local
`--add-source` prepend、project-local managed-write boundary、Release/CI不得联网、PrepareResult不能充当provenance和
sealed consumer snapshot的规则继续有效，除非本文明确改写。

## 资源与资源目录

`ResourceSpec`只绑定：

```text
resource name
ResourceIdentity
ordered configured SourceDescriptor list
dynamic source kind ceiling
```

其中`ResourceIdentity`继续使用：

```text
zero+resource:v1/file/v1?sha256=<64-lowercase-hex>&size=<canonical-decimal>
```

资源没有`materialization_role`、consumer role、profile、路径、license或provenance字段。相同resource可以由多个
consumer引用；每个consumer自行拥有其输入槽、格式解释和启动语义。

所有Prepare-owned持久状态仍位于`output/scaffold-workspace/prepare/`，但每个resource使用自己的规范目录：

```text
resources/<resource-name>/
  lock/resource.lock
  state/resource-state
  staging/resource.part
  objects/sha256/<expected-sha256>
  quarantine/resource.corrupt
  records/00..15/plan.json
  records/00..15/result.json
```

`resource-name`的canonical bytes固定为1至64个lowercase ASCII byte，grammar为
`[a-z0-9][a-z0-9._-]{0,63}`，并拒绝`.`、`..`、separator、control、non-ASCII、大小写转换及任何Unicode/percent
normalization。Parser必须重编码后逐byte相等。ProfileCatalog、ResourceSpec、CLI selector和目录派生只使用同一个parser。
managed filesystem必须提供case-sensitive、byte-preserving且不会折叠尾点/空格的名称语义，否则在effect前拒绝。
resource目录、CAS object path、lock inode、state和record retention均是Prepare实现派生结果，不是配置字段，也不参与ResourceIdentity。
相同bytes经不同source取得仍产生相同ResourceIdentity和OutputIdentity；source、policy和resource选择继续通过各自
plan identity记录。

per-resource state固定绑定canonical resource name和随机256-bit `resource_directory_incarnation`，sequence只在该incarnation内
单调。每条AttemptPlan自包含其`ResourceSpecIdentity`和ResourceIdentity；同一resource name未来可以经committed配置绑定新
ResourceIdentity，历史record仍按自身identity验证，不能按当前配置重解释。Quarantine observation同样绑定造成该内容的
ResourceIdentity。resource目录复制、name/incarnation不一致或record冒充当前内容时fail closed。

`file/v1`首片绝不把resource-root、objects、records、state或quarantine dirfd交给consumer。Supervisor在对应resource共享锁或
排他锁下anchored打开exact CAS object，从同一fd完成type/size/hash验证，再只交付该exact object fd。QEMU consumer在启动前须从
该fd复制、验证并seal到memfd，不得重新按resource目录或CAS path打开文件，也不得把resource目录路径写入QEMU argv。

未来多文件资源必须以独立`tree/v1` identity或受控transform提案定义完整成员清单、snapshot和consumer规则；不能仅因
resource目录存在而扩大`file/v1`语义。

## Source与最小HTTPS闭包

`SourceDescriptor`继续是有序取得候选，不拥有内容identity。其`locator`是冻结的完整字节；source worker从所属
ResourceSpec取得expected size/SHA-256，不能从URL、HTTP header、sidecar、redirect或source metadata导出identity。

自建镜像可以使用内容寻址路径，例如：

```text
https://firmware.example/objects/sha256/<resource-file-sha256>/OVMF_CODE_4M.fd
```

URL path和query只作为opaque source locator处理，不从其中解析hash、版本、release ID或其他内容identity。只有
`ResourceIdentity.sha256`和`size`决定候选是否可发布。将来如需验证source metadata或建立上游provenance，必须由独立owner
提出typed record，不能扩大本事务。

首个HTTPS source使用唯一`HttpsSourceWorker/v1`。Supervisor仍是source election、ResourceIdentity、policy和worker request的
canonical owner；每个worker只接受一份immutable request、一个empty staging fd和一个terminal channel。Worker是本source唯一
DNS/socket/TLS/HTTP effect owner，不拥有fallback source、redirect、内容identity或publication authority。最小闭包为：

- 只允许committed exact canonical HTTPS URL；CLI只能追加已授权的`project:`或`file:` source，不能追加HTTPS。
- URL固定scheme、lowercase IDNA hostname、显式port、absolute path和empty query；拒绝userinfo、fragment、IP literal、encoded
  separator/dot及unknown field。SNI、certificate hostname和HTTP `Host`必须由同一canonical hostname/port机械生成。
- Worker使用host resolver取得最多8个address，按canonical family/address/port排序形成单次source内的bounded candidate list；拒绝
  unspecified、loopback、private、link-local、multicast及其他non-global-unicast address。每次connect后必须以`getpeername`核对exact
  candidate，不能让library重解析hostname、使用Happy Eyeballs隐式扩张或连接未列地址。
- 使用host标准TLS hostname verification和一个显式CA bundle snapshot。`HostRuntimeManifest`绑定worker executable/interpreter、
  已加载module/shared-library closure、CA bundle、resolver configuration及实际使用的只读配置identity。Resolver冻结manifest后禁止
  dynamic import、`dlopen`、provider/config reopen或新增executable mapping；无法完整观察的平台在network effect前拒绝。
- Worker环境使用closed allowlist并显式清除proxy、credential、cookie、netrc、TLS/provider override、trace、preload和用户配置入口；
  除resolver配置和CA bundle外不得读取ambient network配置。Inherited fd closed set只含staging和terminal channel。
- 禁止认证、redirect、content decoding、session resumption、0-RTT和ambient source fallback；仅允许一个无body`GET`和closed header集。
- 每address connect/TLS/HTTP均服从同一source 30秒deadline，全部source election服从160秒总deadline；DNS address最多8个、response
  header最多16 KiB、certificate chain DER最多192 KiB、worker address space最多256 MiB。Body第`ResourceIdentity.size + 1` byte到达前
  必须停止并失败，不能写入staging。
- Terminal schema只记录source index、closed outcome/reason、DNS address count/digest、selected peer class、TLS version/cipher enum、
  peer certificate hash、HTTP status/header digest和delivered byte count；raw library error、certificate或body不得进入authority output。
- 取得完成后由Prepare独立验证普通文件类型、exact size和SHA-256。验证失败的bytes不得发布，且不能被“相近版本”替代。
- `explicit-prepare`和interactive Auto Debug可显式选择`allow-https`或`deny`；CI和Release固定`reuse+deny`。

本候选确认后，未实现的旧policy enum `allow-pinned`由`allow-https`取代并必须拒绝，不增加alias或兼容解释。旧DNS transcript、broker、
trust-root policy identity及对应result字段由本节完整取代，不能与新worker schema混用。

这不把TLS或镜像可用性提升为内容真实性证明。精确hash阻止错误网络bytes被接受；网络或镜像被干扰时结果是有界取得失败。
Host resolver、kernel socket/TLS实现和已冻结HostRuntimeManifest仍是明确host TCB。首次文件hash、size、镜像URL和source顺序仍须在
实现前由维护者冻结并review。

## Debug资源选择与consumer binding

Prepare不定义firmware用途。Auto Debug profile拥有typed input slot，例如：

```toml
[debug.qemu-integration-auto-prepare.execution_inputs.firmware]
input_owner = "prepared-resource"
allowed_resources = ["ovmf"]
default_resource = "ovmf"
consumer_role = "qemu-pflash-code"
```

`consumer_role`是Debug/QEMU consumer解释其`firmware`输入槽的规则，不是资源属性。`allowed_resources`是profile唯一
selection authority；CLI只可使用`--prepare-resource firmware=<resource-name>`选择其中一个名称。未指定时必须使用
`default_resource`，后者必须存在于同一`allowed_resources`集合。默认项、显式选择、最终ResourceIdentity和Prepare plan
均进入resolved Debug plan/result identity。不得按source可用性、文件存在性、resource名称排序或“最新版本”自动切换。

`execution_inputs.<slot>`是closed typed union：

- `manual-workspace`必须且只能含canonical project-relative `path`和`consumer_role`。
- `prepared-resource`必须且只能含非空无重复`allowed_resources`、其中唯一`default_resource`和`consumer_role`。
- `release-readonly-prepared-resource`只存在于resolved Release edge，不允许Debug CLI构造。

每个slot在profile继承时整体替换，不做field/list merge；子profile要改变default时必须重述完整slot。Resolver拒绝unknown slot/field、
未知resource、非法resource name、owner字段错配、manual path与prepared字段并存及同一consumer role的双owner。全局runtime不再向所有
非host profile无条件注入`ovmf_path`；manual path只能来自resolved manual slot。Backend只接收解析后的typed binding，不能同时读取legacy path。

`--prepare-resource <slot>=<resource-name>`规范化为唯一slot-to-resource map；同一slot重复、unknown slot、空值或非法名称在effect前拒绝。
显式/默认选择进入plan、manifest、result、identity和rerun argv。Matrix只能通过自己声明的typed resource parameter选择允许集合成员；没有
该factor时使用profile default，不能静默丢弃顶层selector。offline profile上的选择只改变resource，不能提升`reuse+deny`。

manual Debug继续拥有独立`manual-workspace` binding且不得获得Prepare fallback。Auto Debug从Prepare exact object fd创建sealed memfd；
复制与seal阶段形成的`scaffold.sealed-execution-input-preparation.v1` record只使用
`SHA-256("Zero Sealed Execution Input Preparation v1\0" || canonical-json)`标识本地preparation observation，不占用后续
`scaffold.sealed-execution-input.v1`完整proof identity。验证该record必须同时提供上游保存的expected preparation identity；只需交接前
重验当前fd的调用必须使用明确的live-memfd verifier，不得把调用方提供的source observation重新解释为authority。
`common.run_command`必须使用closed typed `pass_fds`把唯一firmware fd传给`qemu_process.py`，helper重新验证type/size/hash/seal mask后再以
closed `pass_fds`传给QEMU。普通和interactive helper路径复用同一handoff。QEMU argv只引用继承的`/proc/self/fd/<exact-fd>`，启动后
通过pidfd/fd observation核对目标fd；清除`FD_CLOEXEC`不能替代两级显式allowlist。

通用`PreparedExecutionInputBinding/v1`是Auto Debug和Release consumer edge的唯一owner，绑定top-level profile或Release step、nested
resolved profile identity、input slot、selection owner、selected resource name、ResourceSpecIdentity、ResourceIdentity、OutputIdentity、
consumer role、input owner、effective policy、Prepare evidence或Release只读reuse observation及manual-binding absence。该binding是pre-handoff
request，不引用后续sealed proof；`scaffold.sealed-execution-input.v1`单向绑定binding identity，Debug/Release terminal result再同时引用binding
identity与sealed proof identity，禁止形成identity环。
Release只能由committed ReleaseSpec step选择resource，固定`reuse+deny`且没有CLI override；不得继承nested Debug CLI、按存在性选择或保留manual path。

## Build输出并发隔离

当前Scaffold BuildResult identity不等于物理Make object namespace identity：多个Build invocation可能写入同一`OBJ_DIR`，而
Debug可能同时读取其中的EFI、payload或symbols。因此新增独立`BuildOutputNamespace` protocol：

```text
Build writer
  -> acquire exclusive namespace OFD lock
  -> generate/clean/build/validate artifacts
  -> publish BuildResult
  -> release

Scaffold consumer
  -> acquire shared namespace OFD lock
  -> reopen and revalidate each required artifact
  -> copy every required artifact to consumer-private snapshot
  -> validate snapshot and publish its binding
  -> release
  -> consume only the private snapshot
```

唯一side-effect-free Build resolver从resolved Build profile、architecture、mode、compiler family和全部影响object path的Make变量构造
canonical project-relative`OBJ_DIR`；只允许`output/obj/`下由ASCII segment组成的路径，拒绝`.`、`..`、symlink、跨mount和alias。Scaffold把
该exact `OBJ_DIR`作为command-line Make variable传入，Make不得重新选择或覆盖。`BuildOutputNamespaceIdentity/v1`绑定repository workspace
root scope domain、schema和canonical relative path，因此可在目录不存在且无effect时形成；identity hash可在不同clone中相同，但实际lock authority
始终由本invocation anchored repository root下的固定lock inode拥有，不能跨repository path复用。实际目录的device/inode/mount/type observation属于每次
writer/consumer plan和result，不进入稳定lock key。目录不存在时只有持writer lock的Build可按durable anchored协议创建；consumer必须拒绝。每次open均拒绝symlink、
alias和意外跨mount，不支持case-sensitive、byte-preserving语义的平台拒绝。

永久lock inode固定为`output/scaffold-workspace/build/locks/<BuildOutputNamespaceIdentity>.lock`。parent-scoped
`output/.scaffold-build-workspace-init.lock`只串行化build lock namespace首次durable mkdir和永久inode创建；其bootstrap、owner/mode/type、non-symlink、
`fsync`/readback规则复用`SCAFFOLD-PREP-001`的init-lock协议，但不创建随机incarnation或第二份state。Build、Debug、Image和Release只消费同一resolver
record，不能各自复制Make公式或按path重新计算lock key。

锁使用全range Linux OFD contract：`SEEK_SET,start=0,len=0`，writer为`F_WRLCK`，consumer为`F_RDLCK`；只用`F_OFD_SETLK`配合冻结的
monotonic deadline，不使用无界wait。lock fd从open起设置/readback `FD_CLOEXEC`，不得进入Make、validator、helper或任何`pass_fds`集合；禁止
upgrade、downgrade、递归Build和不同inode fallback。成功`F_UNLCK`后关闭全部同description引用是正常释放线性化点，异常退出依赖last-close。

writer在首个BuildResult或artifact namespace effect前取锁，并持续覆盖旧result撤销、build.mk/metadata生成、Make、全部validation、artifact和source
closure重开/hash、BuildResult atomic publication及file/parent fsync/readback；完成后才unlock。固定temp名必须位于锁内或包含invocation nonce，旧PASS不能在
本次writer执行期间被consumer解释为当前成功。

consumer只在reopen、验证和私有snapshot复制期间持有共享锁，不得在完整QEMU运行期阻塞后继Build。每次invocation使用run ID加nonce创建
`exist_ok=false`的独占snapshot root；identity目录不能作为可变working directory。对每个artifact从anchored non-symlink ordinary source fd执行
`fstat -> hash/copy -> fstat`。锁外读取的BuildResult只能作为hint；取得shared lock后必须重新anchored打开并验证当前PASS BuildResult、
BuildOutputNamespaceIdentity、repository identity及role/size/hash，再以该锁内record验收artifact。destination独占创建、在同一复制流计算hash并fsync，
最后原子发布snapshot manifest并readback。

发布binding前必须关闭全部destination write-capable fd，再anchored reopen read-only snapshot fd并重新验证manifest、type、size和hash；释放共享锁前关闭
全部共享namespace fd并完成snapshot binding publication/readback。后继只消费这些read-only snapshot fd或其canonical private path，snapshot owner不得修改或
删除内容，并保留read-only fd/namespace到consumer terminal或已证明的下级handoff完成。持久content-addressed publication遇到已有winner时必须验证完全一致后采用，
不一致fail closed；snapshot owner负责中断清理和retention转交。

Debug、Image和Release若消费Build artifact，必须在释放共享锁前取得并验证自己需要的EFI、runtime payload、symbols和其他artifact snapshot。后续QEMU、
oracle和symbolization只能使用该private snapshot，不能重新打开共享`OBJ_DIR`。现有手工`make`不参加该协议；它与Scaffold并发仍是明确未覆盖风险，
除非未来Make独立采用同一namespace lock。

## 独立审查finding处置

三种fresh-context只读审查已于2026-08-28完成，finding disposition均为`ACCEPTED`并进入本次修订；原审查上下文完成定向复审，未发现新的
BLOCKER/HIGH/MEDIUM。下表`Closure`不替代disposition，全部`CLOSED`均表示`ACCEPTED; CLOSED`：

| ID | Severity | Closure | 修订位置 |
|---|---|---|---|
| `PREP2-SEC-001` 简化HTTPS缺少唯一network authority闭包 | BLOCKER | `CLOSED` | `Source与最小HTTPS闭包` |
| `PREP2-SEC-002` Release/consumer通用edge缺失 | HIGH | `CLOSED` | `Debug资源选择与consumer binding` |
| `PREP2-SEC-003` resource-root dirfd扩大authority | HIGH | `CLOSED` | `资源与资源目录` |
| `PREP2-SEC-004` resource name grammar未冻结 | HIGH | `CLOSED` | `资源与资源目录` |
| `PREP2-SEC-005` Build namespace key缺少canonical owner | HIGH | `CLOSED` | `Build输出并发隔离` |
| `PREP2-SEC-006` 同名resource重绑定生命周期不明 | MEDIUM | `CLOSED` | `资源与资源目录` |
| `PREP2-CON-001` Build namespace resolver/lock inode未闭合 | BLOCKER | `CLOSED` | `Build输出并发隔离` |
| `PREP2-CON-002` OFD lock acquire/release/继承语义缺失 | HIGH | `CLOSED` | `Build输出并发隔离` |
| `PREP2-CON-003` consumer snapshot不是invocation-private | HIGH | `CLOSED` | `Build输出并发隔离` |
| `PREP2-CON-004` snapshot单fd验证与handoff不明确 | MEDIUM | `CLOSED` | `Build输出并发隔离` |
| `PREP2-CON-005` writer临界区未覆盖完整Build事务 | MEDIUM | `CLOSED` | `Build输出并发隔离` |
| `PREP2-CONS-001` sealed memfd无法穿过两级helper | BLOCKER | `CLOSED` | `Debug资源选择与consumer binding` |
| `PREP2-CONS-002` Auto profile继承manual path | HIGH | `CLOSED` | `Debug资源选择与consumer binding` |
| `PREP2-CONS-003` execution input继承schema未定义 | HIGH | `CLOSED` | `Debug资源选择与consumer binding` |
| `PREP2-CONS-004` CLI选择无法可靠重放 | HIGH | `CLOSED` | `Debug资源选择与consumer binding` |
| `PREP2-CONS-005` Release binding字段未闭合 | MEDIUM | `CLOSED` | `Debug资源选择与consumer binding` |

## 实施前置条件与验证

网络取得与Auto Debug Prepare实现开始前必须满足：

1. 三种fresh-context review及定向复审已经完成，全部finding为`CLOSED`。
2. 自建镜像首个immutable URL、下载文件的exact SHA-256和size、source order及`allow-https`限制冻结并review。
3. 明确首个资源仅为`ovmf` direct `file/v1`，不增加tree/archive/toolenv/Git/Release provenance职责。

实现后至少验证：

- source hash/size/type错误、redirect/proxy、超时、network deny、CLI越权和default/explicit resource selection反例。
- 每resource lock竞争、crash recovery、CAS损坏和同bytes多source election。
- Build writer/consumer并发，consumer snapshot期间writer等待，snapshot完成后writer可继续，consumer全程不再读取共享object namespace。
- Build namespace path alias、symlink、bind mount、不同BuildResult共享同一`OBJ_DIR`、lock fd继承、timeout和异常退出反例。
- Auto Debug对QEMU的sealed memfd handoff，manual/Auto互斥，以及CI offline reuse。
- execution-input整体继承、重复CLI slot、rerun、matrix default/explicit resource和Release committed selection反例。
- 实际OVMF执行`prepare`、interactive Auto Debug和offline Auto Debug；结果必须绑定资源identity、选择、Prepare evidence和sealed execution input。
