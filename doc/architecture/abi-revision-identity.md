# KARCH-013 Base Revision与Unstable Epoch候选

状态：`PROPOSED; MAINTAINER DIRECTION RECORDED, INDEPENDENT REVIEW REQUIRED`

本文候选替代KARCH-011的单一、全生命周期单调`epoch`模型，同时保留“稳定promotion创建新身份、历史实验身份不重命名、稳定语义不可原地
重解释”的既有裁决。最终确认及数值迁移前，当前单epoch header、ABI文档和实现仍是事实，不能机械解释成本文tuple。

## 目标与非目标

目标是让每个实验契约同时表达“基于哪条stable baseline”和“该baseline之后第几次unstable contract change”，并使promotion后开发主线拥有清楚的
新base。本文不建立任何具体stable baseline，不为接口分配数值，也不合并Kernel ABI、service protocol、wire format和package revision。

非目标：

- 不规定pair字段宽度、wire encoding、公共宏命名或generator实现；这些在逐责任域迁移提案中冻结。
- 不用数值大小建立隐式兼容范围、Semantic Versioning或“最近版本”协商。
- 不改变KARCH-011的quota、query、support/fence、withdrawal、历史归档和稳定支持责任，只替换单epoch身份表达与对应gate输入。
- 不要求所有责任域同时迁移，也不从当前`epoch == 1`猜测初始pair。

## Revision Identity

每个责任域独立拥有不可拆分的typed pair：

```text
(base_revision, unstable_epoch)
```

- `(0,0)`永久invalid/reserved；`base_revision == 0, unstable_epoch >= 1`表示该责任域尚无stable baseline ancestor的实验身份。
- `base_revision >= 1, unstable_epoch == 0`只用于由promotion创建的stable baseline identity。
- `base_revision >= 1, unstable_epoch >= 1`只有在同域stable identity`(base_revision,0)`已存在时才合法；实验主线不得使用零epoch。
- `(0,E>=1)`属于首次stable baseline前的实验线；`(B>=1,E>=1)`才表示基于同域stable identity`(B,0)`的实验契约。两类都在各自
  `base_revision`内随每次可观察契约变化推进epoch，数值单调、不回绕、不复用。
- `base_revision`只由promotion分配并严格单调、不回绕、不复用；next base已存在、来源不是当前可promotion head或数值无法表示时确定拒绝。
- Pair必须连同责任域类型和契约内容摘要完整比较。不得只比较epoch、按大小推导兼容、选择“最近版本”或把缺失字段默认为零。
- Descriptor version、wire/schema version、package revision、build digest、owner generation、incarnation、query/fence epoch和persistence generation
  继续由各自owner独立维护，不随ABI tuple自动推进或重置。

## Promotion

从实验pair`(B, E)`建立stable baseline时：

1. 责任域唯一`domain ledger owner`在当前锚定chain head上串行验证来源pair是该域当前可promotion head，并审计contract digest、公开声明、
   conformance tests、release manifest和支持/撤回责任。
2. Ledger原子分配严格下一base并创建stable identity`(B + 1, 0)`；next base已分配、同一base重复promotion、来源不是当前head、chain/anchor
   不符或整数溢出时确定拒绝。该身份不是把历史`(B, E)`重命名或提升状态。
3. 历史`(B, E)`永久保留为来源实验身份和证据。Stable identity不继承其未冻结实现细节。
4. 后续实验开发从新identity`(B + 1, 1)`开始；即使初始语义与stable baseline相同，它仍是没有稳定承诺的独立实验身份。
5. 后续可观察实验变化依次使用`(B + 1, 2...)`；下一次promotion再创建`(B + 2, 0)`。

示例：

```text
(0,1) -> (0,2) -> ... -> (0,7)
promotion source=(0,7) creates stable=(1,0)
new development line starts at (1,1) -> (1,2) -> ...
```

Promotion不能关闭或透明重绑运行中的旧pair；消费方迁移、旧关系排空和旧执行面删除仍按KARCH-011已确认的破坏性换代、结果查询和安全撤回规则
执行。稳定baseline的新增可观察语义必须通过新的promotion创建下一`base_revision`，不能修改`(B,0)`。

Promotion、新stable consumer迁移和实验head cutover是三个独立治理事务：

1. **Promotion**只登记stable`(B+1,0)`，不关闭、不排空、不迁移来源`(B,E)`。
2. **Stable consumer migration**只迁移明确列出的consumer binding，不要求排空全部来源实验关系。
3. **Experimental head cutover**从`(B,E)`切换到`(B+1,1)`。设计和构建可以在promotion后开始，但新实验执行面只有在关闭旧准入、旧关系终止/
   隔离、结果query转交及旧入口排空证明完成后才发布；随后删除旧执行面，不允许两个实验pair长期并行。

