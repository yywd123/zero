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

## 文档权威

- 当前代码、已完成验证和下一步以`doc/status/current.md`和`doc/status/current_todo.md`为入口。
- 长期整体架构以`doc/architecture/`中明确标为`CONFIRMED`的决策为最高裁决层。
- 没有对应整体裁决时，以`doc/roadmap/`中最新`CONFIRMED`的专题决策为准。
- ABI成熟度、实验接口换代和稳定分叉以`doc/abi/lifecycle.md`为准。
- KARCH-013正在提议以每责任域`(base_revision, unstable_epoch)`替代单epoch；确认和逐域迁移前，现有epoch仍是事实，不能猜测映射。
- 当前机制、状态机、锁序和硬件不变量以对应`doc/implementation/`文档为准。
- Gate只证明声明在指定环境成立，不能自行创建架构职责或提升ABI成熟度。
- `doc/learning/`和`doc/archive/`用于理解与追溯，不覆盖当前权威文档。
- 文档层次和冲突处理的完整规则见`doc/README.md`和`doc/architecture/document-authority.md`。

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
  正在强调或记录`base_revision`、`unstable_epoch`或完整revision identity，就直接使用该完整identity，不再附加`v0`。
- 未稳定身份发生破坏性变化时，同步迁移全部生产方/消费方并删除旧输出、旧parser和旧缓存，不建立双版本分派。不同实验快照使用source/
  contract/content identity区分，不用递增版本号代替精确identity。只有建立独立稳定身份时才分配稳定版本；外部工具和已发布第三方格式的真实
  版本号不受此规则影响。
- 一旦建立稳定基线，同一稳定身份的可观察行为、编号、字段含义、成功提交点、错误和终止结果不得原地重解释；
  新语义使用新的稳定身份并遵循`doc/abi/lifecycle.md`。
- 若KARCH-013确认，promotion从来源实验pair创建新的stable base identity，历史实验pair不重命名；`unstable_epoch`只在同一
  `base_revision`内单调，并在新base开发线重置为1。完整pair必须共同验证，不能只比较epoch。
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
- 结果说明区分直接观测、支持性推论、根因证据和剩余不确定性。首个failure signal不自动等于根因；`SKIP`、
  `PARTIAL_PASS`和未运行项目不得写成完整PASS。
- 验证结论注明实际命令、variant、backend、topology、artifact或工作树identity以及未覆盖范围。QEMU、KVM、
  TCG、simulator、hosted和真机只证明各自环境中的声明，不得互相替代。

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
./scaffold debug production-efi-ready-smoke
./scaffold debug production-vtd-deny-all-smoke
```

- 不机械运行所有profile。先根据改动识别最小相关Gate；高风险共享核心、ABI、并发、硬件隔离或production路径
  再扩展到GCC/Clang、Debug/Release和focused QEMU验证。
- 不能运行的测试必须明确说明原因和残余风险，不能把“未运行”写成“通过”。

## 按专题深入阅读

- 项目和构建入口：`README.md`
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
- ABI revision identity候选：`doc/architecture/abi-revision-identity.md`
- Device graph与firmware provider：`doc/roadmap/device-graph.md`
- Device职责边界：`doc/engineering/device-subsystem-boundaries.md`
- PCI当前边界：`src/drv/bus/pci.md`
- VT-d deny-all实现契约：`doc/implementation/vtd-deny-all-activation.md`

遇到具体子系统、ABI、并发、硬件或Gate问题时，继续搜索并阅读对应`roadmap/`、`implementation/`、`gates/`
和源码；不得把本文的摘要当作完整设计。
