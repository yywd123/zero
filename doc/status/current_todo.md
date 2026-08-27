# Zero 当前未完成工作

本文只记录当前可执行工作、阻塞和进入/停止条件。已完成流水由Git追溯；长期设计、阶段细节和Gate契约分别由`doc/roadmap/`、
`doc/implementation/`和`doc/gates/`维护。当前架构偏差由`current.md`编号登记，本文件只跟踪关闭动作。

## 当前顺序

1. 冻结许可证审计输入：全部被tracked源码、配置、测试或artifact声明引用的内容必须进入tracked closure，或先删除对应引用。该审计锚点允许
   临时不可完整构建，但不得称为clean checkpoint、milestone、Release证据或稳定基线。
2. 按已确认KARCH-012边界完成许可证L0-L3。L3前只阻塞于法律授权、全部tracked file provenance/classification、MIT exact allowlist及传递
   realpath closure、实际分发第三方/OVMF最小来源与license/NOTICE事实、OVMF bounded artifact-license coverage、逐path机器可读license projection及release-time
   NOTICE/SBOM/source-bundle规则。
3. 完成许可证L4最小验证和fresh-context provenance复审；不把Paging/PAT、一般semantic checker、完整milestone或无关文档重构加入退出条件。
4. 许可证退出后先完成KARCH-013两阶段确认、独立复审和最终落盘，再恢复被推迟的实验基线技术包与clean checkpoint。
5. clean checkpoint闭合后只解锁Semantic Verification：取得维护者确认，冻结tool dependency与首个Clang包，依次闭合`SVF-1`和首条required rule。
6. Semantic对应Gate闭合后才进入Foundation Cleanup；`DEV-003`、reaper/account和新lifetime/revoke路径还必须等待`SVF-3`。
7. Foundation退出后才进入Device graph/firmware provider；Device owner/依赖方向变化必须等待`SVF-4`。
8. Device纵向包退出后才进入VT-d Stage 1B；Stage 1B同时等待`SVF-7`，闭合前禁止DMA/AHCI authority。
9. VT-d Stage 1B退出后，才按`doc/roadmap/storage-runtime-mainline.md`进入DMA/AHCI和Storage后续阶段。

任何架构职责、公共ABI、状态机、ownership或高风险失败语义变化，仍须先形成`PROPOSED`候选并完成适用确认和独立复审。

## 许可证前审计锚定与后置实验基线

许可证L1 inventory必须有封闭输入，但该输入不要求先成为可构建clean checkpoint。先冻结当前tracked/untracked引用图：所有被tracked文件消费、
配置或声明为分发输入的内容必须纳入tracked审计锚点，或删除对应tracked引用；旧snapshot若不再分发则在L1分类中明确删除并以Git历史追溯。
锚定候选允许临时构建失败，必须记录exact commit/worktree identity及已知缺口，不得生成milestone或Release receipt。

### L3前最小阻塞

1. 以已确认KARCH-012技术owner为L0分类输入，由许可证政策和L0另行冻结Kernel ABI MIT候选域、component SDK、package-private实现和third-party artifact边界。
2. 对全部tracked file和实际分发输入完成唯一provenance/license分类；tracked配置或源码不得继续依赖审计外untracked内容。
3. 对`include/zero/**`建立精确allowlist和规范化后的传递realpath closure检查，拒绝`..`、绝对路径、symlink或间接include逃出MIT域。
   C23/C++17/assembler矩阵、配对compiler identity及通用AST semantic checker可推迟，但L3前至少必须证明MIT域不传递消费GPL/private header。
4. 若L3 closure分发任一OVMF artifact，则逐版本绑定实际bytes/hash、upstream/tag/commit或取得identity、许可证/NOTICE、已知source范围、profile选择及
   `binary-origin-unverified`等限制，并从exact build configuration、DSC/FDF/module清单及已知prebuilt/bundled input证明license component集合是actual binary的
   bounded超集；无法证明时停止或移除blob。不分发的artifact必须
   从配置、manifest和release source-bundle规则中移除，不能仅因存在于untracked目录而忽略。
