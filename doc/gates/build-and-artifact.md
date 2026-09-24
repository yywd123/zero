# Build / Release Engineering Gate

状态：`REQUIRED CONTRACT`

本文只定义Build、artifact与Release必须验证的声明、证据和不能外推的范围。当前Build/Release机制见
`doc/engineering/build-test-framework.md`，当前实现缺口见`doc/status/current.md`与`doc/status/current_todo.md`，历史迁移记录见
`doc/archive/gates/build-and-artifact-history.md`。

## Build Required Evidence

- Release必须覆盖声明的compiler/mode/personality矩阵；每个BuildResult绑定exact profile、compiler/tool identity、repository identity、
  source/config identity和artifact roles。
- LTO必须同时进入compile和link，并由artifact-level evidence证明object/link结果确实使用对应GCC LTO或Clang LLVM IR路径。
- Kernel ELF必须拒绝RWX LOAD、executable stack、unresolved symbol、unsupported dynamic relocation、missing build-id及越界section/symbol。
- EFI转换必须绑定exact input ELF、ImageSpec、timestamp policy、ImageBase、relocation directory及included production payload；同一输入重复转换的
  archived bytes必须可复现。
- Generated header/include/Make fragment/JSON mirror只进入object/output tree，参与identity与cleanup；source tree中的ignored/generated候选不得
  成为Build input或oracle。
- Production kernel、architecture production、kernel integration、architecture integration和userspace guest使用互斥正向source group；
  production artifact不得携带test symbol、payload、registration、relocation或injection branch。

## Artifact Required Evidence

- 当前`ProductionArtifactSet`必须内容寻址并绑定BuildResult、repository identity、ELF、EFI、production bootstrap artifact及每个软件成员的exact
  byte length/hash；QEMU使用的外部OVMF只作为独立`execution_inputs`绑定，不是Zero artifact或release member。convenience path不得替代identity。
  完成当前登记的原子cutover后，由`System ArtifactSet`取代该名称和owner，不得长期并列。
- Generic production smoke必须消费归档ArtifactSet，不得从可变default output path重新选择artifact。
- Integration runtime manifest、seed、iterations和focused selection不改变canonical kernel Build identity；每次run使用private staging并绑定
  exact runtime input identity。
- Artifact cleanup必须删除受控generated output，但不得删除失败run的唯一raw evidence、typed result或receipt。

## Root Bundle与System Evidence

状态：`REQUIRED CONTRACT`

本节Gate用于验证KARCH-012的Kernel closure隔离、opaque Root Bundle candidate、mode-bound verified launch以及authority/identity分离高层边界；
下述证据字段、CAS事务、ArtifactSet、平台challenge/observation、release manifest和oracle均由本Gate及其引用的engineering/distribution契约拥有，
不由KARCH-012冻结格式。

- Typed Kernel build record证明exact Kernel artifact由所引用closure/recipe产生；Root Bundle Manifest绑定member runtime package/artifact投影及exact sealed
  bundle bytes。最终System ArtifactSet以role/schema-labeled canonical graph引用这些派生边、root-policy/mode-applicability source record、启动模式、首验证器
  构件/launch description及外层启动artifact，原子取代`ProductionArtifactSet`且不得合并或替代子identity。
- Production/test Root Bundle共用format和transport；认证root policy与首验证器必须拒绝production中的test-only member、role、capability plan和
  terminal policy。Kernel artifact不得包含role parser或test-only launch分支，只通过同一mode-bound authorization算法处理后继component。
- Required Root Bundle negative matrix还覆盖mode confusion、sealed candidate mutation、member substitution、错配认证descriptor/首验证器和未授权
  capability/terminal/retry plan。每项只能形成对应pre-launch rejection，不得发布canonical target、launch commit或completion PASS；缺少任一反例
  证据时本Gate不完整。
- 只改变外部component/member内容的双构建必须证明Kernel source/include/generated/config/link closure和Kernel-owned artifact语义不变；whole-tree
  metadata变化单独记录，不能算作Kernel closure变化或掩盖真实反向依赖。
- Kernel build在内容寻址、只读、无ambient fallback的hermetic execution root和唯一初始为空的private output root中运行；复用只允许完整action
  identity寻址的CAS。Kernel Closure Manifest覆盖TU、depfile/header、generator transitive input、configuration、build recipe、archive/link member、
  link map及全部tool runtime closure。Action Request Identity绑定schema/generator/validator、argv、environment、canonical working directory、stdin、
  execution-platform/namespace policy、tool/input、声明output集合和前驱Action Result identity；clock/random/network/host identity/`uname`/`umask`必须固定进入pre-execution
  identity或禁止。Action Result Identity绑定request、exact output tree和validator result；CAS按request查询唯一immutable result并重验全部绑定。Root外
  read/exec、跨transaction写入、orphan object、mutable overlap、cache key不完整、unknown/invalid schema或无法追溯输入直接失败。CAS命中必须重新
  验证record、input/output hash、前驱边及validator成功结果，不能只比较key。
  路径和mutation检查只提供反例证据。
