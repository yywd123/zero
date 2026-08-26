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
- 每次Distribution Release Manifest按exact artifact identity决定该次发行包含哪些OVMF版本。未被manifest选择的版本可以保留为验证输入，但不自动
  进入release acceptance、source archive、NOTICE或SBOM；被选择的每个版本都必须独立完成linked-binary closure及全部合规证据，不能借default身份复用。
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
