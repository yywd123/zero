# KARCH-012 Root Bundle与Kernel Production Closure

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-26 FINAL LANDING CONFIRMATION`

本文决策强化KARCH-001，并显式修订KARCH-007的认证root tuple和首映像部署选择，但不改变Kernel只拥有安全机制、首验证器固定启动和丰富验证
位于userspace的职责裁决。新增范围是统一production/test Root Bundle模型，以及同仓外部组件对Kernel production closure的零反向依赖。确认只建立
架构契约，不证明实现或Gate已完成；当前实现事实和偏差仍分别由`doc/status/current.md`与`doc/implementation/`拥有。

## 术语

- **Kernel production closure**：组成可发布Kernel artifact的source、header、generated input、configuration、build recipe、受控环境、解析后的
  toolchain及其plugin/spec、object、archive member、link dependency、symbol、relocation、embedded payload和Kernel-owned identity输入闭包。
- **外部组件**：Kernel closure之外的普通后继loader、`init`/`system_manager`、service、driver、provider、test dispatcher、fixture及第三方
  userspace component。是否同仓、同release或共用构建工具不改变该分类。
- **Root Bundle**：production、integration、debug和recovery共用的有界sealed candidate封装与transport contract。它携带待验证component、
  package metadata和必要数据，但不是Kernel构件目录、能力计划或可信manifest。
- **首验证器**：由已认证外层精确绑定身份和固定launch description的第一个userspace component；它是Root Bundle丰富语义的第一个解释者。
- **Bootstrap loader surface**：由同一认证外层和固定launch description精确绑定、只在首验证器确认member后构造首批最终映像的small、typed、bounded
  固定surface。它不解释member selection、dependency、mode、capability或terminal policy；Root Bundle中的普通loader不属于该surface。
- **Mode applicability source record**：启动前由认证root-policy policy owner签发的不可变输入，绑定root-policy descriptor identity/revision、mode、
  candidate、member/component/package revision、capability plan、terminal policy和允许的retry-contract identity或small、typed、bounded selector/proof；
  它不包含尚未创建的runtime instance。
- **Runtime applicability fact**：Kernel创建root-policy domain时原子消费source record后发布的当前启动事实，绑定boot instance、root-policy domain
  incarnation和source record identity；launch authorization只绑定该runtime fact。

## 问题、范围与非目标

本决策解决两个问题：同仓userspace/test内容可以反向污染Kernel production closure，以及production/test当前使用不同的payload/embedded manager
链路而不能证明同一真实userspace启动机制。范围只包括Root Bundle transport、首验证器后的component launch、Kernel closure依赖方向和对应
artifact identity。

非目标：

- 不规定Root Bundle的字节编码、签名算法、压缩、成员命名、文件系统或package manager policy。
- 不取消kernel/architecture integration artifact、语义化integration seam或target-side kernel oracle；只禁止它们进入production closure。
- 不要求production与test拥有相同member、root policy、capability plan、terminal policy或最终System ArtifactSet。
- 不建立Kernel module/plugin ABI，不把service protocol、Root Bundle format或test protocol提升为Kernel ABI。
- 不在本决策中实现首验证器、userspace loader、bundle parser、Kernel Closure Manifest generator或现有embedded closure迁移。

## Kernel纯度不变量

1. Kernel production source group使用正向owner清单。Kernel TU不得include、编译、链接或调用外部组件的public/private实现面，也不得由外部组件
   的存在性、内容、成员顺序、test profile、manifest或package revision选择Kernel TU、generated input、configuration或link order。
2. 外部组件只消费明确公开的Kernel-userspace ABI。Kernel不得反向依赖service protocol、driver SDK、test dispatcher、third-party runtime、
   userspace struct、callback table或package-private header。
3. 修改外部组件可以改变Root Bundle和完整system image identity，但不得改变Kernel closure manifest、Kernel code/data semantics、link members、
   symbols、relocations或embedded bytes。Whole-repository identity可以变化；Kernel artifact identity必须由Kernel-owned closure独立计算。
4. 不建立in-kernel plugin/module ABI、运行时`test_mode`、weak-symbol替换、全局可变callback registry或共享private struct。新增Kernel机制必须由
   不可绕过的安全职责和真实消费者证明，并按独立ABI提案进入。
5. Kernel只保留process/thread、address space、IPC、capability、wait、interrupt、resource arbitration、hardware isolation、authority validation
   和revoke postcondition。Driver matching、manifest、service selection、restart、package verification和test policy留在userspace。

## Root Bundle与启动链

```text
firmware / authenticated outer layer
    -> boot_env交付opaque、bounded、R-only、non-executable sealed Root Bundle view
    -> Kernel按固定launch description启动首验证器
    -> 首验证器验证bundle envelope/member/signature/dependency/configuration
    -> 固定bootstrap loader surface从verified member构造并seal首批最终执行映像
    -> 首验证器请求绑定source member和最终映像的Kernel verified launch authorization
    -> 授权consumer向精确target process消费授权并启动init/system_manager、普通loader、service、driver、provider或test dispatcher
