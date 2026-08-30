# Scaffold Prepare可信边界简化修订

状态：`CONFIRMED; IMPLEMENTED AND COMMITTED; INDEPENDENT IMPLEMENTATION REVIEW COMPLETE`

决策编号：`SCAFFOLD-PREP-003`

本文是对已确认`SCAFFOLD-PREP-001`和`SCAFFOLD-PREP-002`的已确认定向简化修订。它不否定精确内容验证、显式
source authority、per-resource并发隔离和consumer snapshot的目标，而是纠正实现反馈暴露出的责任膨胀：Prepare
不应为了取得一个已知`size + SHA-256`的公开文件，同时成为project bootstrap、host runtime attestation、DNS/TLS
policy engine、持久事务历史数据库和QEMU执行证明系统。

维护者于2026-08-29确认本文完整修订package。本文按`取代范围与唯一事实图`原子取代`SCAFFOLD-PREP-001/002`对应条款；未被
取代的BuildOutputNamespace、typed slot、许可证和provenance职责继续有效。Prepare typed model、store、source worker、transaction、sealed fd、显式
`prepare`命令、两个固定Auto Debug profile及Release readonly edge迁移均已完成；实现finding经多轮fresh-context复审关闭，
最终implementation closure review为`NO FINDINGS`，实现已进入当前`HEAD`祖先提交`125e55f`。该事实不等于clean milestone、额外commit/push授权、firmware
provenance或release membership证明。

## 问题与证据

原契约把以下职责叠加到同一首包：

- 从selected commit加载Scaffold实现的isolated phase-zero bootstrap。
- 对Python、动态加载器、共享库、DNS resolver、TLS provider和配置建立`HostRuntimeManifest`。
- 自行约束DNS address election、TLS/HTTP worker、runtime mapping和fd inventory。
- 持久维护resource incarnation、attempt sequence、16-slot plan/result、staging、quarantine及每个crash窗口的恢复语义。
- 从Prepare CAS到helper再到QEMU建立两级fd传递、pidfd/fd readback和完整execution proof。
- 同时服务interactive Debug、CI offline和Release只读consumer。

这些机制分别有局部安全理由，但组合后已经超出当前需求和可验证能力。实现探索中，数百项host测试通过后，fresh-context
review仍发现retained staging writer、state temp永久阻断、CAS commit后失败、slot轮转误读和verified fd未绑定实际QEMU
argv等BLOCKER/HIGH问题。这不是增加更多局部状态即可解决的信号，而是首包的可信边界和职责范围需要收敛。

原设计还存在收益不闭合：它尝试测量并约束host runtime，却明确不抵抗同UID恶意进程、`ptrace`、process injection或被攻陷
的host kernel。由同一host Python进程测量Python、OpenSSL和loader不能建立独立信任根；继续扩大manifest只会增加自描述
机制、失败窗口和维护成本。

## 修订目标

目标：

- 可靠取得或复用一份由exact loaded configuration中的`ResourceIdentity`定义的direct `file/v1`输入。
- 让网络、镜像和旧workspace bytes不能绕过exact size/SHA-256验证。
- 让正常Scaffold并发、进程失败和损坏CAS不会导致错误bytes被consumer接受。
- 保持manual Debug、Auto Debug、Build、Image、Release和许可证职责互相分离。
- 在QEMU启动前把prepared object复制到sealed memfd，避免普通workspace pathname的验证后替换。
- 让实现规模、失败模型和Gate适合pre-production单仓项目持续维护。

非目标：

- 不认证host OS、Python、动态加载器、DNS resolver、TLS implementation、CA store或同UID进程。
- 不证明OVMF上游真实性、可重建性、源码closure、许可证完整性或发布者身份。
- 不建立跨主机cache、远程attestation、长期attempt数据库或通用package manager。
- 不抵抗`ptrace`、process injection、恶意root、被攻陷kernel或恶意手工修改Prepare managed directory。
- 不把PrepareResult、sealed memfd receipt或下载URL提升为provenance、release membership或Kernel closure事实。

## 可信边界

首包明确受信：

- 用户主动执行的Scaffold入口和当前host kernel/process/filesystem语义。
- 当前运行的Python标准库、动态加载器、DNS resolver、TLS implementation和系统CA配置。
- 普通Scaffold从当前workspace精确加载并绑定identity的resource、profile、source和policy bytes；interactive运行不把dirty
  workspace错误描述为committed source。
- 用户显式委托的`project:`或`file:`local source读取authority。

首包明确不受信：

- HTTPS响应body、`Content-Length`、server metadata和下载中断结果。
- URL路径中看似存在的hash、版本、commit、tag或build ID。
- workspace中已有的CAS object、staging residue和manual firmware文件内容。
- 其他正常Scaffold invocation与本次Prepare/consumer的并发时序。

因此内容接受authority只有exact loaded `ResourceIdentity.size`和`ResourceIdentity.sha256`。Partial Release绑定exact loaded ReleaseSpec/config
及实际repository observation且不产生receipt；只有完整非partial Release的repository owner可以在自身契约闭合后证明clean committed，Prepare
不复制或扩大该证明。TLS用于建立普通host HTTPS
连接并减少无关失败，不是内容identity或provenance owner；CA、resolver、Python和shared-library identity不进入
`ResolvedPreparePlan`或PrepareResult。

## 保留机制

以下`SCAFFOLD-PREP-001/002`机制继续有效：

- `ResourceIdentity`保持closed/versioned `file/v1` envelope：

```text
zero+resource:v1/file/v1?sha256=<64-lowercase-hex>&size=<canonical-decimal>
```

- ResourceSpec只拥有resource name、ResourceIdentity、ordered configured sources和dynamic local source ceiling。
- resource没有consumer role、materialization role、license、provenance或release membership字段。
- URL是opaque locator；不得从URL、redirect、sidecar checksum或`build_info.json`导出ResourceIdentity。
- CLI `--add-source`只能按用户给定顺序prepend ResourceSpec授权的`project:`或`file:`candidate；不能动态增加HTTPS。
- 每个resource拥有独立managed directory和同一把全range Linux OFD read/write lock。
- manual Debug永不隐式Prepare；Build、Image、Check、Make和backend不得在输入缺失时取得网络资源。
- interactive Auto Debug可以`allow-https`；CI offline和Release固定`reuse+deny`。
- consumer在共享锁下重新验证CAS object并复制到sealed memfd；锁外只消费memfd，不重开CAS path。
- BuildOutputNamespace writer/consumer lock和private artifact snapshot保持`SCAFFOLD-PREP-002`现行设计，不属于本次简化范围。
- 许可证、NOTICE、SBOM和provenance继续由独立compliance/distribution owner管理。

## 删除与推迟

若本文确认，以下要求从首个Prepare实现包删除，而不是保留为隐藏的完成条件：

- 从Git object执行Scaffold module的isolated phase-zero loader。
- `ProjectImplementationClosure/v1`和`HostRuntimeManifest/v1`。
- persistent Git batch reader、module sealed loader、runtime mapping和shared-library inventory。
- project-owned DNS broker、DNS transcript、显式address election和peer-class authority record。
- TLS provider、CA bundle、resolver configuration和certificate chain identity绑定。
- 自定义TLS wire budget、MemoryBIO证明和worker mapping不变证明。
- resource directory incarnation、durable attempt sequence和16-slot plan/result ring。
- 持久quarantine state及其跨ResourceIdentity recovery protocol。
- 为每个rename/fsync crash窗口发布跨重启terminal PrepareResult。
- helper/QEMU owner chain、pidfd目标fd readback和完整`scaffold.sealed-execution-input.v1`证明。

