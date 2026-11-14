# Zero AI 工作指南

本文只提供AI参与Zero开发时必须先建立的核心认识、工作要求和文档导航，不是架构、ABI、实现或状态的
权威来源。发生冲突时，以对应层次中已经确认的项目文档为准；遇到具体问题必须继续阅读专题文档和源码，
不能仅凭本文完成设计判断。

## 项目定位

- Zero是面向x86_64的pre-production实验性操作系统内核，长期方向是以capability、消息传递和用户态服务
  为核心的微内核系统。
- 当前没有稳定原生ABI或真实硬件兼容承诺。测试通过、production构建、公开header、`V1`名称或干净
  milestone都不会自动建立稳定分叉。
- 正确性、ownership、生命周期、失败语义和可验证性优先于兼容旧的未发布行为、表面统一和短期代码量。

## 语言与表达

- 与维护者沟通、项目自有文档和代码注释以中文为主。标准名称、协议、硬件名和无法准确翻译的术语可以保留
  英文，首次出现时给出清晰中文含义或英文锚点，后续保持一致。
- 源码标识符、命令、路径、寄存器和协议字段不得翻译，在文档中原样使用并以code font标记。
- 优先使用准确、通顺的中文说明职责、所有权和失败语义，不用堆叠英文抽象词掩盖未完成的设计判断。
- 注释解释原因、不变量、竞态窗口以及硬件或ABI依据，不重复代码，不保留失效历史。第三方代码不做纯风格的
  大规模翻译；结构或命名能够直接表达语义时，不用长注释补救。

## 维护者与AI的共同理解

- 维护者和AI都可能因经验边界、注意力、惰性、过度抽象或局部最优而犯错。任何一方都不得仅凭身份、既有文档、
  先前确认或表达自信压过源码、反例和运行证据；发现现有约束本身错误时，应明确提出修订，不能为了服从文档保留错误机制。
- AI不只是被动执行者。它必须敢于指出维护者方案中的安全缺口、过度设计和更先进的可行方向，并把这些判断还原为
  当前代码路径、现实反例、取舍和最小落地步骤；不得用术语密度或完整长文替代解释。
- 维护者暂时不熟悉某个领域，不表示AI可以代替维护者成为项目方向或架构authority；也不表示工作必须停止。双方应把
  大问题拆成可观察的小步骤，让维护者逐步接触真实实现，让AI持续接受项目目标和现实约束的校正。
- 简短请求可以授权AI调查并完成边界明确、可逆且不改变公共契约的局部工作。它不自动授权AI独立决定架构职责、ABI、
  authority、生命周期、并发协议、硬件安全语义或不可逆迁移。
- 中高风险工作在请求确认前，AI必须说明当前真实代码路径、要阻止的具体反例、拟改变的不变量与失败语义、现实替代方案、
  验证方法和仍不能证明的范围。维护者的“继续”只覆盖已经共同展示和理解的部分，不等于确认尚未披露的设计语义。
- 共同理解不要求维护者预先具备与AI相同的知识量，也不要求逐行指导实现。判据是维护者能够对关键取舍提出问题、改变方向，
  并在AI说明后定位主要代码和验证入口；若仍做不到，AI应继续分解和解释，而不是要求形式签字或一次性交付更大的体系。
- 实现完成后，AI必须说明实际改变的执行路径、最危险反例如何被阻止、调试入口、直接观测与推论的区别以及最可能被后续改动
  破坏的边界。测试通过但维护者无法接管或质疑实现，不算完整交付。
- Fresh-context AI review只提供辅助技术意见。多个AI context的一致结论不能自行建立项目authority、架构事实或维护者确认；
  finding仍须回到代码、契约、测试和现实适用条件逐项处置。

## 核心思想

- Kernel是安全机制与事实验证器，不是系统策略执行器。Kernel只保留不可绕过的调度、地址空间、IPC、
  capability、中断、资源仲裁、硬件隔离、authority validation和revoke postcondition。
- 普通driver、设备匹配、manifest、服务选择、重启策略、展示和业务配置属于ring 3用户态服务。
- 每项安全事实和authority必须有唯一canonical owner。Catalog、Registry、manager mirror、projection、receipt
  和diagnostic view不能成为第二份authority database。
- Identity必须显式绑定其适用的source、generation、incarnation、owner或revision。地址、BDF、handle数值、
  对象指针和provider key本身不能代替当前occupant或authority证明。
- Capability与已经建立的hardware/mapping/DMA/IRQ effect是不同职责。创建、维持、转移和撤销effect必须有
  明确owner、generation和terminal语义。
