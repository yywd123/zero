# Zero许可证迁移事务

状态：`L0 CONFIRMED; L1 INDEX ANCHOR ESTABLISHED; L1 PROVENANCE CLOSURE AND L2-L4 REQUIRED`

本文定义从当前MIT仓库迁移到多许可证目录边界的工程事务、审计输入、原子切换和验证Gate。许可证政策候选由
`doc/roadmap/distribution.md`拥有，当前事实由`doc/status/current.md`拥有，只有`doc/status/current_todo.md`可以激活本事务。本文不是法律意见；
无法证明copyright ownership、授权、许可证兼容性或发行义务时必须停止并取得专业审查，不能按路径或作者名猜测。

## 推进优先级

本事务只由`doc/status/current_todo.md`按当前唯一顺序激活，不在本文复制前后lane。激活后、许可证事务闭合前只允许：

- 许可证/provenance审计、目录分类、release-time NOTICE/SBOM/source-bundle规则、checker及迁移验证；
- 修复阻断许可证审计或保持现有构建/Gate成立的最小缺陷。

不得借许可证工作混入ABI、状态机、driver、hardware authority、semantic analyzer或新userspace service实现。

## 直接观测基线

- 根`LICENSE`当前是MIT，copyright行是`Copyright (c) 2023- yywd_123`。
- `git shortlog -sne --all`当前只列出`yywd_123 <528839006@qq.com>`。Git author identity只是支持性观测，不能单独证明全部copyright、雇佣关系、
  非Git输入或重许可授权。
- `src/third-party/uacpi`是Git submodule，当前commit为`9c9b26d6291a1cdd9014cc5bb6b03e596697cbfd`，上游LICENSE为MIT。
- `include/third-party/musl/elf.h`附带musl MIT `COPYRIGHT`；`nanoprintf`声明`0BSD OR Unlicense`，迁移时必须显式选择实际分发选项并保留原文。
- `third-party/ovmf/`包含两个平行artifact与receipt；default/profile/release选择不改变artifact等级，许可证闭包仍须逐版本复核最小来源、artifact hash、
  license/NOTICE和实际选择。Bit-for-bit复现和完整Receipt V1供应链contract属于后续claim强化，不是本许可证事务前置条件。
- 当前项目自有源码/文档没有系统化SPDX覆盖，本机也没有`reuse`命令。工具缺失不得静默跳过；若采用REUSE，必须冻结受控版本、取得方式和
  tool identity，或实现范围更小且有反例的repository checker。

## 待确认许可证边界

候选边界保持：

- Project-owned kernel、architecture、driver、native service、official userspace/runtime、tool、test、script和文档使用`GPL-3.0-only`。
- Kernel ABI及其他public contract的MIT候选使用逐文件exact allowlist；`include/zero/**`和`include/service/experimental/**`都不能按目录自动视为MIT。
- `include/base.h`及其他kernel-internal header属于GPL域；MIT header只能依赖roadmap确认后的精确MIT allowlist。任何非MIT依赖必须作为
  `distribution.md`中的逐文件exception单独确认并携带自身license、copyright和NOTICE义务。
- `include/third-party/**`、`src/third-party/**`、`third-party/**`保持上游许可证与copyright，不得批量重标。
- Generated output、artifact、binary、image、fixture和archive不按所在目录猜许可证；分别绑定其source/provenance owner或明确不进入源码发行闭包。

维护者确认前不得替换根`LICENSE`、添加批量SPDX、创建双许可证承诺或把实验公共header写成稳定SDK。

KARCH-012只确认精确typed Kernel ABI inventory和component package技术owner；本许可证事务提议经L0逐文件确认的Kernel ABI inventory使用MIT domain，
并让service public contract迁入component-owned SDK。实际
header迁移前，许可证审计必须按当前文件的真实owner逐项分类；不能把`include/zero/**`或`include/service/experimental/**`整体重标MIT，也不能因
未来路径计划把当前service/schema或混合public/private header当成已纯化。

## File-Class审计

每个tracked file必须恰好进入一个class；unknown、overlap或无法证明owner时整体阻塞：

```text
ZERO_GPL_OWNED
ZERO_MIT_PUBLIC
THIRD_PARTY_UPSTREAM
GENERATED_OR_DERIVED
BINARY_OR_DATA_PROVENANCE_REQUIRED
COMPLIANCE_METADATA
```

审计至少记录path、Git origin、copyright holder、当前license expression、source/upstream identity、local modification、build/distribution role、
`relicense_authority`及其证据。Copyright ownership、贡献来源已知和拥有重许可权是三个不同事实，不能互相替代。Project-owned表达只有在每位
实际权利人的授权证据允许迁移到`GPL-3.0-only`时才能进入`ZERO_GPL_OWNED`；无法证明时只能取得授权、排除该表达或停止迁移。
文件分类manifest是审计输入，不是第二套license policy；它必须由确认后的目录政策和逐文件exception机械验证。
`COMPLIANCE_METADATA`只标识license text、NOTICE、SBOM、source offer、receipt、submodule来源记录和本inventory policy等合规记录；它不把
被引用artifact或source的license、copyright、provenance转移给metadata owner。