## 取代范围与唯一事实图

本文确认时按以下精确范围原子取代旧契约，而不是与旧要求并存：

| 旧owner | 被本文取代的范围 | 确认后唯一owner |
|---|---|---|
| `SCAFFOLD-PREP-001` Authority输入与网络闭包 | phase-zero、`ProjectImplementationClosure/v1`、`HostRuntimeManifest/v1`、DNS/TLS/runtime attestation | 本文`可信边界`、exact loaded config identity和`简化HTTPS取得` |
| `SCAFFOLD-PREP-001` Plan/Result与Auto attachment | Admission/AttemptRequest、AttemptPlan、16-slot pair、`scaffold.prepare-input-evidence.v1` | 本文最小ResolvedPreparePlan、PrepareResult及top-level command result |
| `SCAFFOLD-PREP-001` Consumer Snapshot | pidfd/QEMU fd readback、完整`scaffold.sealed-execution-input.v1`proof | 本文typed `PreparedInput`及`scaffold.sealed-execution-input-preparation.v1`receipt |
| `SCAFFOLD-PREP-001/002` Release selection与preflight | committed-only ReleaseSpec admission、旧Prepare state/record/proof依赖 | partial绑定exact loaded selection；本文只读CAS preflight及per-step重新验证/seal |
| `SCAFFOLD-PREP-001` Local Source及Make handoff | ASCII-only path、`O_NOATIME` admission、CAS pathname handoff命令 | 本文canonical Unicode locator与普通atime语义；managed CAS永不作为Make/manual path |
| `SCAFFOLD-PREP-002` HTTPS、resource directory与consumer handoff | 旧worker ABI、store state和`PreparedExecutionInputBinding/v1 -> sealed proof`图 | 本文body pipe、最小store和下述唯一consumer binding |
| `SCAFFOLD-PREP-002` prepared-resource selection | `allowed_resources/default_resource`及`--prepare-resource` | 首包typed firmware slot中的固定`resource = "ovmf"` |

`SCAFFOLD-PREP-002`的ResourceIdentity/ResourceSpec分离、typed execution-input slot、slot整体继承和完整BuildOutputNamespace章节继续有效。
确认package必须同步把`SCAFFOLD-PREP-001/002`对应段标为由本文取代，不能只改变本文状态。

确认后的唯一事实流为：

```text
exact loaded config + CLI selection
  -> ResolvedPreparePlan
  -> PrepareResult(REUSED|PUBLISHED) or Release per-step readonly validation
  -> PreparedInput(live sealed memfd + preparation record)
  -> Debug/Release consumer result
```

Auto Debug consumer binding只在其result中绑定profile、slot、fixed resource、ResourceIdentity、effective policy、PrepareResult identity和
preparation record identity。Release result直接绑定Release step、slot、fixed resource、ResourceIdentity、effective policy和该step的preparation
record identity；首child前availability preflight不建立identity节点。它们不是第二份source election或CAS authority，不生成
`PreparedExecutionInputBinding/v1`或完整sealed proof。

若未来真实需求要求认证host tool/runtime、远程attestation、跨重启审计历史或对抗同UID进程，必须提出独立机制及可信根，
不能重新塞回`file/v1`取得事务。

## Resource配置与首个OVMF

首个resource固定为`ovmf` direct `file/v1`：

```text
size    = 4194304
sha256  = 2a5cb47b67e043b2aa6df07a04ecf0c5a7bd849b9260fab8b0152d41a1f87c87
```

发布方承诺维护locator稳定性，消费者不与镜像仓库commit同步。配置使用无redirect的direct HTTPS locator；当前候选为：

```text
https://raw.giteeusercontent.com:443/yywd123/ovmf-bin/raw/master/builds/
848c6da0883d58e0822c39092bb1646d21591b4ff9cf15fe55bbd431634e2fec/OVMF.fd
```

文档换行仅用于展示，配置中是含显式`:443`的单一exact URL。HTTPS locator identity绑定输入中的exact canonical bytes；首包要求显式
decimal port，不把省略`:443`静默规范化为同一source。Hostname必须非空，拒绝userinfo、query、fragment、control byte和非HTTPS scheme。
首包拒绝redirect、认证、proxy、cookie、netrc和content decoding。

发布目录的`SHA256SUMS`、`THIRD_PARTY_NOTICES.md`、`build_info.json`和`LICENSES/`属于独立compliance evidence，不是
Prepare source list member。Zero可在compliance记录中固定其identity，但Prepare不下载、解析或据此接受OVMF bytes。

## 简化HTTPS取得

HTTPS source使用host Python/TLS/runtime作为明确TCB，并在受监督的独立worker process中执行，以获得有界deadline；
Supervisor不重新实现DNS或TLS，并且是staging file的唯一writer：

1. 顶层resolver在任何managed/network effect前冻结exact URL、ResourceIdentity、source order、network policy和预算。
2. Supervisor创建唯一staging ordinary file、bounded body pipe和closed terminal channel，启动一个worker process。Staging fd不交给worker。
3. Worker使用closed environment，禁用proxy、credential、cookie、netrc和redirect，执行一次HTTPS `GET`。
4. Worker只向body pipe写response body，最多写`ResourceIdentity.size + 1` bytes；不得获得staging fd，不得fork、clone、exec、spawn
   subprocess或传递body/terminal fd。需要外部client的实现不属于首包。
5. Supervisor从body pipe读取，观察第`size + 1`byte、timeout、非成功status、content decoding或协议错误即失败；只有Supervisor向
   staging写入最多`ResourceIdentity.size` bytes。
6. Supervisor在deadline后kill整个worker process group并wait；成功必须同时满足worker terminal合法、body pipe EOF和直接worker正常退出。
7. Supervisor关闭自己的staging write-capable fd后，从同一inode重新只读打开并独立验证ordinary-file type、exact size和SHA-256；
   worker报告和HTTP metadata不能替代验证。

首包每个HTTPS source deadline为30秒，全部HTTPS source累计deadline为160秒，configured source最多4个、CLI source最多4个、总数
最多8个。这些上限在managed effect前验证。Supervisor在首个HTTPS source前冻结absolute monotonic deadline，每次worker预算为
`min(30 seconds, remaining HTTPS budget)`，不能为每个source重置总预算。Local source读取依赖受信host filesystem，不承诺硬deadline；
阻塞filesystem可能占用resource lock，属于明确host TCB可用性风险。DNS、connect、TLS和HTTP共享单worker deadline，不要求分别建模为authority result。

Exact loaded HTTPS locator授权解析其hostname，但不授权连接loopback、unspecified、multicast、link-local或private address。Worker使用
host resolver结果并进行简单address-class过滤，connect后以`getpeername`核对实际peer属于选定结果；不建立DNS transcript、address
identity或自定义resolver。没有可接受address时本source失败。

