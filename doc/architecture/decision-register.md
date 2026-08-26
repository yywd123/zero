# 整体架构决策登记

状态：`ACTIVE`

本文只索引整体架构讨论，不在表格中替代完整决策文本。最终结论写入`kernel-architecture.md`或经确认拆出的
唯一专题文档，并从本表链接。

| ID | 领域 | 状态 | 确认阶段 | 当前问题 | 主要输入 |
|---|---|---|---|---|---|
| KARCH-001 | 内核使命与可信计算基 | CONFIRMED | 2026-08-16完成三阶段确认 | 内核准入标准和内核态/用户态边界 | principles、boundary audit |
| KARCH-001-R1 | KARCH-001定向修订 | CONFIRMED | 2026-08-17完成两阶段确认、最终独立复审和最终落盘确认 | owner死亡/effect边界及适用性澄清 | KARCH-003、retrospective review |
| KARCH-002 | 执行上下文 | CONFIRMED | 2026-08-16完成三阶段确认 | 线程/中断/空闲/延后工作统一模型 | principles、execution、concurrency |
| KARCH-002-R1 | KARCH-002定向修订 | CONFIRMED | 2026-08-17完成两阶段确认、最终独立复审和最终落盘确认 | 条件进展、异常继承和CPU fencing | KARCH-003、retrospective review |
| KARCH-003 | 权限与已建立作用 | CONFIRMED | 2026-08-17完成两阶段确认、最终独立复审和最终落盘确认 | 内核对象、能力、作用和撤销关系 | `capability.md`、`memory.md`、`device.md`、independent review |
| KARCH-004 | 权威状态 | CONFIRMED | 2026-08-18完成两阶段确认、独立复审和联合package最终落盘确认 | 唯一事实源、身份和世代 | 边界审计、device/service roadmaps、independent review |
| KARCH-005 | 生命周期 | CONFIRMED | 2026-08-18完成两阶段确认、独立复审和联合package最终落盘确认 | 等待、取消、死亡、回收和清理统一模型 | `execution.md`、`ipc.md`、`capability.md`、`concurrency.md`、independent review |
| KARCH-006 | 内存与硬件作用 | CONFIRMED | 2026-08-18完成两阶段确认、独立复审和联合package最终落盘确认 | 映射、DMA、IRQ和资源所有权 | `memory.md`、`device.md`、`device-graph.md`、`concurrency.md`、independent review |
| KARCH-007 | 信任与引导 | CONFIRMED | 2026-08-18完成两阶段确认、独立复审和联合package最终落盘确认 | 根策略、交接和用户态验证器边界 | `boot-environment.md`、引导专题、边界审计、independent review |
| KARCH-008 | 设备与固件 | CONFIRMED | 2026-08-18完成两阶段确认、独立复审和联合package最终落盘确认 | 提供者、设备图、中断和驱动边界 | `device-graph.md`、`device.md`、independent review |
| KARCH-009 | IPC与服务 | CONFIRMED | 2026-08-18完成两阶段确认、独立复审和联合package最终落盘确认 | IPC原语、会话、监督和重启层次 | `ipc.md`、`services.md`、`execution.md`、independent review |
| KARCH-010 | 可观测性与调试 | CONFIRMED | 2026-08-18完成两阶段确认、修订后复确认、正式独立复审和联合package最终落盘确认 | 日志、调试和终态证据职责边界 | `observability.md`、`debugging.md`、silent boot、KARCH-009、independent review |
| KARCH-011 | 演进与兼容 | CONFIRMED | 2026-08-19完成候选质量复核、维护者第二阶段复确认、完整正式四视角和最终落盘确认 | 架构、实验主线、稳定分叉和兼容关系 | `compatibility.md`、ABI生命周期、entry ABI、independent review |
| KARCH-012 | Root Bundle与Kernel闭包 | CONFIRMED | 2026-08-26最终落盘确认；全部正式finding已关闭 | production/test统一Root Bundle、init外置及同仓外部组件零反向依赖 | `root-bundle-and-kernel-closure.md`、KARCH-001/007、testing/build |
| KARCH-013 | ABI revision identity | PROPOSED | 维护者方向已记录；待两阶段确认和独立复审 | `base_revision + unstable_epoch`、promotion重置及Kernel稳定承诺边界 | `abi-revision-identity.md`、KARCH-011、ABI lifecycle |
| GOV-001 | 独立复审治理修订 | CONFIRMED | 2026-08-17完成两阶段确认、最终独立复审和最终落盘确认 | 最终确认前的独立复审Gate | `document-authority.md`、retrospective review |

## KARCH-012历史与KARCH-013候选质量复审记录

- 2026-08-26在维护者方向记录后、两阶段确认前执行候选质量复审；该复审只检查候选完整性和明显冲突，不是第二阶段后的正式独立复审，
  不能替代后续确认或最终落盘。
- KARCH-012首轮发现test dispatcher范围过宽、Kernel closure闭集证据不足、System ArtifactSet组成不完整、最终映像/授权顺序遗漏及services
  loader自举死锁。候选已保留独立kernel/architecture integration、改用正向owner inventory加实际构建图、补齐聚合identity和
  `construct/seal -> authorize -> consume`顺序；定向复核为`NO BLOCKER/HIGH/MEDIUM FINDINGS`。
- KARCH-013首轮发现合法pair空间、base分配、domain ledger owner、KARCH-011 gate替换及promotion/cutover事务边界不完整。候选已补齐
  `(0,0)`非法、base单调/溢出拒绝、完整pair canonical owner、三个独立治理事务和重评条件；定向复核为
  `NO BLOCKER/HIGH/MEDIUM FINDINGS`。
- 维护者于2026-08-26确认KARCH-012总体方向没有阻塞问题，本记录按第一阶段确认处理，不提升为最终架构裁决；KARCH-012下一Gate是
  第二阶段确认，之后必须由新的fresh context执行正式独立复审。KARCH-013仍待第一/第二阶段确认。
- 维护者随后按展示的精确候选完成KARCH-012第二阶段确认：确认统一Root Bundle envelope/transport、首验证器与认证root policy的member/authority
  选择、Kernel typed launch authorization验证边界、外部component对Kernel production closure零反向依赖、ABI typed result与internal dump分离，
  以及三层manifest/artifact identity；不确认实现完成、KARCH-013或稳定ABI。下一Gate为正式fresh-context独立复审。
- 第二阶段后的正式复审使用四个相互独立fresh context，分别覆盖authority/lifecycle、build/artifact closure、ABI/testing及治理/license。原始finding为
  `2 BLOCKER + 7 HIGH + 3 MEDIUM`，处置如下：
  - `ACCEPTED`：第一阶段记录不足、路径通配式Kernel ABI/MIT owner、mode applicability owner、toolchain/environment closure、typed artifact派生边、
    外层platform/trust identity、dispatcher前launch-attempt result、KARCH-007 root tuple/bootstrap loader显式修订、authorization替换/死亡fence及
    distribution release identity。
  - `DUPLICATE`：bootstrap loader自举歧义并入KARCH-007显式修订；既有`ProductionArtifactSet`与新聚合owner冲突并入typed派生边及唯一聚合owner。
  - 无`DEFERRED`或`REJECTED` finding。修订新增canonical owner和高风险边界并改变候选范围，按治理规则退回第一阶段确认；此前第二阶段确认保留为
    历史记录但不适用于修订后文本。
- 修订后fresh-context finding-closure复核又发现两个残留并均标为`ACCEPTED`：平台提供但可内容寻址的信任状态未进入任何identity，以及
  distribution/license同步文本未明确`Distribution Release Manifest` canonical owner。候选和Gate现要求所有平台实际firmware、Secure Boot
  `db`/`dbx`、TPM policy及其他信任状态进入当时的Platform/Launch Environment identity候选，并由唯一Distribution Release Manifest绑定System ArtifactSet、
  component package/source、deterministic source archive、NOTICE、SBOM、source offer及适用platform identity。再次fresh-context逐项复核结果为
  `CLOSED`：完整receipt直接绑定distribution manifest与适用platform identity，缺失、错配或第二聚合owner均fail closed。该结果只关闭finding，
  不替代修订后候选重新执行第一/第二阶段维护者确认及正式独立复审。