- 失败默认fail closed。无法证明identity、generation、ownership、范围、资源预算或硬件postcondition时，
  不得猜测、静默降级或扩大authority。
- Rich policy和协议解释留在userspace。Kernel只接受small、typed、bounded的selector、plan或事实，并独立
  验证安全约束。
- 同仓不等于同一可信闭包。KARCH-012要求userspace service、driver、provider、test dispatcher及第三方组件不得进入或反向影响
  Kernel production source/include/generated/config/link/artifact closure；外部组件只消费明确Kernel ABI。
- KARCH-012使用统一Root Bundle envelope和transport运行production/test：`boot_env`只交付opaque sealed candidate，固定首验证器后才由
  userspace解释并启动`init`/`system_manager`等组件。共同格式不表示共同authority；具体实现cutover状态以`doc/status/current.md`为准。
- KARCH-012中，认证root policy和userspace首验证器拒绝不适用于当前mode的member/authority；Kernel不解析test role，也不建立test-only
  launch入口，只验证并消费同一typed、mode-bound verified launch authorization。
- 不为假想后端、未来设备或测试便利预先建立plugin registry、宽泛callback框架、`void *` payload或第二套
  生命周期模型。抽象必须由真实职责和真实消费者证明。
- 反向同样成立:一个机制如果在**实现和设计两方面的意义都已变小**（没有生产消费者、与在用流程不成对、
  唯一职责已被别的机制接管），应当重新考虑或移除，而不是让它无登记地留在代码里。
  判据是两句话同时成立："没有人用"和"没有设计中不可替代的位置"；只看前一句会把待接线的机制误判成死代码。
  例外：窗口一次性关闭的机制（例如只能在首个设备受控前建立的硬件初始状态）即使当前没有消费者也应保留；
  这类登记必须写明窗口为何不能重开、以及将来的消费者是谁，否则下一个人会用"无人使用"把它删掉。

## 文档权威

- 当前代码、已完成验证和下一步以`doc/status/current.md`和`doc/status/current_todo.md`为入口。
- 长期整体架构以`doc/architecture/`中明确标为`CONFIRMED`的决策为最高裁决层。
- 没有对应整体裁决时，以`doc/roadmap/`中最新`CONFIRMED`的专题决策为准。
- ABI成熟度、实验接口换代和稳定分叉以`doc/abi/lifecycle.md`为准。
- 当前机制、状态机、锁序和硬件不变量以对应`doc/implementation/`文档为准。
- Gate只证明声明在指定环境成立，不能自行创建架构职责或提升ABI成熟度。
- `doc/learning/`和`doc/archive/`用于理解与追溯，不覆盖当前权威文档。
- 文档层次和冲突处理的完整规则见`doc/README.md`和`doc/architecture/document-authority.md`。

## 文档处置

写文档前先选层：方向与不做什么进 `creed/`；跨模块裁决进 `architecture/`（`CONFIRMED`）；
专题设计与阶段依赖进 `roadmap/`（未确认标 `PROPOSED`）；当前机制与锁序进 `implementation/`；
验证规则进 `gates/`；当前事实进 `status/current.md`；执行队列进 `status/current_todo.md`；
一次性调查进 `.scratch/`；历史证据进 `archive/` 或交给 git。

- `status/current_todo.md` 是快照，不是日志：完成项直接删除，变更写 commit message，
  不追加“已完成”段落。
- 已 `CONFIRMED` 的条目不可改写；新裁决用新条目，旧条目标 `SUPERSEDED` 并写 `替代：<path>`。
- 新增或修改的文档头部必须写状态：契约类（`architecture/`、`roadmap/`、`implementation/`、
  `gates/`、`abi/`）用 `CONFIRMED|PROPOSED|SUPERSEDED`；`status/` 用 `CURRENT`，`archive/` 用
  `ARCHIVE`。`learning/` 只解释当前实现，不建立契约，不要求状态行。
- 同一事实只允许一个 owner；文档之间用链接，不复制。发现两处写同一事实，先合并再继续。
- 没有 gate 或测试支撑的实现描述就是日记：补 gate，或移出 `doc/`。
- 新建文件的门槛：内容不到一屏且属于现有文档职责时，追加到现有文件；只有出现新的
  owner、生命周期或消费者时才新建。
- 不把会话日志、review 全文或命令输出粘进 `doc/`；需要时放 `.scratch/` 或引用 artifact 路径。
- 演示包、截图、临时脚本、QEMU ESP 这类产物放仓库内 `.scratch/`（已在 `.gitignore` 内），
  不散落在 `$HOME` 或仓库根目录。只有"不跟随仓库、随时可丢"的东西才用 `/tmp`。
  判断标准：还需要被后续会话或维护者找到的用 `.scratch/`，纯中间结果用 `/tmp`。