## 兼容与准入

- 默认只接受exact pair。需要同时支持多个stable baseline时使用独立stable adapter/dispatcher和明确support matrix，不使用`>= base`范围判断。
- 每个Process launch manifest、对象/会话创建和首次入口绑定精确typed pair或精确stable identity；同一关系存续期间不透明升级。
- 同一base内破坏性换代同步迁移全部仓库consumer并删除旧入口，不保留wrapper、alias、dual-layout或forwarder。
- ABI number不编码pair；route前必须先验证完整identity。旧编号只有完成生命周期与外部分发审计后才允许复用。

## 责任边界

- Zero项目级核心兼容承诺只覆盖明确promotion的Kernel-userspace ABI stable baseline。
- Service protocol、Root Bundle format、persistent format和compatibility profile可以采用相同pair构造，但各自拥有独立责任域、promotion、support matrix
  和撤回owner；它们的stable baseline不是Kernel ABI保证。
- 不建立全系统统一pair。Process、Memory、IPC、Device、Registry protocol、Root Bundle format等按真实独立演进边界分别拥有identity。

每个责任域唯一KARCH-011 `domain ledger owner`是pair分配、promotion、退役和历史归档的canonical owner。ABI文档、public header、launch manifest、
runtime及dispatcher只是该记录的契约表达或消费方，不能建立第二身份数据库。KARCH-011所有“稳定/实验身份及实验ABI纪元”entry/commit/use gate
在本候选确认后改为验证`责任域类型 + 完整pair + contract digest`，至少覆盖身份分配/promotion、Process manifest、对象/会话/数据创建、dispatcher/
parser/publication/connection、迁移、历史审计和旧身份退役。

KARCH-011的domain chain/anchor、ledger generation、项目/domain quota、query identity、support/fence epoch、withdrawal、结果保留和历史段规则全部保留；
query domain epoch、support/fence epoch、wire/schema version、package revision和owner generation不得由pair推导或替代。

## 从当前单Epoch迁移

当前`*_ABI_EPOCH == 1`、`*_API_EPOCH == 1`和`*_PROTOCOL_EPOCH == 1`不能自动映射成`base_revision=0, unstable_epoch=1`。迁移必须逐责任域：

1. 审计当前身份、真实consumer、外部分发、wire/persistence依赖和在途关系。
2. 明确初始pair分配及旧epoch墓碑；在同一change中更新ABI文档、public header、runtime、dispatcher、launch manifest、Gate和全部consumer。
3. 旧单epoch执行面删除，不保留兼容入口；历史checkpoint继续按旧身份解释。
4. Repository和artifact Gate拒绝只携带epoch、tuple字段错序、base/epoch混域、epoch零用于实验、promotion重命名历史身份及wire version随tuple隐式变化。

## 取代范围

最终确认时，本候选取代KARCH-011及其同步文档中“每个实验区域只有一个跨stable promotion持续单调、不重置的接口纪元”规则；保留其独立责任域、
stable promotion新身份、历史证据、兼容承诺审计、排空、查询、容量、安全撤回和禁止实验兼容wrapper规则。

## 主要替代方案与Deferred

- **继续单一永不重置epoch**：不采用。它不能表达实验head基于哪条stable baseline，promotion后开发血缘只能依赖外部映射表猜测。
- **只重置epoch、不增加base revision**：不采用。相同epoch数会在不同stable ancestor间碰撞，无法exact match或审计历史。
- **使用SemVer范围协商**：不采用。`major/minor/patch`和`>=`不能替代typed contract digest、失败语义及明确support matrix。
- **把来源实验identity原地提升为stable**：不采用。它会改写历史身份和已有receipt，混合实验与稳定兼容义务。

Pair字段编码、初始数值、公共header布局、launch manifest schema、逐域迁移批次和同时支持的stable adapter数量保持Deferred；确认后必须由真实
consumer、容量和外部分发审计冻结。Canonical owner、合法状态、promotion/cutover事务分离及exact-match不能延后。

## 重评触发条件

出现以下任一事实时必须重开KARCH-013，而不是局部放宽pair解释：真实责任域需要非线性stable ancestry或多个可promotion head；外部/federated
stable identity无法安全映射到本域线性base；字段容量或持久ledger限制使合法promotion无法继续；exact-match加显式adapter无法满足已经确认的
外部兼容需求；或KARCH-011 canonical domain ledger、stable fork治理模型被后续架构决策取代。