- 维护者随后对修订后候选重新完成第一阶段确认，明确确认问题范围、核心术语、目标/非目标和总体职责模型，包括KARCH-007认证root tuple及
  bootstrap loader部署选择的显式修订；不确认wire/schema实现、KARCH-013或稳定ABI。下一Gate为修订后精确不变量的第二阶段确认。
- 维护者随后对修订后完整精确不变量完成第二阶段确认：确认root-policy/applicability绑定、bootstrap loader顺序、launch authorization
  lifecycle/fence/query、dispatcher前typed result、逐文件ABI/package contract owner及许可证分类前置边界、tool/environment build closure、typed artifact派生图及
  System/Platform/Distribution identity边界；不确认实现完成、KARCH-013或稳定ABI。下一Gate为新的正式fresh-context独立复审。
- 新的第二阶段后正式复审使用四个全新fresh context，发现`2 BLOCKER + 7 HIGH + 2 MEDIUM`，全部标为`ACCEPTED`，无`DEFERRED`、`REJECTED`或
  `DUPLICATE`：pre-boot applicability record与runtime instance身份环、authorization issuance恢复/容量准入、consume到首线程commit窗口、
  envelope前target identity、tool runtime hermetic closure、platform observation owner/freshness、launch result到dispatcher completion关联、handoff
  timeout/retry矩阵、launch result schema/parser/verdict owner、KARCH候选identity误写入CONFIRMED distribution段，以及技术owner与copyright/
  `relicense_authority`混淆。修订拆分source record/runtime fact和platform applicability/launch observation，补齐issuance/consume KARCH-003事务、
  原子first-thread commit、typed result/handoff链及hermetic build，并再次因核心模型变化退回第一阶段确认。
- 新一轮修订后的fresh-context finding-closure复核覆盖上述全部accepted finding及handoff竞态、platform派生边和工程同步残留，结果为
  `NO FINDINGS/CLOSED`。该复核不是第二阶段后的正式最终复审；下一Gate仍是维护者重新执行第一、第二阶段确认。
- 维护者随后对最新修订重新完成第一阶段确认，确认pre-boot/runtime applicability拆分、issuance/consume可恢复事务、原子首线程commit、
  launch-attempt/handoff owner、hermetic build、platform applicability/observation和技术owner/许可证权利分离的总体职责模型；不确认实现、
  KARCH-013或稳定ABI。下一Gate为精确不变量第二阶段确认。
- 维护者随后对最新完整精确不变量再次完成第二阶段确认，覆盖applicability派生、issuance/consume事务、原子first-thread commit、launch-attempt
  canonical owner、handoff fence/retry、completion关联、hermetic tool closure、platform freshness派生边及distribution/license分离；不确认实现、
  KARCH-013或稳定ABI。下一Gate为最终正式fresh-context独立复审。
- 最终正式复审使用四个全新fresh context，发现`2 BLOCKER + 6 HIGH + 3 MEDIUM`，全部标为`ACCEPTED`：handoff前operational effect窗口、runtime
  applicability授权派生验证、launch-attempt admission、completion publication authority/query、component source-to-binary provenance、platform
  measurement inventory/challenge、hermetic output/action freshness、target union阶段、diagnostic-intent顺序及后续Semantic候选重建旧ArtifactSet owner。
  修订将first-thread限制为handoff-only能力、handoff原子激活operational plan，补齐attempt/completion KARCH-003事务、Component Build/Provenance
  Record、platform challenge和per-action build DAG，并再次因核心effect/provenance模型变化退回第一阶段确认。无`DEFERRED`、`REJECTED`或`DUPLICATE`。
- 最终修订后的fresh-context finding-closure复核覆盖launch effect/admission/completion、diagnostic intent、component provenance、hermetic action DAG、
  platform inventory/challenge/observer、System/Distribution owner和后续Semantic同步，结果为`NO FINDINGS/CLOSED`。该结果不替代重新执行两阶段确认。
- 维护者在审阅`init`、system process和ordinary process的initial capability plan、逐层attenuation及死亡语义后，选择删除handoff-only first-thread阶段，
  采用atomic launch commit：Kernel在任何target指令执行前原子消费authorization、安装精确完整initial capability plan、提交first-thread、发布
  launch-commit identity并预装适用completion authority/query。该选择按最新修订第一阶段确认处理；service `READY`和业务completion继续是独立
  userspace协议。下一Gate为atomic模型精确不变量第二阶段确认。
- Atomic修订的fresh-context定向复核接受并关闭三组finding：commit unknown必须形成`definitely-not-committed`或Process已fence且全部effect经query证明
  contained/quiesced；initial capability plan逐entry验证source/type/rights/scope/target/flags/generation/lineage/quota且后续传播封闭；测试合同完整绑定
  stage/terminal及boot/root-policy/attempt/immutable launch-commit/Process tuple。修订后finding-closure结果为`NO FINDINGS/CLOSED`；该结果不替代第二阶段
  维护者确认。
- 维护者第二阶段确认atomic launch commit精确不变量：任何target指令前原子消费authorization、逐项验证并安装bounded initial capability plan、提交
  first-thread、发布immutable launch identity并预装completion authority/query；失败无partial plan/thread/consume；unknown commit只有确定未提交或
  Process已fence且全部effect已quiesce才可重试；所有process使用同一capability机制且无`CAP_ALL`/名称隐式权限；capability与hardware effect独立结算；
  `init`死亡先形成Process terminal，system terminal只由预授权独立事务提交。下一Gate为正式fresh-context独立复审。
- 正式fresh-context独立复审接受并修订八项finding：atomic commit必须绑定sealed INERT construction state并拒绝未枚举authority/effect；launch committed
  后默认不可重试，只有authorization预声明、收费并封闭participant的retry effect set例外；attempt/completion/Process各自拥有独立terminal；host只验证
  canonical completion commit proof；Distribution按artifact role引用唯一typed provenance edge；hermetic action identity封闭working directory/stdin及
  non-file ambient input；Platform Launch Challenge和Observer Authority/Revocation分别建立canonical owner；System ArtifactSet只称runtime/boot owner。
  这些改变重开核心职责与失败语义，候选退回第一阶段确认；此前atomic两阶段确认不覆盖本次修订。
- 原四个正式独立复审context完成定向finding closure：launch sealed-state/MOVE rollback与封闭retry set、role-matched provenance/non-file hermetic input/
  runtime owner、attempt/completion/Process terminal与host commit proof均为`CLOSED`；Platform Challenge owner关闭后追加的observer revision/cutover finding也在
  绑定issuer/key/scope/revision、consume与cutover原子排序、默认撤销和exact-successor transfer后为`CLOSED`。当前正式finding全部关闭，但候选仍须重新
  执行两阶段确认和最终复审，不得把finding closure提升为架构确认。
- 维护者重新完成第一阶段确认：atomic commit只接受sealed INERT且完整authority/effect集合与plan精确相等的target；launch committed后默认不可重试，仅
  authorization预声明、收费并封闭participant的retry effect set例外；launch attempt、component completion和Process lifecycle分别拥有terminal；
  Platform Challenge与Observer Authority/Revocation分别拥有canonical domain；Distribution按artifact role引用唯一provenance owner，Kernel build action
  禁止或身份化全部ambient input。下一Gate为修订后的第二阶段精确不变量确认。
- 维护者重新完成第二阶段确认：consume以单一commit冻结并验证exact construction state、安装plan、提交thread/identity/completion authority，失败不消费
  authorization或MOVE source；attempt/completion/Process terminal分离；unknown commit只恢复事实且默认不重试；retry set admission预留全部participant
  settlement容量并与effect gate原子排序；challenge consume与observer revocation cutover原子排序；action CAS封闭非文件输入；每个artifact只有一个
  role-matched provenance edge。下一Gate为全新context最终独立复审。