历史MIT权利是与当前file class正交的version-range维度：记录cutover commit/version、历史license expression及适用范围。切换后继续维护的文件可以
同时是当前`ZERO_GPL_OWNED`和“cutover前版本已授予MIT”；只有不再进入当前发行闭包的历史对象才可单独归档。迁移不能覆盖或撤回旧版本权利。

重点反例：

- Project-owned文件混入复制、翻译或可识别改写的GPL/LGPL/MIT/BSD上游表达；
- MIT public header直接或transitively include GPL-only internal header；
- Submodule、vendored header、binary firmware、图片、fixture或生成文件被父目录规则误重标；
- 非Git输入、旧snapshot、删除后仍在发行闭包的artifact或历史贡献缺少授权证据；
- `OR` expression未选择实际分发选项，或NOTICE/source offer与binary不匹配。

## 原子迁移顺序

### L0：确认

维护者精确确认目标license expression、copyright holder文字、MIT public allowlist、第三方exception、历史版本声明、根`LICENSE`呈现方式，
并确认每位实际权利人的重许可授权证据如何记录和验收。

2026-08-26维护者确认：

- Project-owned kernel、architecture、driver、native service、official userspace/runtime、tool、test、script和文档使用`GPL-3.0-only`。
- 根copyright文字为`Copyright (c) 2023- yywd_123`。维护者声明自己是project-owned表达的唯一实际权利人或已取得全部必要授权，并授权后续版本
  从MIT切换为`GPL-3.0-only`；来源无法证明的文件继续单独阻塞，不因该声明自动重标。
- 历史版本已授予的MIT权利不撤回。切换后根`LICENSE`改为licensing notice，指向`LICENSES/GPL-3.0-only.txt`、MIT exact allowlist及第三方保留；
  不把整个仓库声明为双许可证。
- `ZERO_MIT_PUBLIC` exact allowlist只包含：

```text
include/zero/base.h
include/zero/abi.h
include/zero/experimental/construction.h
include/zero/experimental/wait.h
include/zero/experimental/memory_slice.h
include/zero/experimental/endpoint.h
include/zero/experimental/call.h
include/zero/experimental/device.h
```

  该集合不建立stable ABI、独立升级或兼容义务；其他header必须另行逐文件确认。
- uACPI commit `9c9b26d6291a1cdd9014cc5bb6b03e596697cbfd`和musl `elf.h`来源commit
  `f21a96538f78fa8e2040831b4209b35f2fb581da`按上游MIT分类，保留原copyright/license并进入实际release source bundle、NOTICE/SBOM和binary provenance。
- nanoprintf按上游commit `2e5ce699db2e4109c215a33885e104cb4d6c3ea1`及`0BSD`分发；本地`NPF_FORCE_INLINE`到`NPF_NOINLINE`
  变化记录为Zero local patch，并保留0BSD原文。
- OVMF采用已确认peer-version contract：所有版本平行，202502仅为当前runtime default；profile/release显式选择exact版本。许可证事务逐版本闭合
  artifact hash、upstream identity、取得方式、license/NOTICE及已知限制；完整Receipt V1 provenance/reproducibility contract延后。未来其他firmware先建立
  与其实际分发义务匹配的独立最小记录，不预建通用framework。

### L1：Provenance审计

生成全tracked-file inventory，核对Git历史、submodule、vendored source、binary/data/image和非Git来源；逐项记录copyright、provenance和
`relicense_authority`。所有unknown或未授权表达先关闭，不修改SPDX。
当前文件审计另确认：非OVMF活跃树不存在tracked binary、image、archive或独立fixture payload；无仓库消费者且来源职责不明确的
`.vscode/c_cpp_properties.json`已删除。删除对象不再按目标项目许可证分类，而进入`RETIRED_NOT_DISTRIBUTED`并绑定base object identity；该分类只证明
不进入当前分发，不推断历史重许可权。uACPI父仓只拥有exact gitlink identity，不能把子模块中的ACPICA再打包CI二进制继承为MIT；Zero后续production
source bundle只纳入实际构建所需的uACPI source/header和上游license，不纳入`.github/`、测试fixture或该nested archive。若未来分发完整子模块，必须先为
ACPICA archive建立独立来源、成员、license和notice闭包。
Required checker的`working-tree-candidate`只证明当前dirty工作树及index deletion tombstone，不是可提交锚点。形成稳定锚点时必须切换为
`index-anchor`：路径集合取显式`deletion_base_commit`与index并集，index拥有当前对象，base独占路径作为deletion tombstone；首次形成anchor时base是
提交前`HEAD`，持久化后仍绑定同一不可变commit且必须是当前`HEAD`祖先；任一non-ignored untracked路径或
index之外的unstaged变化均拒绝。Anchor拒绝`assume-unchanged`、`skip-worktree`等隐藏index状态；policy与parent evidence从index object读取，
gitlink内部证据从禁用replace refs后的exact gitlink commit读取，并在结束时复核当前HEAD commit、base tree、index、untracked和unstaged状态未变化。切换后必须按
index object重新冻结第三方、derived和binary identity，不能沿用working-tree digest。