```

- `boot_env`只验证candidate extent、ownership、addressability、immutability和seal，不解析Root Bundle member、路径、角色、依赖、测试计划或权限。
- Root policy descriptor分别绑定启动模式、首验证器身份/launch description、Root Bundle candidate identity、mode applicability source record identity和
  初始能力计划identity。这是对KARCH-007认证root tuple的显式修订：candidate/applicability绑定防止未经外层认证的bundle或bundle-local role选择
  自己的验证器、mode和authority；它不让Kernel解释member业务语义。
- `init`、`system_manager`、Registry、Supervisor、firmware/device manager、driver、provider和test dispatcher均是Root Bundle中的普通授权
  userspace component，不得embedded进Kernel，也不得保留embedded fallback。
- 首验证器可以是外层精确认证的独立构件；它不因与Root Bundle共同打包而改为由未验证bundle自举选择。
- 首验证器与bootstrap loader surface可以位于同一固定映像或由同一外层固定description拆分；任何拆分进程也必须由该description预先授权，不能先
  启动Root Bundle中的普通loader来构造自己的authorization。普通loader必须作为普通后继component先取得并消费自身authorization。
- 验证source、构造/封印最终映像、请求授权和消费授权是不同职责及提交顺序。Bootstrap loader surface在member验证前不得解析或映射未可信
  executable内容，不能承担dependency、service selection或capability policy。
- Kernel创建root-policy domain时原子验证并消费source record，发布runtime applicability fact；source与runtime fact分别拥有identity，System
  ArtifactSet只能引用source record，不能预先声明runtime incarnation。
- Kernel launch-authorization domain是authorization签发/消费状态、线性化点和terminal result的唯一canonical owner。每项authorization绑定
  root-policy/验证器lease与incarnation、launch-attempt identity、启动模式、sealed source member、最终executable image、entry/context、授权consumer
  incarnation、target Process incarnation及其sealed INERT pre-state identity、authorized base-state identity、initial plan delta、terminal-policy identity、
  retry-contract identity、独立issuance/consume operation identity及runtime applicability fact/incarnation。Bundle membership本身不授予执行权或
  hardware authority。
- Issuance和consume分别完整遵循KARCH-003：规范请求与operation identity在admission时原子预留authorization、`PENDING`/terminal/tombstone/replay、
  query locator和最坏失败容量，并把query authority预装到请求者/consumer故障域之外的明确recovery principal。同identity同请求返回同一对象或终态，
  同identity不同请求稳定冲突；容量不足、请求者死亡、替换或过期均产生typed terminal和safe next action，identity在窗口结束后永久退役或推进不可混淆generation。
- Issuance admission必须原子证明requested mode、member/component/package revision、capability plan、terminal policy、retry contract及适用delegation issuer/revision由
  当前runtime applicability fact对应的source record直接授权，或由其授权的small、typed、bounded selector/proof导出；只把请求tuple与fact identity
  同时记录不能通过。Issuance还必须接受同一attempt预留、不可放大的retry participant slots/classes及fence/query/quarantine/cleanup credit，且只绑定
  exact terminal/retry contract；authorization不能跨attempt消费或在issuance后扩大。Kernel不解析bundle role或rich package policy。
- Consume即atomic launch commit。Target必须是authorization绑定、从未启动thread的精确INERT Process incarnation。Sealed pre-state明确区分：已授权
  base state；不承载authority/effect的staged slot/page/table reservations；尚未激活的plan delta。Completion publication authority必须是plan显式entry；
  封闭Kernel bootstrap类别只能作为该entry的合法source类别，不能替代plan枚举或成为附加authority。
- Commit原子冻结target的thread-start、capability-install、mapping/effect-install及construction mutation入口，并在全部source/target/revoke/lifecycle gate下
  验证`committed post-state = authorized base state union exact plan delta`。未枚举occupied entry、direct effect、owner-bound relation、并发mutation或
  reservation携带authority均确定失败；同一唯一提交点消费MOVE source、激活target entries、提交first-thread runnable state、发布不可变launch-commit
  identity及terminal/query结果，并预装故障域外canonical completion record/query。
- 任一步失败都恢复逐位相同的sealed pre-state，不发布线程、不消费authorization或MOVE source、不留下部分plan/entry/effect；成功后replacement不能再次
  消费。Launch commit只证明process已不可重复地启动，不证明service `READY`或业务operation完成。
- 验证器替换必须与旧lease fence原子关闭旧issuance/consume入口；只有root policy预先授权并纳入恢复事务的显式类型可以跨替换存活。结果不明时只能
  通过预装query authority恢复，不得按member名重试。Terminal record按KARCH-003有界保留，unknown、过期、stale incarnation或容量不足一律fail closed。

## Production与Test统一方式

Production与测试必须共用Root Bundle envelope、transport、首验证器、verified launch transaction和userspace loader路径，但不共享authority或
artifact identity：

```text
production Root Bundle -> production mode policy -> production components
test Root Bundle       -> integration mode policy -> test dispatcher + selected components/fixtures
```

- 启动模式由外部认证根绑定；认证root-policy policy owner拥有mode applicability source record，Kernel root-policy runtime domain拥有由其派生的
  runtime applicability fact。Source record至少绑定descriptor identity/revision、mode、Root Bundle candidate、member/component/package identity及
  revision、允许的capability-plan identity、terminal-policy identity和retry-contract identity/selector；bundle内role或plan ID不能覆盖该事实。允许委托时还必须绑定issuer/domain
  incarnation、policy revision和mode。首验证器只验证并执行该事实，Kernel不解析member role，而通过同一transaction验证runtime fact绑定。
- Userspace/service/system integration的test dispatcher只取得integration root policy枚举的能力，只通过public Kernel ABI和正常service protocol
  驱动被测路径，不能注册Kernel内部callback、替换production算法或读取Kernel private struct。
- Kernel/architecture integration继续使用与production互斥的正向source group和显式integration artifact。它可以通过现有语义化integration seam
  触发/观测scheduler、TLB、IRQ、fault transaction等内部危险窗口，但必须执行真实production transaction/state machine，且任何integration TU、
  dispatcher、hook implementation、symbol或branch均不得进入Kernel production closure。
- Target-side userspace dispatcher或kernel/architecture integration runner形成对应层次的typed semantic result；host只验证completion、budget、
  artifact、mode和result identity，不能以文本近似替代target oracle。
- Userspace Kernel ABI测试只能通过public Kernel ABI构造输入并消费public typed result。Kernel internal dump、panic stack、private symbol/source line、
  private layout和内部日志只提供诊断证据，不能成为ABI PASS/FAIL oracle；缺少或截断这些诊断也不能改变已提交的ABI result。
- ABI语义预期不因Debug/Release或其他Kernel构建类型改变。Result仍记录exact build/artifact identity；构建类型只能影响认证diagnostic profile
  已允许的optional诊断是否可用、完整或可符号化，不能扩大字段allowlist或披露authority，也不能改变同一ABI identity的字段含义、成功提交点、
  错误或终止结果。
- Typed completion与internal dump即使复用同一物理terminal transport或基础词法，也必须拥有独立schema owner、semantic-result owner、identity、
  parser condition和verdict路径。停止CPU、冻结reason/profile及写入terminal sink仍由KARCH-010唯一terminal owner负责；dump可以引用已提交的
  completion identity，但不能生成或改写completion。Host可以同时保存两类证据，但不得从dump存在、缺失、文本内容或可符号化程度推导
  userspace ABI结果。
- 只有durable diagnostic intent之前已完整接收、绑定当前attempt并验证canonical completion commit proof的completion才能形成PASS；该proof证明Kernel
  已验证并消费Process-bound publication authority，host不取得或解释authority本身。Intent后取得、仅由dump引用或接收顺序无法证明的completion永久
  tainted，最多形成`INCOMPLETE/ERROR`；dump引用不能恢复其PASS资格。
- Launch-attempt创建完整遵循KARCH-003：规范请求绑定boot/root-policy、mode、Root Bundle、target selector和terminal policy，admission以独立
  operation identity原子安装canonical record与故障域外query authority，并预留最坏terminal/replay/completion容量。规范请求同时冻结retry-contract
  identity、participant slot数量/类别及全部fence/query/quarantine/cleanup credit；后续issuance只能原子认领这些不可放大的预留，运行期exact participant
  incarnation只能登记到匹配的空slot。同identity同请求返回同一attempt，异请求稳定冲突，容量不足时确定未开始，
  detail/tombstone/ACK/expiry及identity retirement防止窗口内外重放。
- Root-policy recovery domain是launch-attempt record、retention、状态转移和query的唯一canonical storage owner；固定launch surface只能向该owner
  提交typed semantic result，不拥有平行规范副本。Versioned schema、独立parser condition和
  Scaffold verdict owner只读canonical record，拒绝unknown/missing required field，并禁止从dump/log/dispatcher completion补造result；Debug/Release
  不改变schema语义。
- Launch-attempt result绑定boot/root-policy instance、mode、Root Bundle identity、attempt及authorization issuance/consume operation。Target字段按
  stage使用`candidate-only | untrusted selector/digest | canonical member/component` typed union；envelope前使用`candidate-only`，member验证期间可记录
  `untrusted selector/digest`但不得提升为canonical identity，只有身份验证完成后才使用`canonical member/component`。Attempt stage至少区分
  candidate/envelope验证、member/policy拒绝、image construct/seal、authorization issuance、原子consume/first-thread launch commit和target running；
  component completion与target termination是由各自canonical owner提交、可在launch后依次发生的关联milestone，不是launch-attempt terminal。
- Launch-attempt outcome只区分确定未签发、签发未知、确定未消费、atomic launch commit未知和launch committed；一旦发布即不可改写。Completion operation
  拥有独立completion terminal，Process lifecycle owner拥有独立target terminal。Root-policy recovery domain只读关联其immutable identity/terminal引用并
  发布versioned projection，不接管或合并三个canonical owner；迟到、重复和缺失按各自operation replay/retention规则处理。
  Unknown状态先通过预装query恢复；若必须fence，Kernel launch domain与精确Process lifecycle及新effect commit gate原子排序，形成
  `definitely-not-committed`，或`committed + exact Process fenced/terminated`的可查询结果。后者只恢复commit事实，不授予重试；必须继续满足下述
  预声明retry effect set的全部quiesce条件，否则保持`INCOMPLETE_NO_RETRY`。Host `TIMEOUT/INCOMPLETE`不证明guest未提交；每个等待有
  absolute deadline和typed wait reason。
- Launch commit发布不可变identity并绑定精确Process incarnation。Component completion必须引用同一boot/root-policy、launch-attempt、launch-commit
  identity和process incarnation；host拒绝缺失、重复、跨attempt/process或顺序不可证明的组合。Result可复用KARCH-010 transport，但不能由internal
  dump生成或改写。
- Atomic launch commit向精确Process安装不可转移、one-shot、绑定attempt/launch-commit/process/schema的completion publication authority，并在
  root-policy recovery domain预装故障域外canonical record/query。Completion使用独立operation identity；同identity同payload重放返回
  同一结果，异payload稳定冲突。Canonical sink原子选择唯一结果并在Process death/deadline后保持可查询，host只消费该commit证明，不能信任自述字段。
- Launch committed后默认稳定为`INCOMPLETE_NO_RETRY`，不能仅因completion timeout重启。只有authorization预先声明并收费的封闭retry effect set支持
  重试：每个participant以exact identity/incarnation绑定attempt fence gate，任何effect commit与该gate原子排序并登记；detach/adopt必须由独立事务证明
  新owner、结算根及与旧attempt重试无关。只有exact Process已fence且query证明全部已登记participant contained/quiesced时才能新建attempt；未登记、
  数量超限、多跳derive/move/session/child launch产生的潜在effect或任一unknown均保持`INCOMPLETE_NO_RETRY`。
- 必须测试同一Root Bundle format下的模式混淆、member substitution、bundle mutation、错配首验证器、test member进入production、未授权
  launch plan和外部组件内容改变Kernel closure等反例。

## ABI与Package边界

- Kernel兼容承诺只覆盖明确promotion的Kernel-userspace ABI，不覆盖Root Bundle member implementation、service protocol或package revision。
- Service protocol、wire format和package SDK由各自userspace owner维护独立身份；它们可以建立自己的稳定基线，但不能成为Kernel ABI或反向
  约束Kernel实现。
- Root Bundle format拥有独立format identity；bundle format、Kernel ABI、service protocol、component package revision和build digest不得互推。
- 文件路径不能决定ABI、package或许可证owner。Kernel public ABI由逐文件typed inventory及未来明确versioned stable目录拥有；当前位于
  `include/zero/**`的service protocol、wire schema或其他非Kernel contract继续服从KARCH-011责任域，不能因路径变成Kernel ABI。Service public
  contract迁入component-owned package属于实验接口换代，必须同步全部consumer；package-private state/transaction/backend header不得进入Kernel SDK。
- 本决策只冻结技术contract/package owner和闭包边界，不确认copyright holder、`relicense_authority`、license expression、MIT exact allowlist或
  第三方许可证结论；这些只由distribution政策和许可证L0-L4事务裁决。

## Initial Capability Plan与后续传播

- Initial capability plan是small、typed、bounded的entry集合，不是受信plan ID、通用root或任意安装脚本。Plan冻结entry数量/总字节上限；每项绑定
  source authority/incarnation或封闭Kernel-created bootstrap类别、object/type、rights、scope/range、target Process incarnation、transfer/delegate flags、
  expiry/generation、revoke lineage和quota/accounting cost。Kernel逐项验证单调attenuation、target installation authority和预算，unknown或overlap失败。
- 首验证器只取得sealed candidate读取、受限launch issuance/query、bootstrap memory/IPC及按mode允许的诊断入口；`init`/`system_manager`只取得受限
  component launch/supervision及具体broker endpoint；system process取得service职责所需endpoint或resource-request authority；ordinary process只取得
  自身资源、明确session和调用者可委托的attenuated capability。Process名称、package role或“system”标签本身不产生authority。
- Launch commit后新增capability只能来自三条封闭路径：既有authority的derive/move且rights/scope单调收窄；service broker/provider通过正式session
  protocol转移的受限capability；或独立typed Kernel transaction在验证具体identity、generation、range、quota和issuer authority后创建。禁止ambient
  authority、`CAP_ALL`、manager全局install入口或仅凭Registry名称/handle/BDF/address铸造capability。
- Capability与已经建立的mapping、IRQ、DMA或device effect分离。委托capability不证明effect已提交，close/revoke也不证明effect已quiesce；effect owner
  必须完成独立readback/timeout/terminal postcondition，无法证明时fail closed或quarantine。
- 任一process死亡首先只形成该Process lifecycle terminal，关闭其capability locations并触发各owner独立结算。Descendant按已提交lifetime scope处理，
  session/claim/hardware effect分别终结；只有root policy预先授权的独立fail-stop/terminal transaction才能把不可恢复root-role死亡提交为KARCH-010
  system terminal。`init`名称或PID本身不自动建立系统终态。

## 实现与Gate要求

- Kernel production build必须在内容寻址、只读、无ambient fallback的hermetic execution root和唯一、初始为空、不可被其他transaction写入的private
  output root中运行；复用只允许来自按完整action identity寻址并验证的CAS entry。Execution root及全部tool runtime closure进入identity，
  覆盖executable interpreter/dynamic loader/shared library、compiler subprogram、resource directory、sysroot、builtin header、default script和generator/
  Make/shell实际执行输入。仅记录`PATH`、主程序hash或version输出不构成闭集证明；任何root外输出相关read/exec或无法分类的host输入fail closed。
- 每个compile/generate/archive/link action发布typed record，绑定schema/generator/validator identity、argv、allowlisted environment、tool closure、
  canonical working directory、stdin、execution-platform/namespace policy、input hash、声明output集合和前驱Action Result identity，形成执行前可计算的
  Action Request Identity。Clock、randomness、network、host
  identity/`uname`、`umask`及其他非文件输入必须被固定并进入pre-execution action identity，或在Kernel build action中被禁止；无法观测、分类或复现的
  ambient input fail closed。Action Result Identity绑定request identity、exact output tree及validator result；CAS只以request identity查询唯一immutable result，
  并重新验证request/result绑定、完整output tree和前驱边。Kernel build record由result构造有向无环派生图；缺失record、orphan object、mutable output
  overlap、同request多个result或cache key不完整直接失败。
- Kernel Closure Manifest由正向Kernel owner inventory与实际构建图共同产生，至少绑定实际TU、compiler depfile/header closure、generated input及
  generator transitive input、Makefile/include fragment/linker script/build recipe、configuration、archive/link member、link map、Kernel-owned identity
  input，以及所有输出相关tool的规范解析路径、文件摘要、target/version和隐式plugin/spec。Build只接受显式allowlist环境；输出相关环境进入闭包，
  provenance-only环境在identity外单独记录。Unknown tool/wrapper/default、owner overlap或无法追溯输入fail closed。
- Typed Kernel build record绑定Kernel Closure Manifest、exact build recipe及Kernel artifact length/hash，证明artifact由该closure产生。Root Bundle Manifest
  只拥有sealed bundle内member的canonical role/order/extent/content摘要投影，逐member引用runtime package/artifact identity并绑定exact bundle length/hash；它
  不拥有mode applicability或执行授权。Component/package manifest继续拥有自身契约和dependency声明，投影不一致直接fail closed。
- 每个可重建外部component拥有独立typed Component Build/Provenance Record，绑定exact artifact、source closure、patch、recipe、tool/action identity和
  派生结果；不可重建或外部取得binary使用不同typed provenance result，不能伪装为source-derived。该record不进入Root Bundle/System runtime identity，
  只由Distribution Release Manifest按exact artifact引用并验证source archive、NOTICE、SBOM和source offer逐artifact coverage。
- Distribution member closure中的每个可分发artifact必须按role引用唯一typed provenance edge：Kernel引用Kernel build record，外部component引用Component Build/Provenance Record，
  外部binary引用其typed external provenance result，Root Bundle/descriptor/认证配置/outer boot artifact/firmware引用各自构造或来源record。Distribution
  Release Manifest只聚合这些既有edge，不重建第二份source-to-artifact owner；unknown role或一个artifact多个canonical provenance owner失败。
- `System ArtifactSet`是KARCH-012生效后的唯一runtime/boot artifact聚合owner，显式取代现有`ProductionArtifactSet`名称；迁移完成前不得并行发布
  两个canonical owner。它以domain/schema/role-labeled canonical有向图引用Kernel build record/artifact、Root Bundle Manifest/bundle、root-policy
  descriptor、mode applicability source record、启动模式、首验证器构件与launch description及实际外层启动artifact；duplicate、unknown、missing role或任一派生
  边不一致均fail closed，父identity只能在全部子identity和派生关系验证后计算。
- 随系统分发或由release profile选择的firmware、bootloader、trust anchor/revocation state、candidate transport metadata和认证配置按精确role进入
  System ArtifactSet。独立Platform Applicability Descriptor由发行方拥有，绑定预期平台条件、支持范围和策略；System/Distribution identity引用该
  descriptor，不声称拥有实际平台状态。
- Platform Applicability Descriptor拥有封闭、versioned、typed measurement inventory，逐项规定`required | optional | required-not-present`、measurement
  method和允许的unknown语义。独立Platform Launch Challenge domain是challenge issuance/consume/terminal/query的唯一canonical owner；issuance在observer
  开始measurement前绑定Descriptor、System ArtifactSet、外层认证配置、boot/launch incarnation、launch attempt、measurement scope、expiry和one-shot
  nonce，以及预期observer issuer identity、key generation、scope和revocation revision，并预装故障域外query。Observation consume与revocation cutover gate
  原子排序，在同一commit点重新验证authority revision并消费精确outstanding challenge；unknown issuance/consume、expired/cancelled或replay均fail closed。
- Challenge issuance和Observation consume分别完整遵循KARCH-003：规范请求绑定稳定operation identity和issuance/consume authority，admission原子预留
  outstanding/terminal/query/replay/expiry/cancel/cutover容量及故障域外query locator；同identity同请求返回同一challenge/result，异请求稳定冲突。
  Reply丢失、容量不足、cancel/expiry/revocation竞争均产生typed terminal、safe next action、retention/ACK/tombstone及不可混淆identity retirement，不能
  通过重新生成nonce恢复unknown结果。
- 独立Observer Authority/Revocation domain拥有当前issuer identity、key generation、scope和revocation revision。Replacement/revocation原子关闭旧issuer的
  新challenge/Observation入口；cutover前outstanding challenge默认撤销。Survivable challenge必须是独立封闭类型，并在issuance时绑定唯一合法successor
  issuer/key generation/revision及一次性transfer规则；否则successor不得消费。Verifier从独立认证来源查询当前revision，不信任Observation自述；stale、
  unknown或query不可用fail closed。
- Platform Launch Observation由当前授权observer对launch签发，绑定issuer/key generation/scope/revocation revision、machine/platform identity、boot/launch
  incarnation、已原子消费的challenge identity/terminal、measurement scope和descriptor inventory覆盖结果，以及完整枚举的平台实际firmware、Secure Boot
  `db`/`dbx`、TPM policy和其他信任/认证状态。Inventory逐项声明事实是immutable，或要求绑定challenge nonce的post-issuance freshness proof；跨项可变
  状态必须属于同一typed snapshot/cut revision，observer在cut前后验证mutation fence，无法证明同时成立或检测到mutation时fail closed。Receipt只引用
  challenge terminal，不拥有或生成freshness事实。可观测内容绑定exact
  digest/version；不可观测项只有在descriptor逐项允许时才可记录typed `unknown`，required项unknown直接失败。Verifier必须从inventory、实际measurement、
  launch incarnation和challenge重新派生coverage/freshness，不信任Observation自述结论；stale/replay、unknown/已撤销issuer或scope不完整均拒绝。
  Runtime/hardware evidence验证Observation到Applicability Descriptor、System ArtifactSet、外层认证配置和当前launch attempt的全部派生边。
- System ArtifactSet只拥有runtime/boot artifact closure，不代表distribution source/license closure。独立Distribution Release Manifest是唯一
  source/license compliance聚合owner；它引用且不得改写System ArtifactSet，并绑定各Component Build/Provenance Record、deterministic source
  archive、NOTICE、SPDX SBOM、适用source offer及Platform Applicability Descriptor。完整release receipt必须直接绑定该manifest identity及
  applicability descriptor；实际runtime/hardware receipt另绑定当前Platform Launch Observation。任一缺失、错配或第二聚合owner一律fail closed。
- Distribution Release Manifest拥有自身canonical content identity和独立构造record，但不得把自身或release receipt列入其member closure。闭包外
  release receipt是该证明链的terminal attestation root，绑定manifest identity、构造record和适用签发authority；receipt不要求进入其自身证明的
  provenance集合，也不建立第二份member provenance owner。
- Repository Gate拒绝Kernel source/include/generated/config/link closure到`user/`、`src/service/`、`src/integration/`、host/test或外部component owner
  的反向边。
- 路径检查和逐external owner mutation是反例，不是闭集证明。Artifact Gate还比较仅改变外部component输入的双构建，证明Kernel closure manifest
  与Kernel-owned artifact内容保持不变；whole-repository provenance字段位于Kernel closure identity之外并单独记录，不能制造伪变化或掩盖反向依赖。
- Current embedded production init、integration supervisor/test payload和kernel-resident rich uACPI均按`current.md`登记为过渡偏差，不因本决策确认
  被描述为已迁移。

## 取代与重评

本决策保持KARCH-007的首验证器和verified launch authority职责，但显式修订其认证root tuple，加入Root Bundle candidate与mode
applicability identity；同时以固定bootstrap loader surface取代“首映像不得链接任何loader”的部署选择。该surface只在member验证后构造首批映像，
不能解释rich policy，普通loader必须先被授权。本决策还取代任何允许manager/test dispatcher作为Kernel embedded payload、允许外部component反向
选择Kernel build input、把test-only loader当作长期机制，或并列维护`ProductionArtifactSet`与`System ArtifactSet`两个聚合owner的旧专题表述。

若真实平台无法在不解析Root Bundle丰富语义的情况下固定首验证器，或某项不可绕过安全机制无法通过public ABI由userspace使用，必须以精确反例
重开本决策；不得以构建便利、同仓开发或测试注入方便扩大Kernel closure。

## 主要替代方案

- **Production/Test分别维护loader**：不采用。它允许测试通过平行启动链，不能证明production Root Bundle、验证器和launch transaction。
- **把test dispatcher或init embedded进Kernel**：不采用。它扩大TCB并使userspace内容反向控制Kernel artifact。
- **只靠目录denylist证明隔离**：不采用。新目录、generator隐式读取和配置选择可以绕过路径规则，必须使用正向owner inventory和实际构建图。
- **让Kernel解析Root Bundle manifest**：不采用。丰富package、dependency、signature和test policy属于userspace，Kernel只验证small typed launch facts。

## 跨专题依赖与Deferred

- 依赖KARCH-007 root policy、固定首验证器和verified launch authority，依赖KARCH-001 production TCB边界及KARCH-009 userspace service职责。
- 依赖Build/Release后续冻结Kernel Closure Manifest、typed Kernel build/action record、Component Build/Provenance Record、Root Bundle Manifest、
  System ArtifactSet、Platform Applicability Descriptor、Platform Launch Observation和Distribution Release Manifest schema；schema编码、容量和tool实现
  可以延后到implementation proposal，但canonical owner、
  typed派生边、identity分离和fail-closed语义不能延后。
- Root Bundle wire encoding、签名/密钥轮换、A/B slot、压缩、增量更新、远程取得、恢复UI及component package manager保持Deferred，由真实
  producer/consumer和威胁模型另行提案。