- 最终fresh-context复审接受并修订六组闭合finding：authorization绑定attempt/terminal/retry contract并认领attempt admission预留；sealed pre-state、
  non-authority reservations、plan delta和committed post-state分离；CAS拆分Action Request/Result identity；Distribution Manifest/receipt作为闭包外证明根避免
  自引用；Platform Challenge issuance/consume完整采用KARCH-003并要求challenge-bound共同snapshot/cut；Root Bundle完整mode/candidate/verifier反例矩阵成为
  required Gate。核心operation和证明链精确语义变化后再次退回第一阶段确认，此前两阶段确认不覆盖本轮修订。
- 最终复审原context完成全部定向closure：authorization source授权retry contract、attempt reservation/跨attempt拒绝、sealed pre/reservation/plan/post及
  completion plan entry；Action Request/Result CAS和闭包外Distribution attestation；Challenge KARCH-003及共同snapshot/cut；完整Root Bundle required Gate
  均为`CLOSED`。`git diff --check`通过；未运行Scaffold。候选无未处置finding，但仍须对本轮修订重新执行两阶段确认。
- 维护者确认最终修订第一阶段职责范围：source policy授权attempt/terminal/retry contract；attempt先预留不可放大的retry slots/settlement credit；atomic
  commit以sealed pre-state、non-authority reservation、plan delta和exact post-state为边界；CAS拆分Action Request/Result；Distribution顶层attestation
  不进入自身member closure；Platform Challenge采用KARCH-003及共同snapshot/cut；完整Root Bundle混淆/篡改矩阵为required Gate。
- 维护者确认最终第二阶段精确不变量：attempt admission在issuance前预留固定retry contract/slot classes/settlement credit，source record授权且issuance只
  认领同一attempt；consume证明`post = authorized base union exact plan`，completion authority为plan entry，唯一commit消费MOVE/激活entry/发布thread，
  失败逐位恢复pre-state；CAS以Request查询唯一immutable Result；Challenge issuance/consume遵循KARCH-003且可变measurement共享challenge-bound
  snapshot/cut；manifest与receipt不自引用。下一Gate仅为维护者最终落盘确认。
- 维护者授权最终落盘。KARCH-012自2026-08-26起为`CONFIRMED`；该确认只冻结架构职责、operation与证明链契约，不声称Root Bundle、Kernel closure、
  launch transaction、Platform observation、Distribution provenance、自动Gate、许可证L0-L4或clean milestone已经实现或通过。

## 2026-08-17独立复审记录

- `GOV-001`：范围覆盖治理权威、单维护者/AI职责、复审不替代维护者裁决及amendment替代关系；发现的状态和历史留痕问题
  已修订，修订后治理一致性复审结果为`READY`。
- `KARCH-001-R1`：范围覆盖架构健壮性及与KARCH-003的owner death/effect边界；发现的提前冻结和术语歧义已回到两阶段确认，
  修订后复审结果为`READY`。
- `KARCH-002-R1`：范围覆盖可满足性、多架构异常/CPU fencing及与KARCH-003预算关系；发现的无条件进展和证明标准问题已回到
  两阶段确认，修订后复审结果为`READY`。
- `KARCH-003`：分别从架构健壮性、用户/API友好性、性能/可扩展性和治理一致性完成多轮独立复审。Effect commit fence、
  kernel-owned settlement、typed terminal、unknown-commit两级保留、root/quarantine credit守恒、无关domain串行禁令及修订状态
  等问题均已回到第二阶段逐项确认；最终四视角复审结果均为`READY`。

## KARCH-004独立复审返回记录

- 2026-08-17完成首轮完整候选的架构健壮性、用户/API友好性、性能/可扩展性和治理一致性复审，四视角均返回`NOT READY`。
- 阻塞项集中在canonical owner replacement缺少上级fencing authority、unknown-commit recovery缺少跨声明故障域anchor、
  kernel gate与live userspace owner原子提交边界不清、service identity/READY/publication ownership不完整、现有`graph generation`
  未映射、全局聚合容量和dependency vector无上限，以及snapshot paging/schema/stale disclosure规则不足。
- 上述问题改变第二阶段不变量、失败边界和跨roadmap采用关系，因此按GOV-001返回第二阶段重新确认；修订后必须重新执行完整
  独立复审，当前复审不能作为最终Gate。
- 修订后首轮全新复审中，性能/可扩展性返回`READY`，架构健壮性、用户/API和治理一致性仍返回`NOT READY`。剩余阻塞项为
  userspace owner fencing必须落在权威commit sink、cross-boot deterministic no-ABA与random freshness冲突、paged projection的
  authorization/replay/privacy、rediscovery故障域、operation query最低状态，以及五份受影响既有roadmap同步修订缺失。
- 上述项已再次返回第二阶段：候选增加commit-sink fencing、拒绝无durable issuer的prior-boot revalidation、snapshot authorization/
  lost-reply模型、外部rediscovery anchor和operation query状态，并将`microkernel-boundary-audit.md`、`device-graph.md`、`services.md`、
  `device.md`及`principles.md`同步修订纳入同一待最终批准package。必须再次重新确认并执行全新复审。
- 最终全新复审中用户/API返回`READY`，其余视角发现执行fence内存owner与external commit gate仍需分型、serialized boot-scoped
  reference必须无条件排除、snapshot lease期限、graph shard/interrupt sequence规则、PIO cache使用debug ID及若干roadmap source qualifier
  遗漏。候选和同步roadmap已逐项修订；由于再次改变fencing和public retention边界，必须重新确认后再运行完整复审。
- 纠正后的完整复审中接口与扩展性返回`READY`；健壮性发现上级隔离权限链缺少无环稳定根，治理复审发现KARCH-010通用安全基线
  边界、历史Device段落和登记状态未闭合。候选已增加有界无环隔离链及稳定根失败终态，澄清KARCH-010保留范围，隔离历史Device
  世代文本并修正操作查询状态数量。维护者已明确要求后续不逐项询问确认，因此这些修订保持`PROPOSED`并留待整体审阅。
- 最终定向复审核验有界无环隔离权限链、跨启动引用、操作恢复、KARCH-010保留范围和历史Device边界，修订后结果均为`READY`。
  KARCH-004候选设计和独立复审至此完成，但未获得维护者最终落盘确认，状态继续为`PROPOSED`。

## KARCH-005独立复审返回记录

- 2026-08-18完成首轮候选的生命周期竞态、等待/取消接口、清理有界性和跨专题治理复审，四视角均返回`NOT READY`。
- 阻塞项集中在共同里程碑被误写成严格总序、关闭提交后可能失去推进所有者、不可变生命周期结果与单调回收阶段混合、栈访问
  入口未退役、最后线程退出与创建未共同线性化、正式等待布防/调度阻塞协议不完整，以及清理根信用可被子层放大。
- 候选已拆分关闭主原因、生命周期主结果、KARCH-003作用结算终态和单调里程碑；增加关闭提交的推进所有者/容量原子取得、正式等待
  四阶段布防、取消与操作提交共同闸门、一次性提前取消、期限迟到回调、所有者关闭/已退出分型、不可放大根信用、有限宽限成员集合
  及延迟动作实例核验。上述内容仍须同步四份既有roadmap并进行全新复审，当前不能作为最终Gate。
- 四份同步路线候选已补齐。全新健壮性和治理复审返回`READY`；等待/清理复审唯一残留为既有路线仍将引用计数写成强制算法，
  补充条件替代语句后定向复核返回`READY`。KARCH-005候选设计与独立复审至此完成，但未获得维护者最终确认，继续保持`PROPOSED`。

## KARCH-006独立复审返回记录

- 2026-08-18完成首轮内存正确性、硬件隔离、用户/API与治理复审，四视角均返回`NOT READY`。
- 阻断项包括关闭前缺页安装者可越过拆除补写页表、页表页和地址空间根缺少独立复用协议、作用终态早于资源处置证明、中断控制器
  投递与处理函数排空顺序不闭合、裸硬件中断无法携带软件实例、未知映射提交恢复链不完整，以及若干PCI/IOMMU具体步骤侵入
  KARCH-008。
