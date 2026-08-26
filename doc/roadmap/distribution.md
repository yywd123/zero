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
4. 记录本地修改并验证对应源码可重建发布二进制。
5. 检查与其他链接或组合组件的许可证兼容性。
6. 更新SBOM、NOTICE、source archive和自动合规检查。

### OVMF固件更新事务

状态：`CONFIRMED; PEER VERSION MODEL EFFECTIVE SINCE 2026-08-26, IMPLEMENTATION MIGRATION REQUIRED`

当前唯一进入Zero runtime/release firmware闭包的仓库内第三方artifact是OVMF，因此Pre-Pivot只建立OVMF-specific contract，不确认通用
third-party receipt schema。本事务一次性同步换代为checker ID `check-ovmf-receipts`和schema `zero.ovmf-receipt.v1`；旧
`check-third-party-receipts`与`zero.third-party-receipt.v1`不保留alias、双schema或forwarding入口，历史result继续保存旧identity即可。

`zero.ovmf-receipt.v1` receipt是对应版本唯一canonical typed OVMF Firmware Provenance Record，不再建立第二份firmware source/artifact record。
`third-party/ovmf/`中的每个版本是平行、独立、内容寻址的firmware artifact identity，不建立baseline/forward等级或隐式promotion关系。每份receipt绑定：

1. 上游仓库、tag、精确commit和实际初始化的submodule commit闭包。
2. 源码取得命令、本地patch、generator、构建参数和工具链版本。
3. 版本目录内唯一`OVMF_CODE_4M.fd`的路径、大小和加密hash，以及源码与artifact之间的可重建声明。
4. 逐文件或package许可证审计结果、随附NOTICE和所有bundled dependency。
5. 用于支持性观测的Scaffold profile、验证日期、环境、evidence grade和scope；精确outcome、`SKIP`、失败及未运行范围由对应Scaffold
   result拥有，不复制为receipt中的第二份结果记录。

Required set和Scaffold绑定固定为：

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

该Gate枚举`third-party/ovmf/`的封闭直接子目录集合，要求每个版本目录恰有一个receipt和一个声明artifact，并拒绝orphan artifact/receipt；它不解释其他
`third-party/`目录，也不建立动态receipt registry。它只能证明工作树内OVMF声明、
artifact和Scaffold角色绑定自洽，不能替代许可证法律审查、逐文件扫描、精确linked closure、source archive/SBOM/NOTICE或可重建性复验。
Receipt不保存`resolved_failure`、`resolution`或PASS/FAIL等outcome；支持性observation若保留，必须引用exact Scaffold result/content identity，否则只能
是明确不声称已运行的context metadata。上游升级或新增平行版本造成Gate失败时，不得通过切回default后宣称该版本兼容；每个版本的结果、适用profile和
未覆盖范围分别记录。删除版本必须由全仓typed consumer graph证明没有live引用，至少覆盖runtime default、实际消费OVMF的Debug/verification/release
profile、Make/manual runtime配置、active System ArtifactSet/Distribution Release Manifest transaction input及受控manifest；不可变历史result继续引用已删除
artifact identity不构成live dependency。不能把修改default等同于删除或降级其他版本。当前OVMF身份、receipt和许可证位于
`third-party/ovmf/`。

其他第三方consumer出现时先建立独立typed checker/schema；只有至少两个真实consumer证明字段、生命周期和失败语义相同后，才提出新的
通用receipt contract。可抽取路径、hash和object-ID等无策略私有helper，但OVMF版本receipt和profile选择策略仍由各自owner维护；本事务不为未来
firmware建立plugin registry、通用role枚举或共享升级生命周期。

实现必须原子迁移receipt、checker/schema、Scaffold config、release显式选择和checker tests：删除`role`、role唯一性、receipt驱动profile授权、
runtime-to-release fallback及host dead selection；在同一换代中删除旧checker/schema identity，不保留alias。Receipt coverage state是封闭枚举
`audit-incomplete | release-complete`：前者必须明确missing coverage且禁止release；后者必须绑定exact linked-binary component inventory、deterministic source
archive、build recipe/tool identity、NOTICE和SPDX SBOM逐member coverage。Gate从实际member和coverage edge重新派生状态并拒绝自述错配；补齐coverage发布
新的receipt identity，历史identity不改写。Distribution Release Manifest只引用`release-complete` exact receipt identity；当前`ProductionArtifactSet`路径
不能冒充KARCH-012 Distribution Release Manifest已实现。

#### OVMF Receipt V1编码与identity候选

状态：`PROPOSED; FIRST-STAGE CONFIRMED 2026-08-27; SECOND-STAGE CONFIRMATION REQUIRED BEFORE IMPLEMENTATION`