HTTPS worker可以使用Python标准库或一个后续明确选择的host client。选型只需进入普通host dependency诊断和最低版本Gate，
不进入内容identity。若host缺少TLS、CA或worker无法启动，本source取得失败；不会扩大authority或接受未验证bytes。

## Local Source

Local locator canonical envelope固定为：

```text
project:<component>/<component>/...
file:///<component>/<component>/...
```

`file:///`中的三个slash属于固定scheme/root envelope，后续第一个component不得为空。完整locator按严格UTF-8编码，最大4096 bytes，
拒绝NUL、surrogate和encode/decode不能逐code point round-trip的字符串；不接受`file:/`、`file://host/`、backslash或percent-encoded
替代拼写。Component以`/`分隔，不能为空或`.`、`..`，不执行Unicode、percent、大小写或filesystem normalization。

`project:`只接受上述canonical project-relative path，拒绝absolute path和symlink escape；Linux实现优先使用
`openat2(RESOLVE_BENEATH|RESOLVE_NO_MAGICLINKS|RESOLVE_NO_SYMLINKS)`。是否使用`RESOLVE_NO_XDEV`由项目workspace边界决定，
不是ResourceIdentity事实。

`file:`表示用户显式委托读取一个absolute ordinary file。实现拒绝NUL、空component、`.`、`..`、symlink、device、FIFO、socket和动态伪文件，并从同一fd完成
copy前后`fstat`及hash。普通host filesystem因读取产生的atime更新属于显式read delegation的host metadata effect，不要求
`O_NOATIME`或read-only/noatime mount证明；Prepare仍不得在source目录创建、删除、rename或写入文件。

Local locator按CLI/TOML解码后的exact Unicode string处理，以`os.fsencode`或等价host filesystem encoding一次性编码并要求严格round-trip。
普通空格和非ASCII文件名允许，只要host encoding可逆且component满足上述结构规则。

## Managed Store与崩溃语义

managed root保持项目内：

```text
output/scaffold-workspace/prepare-v1/resources/<resource-name>/
  lock/resource.lock
  staging/<invocation-nonce>.part
  objects/sha256/<expected-sha256>
```

Project-scoped init lock固定为`output/.scaffold-prepare-v1-init.lock`，只创建`scaffold-workspace/prepare-v1/`祖先和永久resource lock inode；
旧`output/.scaffold-workspace-init.lock`或`prepare/`下任意inode都不参与新协议。若`output/`缺失，init owner先按anchored durable mkdir协议
创建；随后以`O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW`和mode `0600`打开init inode，验证owner/mode/ordinary type/link count及同一anchored
pathname readback，使用全range `F_OFD_SETLK/F_WRLCK`和冻结deadline。新建inode必须`fsync(output)`并readback；协议参与者永久不得unlink、
rename或replace该inode，unsafe既有inode在任何更深namespace write前失败。Lock fd不得进入任何child或`pass_fds`。

不建立resource state、incarnation、sequence、records ring或persistent quarantine。每次invocation的plan、source observations和terminal
result由现有`output/scaffold-results/prepare/<run-id>/`事务结果owner保存；这些诊断记录不是CAS authority。

当前prototype从未形成公开或兼容承诺，新实现使用上述独立`prepare-v1/`namespace，永不读取、迁移或兼容旧`prepare/`下的
state/records/quarantine/lock/CAS。旧root只由维护者在协议外隔离或删除，不能成为新init、lookup或cleanup输入。永久lock inode不替换规则从
新init owner首次创建`prepare-v1/`资源起生效。合法旧CAS bytes如需复用，只能作为显式`file:`source重新进入exact验证，不能由迁移器采信旧state。

Managed root必须从anchored repository dirfd逐级解析和创建。每个component拒绝symlink、非directory ancestor、owner不符、group/other
writable及意外跨mount；全部open、unlink、rename和directory `fsync`相对于已验证dirfd执行。无法证明边界时在任何managed write前失败。

每个resource只有一个永久`lock/resource.lock` inode。一个project-scoped轻量init lock只负责durable创建managed ancestors和该永久inode，
不拥有generation、incarnation或其他state。永久resource lock一旦创建，协议参与者永不unlink、rename或replace。Prepare和consumer均
anchored打开同一inode；consumer/Release不得创建缺失lock。锁固定使用`F_OFD_SETLK`、`SEEK_SET,start=0,len=0`，Prepare writer为
`F_WRLCK`，consumer为`F_RDLCK`。Lock fd从open起必须`FD_CLOEXEC`，不得进入worker、helper或任何`pass_fds`集合。

Init owner相对已验证`lock/` dirfd以`O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW`和mode `0600`打开resource lock，验证ordinary type、expected
owner/mode、link count为1及同pathname device/inode readback；新建时完成`fsync(lock parent)`和anchored readback后才释放init lock。既有inode
任一事实不符即fail closed，不创建fallback inode。

`ensure` Prepare取得排他锁后：

1. Anchored打开现有CAS object并验证ordinary-file type、size和SHA-256；合法则`REUSED`。
2. CAS缺失或不合法时，安全删除不合法的managed object并`fsync`其parent；不解释为source或provenance事实。
3. 在任何source effect前枚举`staging/`：只接受canonical nonce命名、expected owner/mode的ordinary file，删除全部旧invocation文件并
   `fsync(staging parent)`；unknown entry或cleanup失败直接`PUBLICATION_ERROR`。随后每个source使用本invocation唯一`O_EXCL` staging文件；
   失败后只删除自己的staging。
4. staging验证成功后`fsync(file)`，以no-replace rename发布到content-addressed destination，再`fsync(object parent)`。
5. 从destination重新只读打开并验证type、size和SHA-256后，本invocation才可返回`PUBLISHED`。

rename前失败表示本次未发布。rename后到最终readback之间失败时，本次返回`ERROR`且不得启动consumer；不要求跨重启保存
`PUBLICATION_UNCERTAIN`状态。下一invocation在同一锁下重新验证当前CAS：exact object可安全`REUSED`，其他状态按损坏object处理。
这是一条新的明确语义，不把“上一次结果不确定”重解释成“当前bytes未经验证”。

`reuse`只取得共享锁并执行第1步验证；CAS缺失或不合法立即返回`UNSATISFIED`，不得unlink、创建staging、取得排他锁或执行任何managed
directory `fsync`。Offline Auto和Release只调用这一reader路径，不能复用`ensure` writer入口再以flag抑制部分effect。

OFD lock只协调正常Scaffold invocation。手工修改managed目录、恶意同UID进程和不参加协议的工具保持非目标。

## Consumer与sealed memfd

Auto Debug或Release只读edge取得resource共享锁，anchored打开CAS object并重新验证exact identity，然后复制到
`MFD_ALLOW_SEALING` memfd，readback hash并施加：

```text
F_SEAL_WRITE | F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL
```

Scaffold到helper、helper到QEMU仍使用显式closed `pass_fds`。QEMU firmware argv必须唯一引用
`/proc/self/fd/<exact-fd>`，不得同时保留manual或CAS path。Helper在启动QEMU前重新验证fd type、size、hash、seal mask并确认argv
引用同一fd。

首包不要求pidfd下的QEMU目标fd readback、完整owner/process chain或稳定execution-proof ABI。Consumer result只保存
`scaffold.sealed-execution-input-preparation.v1`诊断receipt，绑定ResourceIdentity、memfd observation、seal mask和QEMU argv identity；
它证明本次Scaffold准备了什么输入，不证明host未被篡改、QEMU持续持有fd、上游provenance或release membership。