- 候选已增加映射变更世代和关闭前参与者排空、页表层级/父边及地址空间根拆除协议、处置证明先于终态、平台无关DMA/中断证明
  类别、联合投递/处理函数静默、MMIO处理器本地排序、PIO调度/用户返回共同闸门、DMA故障世代和稳定操作查询。仍须形成六份
  条件生效路线同步候选并进行全新复审，当前不能作为最终Gate。
- 六份同步候选完成后，全新API/治理复审返回`READY`；内存和硬件复审分别发现TLB附接/刷新双漏及旧设备路线顺序冲突。候选改用
  共享串行化域或经证明的全序握手，并明确取代旧中断/DMA简化顺序后，定向复核均返回`READY`。KARCH-006候选设计和独立复审
  至此完成，但未获得维护者最终确认，继续保持`PROPOSED`。

## KARCH-007独立复审返回记录

- 2026-08-18完成首轮信任链、安全、用户/API和治理复审，四视角均返回`NOT READY`。
- 阻断项包括根策略域创建者和唯一胜者不明确、首验证器执行描述可能来自未可信包、引导权限提交未完整绑定KARCH-003事务、验证
  结论缺少不可伪造启动授权、跨启动世代事务和管理器恢复切换不闭合，以及现有验证/调试路线职责冲突。
- 候选已增加已认证根策略描述元组及一次性内核构造器、固定首验证器启动描述、一次性已验证启动授权、全有全无根提交、内部唯一
  引导状态、持久世代事务、旧/新管理租约切换、精确引导闭包和独立调试管理器启动授权。七份条件生效路线同步候选已经形成并
  进入全新复审，当前复审尚未完成最终Gate。
- 全新复审发现storage同步路线误写验证器为授权发行者、启动授权未绑定最终执行映像及services旧双重验证职责残留。修订为验证器
  只请求内核签发、授权绑定最终封印映像/入口/上下文/目标进程，并明确取代旧职责后，信任链、接口和治理定向复核均返回`READY`。
  KARCH-007候选设计和独立复审完成，但未获得维护者最终确认，继续保持`PROPOSED`。

## KARCH-008独立复审返回记录

- 2026-08-18完成首轮设备图、中断协议、用户/API和治理复审，四视角均返回`NOT READY`。
- 阻断项包括声明公共对象契约和混合资源终态不完整、安全组指纹未覆盖可信扫描事实、提供者撤回语义和权限派生来源不明确、
  ACK/rearm可在撤销后迟到解除屏蔽、不可观测边沿和共享线模型不可实现，以及未知提交/管理器死亡可能留下孤儿声明。
- 候选已增加完整/增量清单撤回、跨分片关系规范所有者、内核派生资源权限、全事实依赖指纹、组审查授权、声明close/release/revoke/
  wait/query及成员终态明细、预安装恢复授权、管理器租约/监督接管二选一、重启/撤销硬件串行化、边沿准入、共享线父状态和可查询
  READY结果。四份条件生效路线同步候选已形成并进入全新复审，当前复审尚未完成最终Gate。
- 全新复审发现provider撤回/claim gate、跨分片入边、监督者unknown-commit恢复和旧manager-death/provider-replacement语义仍有残留。
  增加关联完整性所有者、共享查询锚和条件替代后，设备图、声明恢复和中断协议定向复核均返回`READY`。KARCH-008候选设计及
  独立复审完成，但未获得维护者最终确认，继续保持`PROPOSED`。

## KARCH-009独立复审返回记录

- 2026-08-18完成首轮IPC正确性、服务恢复、用户/API/扩展性和治理复审，四视角均返回`NOT READY`。
- 阻断项包括Call提交错误绑定尚未选择的Server、调用监听shutdown不完整、Reply/Completion非单一提交、Completion和MOVE Send缺少
  提交前恢复边界、Session能力包缺少最终commit sink、Connect撤销竞态、Registry替换缺少故障域外恢复锚、Publication未验证
  READY/Process lease、容量未合并根信用，以及快照隐私/回放契约不足。
- 候选已要求用户Call预先持有Completion、Server在receive时绑定、Reply原子消费授权并发布Completion；同步Send返回无歧义结果；
  Connect使用内核撤销租约和结果包提交锚；Registry明确fail-stop/外部监督模式；Publication验证READY/Process/lease；Manager接管与
  Provider重启分型；快照绑定完整授权/schema/策略语境；全部子项共享不可放大结算根。五份同步路线候选已形成并进入全新复审。
- 全新复审四视角仍返回`NOT READY`：接收shutdown可形成新孤儿消息，Send退出竞态仍可丢提交结果，Completion复用及多终态闸门不清，
  Connect未纳入Client死亡且Provider prepared state缺少恢复，Registry/Supervisor稳定所有者与fencing不足，overflow重扫可能截断，快照
  撤权规则未选择，关系根信用枚举不全，以及同步路线和`service generation`治理登记不完整。候选和同步路线已逐项返回修订，须再复审。
- 修订后的完整复审中，IPC正确性、服务恢复和用户/API/扩展性均返回`READY`；治理复审仅发现临时`service generation`规则结束条件
  在正文与登记中不一致，以及最新复审结果尚未落盘。结束条件已统一为KARCH-004、KARCH-009和KARCH-010共同/按依赖批准，并更新
  本记录。定向治理复核通过后，KARCH-009候选设计和独立复审完成，但未获维护者最终确认，继续保持`PROPOSED`。

## KARCH-009/KARCH-010观测术语冲突登记

状态：`RESOLVED; 2026-08-18`

- 冲突范围：现有`observability.md`已确认要求记录`service generation`；KARCH-004/KARCH-009候选把逻辑服务、Deployment、
  Process/Provider、READY、Publication、Session和Registry namespace拆为不同规范所有者及incarnation，拒绝可互换的统一generation。
- 已选裁决：新schema使用带issuer/type的逻辑服务、Deployment、Process/Provider、READY、Publication、Session和Registry namespace
  incarnation；旧`service_generation`只按原schema作为`legacy composite projection`读取，不参与授权、新鲜度或跨重启join。
- 同步处置：`observability.md`、`services.md`、`testing.md`和`kernel-architecture.md`中的条件替代已随联合package生效；临时规则终止。

## KARCH-010预确认候选质量复审返回记录

- 2026-08-18形成首轮候选，范围覆盖规范结果与附加证据分离、普通诊断/强制audit/trace、typed issuer身份与旧`service_generation`
  读取、调试披露/作用/撤销/安全脱离、fatal/diagnostic唯一terminal owner、host/guest verdict分离，以及容量、隐私和schema边界。
- 已形成`observability.md`、`debugging.md`、`services.md`、`testing.md`、`logging-diagnostics.md`、`silent-boot-diagnostics.md`、
  `capability.md`、`execution.md`和`memory.md`条件生效同步候选。本轮是维护者整体审阅前的候选质量复审；因逐项两阶段确认暂停，不能
  替代第二阶段后的正式最终复审Gate。
- 首轮证据安全、调试正确性、terminal诊断和治理复审中，调试正确性返回`READY`，其余返回`NOT READY`。阻断项包括debug授权变更
  缺少规范结果/unknown-commit查询，强制audit保留/回收和revoke保底不足，service身份替代清单不全，diagnostic授权与terminal owner/
  reason/profile未共同仲裁，capture/election顺序冲突，PASS使用不可证明跨域commit顺序，UART耗尽后的end marker承诺冲突，披露profile
  缺少早期fail-closed执行点，以及required/optional未知schema未分型。候选和同步路线已逐项修订，须进行全新候选质量复审。
- 全新候选质量复审中，调试正确性和terminal诊断直接返回`READY`；证据安全仅发现delegate、testing身份全集和queued sink披露同步
  遗漏，治理仅发现复审阶段名称可能与正式Gate混淆。同步候选补齐后两项定向复核均返回`READY`。KARCH-010候选设计、九份条件同步
  和预确认候选质量复审完成，继续保持`PROPOSED`；维护者完成两阶段确认后仍须执行正式独立复审和最终落盘确认。
