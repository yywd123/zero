# Zero 当前未完成工作

本文只记录当前可执行工作、阻塞和进入/停止条件。已完成流水由Git追溯；长期设计、阶段细节和Gate契约分别由`doc/roadmap/`、
`doc/implementation/`和`doc/gates/`维护。当前架构偏差由`current.md`编号登记，本文件只跟踪关闭动作。

## 当前顺序

1. 先完成KARCH-013两阶段确认、独立复审和最终落盘，再恢复被推迟的实验基线技术包与clean checkpoint。
2. clean checkpoint闭合后只解锁Semantic Verification：取得维护者确认，冻结tool dependency与首个Clang包，依次闭合`SVF-1`和首条required rule。
3. Semantic对应Gate闭合后才进入Foundation Cleanup；`DEV-003`、reaper/account和新lifetime/revoke路径还必须等待`SVF-3`。
4. Foundation退出后才进入Device graph/firmware provider；Device owner/依赖方向变化必须等待`SVF-4`。
5. Device纵向包退出后才进入VT-d Stage 1B；Stage 1B同时等待`SVF-7`，闭合前禁止DMA/AHCI authority。
6. VT-d Stage 1B退出后，才按`doc/roadmap/storage-runtime-mainline.md`进入DMA/AHCI和Storage后续阶段。

任何架构职责、公共ABI、状态机、ownership或高风险失败语义变化，仍须先形成`PROPOSED`候选并完成适用确认和独立复审。

## Scaffold Prepare简化修订

状态：`SCAFFOLD-PREP-003 IMPLEMENTED IN CURRENT DIRTY WORKTREE; INDEPENDENT IMPLEMENTATION REVIEW COMPLETE`。精确契约见
`doc/engineering/workspace-preparation-simplification.md`。

- 首轮定向审查后，四个fresh context从架构权威、事务安全、普通维护者和实现迁移重新构造全局模型；全部候选层finding完成多轮
  fresh-context定向复审，最终全局closure review为`NO FINDINGS`。维护者已于2026-08-29确认完整修订package。
- 当前dirty工作树已实现显式`prepare`、两个固定Auto Debug profile、Release readonly edge、exact BuildOutput namespace、anchored OFD/CAS、
  bounded HTTPS、canonical result和sealed双fd handoff；多轮fresh-context implementation finding均已关闭，最终closure review为`NO FINDINGS`。
- 当前剩余动作仅是维护者决定是否形成clean commit/checkpoint；在此之前不得把dirty验证写成repository Gate PASS、milestone或release证据。
- 真实网络结果只证明当前host取得匹配ResourceIdentity的bytes，不建立provenance或release membership；其他resource、transform或toolenv仍须重新提案。
- Release live worktree起止检查存在ABA窗口，PREP-003不把重复point-in-time检查冒充freeze；可信milestone receipt所需immutable source snapshot
  另立Release候选，不塞入Prepare取得事务。

## Semantic Verification Foundation

状态：`PROPOSED; IMPLEMENTATION AND TOOL SELECTION NOT CONFIRMED`。精确路线见
`doc/engineering/static-semantic-analysis.md`。本节只跟踪确认与实施顺序，不建立第二份工具契约。

- 四视角fresh-context复审和finding定向复审已完成，最终均为`NO FINDINGS`；维护者确认、tool dependency取得方式和首个实施包仍未确认。
- 维护者确认前只允许保留`PROPOSED`文档，不写analyzer实现、不新增analysis attribute，也不把候选Gate描述成现有能力。
- 确认后先实施提案中的`SVF-1` canonical semantic input closure，再实施首个Clang shadow rule；required Gate、promotion和各迁移解锁条件
  全部以提案确认后的精确contract为准，不在TODO重复定义。
- Sparse当前不得作为required Gate；后续是否接入只按提案中的真实C23 fixture和tool identity进入条件评审。

## Foundation Cleanup

### 生命周期与资源

- 关闭`DEV-003`：冻结并实现process lifetime scope。普通child默认随parent进入异步subtree termination；只有原子转移到明确
  supervisor/service scope后才能存活。必须覆盖cascade预算、wait/reconcile、cleanup debt和owner死亡。
- 修正memory backing ownership accounting，避免共享mapping重复计费；为超过512 KiB的memory object选择chunked backing或分层metadata，
  不通过放宽固定数组绕过有界性。
- 冻结reaper/account预算、IRQ certified reclaim及manager/driver revoke基础Gate。无法证明reclaim时继续永久quarantine，不能猜测复用vector。
- 按KARCH-013最终裁决分离`base_revision`、`unstable_epoch`、descriptor version、serialized wire version、package revision和persistence
  generation；完整revision pair共同验证，其他字段只由对应责任域解释。
- 冻结Storage userspace session模型：block、partition、filesystem和VFS session默认由service session、capability及generation承担，
  不预先增加kernel kobject。

### 契约与观测