### L2：Compliance closure

准备标准license texts、根licensing notice、third-party attribution、机器可读file/license inventory，以及按actual release member closure生成NOTICE、SPDX SBOM和
source bundle的规则与checker。L2冻结输入、选择规则和失败条件，不要求把尚未发布package的生成结果提交到repository。Repository clone/tag archive是包含两个
OVMF blob的source/binary混合分发；所有tracked binary的再分发许可、选择branch、license/NOTICE及适用source-access义务必须在L3前由仓内材料闭合。

Machine-readable inventory必须让每个当前分发path机械解析到exact current/target license expression、适用`OR` branch、copyright/NOTICE owner、source identity、
distribution role、authority evidence及历史version range。多个path可以共享真实相同的record，但`record-specific`、unknown或无法生成NOTICE/SBOM输入的placeholder
不得通过L2。

公共MIT header执行self-contained和transitive exact-allowlist审计。第三方artifact只要求绑定与当前分发claim相称的事实：exact artifact path/length/hash、upstream
repository/tag/commit或明确的取得identity、license expression及选择branch、随附license/NOTICE、local patch和可用build instructions。无法bit-for-bit重建的
external binary必须明确标为非复现、不得声称`source-derived`，但只要其许可证允许当前再分发且法律材料闭合，不因缺少hermetic tool/action trace阻塞L3。
OVMF允许使用明确标注scope的保守component/license超集，但必须从exact build configuration、DSC/FDF/module清单及已知prebuilt/bundled input建立bounded
artifact-license coverage justification，证明实际binary不可能含集合外component；无法证明时移除blob或停止L3。该超集不能冒充exact linked inventory或精确SBOM。

Repository许可证切换不以KARCH-012 `Distribution Release Manifest`、完整System ArtifactSet provenance或milestone receipt为退出条件，因为本事务不得同时发布正式
public package/image。任何后续公开发行仍必须满足已确认KARCH-012完整release contract；内部最小compliance index只能用于fixture或诊断，不能替代canonical manifest。
任何GPL-covered binary release还必须独立选择并验证合法的GPLv3 conveyance route，提供Complete Corresponding Source、适用控制build/install脚本、Installation
Information及选择该route要求的availability/source-offer条件，不取决于reproducibility claim。

### L3：Repository-visible switch

在一个原子closure中同步：

- 根`LICENSE`/licensing notice和`LICENSES/`标准文本；
- 全部project-owned SPDX或受控file annotation；
- MIT public header说明及allowlist；
- third-party copyright/license preservation；
- `doc/roadmap/distribution.md`、`doc/status/current.md`、OVMF最小分发记录、机器可读license inventory、release-time NOTICE/SBOM/source-bundle规则、
  适用source offer政策和checker配置。

不得提交“根许可证已切换但文件未分类”或“SPDX已批量修改但第三方/NOTICE未闭合”的中间仓库状态。历史MIT版本已授予权利不撤回；迁移不自动
建立持续维护MIT branch、dual licensing或稳定ABI承诺。

### L4：验证与独立复审

- Repository checker拒绝unclassified file、invalid SPDX、class overlap、third-party重标及MIT->GPL include escape。
- 验证实际Build/ArtifactSet中每个source、binary和third-party member都能追溯到license/source identity。
- 对release-time generator/checker运行有界fixture，证明实际member closure会生成并绑定NOTICE、SPDX SBOM、source bundle、binary/source hash、local patch和build
  instructions，并拒绝缺失义务、hash错配、GPL Complete Corresponding Source缺口及把不可重建external binary伪装为source-derived。许可证事务不得同时发布正式
  package/image；不能再分发的组件只能使用明确外部取得或用户导入策略。
- 运行`git diff --check`、repository checks、GCC/Clang host与最小相关artifact build；许可证变化本身不需要机械运行无关QEMU profile。
- Fresh context分别复审copyright/provenance、public-header closure、third-party材料及release-time NOTICE/SBOM/source-bundle边界。

## 退出条件

- 目标边界获得维护者明确确认，全部tracked file有唯一当前class和历史license version-range记录；不存在unknown provenance、缺失或无法验证的
  重许可授权证据。
- Root notice、license texts、SPDX/annotation、public MIT allowlist、third-party attribution和distribution文档原子一致。
- Release-time规则能从exact member closure生成NOTICE、SPDX SBOM、GPL Complete Corresponding Source及适用source offer并由checker验证；本事务不发布
  public package，不伪造Distribution Release Manifest或milestone receipt。后续实际公开发行继续由完整KARCH-012 release contract单独阻塞。
- Repository checker和定向构建通过；结果绑定实际dirty/clean worktree identity，未运行范围明确。
- 当前TODO删除许可证迁移工作项，`current.md`记录新事实和历史MIT权利边界后，本事务只解除许可证阻塞；后续lane的激活和前序Gate唯一由
  `doc/status/current_todo.md`及对应权威决策决定。