- 维护者随后明确将KARCH-004至KARCH-010作为同一package完成两阶段确认并请求最终落盘。正式复审中调试、terminal和治理视角返回
  `READY`；证据安全视角返回`NOT READY`，发现evidence reader授权所有者/commit sink未定义、debug attach及reader授权变更缺少
  unknown-commit查询、reader授权变更未纳入mandatory audit，以及第二阶段状态尚未登记。候选已增加分域disclosure manager、内核lease
  commit sink、attach/detach与reader授权操作结果、grant-time关闭/audit预留和terminal outstanding-audit摘要，须执行全新正式复审。
- 全新正式复审继续发现delegate/attach关闭预留、自动session关闭的统一查询锚、detach最终结算查询、testing竞态覆盖和少量同步顺序
  遗漏。候选已增加每个新lease/session的完整关闭保留、全部关闭触发共享canonical close operation、故障域外查询路径和逐项Gate。
  这些改变规范所有者、提交、失败和容量不变量，按治理要求返回第二阶段复确认；复确认后必须重新执行完整正式独立复审。
- 维护者已于2026-08-18明确复确认上述分域disclosure owner、reader/debug授权unknown-commit、grant/delegate/attach完整关闭/audit预留、
  统一session close operation/查询锚、detach结算和terminal outstanding-audit不变量、例外、依赖与失败边界；现重新执行完整正式复审。
- 修订后正式独立复审从证据安全、调试正确性、terminal诊断和治理一致性重新执行，四视角最终均返回`READY`。治理复核确认Release
  artifact失败和未闭合implementation Gate属于当前实现/验证偏差，按`document-authority.md`不能反向否决架构责任边界。KARCH-010及
  KARCH-004至010联合package现已满足最终落盘确认前置条件，但复审本身不改变`PROPOSED`状态。
- 实现与验证偏差不阻塞本package架构确认：截至2026-08-18，Release `production-release-deadline-nmi-smoke`仍因
  `PE relocation block size is invalid`未通过；attenuated kernel-log-read、用户态observability路径及相关Host/QEMU、reader和artifact Gate
  尚未全部闭合。它们只表示当前实现/证据未满足候选约束，不构成ABI promotion或能力已实现声明，后续须在status/deviation与对应Gate跟踪。
- 维护者于2026-08-18在正式复审四视角全部`READY`后明确完成最终落盘确认。KARCH-004至KARCH-010及全部标记同步路线在同一package
  中原子转为`CONFIRMED`/effective；历史复审中的`PROPOSED`和阻断记录继续保留，不代表当前状态。

## KARCH-011预确认候选质量复审返回记录

本节自首轮记录起的所有`READY`/`NOT READY`均为已结束轮次的历史结果；当前状态只由第22行状态表和本节最后一条最终落盘记录确定，
不能从中间轮次反推当前候选质量复核、第二阶段复确认或正式复审结论。本节首轮记录时KARCH-011仍为`PROPOSED`且不生效。

- 2026-08-18形成首轮候选，范围覆盖架构/实现/Gate/milestone/ABI/schema/profile/hardware独立状态轴、兼容承诺登记、experimental
  epoch/reset与artifact绑定、stable promotion/deprecation/retirement/安全撤回、持久schema migration、foreign profile/prefix/quirk及
  migration容量/失败终态。
- 当时的候选裁决未有显式promotion record的“stable low core”不构成stable承诺；KARCH-005至009确认语义通过新experimental epoch迁移，
  旧checkpoint不要求生产兼容shim。`abi/lifecycle.md`、`abi/README.md`、`entry-abi.md`、`compatibility.md`、`roadmap/README.md`、`execution.md`、
  `device.md`、`device-graph.md`、`ipc.md`和`services.md`十份条件同步候选当时已形成并进入预确认候选质量复审。
- 首轮治理一致性复审返回`READY`；ABI生命周期、迁移安全和profile/API视角返回`NOT READY`。阻断项包括Process manifest未绑定KARCH-007
  精确artifact/package/contract和签发者、全局commitment/allocation清单缺失、reset删除旧执行面与旧关系结算/查询冲突、persistent migration
  缺少durable decision/唯一commit sink/writer fencing/故障域外恢复，以及profile commitment、固定package可用性、provider northbound contract、
  prefix原子迁移和quirk确定选择不足。
- 候选已增加显式`NONE`及allocation inventory、KARCH-007一次性ABI execution manifest authorization、audit和drain-before-cutover、
  epoch-neutral terminal query、persistent schema唯一durable commit/recovery模型、reserved字段协商限制、supported/deprecated安全撤回路径，以及
  profile/prefix/provider/quirk完整内容闭包。当时的十份条件同步路线已同步修订并进入全新四视角复审；首轮结果不能作为确认Gate。
- 全新四视角复审均返回`NOT READY`。阻断项为KARCH-007要求kernel-issued授权而同步文本仍可能解释为验证链签发、commitment audit与
  cutover之间未fence新承诺、epoch-neutral query缺少typed authority/retention/recovery、allocation inventory遗漏known tombstone和Spawn、
  `phases.md`/`status/current.md`仍称low core stable、prefix跨domain原子性及authority来源不闭合、旧Process对prefix cutover观察不确定，以及
  profile状态、artifact lookup和quirk解析不够确定。
- 候选已明确ABI manifest是验证器请求、内核签发的KARCH-007授权子记录；audit绑定index/inventory/attestation revision并在cutover前fence
  新承诺；query store预安装typed no-ABA authority并固定故障域外owner、唯一commit、retention/ACK/expiry和tombstone。Allocation inventory
  现列出全部active area、Spawn/Wire及known tombstone；low core逐项登记active syscall `0..8/15..19/38`、object `1`及historical syscall
  `9..14/20..37/39` tombstone，全部禁止复用或重解释。`phases.md`和`status/current.md`当时加入条件替代，package
  当时扩为十二份同步。
- Prefix改为canonical owner原子发布单一immutable incarnation pointer，staging participant不能独立可见；目标authority必须由调用者授权
  衰减，旧Process固定旧incarnation并预留完整drain闭包。Profile改为不可逆`*_PROFILE`状态机，artifact lookup、content closure和quirk
  precedence/inheritance/conflict算法均确定。上述实质修订后须再次执行全新四视角复审，本轮`NOT READY`不能作为确认Gate。
- 修订后的全新四视角复审中，迁移安全、profile/API和治理一致性返回`READY`；ABI生命周期仅发现legacy low-core inventory仍以集合代称，
  未逐项区分当前syscall `0..8/15..19/38`、object `1`和removed allocation。清单现已逐项登记active值与名称，并把`9..14/20..37/39`
  明确为永久tombstone；须对该单点和跨文档同步执行定向复核。
- 跨文档定向复核返回`READY`；ABI inventory定向复核继续发现Waitset `7/8`、Endpoint Call `9/10`和Completion/Reply `7/8/9`
  public right bit未在全局表精确列出，且Spawn被无依据标为epoch 1。清单现已补齐这些rights及相关Wait/Memory Slice rights，并把Spawn改为
  “unpromoted service API；无独立epoch allocation”。须再次定向核验精确inventory，前次`NOT READY`不作为确认Gate。
- 最终ABI inventory定向复核返回`READY`，确认active low-core、全部experimental syscall/public kobject/public object-local rights、Spawn、
  Native Image/Registry Wire及known tombstone均可从全局index和显式链接contract确定，不再依赖开放式header搜索。KARCH-011预确认候选
  质量复审至此完成：完整复审的迁移安全、profile/API、治理视角及最终ABI生命周期视角均为`READY`。状态继续为`PROPOSED`，复审不替代
  维护者第一阶段、第二阶段和最终落盘确认。
- 维护者随后确认第一阶段总体模型：当前全部接口和实现均属于实验主线；新功能始终在实验主线开发；稳定分叉只从精确实验修订建立新的
  契约身份和版本化基线目录，最低保存职责/接口契约、公开声明、符合性测试和发布清单；具体实现是否共享、复制、独立维护或重写由工程
  情况决定。同一稳定基线只允许保持可观察行为不变的澄清、修复、测试加强和实现替换，新增可观察语义必须建立新基线或执行安全撤回。