Consumer owner传递一个同时拥有live memfd和已验证preparation record的typed `PreparedInput`，不得把fd、size、hash和preparation identity
作为互不校验的独立参数。Helper重新验证live fd与record中的ResourceIdentity一致后才启动QEMU。

跨进程handoff使用两个closed fd：sealed firmware memfd和只读sealed preparation-record memfd，并同时传递expected record identity与
resolved edge中的expected ResourceIdentity。接收方重算record identity、拒绝unknown字段，再用record中的ResourceIdentity验证live firmware fd；
receipt只能记录该验证器返回的identity。QEMU只继承firmware fd，不继承record fd。Release启动Debug/production child时必须传递这一resolved
edge handoff；child禁止重新解析manual path、Auto selector或自行Prepare。

Preparation record本身是closed canonical JSON：

```text
schema             = "scaffold.sealed-execution-input-preparation.v1"
resource_identity  = <canonical ResourceIdentity string>
memfd_device       = <canonical uint>
memfd_inode        = <canonical uint>
memfd_type         = "regular-memfd"
memfd_size         = <ResourceIdentity.size>
content_sha256     = <ResourceIdentity.sha256>
seal_mask          = 15
identity           = SHA-256("Zero Sealed Execution Input Preparation v1\0" || canonical-record-without-identity)
```

Record拒绝unknown字段，最大2048 bytes。Owner写完后对record memfd施加并readback与firmware相同的
`F_SEAL_WRITE|F_SEAL_GROW|F_SEAL_SHRINK|F_SEAL_SEAL`，再通过`/proc/self/fd/<n>`重开只读fd并关闭全部write-capable引用。
接收方先验证record fd type/size/seals/canonical identity，再验证firmware fd的device/inode/type/size/hash/seals与record完全一致。QEMU argv
identity由helper验证后进入外层consumer result，不进入pre-handoff preparation record。

## Profile与policy

`SCAFFOLD-PREP-002`的typed `execution_inputs.<slot>`和按slot整体继承继续有效。首包只有一个真实firmware resource，prepared slot固定包含
`resource = "ovmf"`和`consumer_role`；不提供`allowed_resources/default_resource`或`--prepare-resource`。出现第二个真实可替换resource前，
不得恢复通用selector。

首包profile class保持：

| Profile | 输入owner | Prepare policy | Network policy |
|---|---|---|---|
| `qemu-integration` | `manual-workspace` | `forbid` | `deny` |
| `qemu-integration-auto-prepare` | `prepared-resource` | `ensure` | 用户可选`allow-https|deny` |
| `qemu-integration-auto-prepare-offline` | `prepared-resource` | `reuse` | `deny` |
| Release OVMF edge | `release-readonly-prepared-resource` | `reuse` | `deny` |

manual profile不读取CAS，Auto profile不读取manual path。Build、Image和Check不声明Prepare resource dependency。Release只在实际selected
QEMU step需要OVMF时取得shared lock、验证并seal现有CAS；缺失或损坏直接失败，不初始化、修复或下载。

完整有效CLI/policy矩阵为：

| 入口 | 默认 | 允许override | Resource selector | `--add-source` | CAS缺失/损坏 |
|---|---|---|---|---|---|
| `./scaffold prepare <resource>` | `ensure + allow-https` | `--network-policy allow-https|deny` | positional resource；首包只配置`ovmf` | 允许该resource授权的local prepend | 按policy取得；全部source失败则失败 |
| manual Debug | `forbid + deny` | 不允许Prepare参数 | 固定manual firmware slot | 不允许 | 只检查manual path，缺失即失败 |
| interactive Auto Debug | `ensure + allow-https` | 可降为`deny`，不可改变Prepare owner | profile固定`resource = "ovmf"` | 允许`ovmf`授权的local prepend | 取得或失败 |
| offline Auto Debug | `reuse + deny` | 不允许提升 | profile固定`resource = "ovmf"` | 不允许 | 失败，零network/repair effect |
| Release OVMF edge | `reuse + deny` | 无CLI override | exact loaded ReleaseSpec固定`resource = "ovmf"` | 不允许 | 失败，零network/repair effect |

`prepare --network-policy deny`仍可尝试显式或exact loaded local source，但不能尝试HTTPS。`reuse`从不删除、修复或取得CAS。

ReleaseSpec中的每个实际QEMU step显式声明firmware typed slot和固定resource。应用`--only`并展开selected step的普通Build/Image
prerequisites后，Release resolver必须在首个child step前按distinct ResourceIdentity执行一次零修复、零网络的非权威availability preflight；任一lock/root/object
缺失、busy或invalid时不启动任何child step。Preflight不授权后续使用，每个QEMU step启动前仍独立执行
`reuse+deny -> shared lock -> verify -> sealed memfd`。同一次Release中多个QEMU step各自建立private memfd，不跨step保留live fd或CAS pathname。
现有manual OVMF path必须与Release edge迁移同批删除，禁止双owner。

KARCH-012架构要求已经生效；当前实现cutover完成前，OVMF只可作为`ProductionArtifactSet.execution_inputs`中的独立执行输入观察，不进入其Zero artifact
member集合。实现完成原子cutover后，随系统分发或由Release profile选择的OVMF必须按firmware role进入唯一`System ArtifactSet`；PrepareResult和preparation
receipt都不能选择membership，该authority只属于Release/System resolver。

所有Release invocation只在PREP-003事实中绑定exact loaded ReleaseSpec/config和实际repository observation；Prepare不建立或扩大committed
repository claim。Dirty `--only`保持`PARTIAL_PASS`、无receipt。完整Release是否能签发可信milestone receipt继续由Release owner决定；当前live
worktree起止检查的ABA缺口须由独立Release候选闭合，PREP-003确认不得被引用为该缺口已关闭。

## Result与错误

Prepare接口仍是experimental，首包不建立稳定ABI，但同一次实现线不能使用开放式record。Canonical JSON统一使用UTF-8、对象key按byte
lexicographic order、无多余空白、整数canonical decimal、拒绝float/duplicate/unknown field，并设置16384-byte上限。最小identity图为：

```text
ResolvedPreparePlanIdentity = SHA-256("Zero Resolved Prepare Plan v1\0" || canonical-plan-without-identity)
PrepareResultIdentity        = SHA-256("Zero Prepare Result v1\0" || canonical-result-without-identity)
```

Plan直接绑定本次实际使用的closed配置投影，不绑定整个`scaffold.toml`：字段恰为schema、resource name、ResourceIdentity、ordered source
descriptors、effective prepare/network policy及consumer selection context；CLI local prepend作为exact descriptor进入ordered list。无关Build/Check/
Release字段、注释和未选择profile不进入plan identity，完整workspace/repository observation继续由top-level command result拥有。Result字段恰为：

| Plan字段 | 类型与closed语义 |
|---|---|
| `schema` | exact `scaffold.resolved-prepare-plan.experimental-1` |
| `resource_name` | canonical resource name；首包为`ovmf` |
| `resource_identity` | canonical `zero+resource:v1/file/v1?...` string |
| `sources` | 最多8项ordered SourceDescriptor |
| `prepare_policy` | `ensure|reuse` |
| `network_policy` | `allow-https|deny` |
| `consumer` | closed ConsumerContext |
| `identity` | `ResolvedPreparePlanIdentity` |

