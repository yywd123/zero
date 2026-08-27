# 发行版、第三方兼容组件与许可证边界

本文记录Zero内核、原生服务、外部ABI兼容组件、专有应用和最终发行版之间的源码、进程、package与
许可证边界。本文是工程政策，不是法律意见；正式公开分发前仍需按实际组件、版本和司法辖区审查。

## 总体政策

状态：`CONFIRMED`

外部ABI兼容层独立于Zero内核开发，作为可选ring 3组件由发行版组合。独立仓库、独立process、公开
IPC协议和独立package可以显著降低第三方代码混入、许可证义务不清和安全责任耦合，但不能让复制、
翻译或近似改写的上游代码自动失去其原许可证要求。

推荐交付边界：

```text
zero
    kernel and native services

zero-compat-protocol
    personality/interception/service protocol, schema and conformance SDK

zero-linux-compat
    Linux x86-64 ABI server and ELF runtime

zero-windows-compat
    PE/runtime/Windows semantic server; may contain clearly marked Wine-derived code

zero-distribution
    image recipes, package manifests, policies, licenses and SBOM
```

初期可以在同一工作区开发，但package、进程协议、来源和license domain必须保持可拆分；不得依靠
共享私有结构形成事实上的单体。

### KARCH-012组件与发行闭包

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-26 KARCH-012 FINAL CONFIRMATION`

- 同仓外部component和Root Bundle member不进入Kernel production closure。Kernel、Root Bundle、component package和最终distribution分别拥有
  各自技术source/artifact identity；只有Distribution Release Manifest聚合license/SBOM closure，Root Bundle/System不拥有该事实。
- `init`/`system_manager`、service、driver、provider和test dispatcher是Root Bundle中的userspace package，不因官方维护、共同release或GPL
  许可成为Kernel member。
- 文件路径不决定ABI或license owner。Kernel public ABI候选由逐文件typed inventory及未来明确stable目录拥有；当前位于`include/zero/**`的service
  protocol/wire schema继续服从KARCH-011责任域。Service protocol/SDK由component package维护技术identity及未来独立stable-baseline lifecycle；license expression由
  distribution policy在copyright、provenance和`relicense_authority`证据成立后另行裁决，技术owner不授予许可证选择权或Kernel兼容义务。
- 独立`Distribution Release Manifest`是source/license closure的唯一聚合owner；它只引用exact System ArtifactSet identity，不复制、改写或重解释
  runtime closure，并为每个runtime artifact引用按role匹配的唯一typed provenance edge：Kernel build record、Component Build/Provenance Record、external
  binary provenance result或对应bundle/descriptor/config/boot/firmware来源record。每项record验证exact artifact及适用source/recipe/tool/action/来源事实；
  不可重建或外部binary不得伪装为source-derived，第二canonical provenance owner直接失败。Manifest另绑定deterministic source archive、NOTICE、SPDX SBOM、适用
  source offer和Platform Applicability Descriptor。
  Root Bundle/System不直接绑定source/license identity。完整release receipt直接绑定manifest与
  descriptor；实际runtime/hardware evidence另绑定当前Platform Launch Observation。缺失、错配或第二聚合owner fail closed。
- Manifest member closure不包含manifest自身或release receipt；manifest由独立构造record证明，闭包外release receipt作为terminal attestation root绑定
  manifest identity、构造record和签发authority，不进入其自身证明的provenance集合。

## Zero Core 与兼容组件边界

状态：`CONFIRMED`

Zero原创且不依赖Wine内部实现的范围包括：

- process personality、syscall interception、native hostcall和capability sandbox。
- versioned compatibility protocol和guest memory marshalling schema。
- VFS、socket、GUI、audio、registry等Zero原生服务协议。
- ABI server supervision、prefix policy、resource account、trace和audit。

允许在独立许可证域实现的Windows兼容范围包括：

- PE loader、`ntdll`、`kernelbase`、`kernel32`及后续Win32/NT runtime行为。
- Windows object、registry、COM、USER/GDI、应用quirk和其他成熟兼容逻辑。
- 对Wine等上游组件的适配和修改。

内核与原生服务不得：

- 编译或静态链接Wine/Linux/ReactOS等兼容实现代码。
- include其私有头文件或将其内部struct固化为Zero ABI。
- 识别Wine object、Linux fd或Windows HANDLE的内部编码。
- 因某个兼容provider要求而开放绕过capability policy的特殊入口。

兼容provider只能通过公开、版本化的Zero protocol访问原生服务。协议应使用固定宽度字段、
`size/version/flags`、显式deadline/cancel和capability attachment，不复制Wine server或其他项目的
私有wire layout。协议必须允许第三方在不依赖Wine的情况下实现替代provider。

## 使用 Wine 的两条路线

状态：`CONFIRMED`

### 明确维护 Wine 衍生组件

为尽可能提高专有Windows应用兼容率，默认允许在独立用户态package中采用Wine衍生实现，并按所选
上游版本和逐文件许可证履行义务。不能只根据项目首页概括许可证；必须检查实际commit、文件头、
SPDX、附带第三方代码和本地patch。

Wine衍生package至少应：

- 保留上游版权、许可证和NOTICE。
- 记录上游仓库、commit、文件来源和本地修改。
- 明确哪些目录/文件属于Wine衍生许可证域，不能重新标记为Zero的MIT许可证。
- 分发二进制时提供准确匹配的修改源码、构建脚本和许可证要求的替换/重新构建能力。
- 不附加禁止修改、禁止逆向或其他与上游许可证冲突的限制。
- 将Zero adapter尽可能建立在公开compat protocol上，不让Zero服务include Wine私有头文件。

独立process和package用于建立清楚的组合、升级和责任边界，不是规避LGPL/GPL义务的手段。

### 独立行为兼容实现

如果某个组件要求保持与Wine代码表达完全独立，则实现人员不能通过阅读后改名、翻译、逐行重写、
复制测试或数据表来规避许可证。输入应限制为公开规范、合法黑盒行为、自己编写的probe和许可兼容的
测试。

需要较强clean-room边界时采用：

```text
行为研究
    -> 只输出输入、可观察结果、错误、状态和版本差异规范
    -> 不输出上游源码、伪代码、内部命名或可识别控制流
独立实现
    -> 仅根据行为规范和自有测试编码
```

每项功能记录specification source、behavior probe、test provenance、implementation author和reviewed
source restrictions。无法证明独立表达时停止使用该参考细节，回到公开规范重新推导。

两条路线不能在来源不清的同一文件中混合。项目应明确选择“合规维护衍生实现”或“独立行为实现”，
不能既大量参考Wine源码又声称实现不受其许可证约束。

## 发行版 Package 与镜像

状态：`CONFIRMED`

发行版按可选package聚合：

```text
zero-base
zero-init
zero-vfs
zero-gui
zero-compat-protocol
zero-linux-compat
zero-windows-compat-wine
zero-windows-graphics
zero-compat-application-profiles
```

建议镜像profile：

```text
minimal     不包含外部ABI兼容层
developer   包含Linux compatibility
desktop     包含Linux和Windows x64 compatibility
gaming      增加图形、音频和per-title profile
```

组合进同一镜像不代表所有文件改用Zero主许可证。每个package必须保留自己的许可证、source offer、
attribution和redistribution policy。最终发行版必须生成：

- package/version/upstream URL/upstream commit/license expression清单。
- 本地patch、构建脚本、deterministic source archive和binary/source hash对应关系。
- `LICENSES/`、NOTICE和机器可读SPDX SBOM。
- 适用source offer和平台适用条件。
- 无法合法再分发组件的明确外部获取或用户导入说明。

Receipt必须绑定实际package/source/license输入且拒绝缺失或错配；KARCH-012专属聚合identity和platform对象只由上文已确认规则拥有。

Git仓库、CI artifact或Release可以发布自有和允许再分发的兼容组件；不能因为技术上可加载就提交无
再分发权的Windows DLL、字体、codec、firmware、游戏数据或专有应用。

## 专有应用

状态：`CONFIRMED`

Zero兼容runtime由发行版提供，专有应用由用户合法取得并导入per-app prefix。仓库可以保存：

- executable/version/hash识别规则。
- runtime/DLL选择、environment、namespace和quirk配置。
- 不包含专有表达的测试步骤和结果元数据。

仓库不得保存无授权的应用二进制、系统DLL、游戏资源或测试样本。应用profile的存在不代表Zero项目
背书、授权或重新分发该应用。

## 第三方组件审查

Wine不是唯一边界。Mesa、DXVK、vkd3d、FAudio、SDL、FFmpeg、ReactOS、QEMU、字体、shader、codec和
测试数据可能使用不同或逐文件许可证。不得用“都是开源”代替组合审查，也不得把GPL、LGPL、MIT、
BSD和专有数据统一标为Zero的MIT许可证。

新增或升级第三方package时必须：

1. 固定上游版本/commit并保存来源。
2. 扫描逐文件许可证和bundled dependency。
3. 确认源码、二进制、数据和测试的分发条件。
4. 记录本地修改；GPL-covered binary闭合Complete Corresponding Source，声明为source-derived/reproducible时再验证对应精确重建claim，外部binary明确来源和限制。
5. 检查与其他链接或组合组件的许可证兼容性。
6. 更新release-time SBOM、NOTICE、source bundle规则和自动合规检查。

### OVMF固件更新事务

状态：`CONFIRMED PEER VERSION MODEL; RECEIPT V1 IMPLEMENTATION DEFERRED`

当前唯一进入Zero runtime firmware闭包的仓库内第三方artifact是OVMF，因此只确认OVMF-specific peer-version owner，不确认通用third-party receipt schema。
当前生效规则是各版本平行、default不建立等级或promotion、实际consumer显式选择版本；现有baseline/forward字段只是待删除的legacy implementation metadata，
不得被解释为authority。`check-ovmf-receipts`和`zero.ovmf-receipt.v1`的精确换代已按下方触发条件延后，不是当前许可证事务或无条件下一阶段。

满足恢复条件并重新确认后的目标仍是：`zero.ovmf-receipt.v1`作为对应版本唯一canonical typed OVMF Firmware Provenance Record，不建立第二份firmware
source/artifact record。`third-party/ovmf/`中的每个版本继续是平行、独立、内容寻址的firmware artifact identity，不建立baseline/forward等级或隐式promotion关系。
未来每份V1 receipt绑定：

1. 上游仓库、tag、精确commit和实际初始化的submodule commit闭包。
2. 源码取得命令、本地patch、generator、构建参数和工具链版本。
3. 版本目录内唯一`OVMF_CODE_4M.fd`的路径、大小和加密hash，以及源码与artifact之间的可重建声明。
4. 逐文件或package许可证审计结果、随附NOTICE和所有bundled dependency。
5. 用于支持性观测的Scaffold profile、验证日期、环境、evidence grade和scope；精确outcome、`SKIP`、失败及未运行范围由对应Scaffold
   result拥有，不复制为receipt中的第二份结果记录。

恢复Receipt V1实施后的Required set和Scaffold绑定固定为：

- `name == "edk2-ovmf"`，version与目录名一致，commit和全部submodule identity格式有效；receipt不拥有default、verification或release role。
- 每个version目录拥有递归封闭member inventory；除`receipt.toml`自身外，全部regular file和symlink必须由receipt逐项绑定typed role、长度/hash及目录内
  规范realpath，unknown、orphan、owner overlap或逃出目录直接失败。Receipt identity由固定canonical serialization计算并绑定完整member inventory root，
  不把自身文件hash纳入自引用集合。Artifact、source/patch、license、NOTICE和submodule coverage均通过唯一owner检查；含`OR`的license expression显式选择实际选项。
- `[runtime].ovmf_path`只拥有当前default选择，现值为`edk2-stable202502`；default不创建更高artifact等级、promotion权或未来release承诺。
- 任一Debug、verification或release profile选中的OVMF都必须由有效receipt拥有；profile继承环、未知artifact或无法解析的binding fail closed。
- 每个release profile必须显式声明exact `ovmf_path`，不得从`[runtime].ovmf_path`继承或回退；host-only profile不得声明无消费效果的`ovmf_path`。
- 每次发行的exact System ArtifactSet graph拥有runtime OVMF membership和artifact选择；Distribution Release Manifest只为其中每个firmware node绑定唯一
  provenance edge及合规闭包，不另行选择版本。未进入System ArtifactSet的仓库版本可以保留为验证输入，但不自动进入release acceptance、source archive、
  NOTICE或SBOM；进入System ArtifactSet的每个版本都必须独立完成linked-binary closure及全部合规证据，不能借default身份复用。
- Verification只允许`evidence_grade = "unbound-local-observation"`，不能用`status = "pass"`把dirty/local观测提升为release evidence。

未来OVMF-specific Gate枚举`third-party/ovmf/`的封闭直接子目录集合，要求每个版本目录恰有一个receipt和一个声明artifact，并拒绝orphan artifact/receipt；它不解释其他
`third-party/`目录，也不建立动态receipt registry。它只能证明工作树内OVMF声明、
artifact和Scaffold角色绑定自洽，不能替代许可证法律审查、逐文件扫描、精确linked closure、source archive/SBOM/NOTICE或可重建性复验。
Receipt不保存`resolved_failure`、`resolution`或PASS/FAIL等outcome；支持性observation若保留，必须引用exact Scaffold result/content identity，否则只能
是明确不声称已运行的context metadata。上游升级或新增平行版本造成Gate失败时，不得通过切回default后宣称该版本兼容；每个版本的结果、适用profile和
未覆盖范围分别记录。删除版本必须由全仓typed consumer graph证明没有live引用，至少覆盖runtime default、实际消费OVMF的Debug/verification/release
profile、Make/manual runtime配置、active System ArtifactSet/Distribution Release Manifest transaction input及受控manifest；不可变历史result继续引用已删除
artifact identity不构成live dependency。不能把修改default等同于删除或降级其他版本。当前OVMF身份、receipt和许可证位于
`third-party/ovmf/`。

其他第三方consumer只有在新增/升级并准备作出source-derived、reproducibility或正式KARCH-012 release claim时，才建立与其真实职责匹配的独立typed checker/schema；
许可证审计本身只要求逐path来源和法律事实。只有至少两个真实consumer证明字段、生命周期和失败语义相同后，才提出新的通用receipt contract。可抽取路径、hash和
object-ID等无策略私有helper，但OVMF版本receipt和profile选择策略仍由各自owner维护；本事务不为未来firmware建立plugin registry、通用role枚举或共享升级生命周期。

已确认peer-version行为的最小实现清理与Receipt V1分离：许可证退出后、任何public release或新增firmware profile promotion前，必须让实际consumer显式选择exact
version，删除runtime-to-release fallback、host dead selection及`role`的authority解释。该清理可以沿当前实验配置/checker完成，不要求先建立linked inventory、
reproducibility evidence或release witness，也不是许可证L1-L4前置条件。

完整OVMF receipt/checker换代只有满足下方恢复触发条件并重新确认后才进入实施；进入实施时必须原子同步receipt、checker/schema、Scaffold config、release显式选择和
tests，不保留alias。当前许可证事务只验证实际分发artifact的最小来源与法律事实，不能借许可证迁移预先实现完整release attestation体系。

最小OVMF分发记录必须逐版本绑定artifact path/length/hash、upstream repository/tag/commit、实际取得方式、已知submodule/source范围、现有build command的
非复现性说明、实际profile选择、license expression及选择的`OR` branch、随附license/NOTICE文件及其hash。无法bit-for-bit重建时必须明确写为
`binary-origin-unverified`或等价限制，禁止声称`reproducible`或`source-derived`；但在上游许可证允许二进制再分发、所需license/NOTICE完整且来源身份足以取得
对应版本源码时，该限制本身不阻塞repository许可证切换。保守license bundle可以覆盖可能进入artifact的上游component超集，但必须有bounded artifact-license
coverage justification，至少从exact upstream OVMF build configuration、DSC/FDF/module清单及已知prebuilt/bundled input证明实际binary不可能超出该集合；无法建立该
sup集证明时必须移除artifact或停止L3。该材料必须标明不是exact linked inventory，不得据此宣称精确SBOM。

Repository-visible许可证切换只要求根notice、标准license文本、第三方归属、逐文件SPDX/annotation、OVMF最小分发记录及可执行的release合规生成/验证规则一致；
但repository clone/tag archive本身已包含OVMF binary，因此这些tracked binary的再分发许可、选择branch、license/NOTICE和source-access义务必须在L3时已由仓内材料闭合，
不能全部推迟到未来package。L3不要求预生成某个尚未发布package的source archive、package NOTICE、SBOM或Distribution Release Manifest。

许可证事务不得同时发布正式public package/image。任何后续公开发行仍受已确认KARCH-012约束，必须在完整System ArtifactSet、typed provenance edge、
Distribution Release Manifest及适用release witness闭合后进行；最小compliance index只能作为内部fixture或诊断projection，不能替代canonical manifest。
OVMF bit-for-bit reproduction和完整action trace只有在该正式发行contract或其他恢复触发条件实际要求时才实施，但其延后不降低repository内当前binary的法律闭合要求。

#### OVMF Receipt V1编码与identity候选

状态：`PROPOSED; FIRST-STAGE CONFIRMED 2026-08-27; SECOND-STAGE DEFERRED; NOT A LICENSE BLOCKER`

本候选第一阶段历史确认只覆盖OVMF-specific contract的canonical owner、证据依赖、candidate/release snapshot边界和content identity形状，不改变
peer-version、profile选择、发行owner或许可证职责。精确字段类型、依赖typed evidence schema、canonical projection和测试向量未确认且已延后；
未满足恢复条件并重新确认前不得以`zero.ovmf-receipt.v1`写入receipt、修改checker或生成可由Distribution Release Manifest消费的identity。本文中的`V1`均为
repository-internal实验schema token，不建立stable ABI、wire protocol或外部兼容基线；编码变化使用新token只用于隔离content identity。

##### 第一阶段确认集合

2026-08-27第一阶段确认过以下职责和失败边界；它们只约束未来恢复后的设计，不构成当前许可证lane工作项：

- `zero.ovmf-receipt.v1`是每个OVMF版本唯一Firmware Provenance Record owner；source archive、build evidence、tool manifest和Scaffold result只提供
  被receipt验证并纳入identity的typed evidence，不建立第二份firmware source/artifact事实源。
- Candidate/repository检查从固定Git index objects形成候选identity；release只从同一clean committed tree形成identity和immutable artifact输入。
  Distribution Release Manifest另绑定同一release transaction的typed validation witness，证明clean commit/tree、release-mode checker result、receipt identity
  及immutable artifact capture一致；witness只拥有admissibility observation，不成为provenance owner。
- Receipt声明的submodule集合必须与构建实际使用的递归initialized submodule closure精确相等；遗漏、额外、未声明gitlink或commit/tree错配均fail closed。
  Source archive必须与receipt声明的exact upstream commit tree及该完整submodule closure逐entry等价，初版不允许排除source tree entry。Archive compression、
  metadata normalization和不改变source blob集合的容器表示留到第二阶段。
- Evidence依赖DAG固定为：source archive先证明source components，source components与ordered patches共同进入build evidence；build recipe和完整tool runtime
  closure也进入同一build evidence；build evidence成功且至少两个clean action output共同等于artifact后才能证明artifact reproduction；linked components、
  source components、ordered patches和artifact共同进入license coverage；NOTICE和SBOM分别独立闭合。任一上游predicate失败时全部下游predicate fail closed，
  patch coverage失败也必须使license coverage失败，不存在UNKNOWN或
  真空成功。
- Distribution firmware provenance edge必须绑定exact System ArtifactSet identity及其中的exact firmware node identity，并绑定唯一receipt、member inventory、
  release validation witness及exact artifact identity；Distribution Manifest不得另行选择runtime OVMF版本。

维护者于2026-08-27确认以上五项第一阶段职责和失败边界；该确认不覆盖后续字段、typed evidence schema、canonical projection、测试向量、实现完成度或
release evidence。第二阶段发生canonical owner、snapshot模式、source tree等价边界、证据DAG或System ArtifactSet派生方向变化时必须退回第一阶段。

##### 第二阶段调整与延后边界

维护者于2026-08-27进一步确认：稳定性通过收窄claim和责任获得，不通过让许可证事务接管所有未来供应链职责获得。上述第一阶段五项边界继续约束未来
`zero.ovmf-receipt.v1`设计，但第二阶段精确schema、完整tool/action closure、双workspace复现、firmware逐byte component归属和release witness整体延后；它们
不再阻塞许可证L2-L4，也不得在许可证lane中实现。

恢复第二阶段的触发条件至少满足一项：Zero准备作出bit-for-bit reproducibility claim；正式发行政策要求把OVMF声明为由Zero source-derived；出现需要完整action
trace归因的供应链事件；或至少两个真实consumer证明同一typed contract能显著降低而不是扩大长期维护成本。恢复时仍须形成新的`PROPOSED`精确候选、独立复审并由
维护者确认，不能从本次延后的工作草案推断schema字段或兼容义务。

### Zero许可证政策

状态：`CONFIRMED LICENSE POLICY; L1-L4 IMPLEMENTATION REQUIRED`

推进优先级已由`doc/status/current_todo.md`激活；本政策文档不复制前后lane。维护者已在L0确认下列精确license boundary；工程事务、审计和原子切换
见`doc/engineering/license-migration.md`。

Zero从当前MIT迁移为以下目录许可证边界：

- kernel、architecture、driver、native service、官方userspace/runtime、工具、测试、脚本和项目文档使用
  `GPL-3.0-only`。
- 经逐文件确认的Kernel ABI或其他public contract exact allowlist保持MIT；路径本身不建立class。`include/zero/**`和
  `include/service/experimental/**`均须逐文件确认owner、transitive include closure和license。该许可证集合不自动建立公共
  ABI、独立分发、独立升级或兼容承诺；各header的接口成熟度和package-internal分类仍以
  `doc/abi/lifecycle.md`为准。
- `include/base.h`属于GPL内部头；MIT公共头只能依赖`include/zero/base.h`等MIT基础定义。
- `include/third-party/**`、`src/third-party/**`、`third-party/**`保持各自上游许可证，不能重标为Zero许可证。

KARCH-012只确认精确Kernel ABI inventory和component package技术owner；本许可证政策确认经L0逐文件确认的Kernel ABI inventory使用MIT domain，并让
service public contract迁入component-owned SDK后逐package裁决。当前位于`include/zero/**`的Registry Wire等service/schema contract在迁移完成前仍由原责任域拥有，不得按路径计为Kernel ABI；迁移属于
实验接口破坏性换代，必须同步全部consumer且不保留wrapper。

迁移不能撤回历史版本已经授予的MIT权利，也不建立继续维护MIT分支的承诺。正式切换前必须完成每位实际权利人的重许可授权、历史贡献、非Git来源、
图片、firmware、fixture和历史二进制审计，并由fresh context独立复审目录边界、GPL兼容性及release-time NOTICE/SBOM/source-bundle规则。在L1-L2和原子L3
进入条件闭合前不得替换根`LICENSE`或批量修改文件SPDX。

## 实现不变量

- Zero kernel不包含Wine、ReactOS或Linux用户兼容实现代码。
- 外部ABI语义默认运行在非特权ring 3 process中。
- 兼容层许可证不能改变Zero capability安全模型或原生ABI。
- 原创与衍生实现必须有清楚的文件、目录、package和provenance边界。
- 独立仓库/process/package不消除复制或衍生代码的原许可证义务。
- 专有应用和无再分发权的系统文件不进入发行版。
- 发行版必须能够回答每个文件来自哪里、以何种许可证分发及对应源码在哪里。任何GPL-covered binary都必须按经法律复核的GPLv3 conveyance route提供Complete
  Corresponding Source，包括适用的控制build/install脚本和Installation Information，不取决于是否声明reproducible。只有额外声明为Zero source-derived或
  reproducible的artifact才承担相应精确重建claim；外部预构建binary必须明确来源和限制，不能伪装该claim。