- 维护者同时要求普通概念优先使用通顺中文；必须保留的英文专有名词需在首次出现时定义，代码和协议标识保持原样。架构正文和十五份条件
  同步已按“实验主线/稳定分叉”模型实质重写。该修订取代此前“实验身份原地提升、删除实验声明、同一稳定版本新增式扩展、冻结具体实现”
  的候选假设，因此此前`READY`复审只保留历史，不能作为修订后候选Gate；须重新执行完整候选质量复审后再进入第二阶段确认。
- 最新复审发现`roadmap/defaults.md`、`engineering/phase-workflow.md`和`doc/README.md`仍保留原地提升路径；三份文档已加入显式条件替代，
  同步包扩为十五份。架构正文也已修正为第一阶段确认完成；这些修订须纳入下一轮完整四视角复审。
- 十五份同步包的首轮完整复审均返回`NOT READY`。阻断项包括稳定身份未进入`Process`类型化契约绑定、并行稳定分叉与实验纪元破坏性换代
  共用关闭旧准入规则、安全撤回未复用持久迁移事务、Construction/Device/Serial公开分配清单缺项、工程流程和Entry ABI仍允许宽松编号复用，
  以及兼容配置档内容闭包和候选中文术语不足。当前候选已逐项修订，前述结果只保留为历史，须再次执行全新四视角复审。
- 第二轮完整复审仍均返回`NOT READY`，范围已收敛为Device属性/类身份、Construction和Registry启动编码清单缺项，应用前缀迁移缺少故障域外
  接管，架构总状态和条件替代范围不准确，以及兼容配置档最低内容与三处术语遗漏。候选已补齐注册值、持久恢复锚和接管规则，扩大显式替代
  范围并完成定向中文修订；本轮结果同样不作为确认Gate。
- 第三轮复审中迁移安全返回`READY`，其余三视角返回`NOT READY`；新增发现为Registry Wire注册值清单、Spawn契约纪元、Entry ABI旧占位
  规则替代范围、配置档完整职责集合、应用前缀稳定身份闭包及少量普通英文术语。候选已补齐这些内容并进入下一轮完整复审。
- 第四轮复审仍返回一项迁移`NOT READY`和三项其他`NOT READY`：Spawn虽登记纪元但缺少公开常量及事务状态显式值，Registry API/协议/Wire
  身份仍未完全分离，生命周期既有规则与KARCH-011条件候选边界不清，状态文档提前写入长期规则，应用前缀遗漏独立线格式绑定。当前已增加
  Spawn、Registry API和Registry协议纪元常量及显式枚举值，拆分索引身份，明确条件生效边界并补齐线格式闭包；本轮结果不作为确认Gate。
- 第五轮四视角仍均为`NOT READY`。发现Registry旧聚合纪元仍存在于实验契约和静态检查、API状态到Wire结果依赖裸强制转换、Spawn重复拥有
  内核对象类型数值、Registry公开状态隐式递增、API/协议换代和Spawn在途事务结算未分离，以及Defaults旧“单一稳定编号空间”未被取代。
  当前已建立原生对象类型唯一owner、显式状态映射和独立Registry API/协议/Wire契约，补齐服务换代结算及Defaults条件替代；须重新完整复审。
- 第六轮复审仍均为`NOT READY`，发现静态检查尚有第二处旧Registry聚合纪元要求、Spawn对象别名和Registry协议注册值索引不清、协议状态表
  缺失、Registry API实现头直接依赖Wire V1常量，以及兼容文档仍有旧英文概念。当前已修正静态检查，明确唯一owner和协议状态表，记录当前
  共同发布包依赖不合并三类身份，并完成定向中文修订。仓库静态检查27/27和默认构建均已通过，仍须全新复审。
- 第七轮迁移安全返回`READY`，其余三视角仍为`NOT READY`。剩余问题为Registry API纪元owner位置、协议事件到Wire事件的数值耦合、独立
  纪元静态防回退检查、协议关系状态表，以及兼容配置档规划名称和旧英文术语。当前已移动API纪元owner、增加显式事件映射和静态检查，
  补齐协议关系终态并中文化相关段落；仓库静态检查27/27和默认构建再次通过，须重新完整复审。
- 第八轮迁移安全继续返回`READY`，其他视角发现`status/current_todo.md`仍允许宽松编号复用、Registry纪元静态检查未验证唯一owner和映射
  防回退、API与actor包格式边界不清，以及配置档规划名称/执行配置/旧术语仍混用。当前已收紧TODO规则，增加独立身份owner头和静态唯一性/
  映射检查，将actor启动块拆为包格式身份，并完成配置档与执行配置分离；仓库静态检查27/27和默认构建再次通过，须重新完整复审。
- 第九轮迁移安全继续返回`READY`，其余视角发现唯一owner扫描范围和逐项映射/Spawn别名静态检查仍不足，历史checkpoint仍保留宽松复用规则，
  Registry协议结果被误称API状态，以及应用前缀未绑定进程执行配置。当前已将owner扫描扩大到全部公开头，逐项验证状态/事件映射和Spawn别名，
  修订checkpoint规则并补齐执行配置绑定；仓库静态检查27/27和默认构建继续通过，须重新完整复审。
- 第十轮迁移安全继续返回`READY`，其余视角发现Phase 4历史checkpoint仍有宽松换号措辞、Registry实验文档遗漏actor启动包身份、已登记值与
  对象墓碑缺少静态校验、内部`REGISTRY_DISPATCH_*`误入协议状态，以及应用前缀只绑定稳定配置档并仍有成片旧英文。当前已逐项修订并强化
  静态Gate；仓库检查27/27继续通过，须重新完整复审。
- 第十一轮仍只有迁移安全返回`READY`。新增发现包括Registry四身份文档修订未保留、child-bootstrap换代遗漏、Entry ABI单一编号空间未纳入
  条件替代、API入口未传递纪元owner、登记值/系统调用墓碑静态覆盖不足，以及兼容文档残余术语。当前已直接重写Registry契约、补齐换代和
  owner传递、扩展逐值静态校验并完成术语清理；仓库检查27/27和默认构建通过，须重新完整复审。
- 第十二轮迁移安全返回`READY`，ABI生命周期、治理一致性和语言/API视角仍为`NOT READY`。发现Native Image与Serial线格式值未进入全局
  分配索引，退役Phase 5 checkpoint仍把旧候选写作当前事实，Registry运行时尚未执行的纪元校验与候选责任边界混淆，且静态Gate未覆盖
  API入口、NASM消费者及逐项对象/系统调用值。当前已补齐索引和Serial版本owner，修正历史checkpoint与实现偏差表述，并扩大静态防回退
  检查；仓库检查27/27、默认构建和主机单测49/49均通过，须以当前树重新执行完整四视角复审。
- 第十三轮四视角均返回`NOT READY`。阻断项包括ABI生命周期内联候选的条件生效范围不完整，并行稳定分叉与破坏性换代的关系结算边界
  混写，安全撤回容量失败可能错误保留不安全基线，`PENDING`查询记录可提前到期，应用前缀未明确封锁旧写入者后再取快照，历史Phase 4/5
  checkpoint仍使用当前时态，Native Image API/Wire身份重复，Spawn缺少独立契约责任主体，以及构建工件`AVAILABLE`结果内容闭包不足。
  当前已扩大条件边界，分离两类迁移并补齐不可逆撤回、查询保留、写入封锁和精确查询结果规则；checkpoint增加历史时态声明，Native Image
  身份拆分并新增`experimental/spawn.md`。仓库检查27/27通过，须重新执行完整四视角复审。
- 第十四轮迁移安全、治理一致性和语言/API视角返回`READY`，ABI生命周期视角仍为`NOT READY`。剩余阻断为安全撤回容量失败规则未同步到
  生命周期文档、Native Image Wire V1仍直接复用API段数/保护数值、静态Gate未覆盖Native Image身份及完整实验系统调用/权限/Device注册值，
  以及Spawn预期实施差异被提前称为现行实现偏差。当前已同步不可逆撤回规则，为Wire V1分配独立段数/保护常量并显式映射到API值，扩展
  唯一owner和逐项分配静态检查，并给Spawn差异增加KARCH-011最终确认条件。仓库检查27/27、串行默认构建和主机单测49/49均通过，须以
  当前树重新执行完整四视角复审；并行验证曾因两个make进程同时写同一工件产生一次瞬时失败，不属于产品构建失败。