- 将receipt、runtime manifest、integration oracle和terminal dump的基础`key=value`词法收敛为统一契约；schema负责类型解释，parser不猜测
  空值、数组或数值进制。
- 关闭`DEV-005`：冻结attenuated kernel-log-read实验ABI及sequence/gap、cursor、blocking、buffer、record framing和reader/service lifecycle；实现
  userspace observability service后删除`SYSCALL_DEBUG_WRITE`及全部授权、dispatcher和integration调用方，不保留wrapper或numeric alias。
- 删除旧`ring.v1` shadow的条件必须由新kernel-log-read和terminal evidence覆盖证明，不能仅因新路径存在就移除。
- 全局微内核边界审计中的相关BLOCKER必须在对应ABI扩展或promotion前关闭；详见`doc/roadmap/microkernel-boundary-audit.md`。
- 关闭`DEV-007`前不得扩大embedded bootstrap closure。先冻结首验证器fixed launch、sealed candidate、verified launch authorization和后继
  loader/manager handoff contract；按KARCH-012，production/test统一Root Bundle envelope/transport，`init`、manager、driver、provider和
  test dispatcher全部作为首验证器后userspace member迁移，embedded closure不得成为fallback。

### 生成与测试边界

- 将C/NASM/Make/runner共享的syscall、rights、object type、wire/profile和artifact常量收敛到Scaffold单一登记与受控generator；派生产物只进入
  object/output tree并纳入identity、清理和exact-value交叉检查。
- 清除production编译图中的legacy weak hook、兼容wrapper、测试旁路和无consumer seam；测试适配只替换host无法执行的最小底层设施。
- 建立Kernel Closure Manifest、typed Kernel build/action record、Component Build/Provenance Record、Root Bundle Manifest/bundle、System ArtifactSet、
  Platform Applicability Descriptor、Platform Launch Observation及Distribution Release Manifest的唯一owner和typed派生边；外部component/member mutation反例必须证明Kernel
  source/include/generated/config/tool/environment/link closure及Kernel-owned artifact语义不变。
- 按KARCH-012，将userspace Kernel ABI typed completion与Kernel internal dump拆为独立schema owner、semantic-result owner、parser
  condition和verdict；共享transport仍复用KARCH-010唯一terminal owner。物理transport或基础词法复用不得允许dump/log fallback成为ABI oracle；
  同一ABI identity的预期不得按Debug/Release或compiler分叉，构建差异也不得扩大认证diagnostic profile的披露authority。
- 为Registry `WATCH_CREATE`/`RESCAN`补齐production端到端Gate，并将Supervisor剩余nonblocking process poll迁入已确认的Waitset lifecycle；
  在此之前不得把watch/rescan或完整supervision event loop写成production闭环。
- 关闭`DEV-008`：冻结唯一typed guest profile/catalog owner，以受控generator或严格派生adapter替换C/Python手写镜像，并增加闭集、顺序、
  suite membership和identity mutation repository反例；`scaffold.toml`继续只拥有Scaffold transaction profile。
- 关闭`DEV-006`：统一Scaffold transaction private root、cleanup和atomic result publication，并继续删除重复shell runner生命周期实现。

## Device Graph与Firmware Provider

进入条件：不得扩展遗留`device_t`、`driver_t`、`bus_t`或新增kernel builtin driver；每批保持当前boot-static行为和公共契约不变。

- 关闭`DEV-002`：建立`src/kernel/device_graph/`模块目录，先迁移PCI reconciliation、firmware attachment和Catalog projection三个独立adapter，
  再将core收窄为entity/relation/generation/lifecycle/capacity及owned typed fact storage。
- 关闭`DEV-001`：修复uACPI过渡实现的mapping、OpRegion、SCI/GPE/Notify和S5失败边界，随后将完整uACPI迁入userspace
  `firmware_service`；kernel只保留boot-critical typed facts、SCI/PM机制和scoped OpRegion broker。
- 实现provider identity、provider-local key、immutable evidence和typed attachment；ACPI pointer、DT offset/phandle和UEFI handle不得进入
  通用entity或形成跨provider union。
- 建立bus facet和显式reconciliation transaction；未匹配PCI evidence保持unresolved，不能静默降级为platform device。
- 关闭`DEV-004`：从operational graph生成受权Catalog projection并冻结replacement claim ABI，不维护第二份authority database；
  property/record namespace必须可扩展而不修改core固定allowlist；同步迁移全部consumer并删除旧workflow对象。
- 冻结并实现通用`INTERRUPT_EVENT`：non-wrapping sequence、persistent delivery、coalesced/overflow、Waitset source、exact ACK、
  verified mask/rearm和owner-death revoke。
- 在graph identity、generation、resource ownership和requester reconciliation闭合前，不开放userspace DMA authority或driver bootstrap。

## VT-d Stage 1B

当前Stage 1A只证明无fault deny-all activation及失败矩阵。Stage 1B必须完成：