- 随发行选择的firmware/trust configuration进入System ArtifactSet。Platform Applicability Descriptor绑定发行预期条件、支持范围、策略及封闭
  versioned measurement inventory。Platform Launch Challenge domain在measurement前签发并绑定Descriptor/System/外层配置/boot/launch/attempt/scope/
  expiry及observer issuer/key generation/scope/revocation revision，Observation consume与revocation cutover gate原子排序并重新验证revision，receipt只引用
  terminal。Observer Authority/Revocation domain拥有issuer tuple；replacement/revocation关闭旧入口并默认撤销outstanding challenge。Survivable类型必须
  预先绑定唯一successor revision和一次性transfer规则。Platform Launch Observation由当前授权observer绑定这些身份、machine/platform、
  boot/launch incarnation和measurement scope，并完整枚举当前
  firmware、Secure Boot `db`/`dbx`、TPM policy及其他信任/认证状态。可观测内容绑定digest/version，不可观测内容typed unknown并fail closed；
  stale/replay、unknown/已撤销issuer或scope不完整直接失败。Gate验证当前认证链、授权scope、replacement/revocation状态，并从Descriptor inventory、
  实际measurement、launch incarnation和一次性challenge重新派生coverage/freshness；不得信任Observation自述结论。Observation到Descriptor、System、
  外层认证配置和当前attempt的全部派生边均须成立；System不得复制实际观测状态。Descriptor允许的unknown按逐项规则解释，未授权unknown fail closed。
  Gate覆盖challenge issuance-vs-cutover、consume-vs-cutover、旧revision outstanding默认撤销、survivable向exact successor转移、revocation query unavailable、
  expiry/cancel-vs-consume及同challenge并发consume唯一winner。
- Challenge issuance/consume分别验证完整KARCH-003 operation identity、authority、capacity、query、replay、terminal/ACK/tombstone/retirement。Measurement
  inventory逐项证明immutable或challenge-bound post-issuance freshness；可变跨项事实必须共享snapshot/cut revision并验证mutation fence，混合时点失败。
- Distribution Release Manifest是唯一source/license compliance聚合owner；它引用且不得改写System ArtifactSet，并为每个runtime artifact绑定按role
  匹配的唯一typed provenance edge：Kernel build record、Component Build/Provenance Record、external binary provenance result或对应bundle/descriptor/
  config/boot/firmware来源record，再绑定deterministic source archive、NOTICE、SPDX SBOM、适用source offer及Platform Applicability Descriptor。
  Gate逐record验证exact artifact及适用source/recipe/tool/action/来源事实，并拒绝第二owner或把不可重建/外部binary伪装为source-derived；
  Manifest不得把自身或receipt列入member closure；独立构造record证明manifest，闭包外receipt绑定manifest/record/签发authority并作为terminal root。
  Root Bundle/System不直接绑定source/license identity。缺失、错配或第二聚合owner
  直接失败，完整release receipt必须直接绑定该manifest及applicability descriptor；实际runtime/hardware evidence另绑定当前Platform Launch
  Observation及其到System、外层认证配置和launch attempt的派生边。

## Release Required Evidence

- 完整ReleaseTransaction只能从已提交、clean HEAD开始。开始、每个子结果接收点、ArtifactSet发布、结束及receipt发布前都必须验证同一
  `commit + content identity + dirty=false`。
- 全部Check/Build/Debug/Matrix结果必须绑定Release起始repository identity；任一mismatch、dirty transition、HEAD switch或unknown identity
  立即fail closed，不得继续发布receipt。
- Focused/`--only`运行可以接受dirty candidate，但只能产生`PARTIAL_PASS`，不得生成milestone receipt。
- Milestone receipt必须绑定ReleaseResult、ordered step results、ArtifactSet和exact repository identity，并明确
  `formal_hardware_release=false`，除非另有独立正式硬件发布contract。
- 当前`ProductionArtifactSet`是`current.md`登记的未迁移偏差，不得与`System ArtifactSet`并行成为owner。实现完成原子cutover后，
  上述ArtifactSet必须是唯一System ArtifactSet；完整release receipt还必须绑定唯一Distribution Release Manifest及Platform
  Applicability Descriptor，不能只绑定runtime artifact closure。实际launch/hardware receipt绑定当前Platform Launch Observation。
- Required step的`SKIP`、`INCOMPLETE`、tool failure、timeout或evidence缺失不得聚合为完整PASS。

## 证据边界

- Milestone receipt是同一工作区内防止绕过aggregate、复用旧artifact或误用partial result的工程证据，不是签名、remote attestation或
  hostile-maintainer threat model。
- QEMU/OVMF、TCG/KVM及software relocation证据不能替代非OVMF firmware、真实APIC/IOMMU/device、真机或正式hardware release。
- Gate PASS不建立ABI稳定分叉；ABI maturity只由`doc/abi/lifecycle.md`及独立稳定基线记录决定。