SourceDescriptor字段恰为`origin = CONFIG|CLI`、`kind = project|file|https`和exact `locator`；CLI只允许前两种kind。
ConsumerContext恰为`{kind: explicit-prepare}`或
`{kind: auto-debug, profile: <canonical-name>, slot: firmware, resource: ovmf}`，不嵌入完整profile、argv或无关配置。

PrepareResult字段恰为：

- schema、ResolvedPreparePlanIdentity、resource name和ResourceIdentity。
- effective prepare/network policy。
- closed terminal resolution及`consumer_allowed`。
- selected source index或`CAS`。
- network attempted和CAS postcondition。
- PrepareResultIdentity；CAS不建立ResourceIdentity之外的第二个content identity。

其机械schema为：

| Result字段 | 类型与closed语义 |
|---|---|
| `schema` | exact `scaffold.prepare-result.experimental-1` |
| `plan_identity` | exact `ResolvedPreparePlanIdentity` |
| `resource_name` | 与plan相等 |
| `resource_identity` | 与plan相等 |
| `prepare_policy` | 与plan相等 |
| `network_policy` | 与plan相等 |
| `resolution` | `REUSED|PUBLISHED|UNSATISFIED|ACQUISITION_FAILED|VERIFICATION_FAILED|PUBLICATION_ERROR` |
| `consumer_allowed` | 仅`REUSED|PUBLISHED`为true；仍须top-level command在成功unlock后另行授权 |
| `selected` | `REUSED`时恰为`{kind: CAS}`；`PUBLISHED`时恰为`{kind: SOURCE, index: <uint>}`；其他为null |
| `network_attempted` | boolean |
| `cas_postcondition` | `EXACT|UNCHANGED_INVALID_OR_ABSENT|NO_EXACT_OBJECT_PUBLISHED|REVALIDATION_REQUIRED`，与下表逐行对应 |
| `identity` | `PrepareResultIdentity` |

Parser必须逐层重算identity并拒绝旧`SCAFFOLD-PREP-001/002`plan/result/attachment schema；旧记录只作人工诊断历史，不可成为reuse、
consumer或migration输入。Top-level command result沿用各command现有identity owner，不创建Prepare共享父identity。

Source index固定为从0开始的`plan.sources`数组下标；`selected.kind=SOURCE`的index必须小于source count。Diagnostic attempt按实际执行顺序
严格递增、不得重复、kind必须等于对应plan source且index必须小于source count；diagnostic存在时，selected source对应最后一条
`SUCCESS` attempt，成功后不得存在后续attempt。

每次invocation可另写`scaffold.prepare-diagnostics.experimental-1` bounded非权威diagnostic。顶层字段恰为`schema`、`plan_identity`和最多8项
`attempts`；每项字段恰为`index`、`kind`、`reason`、`observed_size`、`observed_sha256`和`http_status`。`observed_size`为null或
`0..ResourceIdentity.size+1`的canonical uint，其中`size+1`表示oversized detector的有界观察；`observed_sha256`为null或64 lowercase hex，
只在exact-length candidate完成独立digest时非null；`http_status`为null或`100..599`，`HTTP_STATUS`时必须非null。它不进入plan/result
identity，也不能授权consumer。Reason映射固定为：local缺失/权限/结构分别为`LOCAL_NOT_FOUND|LOCAL_DENIED|LOCAL_UNSAFE`；resolver失败为
`DNS_FAILED`，无可接受或peer不匹配为`ADDRESS_REJECTED`，TLS/CA为`TLS_FAILED`，非成功HTTP status为`HTTP_STATUS`，非法framing、禁止的
content encoding或其他HTTP语义错误为`HTTP_PROTOCOL`，累计deadline为`TIMEOUT`，EOF前不足/超过expected size为`TRUNCATED|OVERSIZED`，
其他body/local读取失败为`READ_FAILED`，exact-length digest不匹配为`HASH_MISMATCH`，无法取得更具体typed terminal的worker异常退出为
`WORKER_FAILED`；被Supervisor独立验证并选中为`SUCCESS`。Raw exception和建议文本只进入bounded log；CLI可按reason输出一条非权威修复建议。

显式Prepare及实际执行Auto Prepare的Debug command result嵌入closed `prepare_terminal` union，字段恰为`kind`、`plan_identity`、`result_identity`、`reason`和
`cas_postcondition`：

- `RESULT`：plan/result identity均非null，reason为null，CAS postcondition与PrepareResult一致。
- `NOT_STARTED`：result identity为null，reason为`REJECTED|STORE_INIT_FAILED|LOCK_UNAVAILABLE|STORE_INVALID`，plan identity按拒绝时点为值或null，
  CAS postcondition为`UNOBSERVED`。
- `RESULT_ERROR`：plan identity非null、result identity为null、reason为
  `RESULT_PUBLICATION_FAILED|INTERRUPT_QUIESCE_FAILED|STAGING_CLEANUP_FAILED|UNLOCK_FAILED`，CAS postcondition为`REVALIDATION_REQUIRED`。
- `INTERRUPTED`：result identity为null、reason为`USER_INTERRUPT|HOST_TERMINATION`，plan identity按中断时点为值或null，CAS postcondition为
  `REVALIDATION_REQUIRED`。

该union不建立独立identity。显式Prepare command result使用
`SHA-256("Zero Prepare Command Result v1\0" || canonical-command-without-identity)`；Auto Debug由其现有canonical result identity覆盖
同一union。Parent只有在PrepareResult成功readback、resource lock成功释放且typed `PreparedInput`完成接管后，才可在自己的closed字段中授权
consumer；PrepareResult的`consumer_allowed=true`单独不能启动consumer。

显式`command.json`字段恰为`schema = scaffold.prepare-command-result.experimental-1`、`prepare_terminal`和`identity`，拒绝其他字段；
通用run metadata由同目录现有外层manifest拥有，不复制进该identity。

`prepare_terminal`只用于显式Prepare和实际执行Auto Prepare的Debug。Auto Debug result另含一个nullable `prepared_input_edge`，字段恰为：

```text
input_owner                = AUTO_DEBUG
consumer_key               = <resolved Debug profile canonical name>
slot                       = "firmware"
resource_name              = "ovmf"
resource_identity          = <canonical ResourceIdentity>
prepare_policy             = ensure | reuse
network_policy             = allow-https | deny
prepare_result_identity    = <exact PrepareResultIdentity>
preparation_record_identity = <verified record identity>
qemu_argv_identity         = <helper-verified argv identity>
```

Auto只有在QEMU launch edge建立后该字段非null；其`consumer_key/slot/resource/policy`必须与resolved Debug plan逐字段相等，
`prepare_result_identity`必须等于同一parent中`prepare_terminal.result_identity`，record中的ResourceIdentity必须等于该PrepareResult。

Release result不含`prepare_terminal`，而含按`expanded_steps`顺序排列、数量不超过selected QEMU step预算的closed `firmware_edges`数组；每个
实际selected QEMU step恰有一项且`consumer_key`不得重复：