- 稳定读取并drain `FSTS/FRI/PPF/PFO`，保持fault record persist-before-ack。
- 证明`FECTL.IP`、APIC pending/in-service和final drain达到quiet，所有等待均有明确timeout和commit后fail-stop策略。
- 冻结独立fault epoch identity和handoff线性化点，并用QEMU 9.2.1双epochfault-delivery acceptance验证late record不会误归属，
  新fault不会在unmask、drain或terminal窗口丢失；该结果不等于真机VT-d/IRQ验证。
- 将overflow、drain failure和commit后hardware uncertainty绑定现有activation authority、receipt及sticky fatal/quarantine终态。

停止条件：Stage 1B闭合前继续禁止AHCI requester attach、DMA/pin/IOVA、allowing domain和userspace DMA claim。

## Scaffold与供应链

- 旧OVMF peer-version artifact、receipt、checker和profile authority已随tracked closure删除；当前只有ignored workspace输入路径，缺失时明确失败。
- `SCAFFOLD-PREP-001`已最终确认第四种标准`PrepareTransaction`及顶层自动依赖编排，见`engineering/workspace-preparation.md`；build framework和distribution owner
  已同步。契约使用identity-only versioned ResourceIdentity、ordered configured sources、repeatable CLI `--add-source` prepended local candidate、
  visible/persistent source election和project-local persistent-write boundary；受影响的fresh-context pre-confirmation findings已闭合且无剩余
  BLOCKER/HIGH/MEDIUM。维护者第一、第二阶段确认已于2026-08-27分别完成；四视角formal review及受影响视角定向复审已完成，全部findings均`CLOSED`且未发现
  新的BLOCKER/HIGH/MEDIUM；维护者最终原子package确认、owner/inventory同步及29/29 repository Gate已于2026-08-27完成。
- PREP-003首个纵向切片已实现单一OVMF ResourceIdentity、project/file/HTTPS ordered source election、显式及interactive Auto local prepend、per-resource
  OFD lock、atomic CAS、offline reuse、sealed双fd Auto/Release QEMU handoff和Release prerequisite expansion。全部Prepare-owned持久state位于
  `output/scaffold-workspace/prepare-v1/`；不建立state ring、quarantine、通用quota/GC或mutable projection。Archive transform、Python/Clang toolenv和
  uACPI git resource/materialization仍未授权，须分别重新提案。
- `SCAFFOLD-PREP-002`已于2026-08-28确认并按精确范围修订`SCAFFOLD-PREP-001`，位于`engineering/workspace-preparation-revision.md`。修订采用
  per-resource Prepare目录、无资源`materialization_role`、profile `allowed_resources/default_resource`、最小HTTPS闭包和BuildOutputNamespace
  OFD lock/consumer-private snapshot。三种fresh-context review及定向复审已完成，全部findings均`CLOSED`且未发现新的BLOCKER/HIGH/MEDIUM；
  其继续有效的BuildOutputNamespace和consumer-private snapshot职责已随PREP-003实现；被取代的`allowed_resources/default_resource`和旧HTTPS/consumer条款不再是TODO。
- uACPI、musl、nanoprintf或其他第三方consumer在新增/升级并准备作出`source-derived`、reproducibility或正式KARCH-012 release claim前，才分别建立与其artifact、
  源码取得、许可证和验证owner匹配的typed receipt/checker；不得直接套用OVMF schema。许可证lane只要求exact来源、license/NOTICE、patch、分发限制和逐path inventory，
  不要求先建立逐组件receipt framework或通用receipt schema。
- 完整绑定BuildResult、RunSpec、ArtifactSet、oracle和receipt identity；同一profile的compiler/mode结果不得通过latest convenience文件错误复用。
- 先确认统一transaction result schema，再迁移BuildResult的`conditions/evidence/identity`和typed `ERROR/TIMEOUT`；确认前保持
  `scaffold.build-result.v1`事实描述，不让文档提前宣称已实现。
- 继续将QEMU stdout/stderr、serial、QMP和events拆成typed channels；QEMU/Make子进程和剩余runner owner迁入Scaffold `DebugSession`。
- 结构化argv取代Build路径中的`sh -c`；所有运行默认值只来自TOML ProfileCatalog，ambient environment不得静默补值。
- 真实ATA target出现前不重建AHCI injection Gate；届时使用named injection和DebugSpec，不恢复旧数字mask。

## 后续阶段

- DMA/IOVA、AHCI claim、Ring 3 block service、GPT、FAT32、signed manifest、storage-backed Spawn、VFS、Native Runtime和virtio-blk的长期顺序、
  进入/退出Gate及停止条件由`doc/roadmap/storage-runtime-mainline.md`维护。
- 当前只在前置条件满足时，由本TODO登记一个已激活阶段及其关闭动作；未激活的长期阶段不是当前执行清单。Service topology和bootstrap
  bundle职责分别见`doc/roadmap/services.md`与`doc/roadmap/storage-manifest-bootstrap.md`。