本候选第一阶段只确认已确认OVMF-specific contract的canonical owner、证据依赖、candidate/release snapshot边界和content identity形状，不改变
peer-version、profile选择、发行owner或许可证职责。精确字段类型、依赖typed evidence schema、canonical projection和测试向量仍属于第二阶段输入；
确认前不得以`zero.ovmf-receipt.v1`写入receipt、修改checker或生成可由Distribution Release Manifest消费的identity。本文中的`V1`均为
repository-internal实验schema token，不建立stable ABI、wire protocol或外部兼容基线；编码变化使用新token只用于隔离content identity。

##### 第一阶段确认集合

本轮只请求确认以下职责和失败边界；后续“第二阶段工作草案”不在本轮确认范围内：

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

##### 第二阶段工作草案（不属于本轮确认）

##### TOML语义模型

每个版本目录中的`receipt.toml`只允许下列顶层key/table。除明确标为conditional的字段外全部required；array/table即使为空也必须显式存在，
duplicate、unknown、类型错误、非法空值或缺required字段直接失败。SHA-256及其他content identity统一为64字符小写hex，Git commit为40字符小写hex，
日期统一为`YYYY-MM-DD`：

```text
schema = "zero.ovmf-receipt.v1"
name = "edk2-ovmf"
version = <直接版本目录名>

[upstream]
repository, tag, commit, checkout_command, submodule_command, submodule_scope,
archive_path, license_component

[artifact]
member

[[submodules]]
path, repository, commit, archive_path, license_component

[[members]]
path, kind, role, bytes, sha256, realpath

[[license_components]]
id, expression, selected, source, source_paths, members, applicability

[[notices]]
id, source, member

[[observations]]
id, profile, record_kind, evidence_grade, observed_at, environment, scope,
result_member, result_schema, result_identity, repository_content_identity, artifact_sha256

[coverage]
state, missing, patch_members, linked_component_inventory_member, source_archive_member,
build_recipe_member, tool_manifest_member, build_evidence_member,
notice_member, sbom_member
```

`upstream.archive_path`及每个`submodules.archive_path`是其在同一deterministic source archive中的规范相对根；仅当
`coverage.source_archive_member`存在时required，否则禁止。一个source archive可以聚合主树及全部submodule，但每个archive内路径只能由一个source component拥有。
`selected`只在`expression`含`OR`时required，否则禁止。

`observations.id`是receipt内唯一ASCII token。`observations.record_kind`是`context-only | observed`：前者禁止`observed_at`及全部`result_*`、
`repository_content_identity`、`artifact_sha256`字段；后者要求这些字段全部存在，`result_member`指向role为`supporting-evidence`的持久typed Scaffold
result，并由checker验证result schema/identity、repository content identity和实际使用的OVMF hash。`evidence_grade`固定为
`unbound-local-observation`。`observed`记录的profile、resolved mode/configuration、attempt/result identity、artifact path/hash、repository identity、
result-owned date/environment/scope必须由被引用result projection逐字段派生并相等；result不能证明的自由说明只能放入明确不参与coverage的context字段。
任何outcome、`status`、`resolved_failure`、`resolution`或`SKIP`字段均不在schema内。

`members.kind`是`file | symlink`；`members.role`是封闭枚举`artifact | source-archive | source-patch | build-recipe | tool-manifest |
build-evidence | license | notice | sbom | supporting-evidence`。每个member只有一个role；`artifact.member`
必须唯一指向role为`artifact`且basename为`OVMF_CODE_4M.fd`的member。

`upstream`及每个实际初始化submodule的source/license coverage由archive内路径和`license_component`唯一绑定；未初始化submodule不进入
`submodules`。`coverage.patch_members`是按实际应用顺序保存的source-patch member array，空array明确表示无本地patch。一个source archive可以拥有多个
互不重叠的archive内component path；同一member被不同artifact/patch/license/NOTICE/SBOM owner重复认领时失败。

`coverage.missing`是下列closed token的无重复集合：`linked-components`、`source-archive`、`source-components`、`patch-closure`、
`build-recipe`、`tool-runtime-closure`、`build-evidence`、`artifact-reproduction`、`license-coverage`、`notice`、`sbom`。Checker逐项验证对应predicate，
并要求`missing`与所有失败predicate的token集合精确相等；输入顺序可以任意，projection前按ASCII token排序。

`coverage.state`是`audit-incomplete | release-complete`。`audit-incomplete`可以保留任意已经验证的edge，包括全部`*_member`，但必须至少有一个
missing token；`release-complete`要求`missing`为空、全部edge和predicate闭合。存在文件或自述hash不构成predicate成功：linked inventory、source archive、
recipe、tool manifest、build evidence、NOTICE和SBOM都必须解析各自typed schema并与receipt member identity一致；source/submodule/archive path、patch顺序、
license及NOTICE必须全覆盖。Checker从实际member和edge重新派生状态，自述与派生结果不一致直接失败。