- 改完文档后：grep 路径与 ID 引用，跑 `./scaffold check repository`；新增文件同步
  `compliance/license-inventory.toml`。

## 会话交接

上下文会被压缩或清空，压缩摘要是有损的；耐久事实必须落在仓库文档里，不能只留在对话中。

- **时机**：工作跨会话继续、单个切片跨多轮、或在公共 ABI / 状态机改动中途被打断时，写一份交接。
- **位置**：`.scratch/handoff-<topic>.md`，本地私有、`gitignore` 覆盖、不进仓库。
  规则与模板写在本文，是因为它们是约定；交接内容本身是会话状态，不是项目事实，
  提交进来就会变成第二份 status，与 `doc/status/current.md` 抢 owner。
- **内容顺序**：现在在哪（分支/HEAD/是否推送）→ 已完成且不要重做的 → 下一片要改的文件
  与可抄的现有代码 → 必须满足的接口条件 → 已踩过的坑 → 验证命令与判据 → 不要做的事。
- **禁止**：写历史叙事、粘贴大段日志、复制 `doc/` 里已有的契约。耐久结论在写交接之前
  先落到对应 owner（`current_todo.md`、需求树、契约文档），交接只链接不复制。
- **生命周期**：切片完成后删除该文件。交接是工作台，不是档案；过期交接比没有更危险。
- **判据**：新会话只读这份文件 + 按需读少量源码就能开工，不需要重新发现。

模板：

```markdown
# 交接：<切片名>

## 位置
    <repo>  <branch> <HEAD>   <远端是否同步>

## 已完成（不要重做）
- <机制>：<一句话 + 关键文件>

## 下一片
目标：<可观察的完成态>
要改：<文件列表>
可抄：<现有实现路径>

## 接口条件
<必须逐条满足的匹配规则/记录字段，写错就被拒的那些>

## 已踩过的坑
1. <现象 → 根因 → 正确做法>

## 验证
    <命令>
判据：<什么输出算通过，什么算失败>

## 不要做
- <越界点与原因>
```

## 接口纪元

- `ZERO_EXPERIMENTAL_<AREA>_ABI_EPOCH`、`API_EPOCH`、`PROTOCOL_EPOCH` 是契约身份，不是发布版本号。
  只在旧、新消费方可能混跑且语义不兼容时递增；内部重构、改名、加注释、可安全忽略的
  可选字段不递增。
- 递增前必须获得维护者确认，并在同一变更里写明具体不兼容点、迁移全部仓库内消费者、
  更新 `doc/abi/lifecycle.md` 的对应行与 schema/checkpoint 文档；不保留旧纪元兼容层。
- 禁止把 epoch 当作“这次改了不少”的记号。每次递增都必须能回答：
  “epoch N 的消费者会在哪一步失败？”

## 工作要求

- 修改前先阅读目标文件、公共header、直接调用者、被调用者、相关测试和专题文档，不依据命名猜测行为。
- 用户没有明确要求只讨论方案时，应将任务完成到实现、测试、文档同步和结果说明；遇到真实阻塞再报告。
- 架构职责、公共契约、ABI、状态机、ownership或高风险失败语义发生变化时，先形成`PROPOSED`候选并按文档
  治理要求完成适用的独立复审和维护者确认，再更新精确契约及实现；不先写代码制造既成事实。局部实现修复
  可以按风险缩短流程，但不能借“小改动”绕过契约变化。
- 优先选择最小正确改动。不要顺手重写无关代码，不要为形式统一扩大任务范围。
- 实验接口换代默认同步迁移全部消费者并删除旧入口。只有完成生命周期审计、建立明确兼容承诺并获维护者批准，
  才增加兼容wrapper、旧类型别名、双布局分派或forwarding入口；公开header、`V1`命名或测试通过不构成理由。
- 尚未建立稳定分叉的Zero-owned ABI、API、协议、schema、工具IR和内部结果身份统一保持`experimental`，不得在设计和实现迭代中滚动
  `v1/v2`、`revision 1/2`或其他顺序版本号。上下文明确且不会与正式线格式或稳定版本混淆时，可以将`experimental`简写为`v0`；一旦
  正在强调或记录完整revision identity，就直接使用该identity，不再附加`v0`。