```text
consumer_key                = <expanded Release step canonical name>
slot                        = "firmware"
resource_name               = "ovmf"
resource_identity           = <canonical ResourceIdentity>
prepare_policy              = "reuse"
network_policy              = "deny"
status                      = READY | FAILED | NOT_REACHED
failure_reason              = null | PREFLIGHT_UNAVAILABLE | LOCK_UNAVAILABLE | STORE_INVALID |
                              UNSATISFIED | UNLOCK_FAILED | RECORD_ERROR | HANDOFF_ERROR | STEP_NOT_REACHED
preparation_record_identity = <verified identity when READY | null when FAILED>
qemu_argv_identity          = <helper-verified identity when READY | null when FAILED>
```

`READY`要求failure为null且两个identity非null，并且只在shared lock成功释放后形成；`FAILED`要求除`STEP_NOT_REACHED`外的closed reason非null且
两个identity为null；`NOT_REACHED`恰使用`STEP_NOT_REACHED`且两个identity为null。
Preflight失败时，所有引用该ResourceIdentity的selected step按expanded顺序形成`PREFLIGHT_UNAVAILABLE`，不启动child。Edge的slot/resource/policy
必须等于resolved step，record中的ResourceIdentity必须等于edge。数组进入既有Release result identity，不能由preflight diagnostic、step名称
邻接或child重新解析补造。

配置、selector、预算、平台能力和policy错误在managed effect前拒绝。Source-local DNS/TLS/HTTP/path/read失败可以继续下一个source；
只有worker正常结束并交付exact expected byte count后，独立hash不匹配才属于`VERIFICATION_FAILED`。截断、oversized、协议错误和读取失败
属于`ACQUISITION_FAILED`。Managed lock、任意staging cleanup、CAS publication和result publication错误终止本次事务。Raw library exception只进入bounded diagnostic log，不进入
identity或稳定reason。

最小terminal表为：

| Resolution | 含义 | CAS postcondition | `consumer_allowed` |
|---|---|---|---|
| `REUSED` | 当前CAS已重新验证 | exact object available | true |
| `PUBLISHED` | 本次完成rename、fsync和最终readback | exact object available | true |
| `UNSATISFIED` | `reuse`下CAS缺失或损坏 | absent或invalid，未修复 | false |
| `ACQUISITION_FAILED` | 所有允许source均未交付exact expected byte count | 无新object | false |
| `VERIFICATION_FAILED` | 至少一个source交付exact expected byte count但独立hash不匹配，且没有source成功 | 无新object | false |
| `PUBLICATION_ERROR` | 任意managed staging cleanup、CAS commit、fsync或最终readback失败 | 当前状态须由下次重新验证 | false |

上表逐行对应的`cas_postcondition`依次为`EXACT`、`EXACT`、`UNCHANGED_INVALID_OR_ABSENT`、
`NO_EXACT_OBJECT_PUBLISHED`、`NO_EXACT_OBJECT_PUBLISHED`和`REVALIDATION_REQUIRED`。`RESULT_ERROR`不是可发布的PrepareResult resolution；它只由
top-level command result记录，CAS postcondition不得推导，后续使用前必须重新持锁验证。

配置、selector、budget或platform拒绝发生在Prepare result owner建立前时，由顶层command result记录`REJECTED`，不得创建managed namespace。
`PUBLICATION_ERROR`只描述本次调用，不建立persistent uncertain state。

Plan形成后的中断由top-level owner先latch，禁止继续source election，再kill并wait HTTPS worker process group、关闭body/terminal pipe；若本次
staging已创建则删除并`fsync`其parent，最后正常unlock。全部quiesce、cleanup和unlock成功时，Owner不伪造PrepareResult，而按上述union发布
`INTERRUPTED`，CAS为`REVALIDATION_REQUIRED`。任一步失败改为`RESULT_ERROR`，reason按首个失败固定为
`INTERRUPT_QUIESCE_FAILED|STAGING_CLEANUP_FAILED|UNLOCK_FAILED`，不得以diagnostic掩盖managed错误。Host强制终止导致来不及发布时不存在
成功command result，后续同样只能重新持锁验证。

多source聚合优先级固定为：任一source成功即`PUBLISHED`；否则任意exact-length candidate发生hash mismatch则
`VERIFICATION_FAILED`；否则为`ACQUISITION_FAILED`。Managed cleanup/publication错误覆盖source聚合结果并成为`PUBLICATION_ERROR`。

每个顶层Scaffold invocation在其他transaction effect前建立自己的command result owner。显式Prepare使用
`output/scaffold-results/prepare/<run-id>/command.json`；Auto Debug和Release使用各自既有result owner。Prepare terminal result无法durable
publish时，该独立owner记录`RESULT_ERROR`并禁止consumer；若command result自身也无法发布，进程以非零退出且没有任何可消费成功证据。

`ensure`模式的显式Prepare或interactive Auto Debug是唯一允许调用project-scoped init owner的入口；resource lock缺失时，它先在任何
source/network effect前durable创建managed ancestors和永久lock inode，bootstrap失败由top-level command result记录`STORE_INIT_FAILED`。
`reuse`、manual、offline和Release从不调用init owner，resource lock缺失直接记录`LOCK_UNAVAILABLE`。对所有模式，既有lock unsafe、open失败、
busy或acquire timeout使用`LOCK_UNAVAILABLE`；其他managed namespace结构不合法使用`STORE_INVALID`。这些reason均
`consumer_allowed=false`，waiter不得创建、修复或删除resource内容。正常事务中已发布的PrepareResult保持其历史事实；后续排他锁unlock失败
只由外层`prepare_terminal=RESULT_ERROR/UNLOCK_FAILED`表示并禁止consumer，不得试图原地改写PrepareResult。

## 实现迁移

确认后，当前实现探索按最小正确改动迁移：

保留并收窄：

- `prepare_model.py`中的ResourceIdentity、ResourceSpec、source selector和typed execution-input模型。
- per-resource OFD lock、exact staging/CAS验证和content-addressed object布局。
- HTTPS worker的独立process边界；其request ABI必须一次性替换为body/terminal pipe，Supervisor成为唯一staging writer并执行独立size/hash验证。
- `prepared_input.py`的memfd copy/hash/seal primitive。
- `common.run_command(pass_fds=...)`及helper对prepared fd和argv的一致性验证。
- 已完成的BuildOutputNamespace和consumer-private artifact snapshot。

删除或重写：

- resource incarnation、sequence、16-slot record和persistent quarantine实现。
- 当前`prepare_store.py`应直接重写为最小store，不增加`simplified mode`或保留失效state兼容路径。
- 以完整execution proof domain命名但缺少host-independent证据的record。
- 自定义DNS candidate authority、global-unicast policy和TLS runtime identity逻辑。
- 显式`ca_bundle`参数和配置；HTTPS使用`ssl.create_default_context()`或等价系统CA入口，不建立隐藏CA path selector。
- 未经typed error分类的宽泛`except Exception` source fallback。
- 任何把Prepare CAS path直接交给QEMU或同时保留manual fallback的入口。
- 当前把firmware fd、size、hash和任意preparation identity拆开的handoff；改为firmware/record双fd的typed `PreparedInput`。
- Release通过普通child CLI重新解析firmware owner的路径；改为Release parent传递resolved edge，child不得自行选择输入。
- Auto Debug在Build effect之后才建立result owner的顺序；纯解析后必须先建立command result owner再执行Build/Prepare。
- Prepare acquisition/store/worker的eager import；非Prepare命令只依赖纯typed model，effect模块按实际prepared edge lazy加载。
- `file:`的`O_NOATIME` admission、flag readback及其拒绝测试；改为普通只读anchored open和copy前后`fstat`。
- 只允许`[A-Za-z0-9._-]`的local path segment grammar；按本文exact host encoding规则迁移。