Predicate与token的唯一映射为：对应coverage edge缺失、typed record解析失败或member identity错配时，分别产生`linked-components`、`source-archive`、
`build-recipe`、`tool-runtime-closure`、`build-evidence`、`notice`或`sbom`；主树/submodule commit、archive path或component owner不全产生
`source-components`；build evidence中的ordered patch set与`coverage.patch_members`不等产生`patch-closure`；任一action result不成功、request identity不等或
输出不等于artifact产生`artifact-reproduction`；任一source/artifact/bundled component没有唯一适用license owner产生`license-coverage`。Coverage edge在
`audit-incomplete`中均为conditional且可以独立存在，在`release-complete`中全部required。

所有predicate都是fail-closed二值判断，不允许UNKNOWN或因前置缺失而真空成功；依赖edge缺失、无法解析或上游predicate失败时，所有依赖predicate也失败并
进入`missing`。因此缺`build_evidence_member`至少同时产生`build-evidence`和`artifact-reproduction`，缺source archive至少同时产生
`source-archive`、`source-components`、`patch-closure`、`build-evidence`和`artifact-reproduction`。

`build_evidence_member`指向后续第二阶段冻结的`zero.ovmf-build-evidence.v1` canonical JSON evidence。它不是第二个firmware provenance owner；
`zero.ovmf-receipt.v1`仍是唯一canonical OVMF Firmware Provenance Record，并把已验证evidence identity及其派生关系纳入receipt identity。Evidence必须绑定
source archive、ordered patch members、build recipe、
tool manifest、规范workspace root、完整argv/environment/stdin/umask/clock/network policy、parallelism、每个action的输入输出DAG及至少两个clean action result。
每个action result绑定相同request identity、完整tool/runtime closure和exact output length/hash；只有两个结果均为`success`且输出都等于
`artifact.member`时，`artifact-reproduction` predicate才成立。Tool manifest必须递归绑定compiler driver、subprogram、LTO plugin、assembler、linker、
BaseTools、interpreter、dynamic loader、shared library、sysroot、specs和builtin header等实际exec/read closure；未观测或无法封闭的ambient input使
`tool-runtime-closure`失败。Receipt不得复制第二份action outcome，只验证evidence与自身source/artifact/coverage edge逐字段相等。

Deterministic source archive evidence必须从禁用replace object后的exact upstream commit tree及receipt列出的initialized submodule commit tree递归派生，
逐路径绑定type、mode和blob bytes；主树gitlink只可由同path的声明submodule tree展开。缺失、额外、重叠、未声明gitlink或commit/tree错配失败。初版禁止
排除tree entry；archive metadata normalization和容器表示不得改变source blob集合，精确编码由第二阶段冻结。

##### Snapshot与member identity

Candidate/repository模式以单次捕获的Git index object snapshot为identity byte source；release模式只接受clean committed `HEAD` tree，并要求index与HEAD tree
完全相等、working tree及untracked/ignored集合为空。两种模式都不把可变working-tree pathname冒充identity source。Checker在禁用replace object的受控Git
环境中固定起始`HEAD`、index checksum及`git ls-files --stage -z -- third-party/ovmf/`结果，随后只从对应Git object读取`receipt.toml`及member bytes；结束前
重新读取HEAD、index checksum和entry集合，任一变化直接失败。

Working-tree cleanliness是独立admissibility witness，不是identity byte source：受控枚举必须前后复核version目录下全部tracked、untracked和ignored pathname，
并拒绝unstaged divergence、intent-to-add、skip-worktree、assume-unchanged、gitlink、conflict stage、权限/枚举错误或非`100644 | 100755 | 120000`
mode。Release consumer必须从同一已验证commit tree捕获artifact bytes到其immutable transaction input，不能验证receipt后再从可变working-tree path重新读取。

除`receipt.toml`自身外，version目录index前缀下全部regular blob和symlink blob必须恰好出现一次；目录由path prefix派生而不成为member。Git object缺失、
类型错误或读取失败直接失败。由于identity建立在Git object而非filesystem inode上，hardlink和外部pathname alias不参与snapshot模型，也不能改变已捕获bytes。

- `path`使用ASCII POSIX相对路径，禁止空component、`.`、`..`、反斜线、NUL、absolute path及非最短拼写；长度上限512 bytes，目录深度上限32。
- regular file的`bytes`和`sha256`覆盖Git blob exact bytes，`realpath == path`。
- symlink的`bytes`和`sha256`覆盖mode `120000` Git blob中的exact link payload bytes，不跟随host filesystem。Payload必须是1..512 bytes的ASCII POSIX
  相对路径，拒绝NUL、反斜线、absolute path、空component和超深度；从symlink所在parent目录开始解析，`.`按无操作规范化，`..`逐component回退但不得
  越出version root。`realpath`绑定在同一
  index graph中解析后的最短规范相对target；escape、cycle、超过32次symlink解析或target不是已声明regular-file member均失败。
  Target内容由其自身member identity另行绑定。