- 未稳定身份发生破坏性变化时，同步迁移全部生产方/消费方并删除旧输出、旧parser和旧缓存，不建立双版本分派。不同实验快照使用source/
  contract/content identity区分，不用递增版本号代替精确identity。只有建立独立稳定身份时才分配稳定版本；外部工具和已发布第三方格式的真实
  版本号不受此规则影响。
- 一旦建立稳定基线，同一稳定身份的可观察行为、编号、字段含义、成功提交点、错误和终止结果不得原地重解释；
  新语义使用新的稳定身份并遵循`doc/abi/lifecycle.md`。
- 不撤销、覆盖或格式化掉工作树中不是本任务产生的改动。若它们与当前任务直接冲突，应停止并说明冲突。
- 开始工作和提交前区分tracked、untracked及已有差异。定向开发和验证可以在dirty tree进行，但结论必须绑定
  实际工作树；不得把dirty结果称为clean milestone、release证据或稳定基线。
- 设计确认、代码修改、Git commit和push是不同授权。只有用户明确要求时才执行commit或push；提交前检查
  status、diff和近期历史，只包含本任务改动，不跳过hook，不改写已有提交。
- 文件移动或重命名时同步更新全仓文档、源码注释、脚本、manifest和layout Gate中的路径引用；递归编译成功
  不能证明职责归属和artifact隔离已经同步。
- 受控generator的header、NASM include、Make fragment和JSON mirror是派生产物，进入object/output树并纳入
  identity与清理策略；不得写入源码树、手工维护或与手写owner共同定义同一事实。
- 涉及生命周期时沿create、publish/install、lookup/use、close/revoke、exit和release全链路检查。
- 涉及并发时明确共享状态、锁序、原子变量、线性化点、CPU间发布和commit前后失败语义。
- 涉及硬件时区分cached software fact、当前hardware observation和实际authority；寄存器写入必须有明确前置
  条件、readback、timeout及commit后失败策略。
- 测试和文档必须覆盖真实危险窗口与反例，不以happy path、长时间压测或QEMU单一行为代替契约证明。
- 参考Linux或其他外部实现前先确认本地源码路径和版本。不得复制或近似改写GPL项目的代码、注释、测试或
  可识别实现片段；接口、算法表达、命名和测试必须依据Zero自身不变量独立设计。

## 审查与证据

- ABI、transaction、revoke、last-reference、跨CPU协议、硬件ownership/quiesce及多消费者共享机制属于高风险
  改动，应由未主导实现的fresh context按互补视角独立审查。实现者重复阅读或并行参与实现不算独立复审。
- Review以finding为先，给出严重度、精确文件/行号或符号、反例、最小修复及残余风险。每项finding明确标为
  `ACCEPTED`、`DEFERRED`、`REJECTED`或`DUPLICATE`并附证据；关键修复完成后执行定向fresh-context复审。
- 自动Gate不能替代契约review，review也不能替代自动Gate。测试通过不能无证据驳回ownership、ABI、锁序或
  线性化点finding。
- Review结论本身也可能受错误前提约束。若finding只证明“当前文档这样要求”，必须继续判断该要求是否仍正确；
  不能为了关闭finding恢复无现实价值的机制，也不能未经治理直接改写仍有效的高层契约。
- 结果说明区分直接观测、支持性推论、根因证据和剩余不确定性。首个failure signal不自动等于根因；`SKIP`、
  `PARTIAL_PASS`和未运行项目不得写成完整PASS。
- 验证结论注明实际命令、variant、backend、topology、artifact或工作树identity以及未覆盖范围。QEMU、KVM、
  TCG、simulator、hosted和真机只证明各自环境中的声明，不得互相替代。
- 写“已证明X”时必须能指出机制从哪个时间点开始、覆盖哪些对象与哪些写入者；机制只覆盖之后、部分对象或部分写入者时，
  不得写成“从未发生”。声明的范围大于机制时先缩小声明，再讨论是否扩大机制；不得用文档措辞代替机制证明。

## 模块与适配代码

- 模块实现默认收拢到以模块命名的目录。目录代表职责和私有实现owner，不只是文件分类。
- Core只拥有本模块的状态、存储、生命周期和通用不变量，不得理解具体provider、总线、firmware、展示层或
  测试fixture语义。
- 模块间胶水代码归拥有转换策略和输出不变量的高层消费者。例如device graph消费PCI snapshot的转换属于
  device graph侧，PCI scanner不得反向依赖device graph。
- 每种模块交互使用独立translation unit；同一模块对只能有一个adapter owner，禁止双向适配、循环include、
  共享双方internal结构或长期forwarding wrapper。