- 第十五轮四视角再次返回`NOT READY`，但迁移与治理只指向同一同步遗漏：生命周期撤回段被并行变更覆盖为旧措辞，且通用容量规则未明确
  排除`WITHDRAWN_UNSAFE`。ABI视角还发现静态Gate不是闭集，遗漏六个原生实验纪元owner和low-core rights；语言/API视角发现Native Image
  映射检查不能防止错配、API容量检查缺少传播验证，Serial NASM消费者偏移未绑定契约。当前已重新同步不可逆撤回和`PENDING`保留规则，
  明确安全撤回不适用“保持旧版本”，把系统调用、权限、Device记录/属性/类身份、low-core rights及全部纪元owner改为闭集检查，收紧Native
  Image映射配对/双容量检查，并为Serial全部字段增加C偏移断言、单测和NASM符号化偏移。仓库检查27/27、默认构建和主机单测49/49均通过，
  须以当前树重新执行完整四视角复审。
- 第十六轮迁移安全返回`READY`；ABI、治理和语言/API视角返回`NOT READY`。剩余阻断为low-core syscall/object仍非闭集检查，Registry
  Wire子版本、Wait退出记录版本和low-core ABI版本等owner未纳入唯一性检查，Phase 3历史checkpoint缺少全篇时态边界，Serial opcode/
  version生产方与消费方仍可脱离owner，以及Supervisor Runtime和Device Claim-Spawn公开辅助面未说明是否为独立接口。当前已将low-core
  syscall/object改为符号和值闭集，补齐版本owner，给Phase 3增加历史时态声明，将Serial生产方/消费方全部改用符号并检查出现次数，并把
  Supervisor/Device Claim-Spawn明确登记为绑定精确Spawn运行时/服务软件包摘要、不可独立分发或换代的包内C辅助面。仓库检查27/27、默认
  构建和主机单测49/49均通过，须以当前树重新执行完整四视角复审。
- 第十七轮以当前树重新执行完整复审，ABI生命周期、迁移安全、治理一致性和语言/API四视角均返回`READY`。复审确认low-core与实验分配
  闭集、身份owner、历史checkpoint时态、Native Image映射、Serial跨语言布局和包内辅助面分类已经闭合；剩余Registry/Spawn运行时绑定
  属于KARCH-011最终确认后的实现偏差。本轮完成第二阶段确认前候选质量复审，不替代维护者第二阶段确认或后续正式独立复审。
- 维护者随后提出ABI Registry编译器讨论方向：局部名称由ABI修订和模块上下文生成最终符号，规律编号由编译器按空间策略自动生成，模块
  生成运行时契约身份哈希，并以ABI修订切换支持稳定分叉。该方向记录于`doc/abi/registry-compiler.md`，状态为不生效讨论草案。因其会细化
  KARCH-011的身份、分配和稳定分叉机制，第二阶段确认暂缓到命名、分配策略、哈希边界和整合顺序讨论完成；第十七轮`READY`只针对提出该草案
  前的候选修订，草案若并入KARCH-011须重新执行受影响视角复审。
- 维护者进一步确认实验主线不承担数值稳定承诺：满足“先验证模块身份、再解释任何数值”及无跨修订持久数据等准入条件的空间，默认可按
  规范名称顺序紧凑重排；稳定分叉时才把来源实验映射物化为不可变`frozen`基线。身份验证前入口、遗留low-core和无身份封装格式继续使用
  `fixed`或实验追加策略。草案已据此修订，不再要求实验主线维护跨修订全局lock。
- 维护者在评估类C布局语言、约束生成和通用Registry后要求重新审视复杂度。当前结论是完整ABI DSL属于过度设计，不并入KARCH-011，也不
  作为第二阶段确认前置条件。C公开头和显式Codec继续作为事实源；后续只在真实漂移出现时考虑窄跨语言常量生成、契约文件摘要和稳定基线
  快照。`registry-compiler.md`保留完整方案作为重评记录。KARCH-011当时恢复为候选质量复审四视角全部`READY`、等待维护者第二阶段确认。
- 维护者进一步要求后续以实践为基础控制复杂度。KARCH-011治理闭包后暂停新增通用架构层、完整工具语言和假想兼容机制，优先用现有
  Spawn/Registry、用户态Device和后续Storage纵向切片验证权限、身份、作用结算、owner死亡、容量和性能。用户态逻辑边界不要求首版立即
  进程化；实现证据可以触发简化或重评，不能只为满足既有文档继续扩大框架。
- 首个实践优先切片选择现有COM2 supervision路径，而不是新增ABI或框架。production acceptance现跨三代COM2记录并验证两次
  owner-death receipt进入`TERMINAL_RELEASED`、撤销原因非零、cleanup error为零、receipt/control/status及ownership完整清理，且后继
  process identity、supervisor incarnation和claim identity均不复用；Scaffold将独立恢复marker纳入strict QEMU Gate并已通过。该证据验证
  KARCH-003至KARCH-006及KARCH-008/009的既有组合，不提前使KARCH-011候选生效。KARCH-011治理闭包后的下一最小偏差为
  Spawn/Registry运行时契约身份绑定；Storage纵切继续等待现有DMA/IOMMU和Device graph前置条件。
- 维护者于2026-08-18明确完成KARCH-011第二阶段确认，范围覆盖当前完整候选的不变量、例外、跨专题依赖、失败/降级边界和重评条件，
  并确认完整ABI DSL不并入候选、实践证据优先于新增通用工具层。KARCH-011及十五份条件同步仍保持`PROPOSED`且不生效；当时下一Gate为由
  全新独立上下文执行架构健壮性、用户/API友好性、性能/可扩展性和治理一致性正式复审，复审及处置完成后再单独请求最终落盘确认。
- 第二阶段后的首轮正式独立复审四视角均返回`NOT READY`。架构视角发现安全撤回未关闭既有危险作用commit gate、纪元中立查询缺少授权
  血缘/披露边界及旧`PROCESS_START`占位冲突；用户/API视角发现Process依赖闭包、稳定身份/版本关系、查询恢复流程和Device专属硬件Gate
  范围不确定；性能视角发现逐操作永久墓碑导致系统寿命内存储无界；治理视角发现内联候选的当前有效边界和十五份采用/取代集合不够可审计。
- 候选已按最小模型修订：不可逆撤回决定与全部危险作用commit gate原子fail-closed；查询凭据只从原调用方authority或预授权恢复委托衰减，
  查询存储只有提交/保管/按凭据披露权；Process清单由软件包声明并在构建/发布时封闭实际依赖；每个稳定基线使用全新身份，目录版本只作
  不可变标签；`PENDING`必须终止或隔离，逐操作结果到期后使用纪元退役高水位和有界例外集防重放；Device硬件矩阵不阻塞无硬件承诺的其他
  契约；十五份同步增加原子采用/取代矩阵。上述修改改变第二阶段不变量和失败边界，原第二阶段确认不覆盖当前文本，须复确认后全新复审。
- 第二阶段复确认前候选质量复核中，安全视角返回`READY`；容量、治理和API视角发现共享配额缺少唯一owner/修订、撤回容量在不可逆决定后
  才申请、活动责任域和未封段工作单元未封顶、统一commit sink错误跨越事实域、syscall namespace及phase-workflow替代锚遗漏，以及动态依赖
  “使用”和`RESULT_EXPIRED`证明不足。候选现改为唯一项目配额清单及治理余量、逐域数值和分段上限、稳定分叉准入预留最坏撤回容量、共同
  fence owner但各事实域保留权威sink、完整条件矩阵/文本锚、按封印配置的潜在可达依赖闭包，以及连续签发身份和粗粒度过期终态。本轮
  `NOT READY`只保留为处置记录，须由全新上下文重新复核当前文本。