公开`prepare` CLI、Auto Debug profile和Release edge只能在迁移、测试及复审完成后启用；确认本文不等于当前prototype自动获得完成状态。

## 验证与退出条件

实现至少覆盖：

- wrong size/hash、truncated/oversized response、redirect、proxy、timeout、全部source失败。
- HTTPS resolver返回loopback/private/link-local/multicast及connect peer不匹配。
- CLI source越权、source数量超限、固定`resource = "ovmf"`和slot整体继承反例；`--prepare-resource`必须被拒绝。
- 两个Prepare writer、Prepare writer与Debug/Release reader的OFD lock竞争。
- stale staging、损坏CAS、rename前失败、rename后fsync/readback失败及下一invocation重新验证。
- local path escape、symlink、FIFO/device/socket及copy期间source变化。
- sealed memfd exact seal mask、两级`pass_fds`、QEMU argv fd绑定和manual/Auto互斥。
- 跨进程record fd identity重算、record/live firmware mismatch、伪造identity和Release child重新解析输入反例。
- Worker request ABI不得含staging fd；child继承fd集合恰为body-write、terminal-write及明确标准fd，并在真实child中证明staging fd不可访问。
- CI offline和Release在缺失/损坏CAS时零network、零Prepare repair effect。
- Release在首个child step前按distinct ResourceIdentity完成selected firmware只读preflight，并在每个实际QEMU step启动前重新验证和建立private memfd。
- Build writer/consumer snapshot现有并发Gate继续通过，并新增artifact source必须属于所持锁的exact `namespace.object_dir`反例。

真实网络Gate只证明指定host/TLS/runtime环境下可以取得匹配ResourceIdentity的bytes，不证明上游provenance或其他mirror可用性。
Release Gate必须使用预先准备的CAS和`deny`，不得依赖公网。

## 确认问题

维护者确认本文时同时确认：

1. Host OS、Python、DNS、TLS和系统CA作为开发工具链TCB，不再由Prepare自测量或认证。
2. 删除phase-zero、HostRuntimeManifest、16-slot recovery和完整QEMU fd attestation要求。
3. 保留exact ResourceIdentity、ordered sources、per-resource OFD lock、atomic CAS、sealed memfd和Release `reuse+deny`。
4. 允许显式`file:`读取产生普通host atime metadata effect。
5. 允许rename后失败由本次`ERROR + no consumer`及下一invocation重新验证CAS闭合，不持久化跨重启uncertain状态。
6. 本文按`取代范围与唯一事实图`原子取代旧attachment/proof/binding和通用resource selector，保留typed slot与BuildOutputNamespace。
7. Interactive authority绑定exact loaded config而不冒充committed；只有完整非partial Release可由其repository owner建立clean committed claim。
8. Release按distinct ResourceIdentity执行非权威只读preflight，并对每个step重新验证；实现完成KARCH-012原子cutover后，firmware membership只由System
   resolver拥有。

## 独立审查finding处置

首轮三视角fresh-context审查及受影响视角定向复审已完成。下表历史短写按机械规则解释：`CLOSED`=`ACCEPTED; CLOSED`，
`DEFERRED...`的disposition为`DEFERRED`，`REJECTED`的disposition为`REJECTED`，`ACCEPTED; ...`首项即disposition；后续文字只是closure/evidence，
不创建第五种处置状态。

| ID | Severity | Disposition / Closure shorthand | 修订位置 |
|---|---|---|---|
| `PREP3-SEC-001` managed namespace缺少anchored fail-closed边界 | HIGH | `CLOSED` | `Managed Store与崩溃语义` |
| `PREP3-CON-001` permanent OFD lock inode owner未闭合 | HIGH | `CLOSED` | `Managed Store与崩溃语义` |
| `PREP3-SEC-002` worker退出不能证明staging writer消失 | BLOCKER | `CLOSED` | `简化HTTPS取得` |
| `PREP3-SEC-003` connect address authority未定义 | HIGH | `CLOSED` | `简化HTTPS取得` |
| `PREP3-DOC-001` framework owner仍要求旧attachment/proof | MEDIUM | `CLOSED` | 本文及`build-test-framework.md`同步 |
| `PREP3-USE-001`有效CLI/policy需跨三文档推导 | HIGH | `CLOSED` | `Profile与policy` |
| `PREP3-USE-002`Release consumer edge未闭合 | HIGH | `CLOSED` | `Profile与policy` |
| `PREP3-USE-003`terminal reason过粗 | MEDIUM | `CLOSED` | `Result与错误` |
| `PREP3-USE-004`atime迁移未列出 | MEDIUM | `CLOSED` | `实现迁移` |
| `PREP3-USE-005`local path grammar不必要受限 | MEDIUM | `CLOSED` | `Local Source` |
| `PREP3-CON-002`160秒总deadline不可覆盖local filesystem | HIGH | `CLOSED` | `简化HTTPS取得` |
| `PREP3-IMP-003`旧store不能增量收窄 | HIGH | `CLOSED` | `实现迁移` |
| `PREP3-IMP-004`rename后错误缺少顶层terminal owner | HIGH | `CLOSED` | `Result与错误` |
| `PREP3-CONS-005`Release仍有manual pathname双owner | HIGH | `CLOSED` | `Profile与policy` |
| `PREP3-CONS-006`preparation identity与live fd分离 | MEDIUM | `CLOSED` | `Consumer与sealed memfd` |
| `PREP3-R2-TERM-001`terminal集合与聚合优先级不唯一 | HIGH | `CLOSED` | `Result与错误` |
| `PREP3-R2-PATH-001`local locator wire grammar未冻结 | HIGH | `CLOSED` | `Local Source` |
| `PREP3-R2-CLI-001`完整矩阵遗漏resource selector | MEDIUM | `CLOSED` | `Profile与policy` |

上述定向复审结论只覆盖当时已知finding。维护者要求扩大审查边界后，四个新fresh context从文档权威、全事务安全、普通维护者和实现迁移
重新构造模型；去重后的finding处置如下：