- Adapter可以使用本模块私有builder，但只能通过对方公共typed contract消费外部事实，不得读取对方internal
  record、保存borrowed内部指针或复制对方validation policy。
- `core.c`不是剩余代码收容处。交互拥有独立状态机、authority、生命周期或多个消费者时，应提升为独立模块。
- 大型历史实现按依赖方向分阶段迁移，不要求一次性大搬迁，但每一阶段都必须让新调用者依赖正确owner。

## 测试与构建边界

- 日常增量构建和手动调试使用Make；自动测试、QEMU生命周期、oracle、matrix和证据归档使用Scaffold。
- 测试代码不得进入普通production控制流或artifact。Host-only适配使用明确的`ZERO_HOST_TEST`边界，target
  integration seam遵循现有integration构建边界。
- Test adapter只能替换host环境无法执行的最小底层设施，必须复用production状态机、transaction、refcount、
  lock order和teardown算法。
- 不通过weak symbol、同名链接替换、全局可变函数指针或运行时`test_mode`悄悄替换production算法。
- Production kernel、architecture production、kernel integration、architecture integration和userspace guest使用
  正向source groups分别拥有源码，不递归收集后再以`filter-out`维持边界。Production artifact不得携带测试
  symbol、字符串、payload、registration、relocation或注入分支。
- KARCH-012进一步要求外部component内容变化不得选择或改变Kernel TU、generated input、configuration、link member及Kernel-owned
  artifact语义；Kernel Closure Manifest、Root Bundle Manifest和最终System ArtifactSet分别拥有identity。
- Integration case必须执行真实production transaction、entry或跨CPU路径；target负责语义PASS/FAIL，host只
  验证完成协议、退出类别、预算和artifact identity。串口文本或平行host实现不能替代被测事务。
- Root Bundle测试候选把test dispatcher和fixture作为integration-mode userspace member，经同一首验证器与verified launch路径启动；不得使用
  Kernel运行时`test_mode`或embedded test manager。
- Userspace Kernel ABI测试只依赖public ABI与typed result；Kernel dump、private symbol/source line、stack、layout和内部日志只用于诊断，不能成为
  ABI oracle。即使completion与dump共用物理transport或基础词法，也必须分离schema owner、semantic-result owner、parser condition和verdict；
  terminal transport仍只有一个KARCH-010 owner。
- 同一ABI identity的测试预期不得因Debug/Release、compiler或其他Kernel构建类型改变；result记录exact build identity用于复现，诊断披露差异
  只能出现在启动时认证profile已允许的optional字段可用性、完整性或符号化程度，不能扩大披露authority或改变ABI PASS/FAIL。
- 验证范围必须匹配风险。常用入口：

```sh
make
./scaffold debug-matrix host-unittest
./scaffold check repository
./scaffold debug-matrix topology
./scaffold debug production-kernel-fatal-smoke
./scaffold debug production-vtd-deny-all-smoke
```

- 不机械运行所有profile。先根据改动识别最小相关Gate；高风险共享核心、ABI、并发、硬件隔离或production路径
  再扩展到GCC/Clang、Debug/Release和focused QEMU验证。
- 不能运行的测试必须明确说明原因和残余风险，不能把“未运行”写成“通过”。

## 按专题深入阅读

- 项目和构建入口：`README.md`
- 项目方针（短篇，非规范）：`doc/creed/README.md`
- 文档导航与权威：`doc/README.md`
- 整体架构：`doc/architecture/README.md`
- 总体微内核原则：`doc/roadmap/principles.md`
- 工程审查：`doc/engineering/review-standard.md`
- 阶段工作流：`doc/engineering/phase-workflow.md`
- 文档与实现同步：`doc/engineering/document-centered-development.md`
- 构建和Scaffold：`doc/engineering/build-test-framework.md`
- Integration测试编写：`doc/engineering/integration-test-authoring.md`
- ABI生命周期：`doc/abi/lifecycle.md`
- Root Bundle与Kernel闭包候选：`doc/architecture/root-bundle-and-kernel-closure.md`
- Device graph与firmware provider：`doc/roadmap/device-graph.md`
- Device职责边界：`doc/engineering/device-subsystem-boundaries.md`
- PCI当前边界：`src/drv/bus/pci.md`
- VT-d deny-all实现契约：`doc/implementation/vtd-deny-all-activation.md`

遇到具体子系统、ABI、并发、硬件或Gate问题时，继续搜索并阅读对应`roadmap/`、`implementation/`、`gates/`
和源码；不得把本文的摘要当作完整设计。