- 全新上下文复核中，架构安全和API/ABI视角返回`READY`；容量视角仅发现未封段缺少规范工作单位上限，治理视角仅发现Section 4列表取代
  结构、Device短语锚、Entry当前/候选边界和状态页过时复审句。修订后容量与治理均由再次全新定向复核返回`READY`；`git diff --check`及
  repository Gate 27/27通过。当轮候选质量复核已闭合，但不替代维护者第二阶段复确认；复确认后仍须重新执行正式四视角独立复审。
- 维护者随后明确完成修订候选的第二阶段复确认，确认统一撤回fence与逐事实域sink、项目配额修订/撤回预留、有界索引和工作、依赖闭包、
  过期结果证明及精确条件采用边界。KARCH-011和十五份同步仍保持`PROPOSED`且不生效；当时下一Gate为全新正式四视角独立复审。
- 复确认后的全新正式四视角均返回`NOT READY`。阻断项为撤回fence遗漏已授予MMIO/PIO/DMA等持续数据面使用、额度预留缺少持久abort/恢复
  释放、依赖闭包及配置档/应用前缀/特例规则的计数/字节/工作维度未冻结、Capability误称稳定handle ABI、low-core版本/errno未进入闭集索引，
  以及状态和TODO残留过时表述。候选已增加直接作用containment、持久额度事务、逐类数值预算、当轮实验handle分类、版本/errno索引及静态
  闭集检查，并修正治理状态。上述修改改变撤回线性化和容量准入不变量，前次第二阶段复确认不覆盖当轮文本；原`NOT READY`保留为处置记录，
  当时须先完成修订候选质量复核，再请求维护者第二阶段复确认并重新执行完整正式四视角。
- 正式复审修订后的候选质量复核中，撤回安全、容量和API/静态检查视角返回`READY`；治理视角仅发现本登记的当时Gate摘要仍混用历史
  “下一Gate”措辞。现已把历史节点改为“当时/当轮”并在表格完整列出候选质量复核、第二阶段复确认和完整正式复审顺序，等待治理定向复核。
- 治理定向复核继续发现status/lifecycle未完整列出最终落盘确认及Device历史编号条件边界；修订后由再次全新治理复核返回`READY`。至此该轮
  正式复审修订候选的架构安全、容量、API/静态检查和治理质量复核全部`READY`；Scaffold ABI闭集解析新增注释剥离、重复定义拒绝和两项对抗
  单测。KARCH-011当时仍为`PROPOSED`，当时下一步仅为维护者对该修订文本完成第二阶段复确认，之后重新执行完整正式四视角。
- 维护者已对上述当轮修订文本再次明确完成第二阶段复确认，确认两阶段安全撤回、持久额度事务、依赖/配置档/应用前缀预算和low-core ABI
  闭集治理。KARCH-011及同步候选当时仍不生效；当时下一Gate是重新执行完整正式四视角，全部`READY`后才可请求最终落盘确认。
- 再次执行的完整正式四视角均返回`NOT READY`。阻断项为持久治理状态缺少防回滚/分叉世代根、query凭据仍可能随原执行authority撤销、配额
  修订未承接旧收费且abort/commit清理提前释放、运行期关系可超出撤回预留、各换代和配置档峰值活动维度不足、配置档查询终态未签名/fence、
  以及Registry/Spawn/Native Image/Wire静态检查仍非完整闭集。候选已增加唯一单调治理账本、独立query revoke domain、跨修订单一账本及
  cleanup收费状态、逐类活动上限/索引/峰值预算、全状态签名和commit时epoch重验，并把关键实验值和Registry Wire公开布局改为精确闭集检查。
  这些修改再次改变第二阶段不变量，前次复确认不覆盖；须先完成候选质量复核。
- 当轮修订的候选质量复核已由架构安全、容量、治理和API/静态四视角全部返回`READY`。处置包括把防回滚锚冻结为治理世代下限与已接受
  链头摘要的原子绑定、为生命周期索引全部责任域实例化entry/commit/use gate、统一typed query issuer与独立query revoke domain，以及把
  ABI闭集检查扩展到词法注释/字面量边界、全局一方头owner、隐式枚举、Device/rights符号族、Registry Worker和Registry Wire完整类型库存。
  18项定向检查器测试、`git diff --check`和repository Gate 27/27通过。该质量结论不替代维护者第二阶段复确认；当时下一Gate仅为维护者对本次
  修订文本明确复确认，之后重新执行完整正式四视角独立复审，全部处置后仍须单独最终落盘确认。
- 维护者随后明确完成当轮修订文本的第二阶段复确认，确认范围包括世代与链头摘要原子防回滚锚、全部登记责任域entry/commit/use gate、typed
  query issuer与独立query revoke domain、跨修订额度/清理收费和活动关系守恒、配置档结果fence，以及词法和全局owner闭合的窄ABI静态
  检查。KARCH-011及同步候选当时仍为`PROPOSED`且不生效；当时Gate是重新执行完整正式四视角独立复审，处置全部发现后才能请求最终落盘确认。
- 复确认后的完整正式四视角再次全部返回`NOT READY`。架构阻断为全局治理链违反无关domain隔离、不可逆撤回冻结早于危险直接作用停止、query
  issuer缺少KARCH-003 authority owner原子授权，以及后加query模型泄漏进已确认KARCH-003正文；容量阻断为清理状态/恢复索引、sealed segment/
  证明工作和稳定分叉完整峰值缺少显式非零维度；API阻断为预处理拼写、全源owner、公开契约完整布局/入口和Registry child跨语言映射未闭合；
  治理阻断为顶部摘要和框架状态过时。当前已改为项目root仅治理准入、逐domain防回滚子链，hazard-stop后才提交`WITHDRAWAL_FROZEN`，由业务
  authority owner原子提交query authorization，并补齐容量维度、公开头精确摘要、全源符号owner及Bootstrap全部offset/role消费检查；NASM本地
  公开名常量已机械改为`LOCAL_*`，不再冒充owner。上述实质修订再次使前次第二阶段复确认失效；当时返回候选质量复核，不能直接最终确认。
- 维护者随后明确确认当前修订候选质量复核四视角均为`READY`，并完成本轮第二阶段复确认。确认范围包括项目root/domain ledger分片、
  transition identity与额度/清理守恒、hazard-stop撤回线性化、KARCH-003 canonical owner query准入、容量非零维度、跨文档契约边界和ABI
  静态闭集。KARCH-011及同步候选当时仍为`PROPOSED`且不生效；当时Gate为重新执行完整正式四视角，全部发现处置后仍须单独最终落盘确认。
- 第二阶段复确认后的完整正式四视角已重新执行。架构安全视角在补齐`ACK_IN_FLIGHT`独占排空/无锚定ack证明边、业务operation
  canonical owner最终协调/恢复责任和自治DMA三选一平台谓词后返回`READY`；API/静态视角在Registry Worker仅保留事务入口、缺失rollback
  backend仍持久保留cleanup debt以及Codec/布局/broker/摘要闭集检查后返回`READY`；容量和治理视角均返回`READY`。Release PE relocation
  artifact失败仍按第160至162行登记为实现/证据偏差，不反向阻断本架构package。维护者于2026-08-19明确最终落盘确认，KARCH-011及十五份同步
  候选现转为`CONFIRMED`并生效。

## 登记规则

- 一次只推进一个ID，除非两个问题无法在不共同裁决时定义。
- 从`OPEN`进入`PROPOSED`前，先列出范围、非目标、候选方案和已知冲突。
- 从`PROPOSED`进入`CONFIRMED`必须由项目维护者明确确认。
- 每项至少记录第一阶段、第二阶段和最终落盘确认，不允许从初步设计直接进入`CONFIRMED`。
- 第二阶段后必须记录独立复审范围和处置；复审不能替代最终落盘确认。
- 决策影响其他ID时记录依赖，不在一个条目中顺带冻结未讨论领域。
- 发现实现偏差只登记为后续deviation，不改变本表决策状态。
