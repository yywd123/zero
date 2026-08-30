# Zero 当前未完成工作

本文只记录当前可执行工作、阻塞和进入/停止条件。已完成流水由Git追溯；长期设计、阶段细节和Gate契约分别由`doc/roadmap/`、
`doc/implementation/`和`doc/gates/`维护。当前架构偏差由`current.md`编号登记，本文件只跟踪关闭动作。

## 当前顺序

1. 维护者当前调度决定是KARCH-013确认前不实施Semantic package；这是项目调度边界，不从KARCH-013架构适用范围推导，也不阻塞独立Release source snapshot
   修复、文档同步、局部修复和clean checkpoint。其他会编码、比较或迁移ABI/API/protocol revision identity的包仍按KARCH-013自身范围受阻。
2. Semantic当前只允许完成候选确认、finding closure和tool evidence；`SVF-1`还等待confirmed phase workflow授权bounded recovery package，维护者确认前不实施。
3. Foundation、Device、VT-d与Storage的整体先后仍是候选调度，不建立现行required Gate。候选路线建议在完整Semantic package确认后，让`DEV-003`、
   reaper/account及新lifetime/revoke路径等待`SVF-3`，Device owner/依赖方向变化等待`SVF-4`，VT-d Stage 1B等待`SVF-7`；确认前这些编号不构成独立
   blocker authority。
4. VT-d Stage 1B闭合前继续禁止DMA/AHCI authority；其退出后才按`doc/roadmap/storage-runtime-mainline.md`进入DMA/AHCI和Storage后续阶段。

任何架构职责、公共ABI、状态机、ownership或高风险失败语义变化，仍须先形成`PROPOSED`候选并完成适用确认和独立复审。

## Release Milestone Snapshot

- Prepare实现已提交，历史closure由`doc/engineering/workspace-preparation-simplification.md`和Git记录，不再作为TODO。
- Release live worktree起止检查存在ABA窗口；可信milestone receipt所需immutable source snapshot必须由Release候选闭合，不塞入Prepare取得事务。
- 当前confirmed phase workflow要求下一阶段前已有完整receipt；Semantic候选提出的bounded recovery package尚未确认，确认前不能用clean checkpoint替代receipt
  启动`SVF-1`。

## Semantic Verification Foundation

状态：`PROPOSED; TARGETED CONTRACT REVIEW COMPLETE, TOOL EVIDENCE/WORKFLOW/MAINTAINER CONFIRMATION OPEN`。精确路线见
`doc/engineering/static-semantic-analysis.md`，Python/LLVM手动环境边界见`doc/engineering/scaffold-tool-environment.md`。本节只跟踪确认与
实施顺序，不建立第二份工具契约。

- 2026-08-30已从Build/reproducibility、domain/lifecycle、compiler/tooling和supply-chain四个fresh context完成初轮复审，并对exact experimental schema/identity、
  transaction terminal/DAG及manual toolenv/Repository zero-impact完成三条定向复审；接受的finding修正后各lane最终均无`BLOCKER/HIGH/MEDIUM`。原自动Prepare toolenv候选已
  收敛为manual provisioning。
- LLVM官方archive已手动取得并匹配固定size/SHA-256；自有bounded USTAR/XZ inventory在不产生filesystem member的前提下完成首轮path/type/link、member及expanded budget审计，
  safe extractor也已完成实现及52项Semantic合成测试，其中extractor定向测试20项；但同一archive真实提取在1800秒和3600秒host预算均timeout且未发布tree。该结果固定为
  `INCOMPLETE`，不以继续放宽
  timeout替代根因证据。维护者已暂停Zero仓内Semantic后续实现；性能定位、完整extract+tree复验、required member role、license/NOTICE admission、host runtime evidence及Prepare
  integration均不进入当前主线排期，恢复时必须从本状态重新建立proposal和实际输入证据。
- 独立实现现包括`tools/semantic/contract.py`、manual hash CLI、只读archive inventory及显式测试：它们绑定或消费已冻结基础契约，但不验证具体Semantic schema、不产生
  SHADOW/Build/Release result。Safe extraction与LLVM/runtime输入闭包完成后，下一纵切加入typed schema validator和非权威SHADOW writer，不能把通用hash或diagnostic CLI冒充
  evidence consumer。Typed schema validator和SHADOW writer不得绕过当前safe extraction `INCOMPLETE`去声称完整tool observation；维护者恢复该方向前不实施二者。
- 维护者确认前只允许保留`PROPOSED`文档和显式manual SHADOW feasibility，不写required analyzer integration、不新增analysis attribute，也不把候选Gate描述成
  现有能力。现有29项Repository Check的ID、顺序、owner、claim和tool dependency必须保持不变。
- Semantic package、bounded recovery workflow修订及维护者当前KARCH-013调度阻塞全部关闭后，才实施`SVF-1` canonical semantic input closure，随后实施首个
  Clang shadow rule。Exact experimental schema候选已冻结并完成定向复审；Required integration还必须等待统一transaction result无损表达`INCOMPLETE`；不建立临时双terminal或数字
  schema升级。Required Gate、promotion和各迁移解锁条件全部以确认后的精确contract为准，不在TODO重复定义。
- Linux Sparse只保留为外部研究输入；Zero不移植该工具，也不建立同名command、profile、condition、schema或annotation namespace。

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

- 已完成的OVMF Prepare、BuildOutput和review历史只由专题文档及Git记录，不在TODO复制。Archive transform及Python/Clang的Prepare integration仍未授权；manual Semantic
  环境只按专题候选显式消费，当前精确OPEN项见
  `scaffold-tool-environment.md`和本文件Semantic章节。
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