5. 完成L0-L2要求的重许可授权、第三方归属、license/NOTICE材料、逐path机器可读inventory及release-time NOTICE/SBOM/source-bundle generator/checker规则，
   才允许执行原子L3切换。Bit-for-bit OVMF复现、完整Receipt V1和Distribution Release Manifest不是L3前置条件。

当前工作树的审计锚点选择如下；这里只确定必须审计和追踪的输入，不确认其技术契约或许可证结论：

- 纳入`include/zero/base.h`。Tracked `include/base.h`、`include/zero/experimental/registry_wire.h`、production/host编译和public-header Gate均已消费它，
  删除引用会扩大为canonical base ABI owner迁移。
- 纳入`unittests/early_pagetable_test.c`。Tracked `unittests/main.c`已注册并调用其符号；纳入锚点不表示Paging/PAT候选已确认，相关行为和反例仍整体后置。
- 若保留当前default/verification profile，则分别完整纳入`third-party/ovmf/edk2-stable202502/**`和
  `third-party/ovmf/edk2-stable202608/**`的artifact、receipt、license与notice closure；不能只追踪固件blob或receipt之一。Receipt可明确保存非复现限制，
  不要求许可证lane先证明exact linked inventory或hermetic build。
- 纳入已被tracked导航、decision register、status或authority转交文本引用的当前候选/归档文档；不准备保留的文档必须先删除全部tracked引用，
  不能以untracked状态规避L1分类。
- 其余non-ignored untracked文件也必须逐项选择纳入或删除。Scaffold repository `content_identity`会哈希`git ls-files --others --exclude-standard`
  返回的regular file；ignored output不因此成为审计输入，但任何被tracked配置或发行metadata引用的ignored输入仍必须由对应artifact/source owner显式纳入，
  不能以ignore规则规避审计。该事实不把纯文档提升为编译依赖。

### 许可证后恢复事项

- Paging/PAT level policy、large-leaf PAT保持、runtime split反例和对应候选确认整体推迟，不作为许可证切换证据。
- 公共header完整技术矩阵、checker tool identity/budget、一般semantic规则和ABI digest工程化在许可证L4最小闭合后恢复。
- Release same-clean-HEAD enforcement、完整`./scaffold release milestone`、平行OVMF版本验证、VT-d Stage 1A及完整实验checkpoint后置；L4若不使用
  milestone receipt作为证据，就不得声称该路径已经验证。
- KARCH/status之外的大规模roadmap压缩、独立learning清理及无关文档重构继续分离，不进入许可证closure。

后置checkpoint恢复时仍须按Paging/PAT、公共header/ABI、artifact/release分别执行定向fresh-context复审，绑定实际variant、backend、topology、
artifact和repository identity；退出条件仍是默认构建不依赖untracked文件、实现/测试/文档无已知矛盾，并在同一clean HEAD产生完整milestone
receipt。以上只规定closure顺序；只有维护者明确授权后才stage或commit。

## 许可证迁移优先Lane

状态：`L0 CONFIRMED; L1 INDEX ANCHOR ESTABLISHED; L1 PROVENANCE CLOSURE AND L2-L4 REQUIRED`。精确工程事务见`doc/engineering/license-migration.md`，许可证政策见
`doc/roadmap/distribution.md`。

- L0已确认：`GPL-3.0-only`项目域、8文件MIT public header exact allowlist、第三方保留、copyright文字、历史MIT声明、根notice形态、维护者
  `relicense_authority`声明、uACPI/musl来源、nanoprintf `0BSD`选择及OVMF peer-version contract均已落盘。
- L0以KARCH-012确认的Kernel ABI、component SDK、package-private实现和third-party artifact技术owner为输入，另行冻结license domain；同仓不合并license或
  production closure，当前混合service header按实际内容审计而不是按未来目标路径猜测。