| ID | Severity | Disposition / Closure shorthand | 处置 |
|---|---|---|---|
| `PREP3-GLOBAL-001`旧001/002取代集合不封闭 | BLOCKER | `CLOSED` | 新增`取代范围与唯一事实图` |
| `PREP3-GLOBAL-002`删除旧父节点后identity图未定义 | BLOCKER | `CLOSED` | plan直接绑定相关配置投影并冻结最小plan/result identity，拒绝旧record |
| `PREP3-GLOBAL-003`dirty interactive配置冒充committed authority | HIGH | `CLOSED` | 改为exact loaded config；committed证明仅由Release owner建立 |
| `PREP3-GLOBAL-004`firmware membership与KARCH-012冲突 | HIGH | `CLOSED` | 区分当前PAS execution-input observation与未来System role |
| `PREP3-GLOBAL-005`Release preflight与per-step检查冲突 | HIGH | `CLOSED` | 两阶段均保留，职责不同 |
| `PREP3-GLOBAL-006`旧prototype namespace处置未定义 | MEDIUM | `CLOSED` | 使用独立`prepare-v1/`namespace，永不读取旧root |
| `PREP3-GLOBAL-007/008`状态和导航误述PREP-002 | MEDIUM/LOW | `CLOSED` | 同步`current.md`及文档导航 |
| `PREP3-GLOBAL-USE-001`失败原因不可行动 | HIGH | `CLOSED` | canonical result保持最小；attempt reason作为closed bounded非权威diagnostic |
| `PREP3-GLOBAL-USE-002`让Prepare写入manual canonical path | HIGH | `REJECTED` | 会让显式Prepare改变manual owner并恢复隐式双轨；同时明确删除旧CAS-path Make handoff |
| `PREP3-GLOBAL-USE-003`首包通用resource selector缺少第二个真实选择 | MEDIUM | `CLOSED` | 保留typed slot，固定`resource = "ovmf"`并拒绝`--prepare-resource` |
| `PREP3-GLOBAL-IMP-001`prototype仍含staging writer/store/result/fd绑定缺陷 | BLOCKER/HIGH | `ACCEPTED` | 提交`125e55f`按`实现迁移`一次性替换旧入口；定向implementation review及最终closure review完成 |
| `PREP3-GLOBAL-IMP-002`Release child编排尚无typed live-fd handoff | BLOCKER | `ACCEPTED` | 提交`125e55f`完成typed sealed双fd handoff且未保留双owner阶段；implementation review完成 |
| `PREP3-GLOBAL-IMP-003`BuildOutput允许跨namespace artifact path | HIGH | `ACCEPTED` | exact BuildOutput namespace和readonly consumer已实现并完成定向验证与review |
| `PREP3-GLOBAL-IMP-004`Release live worktree起止检查存在ABA窗口 | HIGH | `DEFERRED TO RELEASE CANDIDATE` | PREP-003不声称闭合repository freeze；可信milestone receipt需独立immutable snapshot设计 |
| `PREP3-GLOBAL-IMP-005`internal runner全局环境并发混合 | MEDIUM | `DEFERRED` | 当前top-level为独立进程且matrix串行；若开放进程内并发，须先移除全局环境输入 |
| `PREP3-GLOBAL-IMP-006`Prepare effect模块进入所有CLI eager import closure | MEDIUM | `ACCEPTED` | 非Prepare命令只依赖纯typed model，store/network模块lazy加载；implementation review完成 |
| `PREP3-R3-ID-001`plan/result字段仍不能机械重算 | HIGH | `CLOSED` | 冻结Plan、SourceDescriptor、ConsumerContext和Result exact schema |
| `PREP3-R3-RESULT-001`失败terminal的selected/CAS语义不闭合 | HIGH | `CLOSED` | 冻结selected union、CAS postcondition映射并把`RESULT_ERROR`留给command owner |
| `PREP3-R3-DOC-001`候选CLI被误称为已确认入口 | MEDIUM | `CLOSED` | `build-test-framework.md`区分已确认事务方向与PREP-003候选CLI |
| `PREP3-R4-CMD-001`top-level Prepare terminal未冻结 | HIGH | `CLOSED` | 冻结embedded union及显式Prepare command result identity |
| `PREP3-R4-INDEX/DIAG-001`source index与diagnostic typed范围不唯一 | HIGH/MEDIUM | `CLOSED` | 冻结0-based引用、顺序、范围、null和success约束 |
| `PREP3-R4-READONLY-001`reuse可能执行writer删除路径 | HIGH | `CLOSED` | 独立shared-lock reader，零unlink/staging/fsync |
| `PREP3-R4-INT-001`effect后中断没有terminal owner | HIGH | `CLOSED` | top-level `INTERRUPTED`、worker quiesce和CAS revalidation语义 |
| `PREP3-R4-RECORD-001`跨进程preparation record schema未冻结 | HIGH | `CLOSED` | 冻结record字段、identity、seal和双fd验证顺序 |
| `PREP3-R4-REL-001`PREP-003误授予Release committed receipt claim | HIGH | `CLOSED` | 明确不扩大Release authority，ABA留给独立Release候选 |
| `PREP3-R4-NS-001`新init lock路径未冻结 | MEDIUM | `CLOSED` | 固定`.scaffold-prepare-v1-init.lock`并排除旧inode |
| `PREP3-R5-RESULT-001`Auto/Release outer result不能表达多step edge | BLOCKER | `CLOSED` | 冻结Auto nullable edge与Release ordered bounded edge array |
| `PREP3-R5-REPLACE-001`旧committed-only Release admission仍可复活 | HIGH | `CLOSED` | replacement矩阵纳入partial exact-loaded selection |
| `PREP3-R5-INT-001`interrupt cleanup失败terminal冲突 | HIGH | `CLOSED` | quiesce成功才`INTERRUPTED`，否则closed `RESULT_ERROR` reason |
| `PREP3-R5-INIT-001`init lock没有永久inode协议 | HIGH | `CLOSED` | 冻结anchored创建、OFD锁、durability、readback和never-replace |
| `PREP3-R5-STAGING-001`崩溃staging残留无界 | HIGH | `CLOSED` | ensure writer在source前closed枚举并清理旧nonce |
| `PREP3-R5-SCHEMA-001`Result prose与字段表不一致 | MEDIUM | `CLOSED` | 删除多余CAS observation字段，ResourceIdentity仍是唯一内容identity |
| `PREP3-R6-EDGE-001`prepared edge不能机械绑定parent | BLOCKER | `CLOSED` | 使用parent canonical consumer key并冻结逐字段相等关系 |
| `PREP3-R6-REPLACE-001`正文仍误述所有Release为committed | HIGH | `CLOSED` | 顶层可信边界同步partial exact-loaded语义 |
| `PREP3-R6-TERM-001`正常unlock失败存在双terminal owner | HIGH | `CLOSED` | 保留已发布Result历史，外层唯一记录`RESULT_ERROR/UNLOCK_FAILED` |
| `PREP3-R6-INIT-001`resource lock创建/durability未冻结 | HIGH | `CLOSED` | 与init lock同等级验证、parent fsync和same-inode readback |
| `PREP3-R7-SOURCE-001`局部文字仍把source误称committed | HIGH | `CLOSED` | 全部改为exact loaded或显式source |
| `PREP3-R7-RELEASE-001`Release错误引用Prepare terminal union | HIGH | `CLOSED` | Release改用每selected QEMU step closed `firmware_edges` union |

全部候选层finding经fresh-context定向复审关闭，最终全局closure review为`NO FINDINGS`。除明确defer到Release候选的ABA及未来进程内并发项外，
Implementation Gate已由提交`125e55f`和后续implementation closure review关闭；这些历史状态不建立release evidence。

确认后，本文按上述精确范围取代`SCAFFOLD-PREP-001/002`。未列出的BuildOutputNamespace、typed slot、许可证和provenance职责继续以原确认
文档为准；旧Local Source、Make CAS handoff、selector、attachment、proof或Release Prepare条款不得以“未列出”为由复活。