- 单个member上限1 GiB，单版本最多4096个member且总regular-file bytes上限4 GiB；超限先失败，不进行部分identity发布。

##### Canonical serialization

Identity输入不是原始TOML bytes，而是成功解析、完成默认禁止检查并按schema投影后的语义对象。Canonical serialization使用RFC 8785 JSON
Canonicalization Scheme的exact UTF-8 bytes，不附加换行；数据模型只允许object、array、string、boolean及`0..2^53-1`整数，禁止float和null。
所有路径、schema token、hash、commit、role、license expression及identity字段必须为ASCII；free-text observation字段允许Unicode scalar value，
禁止lone surrogate。

所有语义为set的array先按下列ASCII key排序并拒绝重复：`members/submodules`按`path`，
`license_components/notices/observations`按`id`，`coverage.missing`按token；`license_components.source_paths`和`.members`分别按path排序。
`coverage.patch_members`是唯一保留声明顺序的array。其他array是否为set必须由其typed member schema明确，不得由checker猜测可交换性。

Member inventory projection固定为：

```text
{"schema":"zero.ovmf-member-inventory.v1","version":<version>,"members":<排序后的完整member records>}
```

`member_inventory_identity = lowercase-hex(SHA-256(ASCII("zero.ovmf-member-inventory.v1") || 0x00 || JCS(projection)))`。Receipt projection包含上述除原始
`members` array外的全部语义字段，并新增计算所得`member_inventory_identity`；receipt不保存自述identity字段，也不hash `receipt.toml`自身。
Conditional字段不存在时从projection省略，required空array/map按空值保留；不得用空字符串代替缺失字段。
`receipt_identity = lowercase-hex(SHA-256(ASCII("zero.ovmf-receipt.v1") || 0x00 || JCS(receipt projection)))`。Checker result发布两个identity、
artifact member path/length/hash及完整version目录相对路径。第二阶段确认前必须附一份完整TOML、两个projection的exact JCS bytes和预期digest测试向量。
未来Distribution Release Manifest的firmware provenance edge必须同时绑定所引用`System ArtifactSet identity`、其中exact firmware node/member identity、
封闭firmware role、artifact length/hash、artifact member path、`member_inventory_identity`、`receipt_identity`及同一release transaction的typed
validation witness identity；每个System firmware节点必须恰有一个匹配provenance edge，consumer重新验证两个projection、clean committed tree witness、
`release-complete`派生状态及exact immutable artifact equality。路径只用于定位，Manifest不得另行选择runtime版本。

##### Required反例与迁移边界

实现Gate至少覆盖TOML空白/comment/table顺序不改变identity、任一语义字段或member path/content/link payload变化改变对应identity、枚举顺序不影响root、
unknown/orphan/overlap、symlink escape/dangling/cycle、index/HEAD race、untracked/unstaged/hidden-index state、容量边界、旧schema/checker拒绝、host dead
selection、release fallback、伪造或错配build result、相同source不同artifact及`audit-incomplete`进入release失败。还必须证明已闭合edge可以在
`audit-incomplete`中保留，且两个clean action result未共同匹配artifact时不能派生`release-complete`。

原子迁移必须同步两份receipt、checker ID/schema、Scaffold config、release显式选择、release fail-closed consumer、测试和文档；不保留旧alias。
现有OVMF artifact在新recipe下bit-for-bit复验失败时只能登记为`audit-incomplete`，不得通过替换hash或选择另一次本地输出伪造来源闭合。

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
图片、firmware、fixture和历史二进制审计，并由fresh context独立复审目录边界、GPL兼容性及NOTICE/SBOM/source archive要求。在L1-L2和原子L3
进入条件闭合前不得替换根`LICENSE`或批量修改文件SPDX。

## 实现不变量

- Zero kernel不包含Wine、ReactOS或Linux用户兼容实现代码。
- 外部ABI语义默认运行在非特权ring 3 process中。
- 兼容层许可证不能改变Zero capability安全模型或原生ABI。
- 原创与衍生实现必须有清楚的文件、目录、package和provenance边界。
- 独立仓库/process/package不消除复制或衍生代码的原许可证义务。
- 专有应用和无再分发权的系统文件不进入发行版。
- 发行版必须能够回答每个文件来自哪里、以何种许可证分发、对应源码在哪里以及如何重建。