- L1 index anchor已由`compliance/license-inventory.toml`和required `check-license-inventory`封闭显式`deletion_base_commit`与index并集的639个
  parent路径；删除无消费者的`.vscode/c_cpp_properties.json`后包含30个deletion tombstone。base固定为提交前`HEAD`且必须是当前`HEAD`祖先，逐规则
  count/digest及第三方/gitlink/derived/binary/retired index
  identity拒绝新增、删除、overlap、来源变化和fallback静默吸收，
  当前分类计数为557/8/35/19/4/7/9（最后一项为`RETIRED_NOT_DISTRIBUTED`）。活跃非OVMF树已确认没有tracked binary、image、archive或独立fixture；
  uACPI nested ACPICA CI archive明确排除在Zero release source bundle之外。OVMF 202502官方源码两处独立构建不能重建仓库artifact，且不同workspace
  产生不同输出；该结果现在只阻塞reproducibility/`source-derived` claim。两个receipt已结构化固定`binary-origin-unverified`、false claim及incomplete coverage，
  checker已封闭全部`licenses/`文件owner。Receipt V1第一阶段职责保留为长期边界，第二阶段整体延后；当前下一停止点是从exact DSC/FDF/module/prebuilt条件建立
  bounded artifact-license coverage并闭合NOTICE completeness，再完成其余L2法律材料与generator/checker规则。
  Git author identity不能单独证明重许可权。初始anchor已持久化为commit `b5ced33`，显式base修复位于`e2528b0`。
- L2闭包：准备license texts、根/third-party attribution、机器可读license inventory、release-time NOTICE/SPDX SBOM/source-bundle规则、适用source offer政策、
  public-header exact-allowlist Gate，并让每个分发path机械解析到exact license/branch/owner/source/authority/version-range；`reuse`当前不可用，
  若采用必须先冻结tool version/取得方式/identity，否则使用范围更小且有反例的repository checker。
- L3切换：根notice、`LICENSES/`、SPDX/annotation、MIT allowlist、third-party保留、OVMF最小分发记录、机器可读inventory、release-time合规规则、
  distribution/status和checker配置在一个repository-visible closure中同步，不提交中间不一致状态，不预生成尚未发布package的NOTICE/SBOM/source bundle。
- L4验证：repository/public-header/third-party/artifact Gate、GCC/Clang host及fresh-context provenance/release复审全部闭合；未运行QEMU不写成PASS。

停止条件：任一文件copyright、重许可授权、来源、license compatibility、NOTICE/source offer或public-header closure无法证明时停止并请求维护者/法律审查，
不得猜测重标。退出前禁止新功能实现；只允许许可证工作和保持当前构建/Gate成立的最小修复。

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

- 将receipt、runtime manifest、integration oracle和fatal dump的基础`key=value`词法收敛为统一契约；schema负责类型解释，parser不猜测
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

- OVMF-specific peer-version职责及Receipt V1第一阶段五项长期边界已经确认。两个平行artifact的最小取得身份、artifact hash、license file ownership、profile选择和
  非复现限制已结构化并由现有checker验证；当前202502 blob未通过bit-for-bit来源复验，不能替换为某次path-dependent本地输出或宣称`source-derived`。许可证lane
  剩余OVMF工作是bounded artifact-license coverage、NOTICE completeness及相应逐path L2 projection。
- 许可证退出后、任何public release或新增firmware profile promotion前，先完成最小peer-selection清理：actual consumer显式选择exact版本，删除role authority解释、
  runtime-to-release fallback和host dead selection。该清理不要求Receipt V1、linked inventory或reproducibility framework。
- Receipt V1第二阶段精确编码、typed build evidence、双workspace复现和release witness继续后置；只有更强正式发行claim、供应链事件或真实consumer满足roadmap触发条件时，
  才恢复完整receipt/checker原子换代。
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
