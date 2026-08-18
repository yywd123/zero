# 阶段推进工作流程

KARCH-011同步修订状态：`PROPOSED; EFFECTIVE ONLY WITH KARCH-011 FINAL CONFIRMATION`

条件边界：最终确认前，既有阶段工程流程及其成熟度规则继续有效；只有`KARCH-011稳定分叉流程同步候选`枚举的精确条款替代不生效。
精确原子采用/取代集合见`doc/architecture/kernel-architecture.md`第11节矩阵。

本文定义 Zero 后续每个实施阶段的标准工程流程。目标是让架构决策、用户 ABI、公共头文件、
具体实现和验证证据按固定顺序推进，避免先写实现再倒推接口，或让代码悄悄偏离已确认设计。

本流程适用于新增内核机制、用户 syscall、capability-visible object、ring 3 服务基础和硬件资源
接口。小型 bug fix 可以缩短流程，但不能绕过已发布 ABI、生命周期、锁序和发布 Gate。

原生 ABI 的 experimental/stable 成熟度、破坏性重置、promotion 和持久化规则以
`doc/abi/lifecycle.md` 为事实源。当前项目仍处于 pre-production 阶段；clean milestone 是验证
检查点，不自动建立 ABI 兼容义务。

## 核心顺序

```text
确认前一阶段 Gate
    -> 阅读当前文档和实现
    -> 询问并检查参考源码
    -> 架构打磨与多视角独立审查
    -> 用户确认
    -> API/ABI 设计文档落地
    -> 字段级/事务级多视角复审
    -> 公共头文件声明与 ABI 测试
    -> 分层填充实现
    -> 实现后并发/集成对抗审查
    -> 自动验证与故障注入
    -> clean milestone snapshot
    -> 同步当前状态
```

不得颠倒为：

```text
先增加 syscall case/内部 struct
    -> 实现基本能运行
    -> 再猜测 rights、错误和 teardown
    -> 最后补文档
```

## 1. 阶段启动与前置 Gate

开始一个阶段时先阅读：

- `README.md`。
- `doc/status/current.md`。
- `doc/roadmap/README.md`。
- `doc/roadmap/phases.md`。
- 当前阶段涉及的专题文档和`doc/roadmap/defaults.md`。
- 前一阶段的架构、构建和发布Gate。

必须确认：

- 前一阶段的软件正确性Gate是否通过。
- 是否存在 clean、已提交版本生成的 milestone snapshot。
- 前一阶段接口属于 experimental 还是已经显式 promotion 的 stable ABI。
- 尚未完成的是实现阻断项，还是可以并行推进的硬件发布证据。
- 当前阶段的范围、明确非目标、依赖和验收条件。
- 当前工作树中的已有改动，不得覆盖或回退其他工作。

软件/QEMU Gate、milestone snapshot和正式硬件发布是三个不同边界。后续阶段是否可以与
硬件矩阵并行推进，必须在阶段文档中明确，不能用 QEMU 结果宣称真机发布，也不能默认所有真机
证据都阻塞架构开发。

ABI promotion 是第四个独立边界。milestone snapshot 只归档某个 clean commit 的 artifact 和证据；
即使 snapshot 已存在，也不能据此宣称 syscall、descriptor 或 runtime API 已稳定。

退出条件：

- 前置正确性 Gate 已闭合。
- 未完成发布边界已明确记录。
- 当前阶段不依赖尚未定义的上一阶段行为。
- 建立了可追踪的设计、API、实现和验证任务列表。

## 2. 架构打磨与参考实现

### 2.1 先理解 Zero

在参考其他系统前，先检查 Zero 当前：

- 对象和 capability 模型。
- 状态机、ownership 和 teardown。
- 锁序、执行上下文和可阻塞边界。
- syscall/wire ABI 约定。
- quota、bounded work 和 deferred cleanup。
- 已有原型、测试、故障注入点和历史失效模式。

不得因为当前存在内部原型，就默认它适合成为用户 ABI。原型若缺少 process owner、rights、quota、
稳定 identity 或 teardown，只能作为机制实验输入。

### 2.2 使用流程时询问 Linux 源码路径

每次进入需要 Linux 实现对照的架构打磨阶段，执行者必须主动询问用户：

> 请提供本机要参考的 Linux 内核源码绝对路径；如果当前没有本地源码，请明确是否仅基于
> Zero 当前文档和实现继续。

该路径在使用流程时询问，不在本文中假设固定位置。获得路径后：

1. 验证目录存在并识别源码版本或 commit。
2. 只读取与本次问题直接相关的实现和文档。
3. 记录参考文件、关键函数、状态机和同步机制。
4. 区分 Linux 内部机制、Linux 用户 ABI 和 POSIX 兼容策略。
5. 根据 Zero 的 capability、kobject、固定 ABI、quota 和锁序重新设计，不机械复制结构。

许可证边界是强制要求：在所有情况下，严禁将 Linux 内核或其他 GPL 项目的代码、注释、测试或
可识别实现片段直接复制或近似改写到 Zero。参考源码仅用于理解设计思路、状态机、同步问题和 API
形态；Zero 的接口、数据结构、算法表达、命名、注释和测试必须基于本项目约束独立设计和实现。
如果无法清楚证明某段实现是独立表达，应停止使用该参考细节，回到公开规范和 Zero 自身不变量
重新推导。subagent 任务也必须显式携带这一限制。

如果用户没有本地 Linux 源码，必须明确采用的替代输入，例如 Zero 当前文档、公开规范或其他经
用户批准的源码；不能假装已经完成 Linux 实现对照。

常见参考区域包括：

```text
kernel/sched/
kernel/time/
kernel/futex/
kernel/locking/
ipc/
mm/
include/linux/wait.h
include/linux/uaccess.h
arch/x86/include/asm/uaccess*.h
```

实际使用哪些目录由当前阶段决定，不要求每次读取全部内容。

### 2.3 多视角独立审查

高风险设计和实现不能只由提出方案或编写代码的同一上下文自证正确。进入用户确认、冻结公共头文件或关闭
阶段Gate前，应按风险启动多个彼此独立的审查身份。这里的“独立”要求审查者从原始文档、代码和测试建立
自己的判断，而不是先读取主实现者的结论再改写；可使用fresh-context subagent、不同维护者或其他明确隔离的
review session。

必须进行多视角审查的情况：

- 新增或重置用户ABI、syscall、capability-visible object、wire schema或持久化格式。
- 新增跨table/process的transaction、unknown-commit防护、reservation、escrow或publication primitive。
- 修改close/revoke/process death、last-reference、deferred cleanup或硬件quiesce语义。
- 修改全局锁序、remote ACK、IRQ/TLB/DMA协议或其他难以由普通压力测试覆盖的并发窗口。
- 一个机制将由两个以上不同子系统或真实消费者复用。
- 设计review中已经出现相互冲突的解释，或实现反馈要求改变已冻结契约。

最低角色组合按阶段选择，不能让多个审查者都只做相同的代码风格检查：

```text
架构/ABI冻结前：
    普通消费者/可理解性审查者
    契约与安全批判者
    现有实现可行性审查者

并发机制实现后：
    实现正确性审查者
    并发/生命周期攻击者
    调用方与集成审查者

Gate关闭前：
    测试充分性与fault-injection审查者
    artifact/build/release边界审查者
```

小型、局部且不改变上述边界的bug fix可以缩减为一个独立批判审查者；ABI、transaction、revoke或跨CPU协议
不得省略至少三个互补视角。角色数量不是目标，覆盖不同失败模型才是目标。

主协调者给每个审查者的输入必须包含：

- 原始目标、范围、非目标和当前成熟度，不把推荐结论写成既定事实。
- 要读取的事实源、相关实现和允许使用的外部参考。
- 明确的攻击面，例如unknown commit、ABA、copy fault、owner death、quota、lock inversion或artifact泄漏。
- 只读审查还是允许修改；默认审查阶段只读，避免审查者通过改代码掩盖finding。
- 要求返回按严重度排序、带文件/行号或符号引用的具体finding，以及最小修复方向。
- 若使用GPL等外部参考源码，携带2.2节的独立表达和许可证限制。

独立性规则：

- 审查者不得以另一审查者的总结代替原始文件检查。
- 主实现者不能把自己的第二次阅读计作独立视角。
- 多个subagent若使用同一类型，也必须给出不同角色、攻击面和成功条件；简单复制同一prompt不增加证据。
- 审查者不得自行宣称Phase或promotion Gate通过，只能报告其范围内的findings和残余风险。
- 负面结论同样必须保留：没有finding时要写明读取范围、未运行测试和仍可能遗漏的风险。

主协调者必须建立finding处置记录。每项finding只能进入以下状态之一：

```text
ACCEPTED   已修改文档、代码或测试，并记录验证
DEFERRED   明确不属于当前epoch/阶段，记录安全边界和重新打开条件
REJECTED   以代码、规范或测试证据说明报告为何不成立
DUPLICATE  指向已存在且仍有效的finding
```

不能仅写“已吸收review”。P0/P1 finding、影响ABI layout/线性化点的finding和审查者之间的实质分歧，必须在修改后
由原审查者或新的fresh-context审查者定向复审。若修复改变公共契约、状态机或锁序，应重新执行受影响阶段的
完整角色组合，而不是只检查diff。

多视角审查退出条件：

- 所有阻断finding均有可追踪处置，未解决项已明确阻止冻结或被安全地defer。
- 不同审查身份对成功线性化点、ownership、terminal result和错误交付没有互相矛盾的解释。
- 修复后的文档、header、实现和测试使用同一契约。
- review不能替代自动Gate；已接受finding尽可能转化为static assertion、host test、fault injection或artifact check。

### 2.4 架构输出

架构打磨至少输出：

- 问题定义和适用范围。
- 明确不决定的内容。
- 当前代码和已确认文档约束。
- 参考实现采用的机制及不采用的兼容语义。
- 候选方案、权衡和推荐方案。
- object identity、状态机和 ownership。
- capability rights、attenuation 和 revoke 行为。
- 锁序、线性化点和禁止持锁操作。
- prepare/reserve/commit/abort 边界。
- close、revoke、shutdown、destroy 和 process death 的区别。
- deadline、cancel、failure rollback 和资源回收。
- quota、复杂度上限和 deferred work budget。
- 可自动验证的不变量和故障注入点。
- 保留的未决问题。

关键取舍必须与用户确认后才能标为 `CONFIRMED`。尚未确认的数字、编码和方案使用
`PROPOSED`，不写成当前事实。

退出条件：

- 状态、ownership 和 terminal result 没有歧义。
- 所有阻塞路径都有 wake、timeout、cancel 和 teardown 边界。
- 所有事务路径都有失败回滚。
- 所有队列、遍历、reservation 和延迟工作都有硬上限或明确预算。
- 关键设计选择已由用户确认。
- 已完成适用的多视角独立审查，阻断finding已处置。

## 3. API 与 ABI 设计文档

架构语义确认后，先新增或更新精确 API/ABI 文档，再修改公共头文件。阶段 ABI 文档应记录：

- syscall 编号和参数寄存器。
- capability-visible object type。
- rights bit、flags 和稳定 enum。
- descriptor 字段、offset、宽度、alignment 和最小尺寸。
- 输入、输出和 reserved 字段验证。
- 返回值和稳定 errno。
- quota、hard limit 和 accounting 单位。
- success 的线性化点。
- commit 前后失败语义。
- close、revoke、shutdown、timeout、cancel 和 process death 的结果。
- descriptor/version 的兼容扩展规则。
- ABI maturity、experimental epoch 或 stable promotion 状态。
- ABI static assertions 和非法参数测试矩阵。

规则：

- 已确认架构语义标为 `CONFIRMED`。
- 尚未逐项 review 的编号、bit、offset 和上限标为 `PROPOSED`。
- `PROPOSED` 数值不能进入已发布公共 ABI。
- wire layout 不直接暴露 compiler-dependent C struct、pointer、`size_t`、bitfield 或内部 enum。
- 用户可见状态编码与内部 enum ordinal 分离。
- 复杂 descriptor 使用固定宽度、单层布局，避免嵌套用户指针图。
- 已交付外部消费者、持久化数据或已承诺跨版本兼容的 syscall、字段和编码不得复用或重解释；没有外部消费者的
  experimental allocation不建立无收益的tombstone，清理全部引用后允许删除并重新分配。
- public syscall、capability-visible object type、rights bit以及独立wire/persistence schema中的opcode、
  record kind等注册型数值，必须在唯一owner header中使用命名macro或显式赋值定义；使用方不得散布
  对应raw literal。该规则不泛化到普通算法常量或硬件register bit。
- 外部可见数值不得依赖enum隐式递增、数组位置、声明顺序或“最后一项加一”推导。连续band也必须
  为每个allocation保留显式symbol和值。
- Implementation source中的精确ABI allocation literal只允许出现在owner定义和验证编码的focused exact-value
  test中；普通实现、wrapper和integration payload引用symbol。Canonical allocation文档以及明确注明来源的
  status/evidence可以同时展示symbol与值；新建或修改的allocation表必须列出symbol，避免只有裸数值。
- 清理或重置experimental allocation时，必须同时检索旧symbol和raw literal，更新dispatcher、wrapper、
  exact-value test和active文档；没有实际消费者的旧ABI、旧hook和专属测试数据应直接删除，历史追溯依赖Git history，
  不为无人使用的机制保留archive目录。
- 供C、NASM、Make、runner和Scaffold共同使用的ABI allocation、wire常量、profile值和artifact metadata必须由
  Scaffold的单一登记/生成路径导出；手写assembly数字、平行包装脚本和只服务单个测试的解析器不得进入active tree。
- 测试、数据处理和故障注入需求必须以干净的production-neutral抽象接入Scaffold；不得在production路径保留弱hook、
  legacy wrapper或仅为测试数据服务的旁路。
- experimental API 使用职责名和 epoch，不用 `_v1/_v2` 为每次内部迭代制造兼容包袱。
- 只有确需长期共存的 wire/persistence schema 才使用格式版本。
- 状态改变 syscall 必须在 commit 前保证结果可交付，不能产生 unknown-commit。

退出条件：

- 没有影响安全和可观察语义的未决问题。
- 所有输入、输出和错误都有明确规则。
- 与 roadmap 专题和 defaults 不冲突。
- ABI review checklist 通过。
- 字段级契约已由消费者、批判者和实现可行性三个互补视角复审。
- 待冻结数值已由 `PROPOSED` 改为 `CONFIRMED`。

## 4. 公共头文件声明

只有精确 API/ABI 文档完成 review 后，才修改用户可见公共头文件。尚未 promotion 的接口进入
`include/zero/experimental/`；stable 接口进入 `include/zero/`，且 stable header 不得 transitively include
experimental header。推荐顺序：

公共头文件冻结、实现完成、Gate通过和Phase退出都不应顺带触发promotion。项目仍长期处于
pre-production时，默认继续使用experimental；stable迁移必须有真实外部兼容需求、独立promotion提案和
项目负责人显式批准。

1. 稳定 errno。
2. object type 编码。
3. capability rights。
4. syscall number。
5. flags 和稳定 enum。
6. descriptor wire struct。
7. size、offset 和数值 static assertions。
8. 内核内部机制接口声明。

要求：

- wire 类型只使用固定宽度整数。
- 所有 reserved 字段必须显式存在并要求为零。
- descriptor 允许兼容尾部时，最小尺寸必须独立常量化。
- 头文件中的注释指向对应阶段 ABI 文档，不复制容易漂移的长篇语义。
- 新声明先有 host ABI tests；stable 变更确认旧 ABI 没有变化，experimental 变更确认 epoch 和全部消费者一致。
- experimental epoch 变化时同步迁移仓库内全部消费者，不增加旧 epoch forwarding wrapper。
- 编号冻结但实现尚未接入时，只能使用文档规定的稳定未实现结果，不能提供部分行为。

退出条件：

- 公共头文件逐字段匹配已确认 ABI 文档。
- ABI static assertions 和 host ABI tests 通过。
- stable syscall、rights、object type 和 descriptor 数值不变；experimental 数值变化已同步更新消费者和测试。
- 新增或清理注册型数值后，静态Gate确认唯一性、owner header定义、dispatcher覆盖和active实现source无
  未批准raw literal。历史活动文档的数值表按触及范围渐进迁移，不要求无关阶段一次性重写。
- 内部接口足以表达生命周期和事务，不要求 syscall 层绕过机制。

### 4.1 头文件冻结后的多 Subagent 并行实现

公共头文件、内部接口边界和ABI tests通过后，默认积极使用多个subagent按模块并行推进实现，
而不是由单一执行者依次完成所有相互独立的子系统。并行化用于缩短实现和验证反馈周期，但不能
绕过依赖顺序、接口 review 或统一集成责任。

本节的并行实现与2.3节的多视角审查是两个独立要求：多个subagent分别编写不同模块不自动构成独立review；
参与实现的subagent也不能单独关闭自己负责模块的批判审查。高风险共享核心应由单一owner实现，再由未参与该
核心实现的并发攻击者和集成审查者复审。

启动并行实现前，主协调者必须：

1. 根据已冻结头文件拆分模块和依赖图。
2. 为每个 subagent 指定明确目标、允许修改的文件或目录、禁止修改的共享接口和验收命令。
3. 标出共享核心文件、线性化点、锁序和跨模块不变量，由主协调者负责最终集成。
4. 将可独立进行的实现、host tests、integration tests 和文档/Gate 工作同时委派。
5. 保留一个明确的集成顺序，依赖上游机制的模块不得假设尚未完成的行为。

适合并行的工作示例：

```text
子任务A：wait registration / deadline core
子任务B：capability transaction / escrow
子任务C：memory-slice object / range mapping
子任务D：endpoint nonblocking queue / accounting
子任务E：futex key / unmap index
子任务F：host ABI/state-machine tests
子任务G：QEMU integration/fault-injection tests
```

实际拆分必须服从当前阶段的依赖。例如endpoint attachment依赖capability escrow和memory
slice；blocking endpoint 和 futex 依赖 wait/deadline core。允许 subagent 先实现不依赖部分或准备
测试，但不得通过临时私有 ABI 绕过尚未完成的上游接口。

并行协作规则：

- 已冻结的公共头文件默认只读；任何接口修改先停止受影响工作并返回 API/ABI review。
- 每个subagent拥有明确文件边界，避免同时编辑同一实现文件。
- `syscall.c`、公共 object type/rights、全局锁序、process teardown 和 aggregate test registry 等
  高频共享位置由主协调者或指定唯一 owner 修改。
- subagent不得回退、覆盖或格式化不属于其任务的现有改动。
- 每个subagent必须返回：修改文件、实现的不变量、未解决风险、执行的测试和结果。
- subagent应验证本模块，但不能自行宣称整个阶段Gate通过。
- 主协调者负责 review 所有并行结果，检查 ABI 一致性、锁序、ownership、错误映射和 teardown。
- 集成时按依赖顺序逐批合入并运行跨模块测试，不把多个未经验证的结果一次性视为完成。

如果两个模块必须共同修改同一状态机、同一 transaction commit 或同一锁保护的数据结构，不应
为了追求并行而强行拆分；应由一个owner完成核心修改，其他subagent并行编写模型测试、故障
注入、调用方适配或独立 review。

并行实现退出条件：

- 所有subagent结果已经由主协调者审查和集成。
- 没有私有接口、临时编码或重复实现偏离已冻结头文件。
- 各模块局部测试通过，跨模块 transaction、teardown 和 race tests 通过。
- 共享文件的最终修改具有单一清晰 owner，工作树中不存在未解释的冲突或重复逻辑。

## 5. 分层填充实现

实现不以向 dispatcher 添加 case 为起点，而按依赖从下向上推进：

```text
底层 identity、生命周期和同步
    -> reservation/transaction/deadline 等通用机制
    -> concrete object
    -> capability adapter
    -> syscall adapter
    -> teardown/revoke
    -> observability
```

每个可验证子阶段遵循：

1. 先实现纯机制和 nonblocking 路径。
2. 加入 allocation/quota/fault injection。
3. 验证 rollback、引用和资源计数闭合。
4. 再增加 blocking registration。
5. 再增加 deadline 和显式 cancel。
6. 最后接入 revoke、process/thread death 和 destructive teardown。
7. 每完成一个切片立即运行相应 host/QEMU tests。

实现限制：

- 不直接公开内部原型 ID 或裸指针。
- 不为未发布行为增加无具体需求的兼容层。
- 不在 ranked spinlock 下 user-copy、动态分配、阻塞或等待远端 ACK。
- 不跨 sleep 保留半完成 capability/message transaction。
- 不在 commit 后执行仍可能失败的结果交付。
- 不通过放宽 scheduler、kobject 或 lockdep assertion 掩盖竞态。
- last-put、复杂析构和无界遍历移到安全的锁外或 bounded deferred path。

### 5.1 测试代码隔离

测试代码不得直接嵌入正常业务路径或 production artifact。该约束适用于 host unit test、QEMU
integration test、fault injection、mock allocator/lock、测试 syscall、测试对象和测试数据。

允许的组织方式：

- 优先把host测试放在`unittests/`；module suites放在`src/integration/tests/`，integration实现放在
  `src/integration/`，共享framework/catalog/environment/platform/hooks声明放在`include/integration/`，
  architecture adapter放在`src/arch/<arch>/integration/`，guest images放在
  `src/arch/<arch>/bin/integration/<module>/`。具体规则见`integration-test-authoring.md`。
- 业务代码需要暴露可测试机制时，抽象稳定、通用、非测试专用的内部函数，由测试从外部调用。
- 只有无法通过正常机制测试的架构路径，才允许使用预处理开关编译 test-only 代码。
- Host-only 适配统一使用明确的 `ZERO_HOST_TEST` 或等价构建宏。
- 当前target integration personality和部分semantic seams统一由`QEMU_INTEGRATION_TEST`控制；QEMU completion
  backend也由该variant选择。这是当前构建事实，不是长期多backend边界。新增非QEMU backend前必须先拆出
  backend-neutral integration/seam capability；新增semantic seam不得继续引入`qemu_test_*`语义名称。
- fault injection hook必须由测试构建宏控制，production build中不产生代码、数据或未解析符号。

禁止：

- 在正常业务函数中保留运行时 `test_mode`、`test_backend`、mock allocator或mock lock分支。
- 通过 weak symbol、链接时同名函数或全局可变函数指针，让测试悄悄替换production算法。
- 在公共业务头文件中无条件声明`*_test_*`类型、setter、hook或测试专用状态。
- 将test syscall、test object type、test rights、test payload或test marker加入稳定用户ABI。
- 让production artifact包含integration binary、测试字符串、测试symbol、测试registration或故障注入
  分支。
- 为了host test方便而绕过真实refcount、lifecycle、lock order、transaction或teardown算法。

如果测试需要不同执行环境：

```text
same production source
    -> production compile: no test macro, only real mechanism
    -> host-test compile: ZERO_HOST_TEST, explicit test adapter enabled
    -> current target integration compile: QEMU_INTEGRATION_TEST,
       target seams plus QEMU backend enabled
    -> future backend-neutral target integration: separate integration/seam
       capability plus selected completion backend
```

Test adapter必须整组启用，不能分别探测allocator、free、lock和release hook后形成混合backend。即使
由预处理控制，测试路径也应尽量复用相同状态机和事务逻辑；适配层只替换host环境无法执行的最小
底层设施，例如特权IRQ lock指令或物理allocator。

验证要求：

- production build运行artifact test-isolation检查。
- release artifact不得有未解析test hook或test-only relocation。
- host-test和integration variant使用独立输出目录，禁止共享会并发覆盖的构建产物。
- code review必须检查新增测试符号是否被预处理边界完整包围。
- 测试结束后object/ref/page/capability/accounting仍回到基线，不能因mock路径跳过真实清理。

## 6. 验证和阶段 Gate

最低验证层次：

- ABI layout 和编码 host tests。
- 纯状态机、quota arithmetic 和 transaction host tests。
- 单 CPU integration。
- 1/2/4/8 CPU SMP integration。
- allocation、copy、reservation 和 commit fault injection。
- timeout、cancel、close、revoke、unmap 和 process death race。
- stale handle、generation 和 ABA 定向测试。
- object/ref/page/capability accounting 回到基线。
- Release 重复测试和 deterministic interleaving。
- x2APIC/xAPIC 与当前支持的固件/硬件矩阵。

优先复用`scaffold.toml`中的权威Debug/Release profile，不手工拼装“等价”QEMU命令：

- `topology` matrix覆盖TCG/KVM、CPU feature和SMP 1/2/4/8；Release过滤为TCG子集，kernel根据实际online CPU与test
  `min_cpus`自动skip不适用测试。
- `qemu-release-interleaving`覆盖确定性交错；失效AHCI injection入口已删除并明确排除。
- `qemu-release-xapic`覆盖APIC personality；relocation需按完整ImageSpec重建后才能恢复。
- `release.milestone`组合clean-tree aggregate、双production artifact-set、exact-hash smoke和receipt。

新增或移动source、header、profile、guest image或artifact时，必须检查现有source-manifest/layout Gate是否需要
同步。Makefile递归发现文件只解决编译收集，不代表architecture boundary、expected count或artifact isolation已更新。

每个 Gate 文档记录：

- tested commit 和工作树状态。
- 完整命令、工具链和关键外部依赖 hash。
- seed、CPU 数、round、executed/skipped/failures。
- watchdog、deadline 和 fault injection 配置。
- 资源基线和结束计数。
- 已知未覆盖范围。
- manifest scope，明确是否为正式硬件发布。

禁止 silent skip。未运行项目不能记录为通过；QEMU 证据不能替代对应真机证据。

退出条件：

- 阶段验收不变量都有自动证据。
- 适用的实现后并发/集成审查和Gate边界审查已完成，findings均有处置记录。
- 所有失败路径有明确结果并完成资源回收。
- clean tree 上的 aggregate Gate 通过。
- HEAD 在 Gate 前后不变。
- 生成与该 commit 对应的 milestone snapshot。
- README、`doc/status/current.md` 和阶段 Gate 已同步。
- snapshot manifest 明确记录 ABI maturity；只有完成 `doc/abi/lifecycle.md` promotion Gate 才能标为 stable。

## 7. 实现反馈和设计变更

实现发现原 API 或架构不可行时：

```text
停止扩大实现
    -> 记录可复现证据和受影响不变量
    -> 返回架构打磨
    -> 更新 PROPOSED/CONFIRMED 决策
    -> 重新执行 API/ABI review
    -> 再修改头文件和实现
```

不得：

- 让代码静默偏离文档。
- 为保持错误 API 而增加无真实消费者的兼容代码。
- 未经 review 重解释已冻结 syscall、rights、flags 或 descriptor 字段。
- 把 milestone snapshot 或 public header presence 当作 ABI promotion。
- 把当前实现限制误写成永久 ABI，或把长期目标误写成当前能力。

## 8. 文档职责

- `doc/roadmap/*.md`：长期责任边界、已确认语义、默认值和阶段依赖。
- `doc/abi/checkpoints/`：历史阶段的精确 API/ABI、数值状态和 review checklist，不自动代表 stable。
- `doc/abi/lifecycle.md`：原生 ABI 成熟度、reset、experimental namespace 和 promotion 事实源。
- `include/`：已经完成 review 并进入代码的公共 ABI 事实源。
- `doc/gates/`：当前验证规则、证据和发布边界；历史 Gate 进入 `doc/archive/gates/`。
- `doc/status/current.md`：当前事实、最近阶段验收和仍影响下一步的迁移账本；长期设计进入roadmap，已经关闭且
  不再影响当前决策的历史流水通常直接由Git history保留；只有仍需作为外部ABI、法律/发布证据或明确复现输入的材料才进入
  `doc/archive/`或ABI checkpoint。不得为了保存无人使用的旧机制而增加archive，也不得让`current.md`无限累积已失效过程记录。

发生冲突时，先区分设计、已冻结 ABI、当前实现和验证事实属于哪一层，再按 roadmap 的决策状态
和最新 Gate 修正文档；不能简单以篇幅更长或文件更旧者优先。

## KARCH-011稳定分叉流程同步候选

状态：`PROPOSED; EFFECTIVE ONLY WITH KARCH-011 FINAL CONFIRMATION`

- KARCH-011最终确认时只取代下列当前树条款及其连续句，不按模糊主题扩大范围：开篇“原生 ABI 的 experimental/stable 成熟度、破坏性
  重置、promotion 和持久化规则”；第1节“前一阶段接口属于 experimental 还是已经显式 promotion 的 stable ABI”以及从“软件/QEMU Gate、
  milestone snapshot和正式硬件发布是三个不同边界”至“ABI promotion 是第四个独立边界”的两段；第2.3节“审查者不得自行宣称Phase或
  promotion Gate通过”；第3节清单中的“稳定 enum”“稳定 errno”“ABI maturity、experimental epoch 或 stable promotion 状态”以及从
  “已交付外部消费者”至“允许删除并重新分配”的编号复用规则；第4节保留“只有精确 API/ABI 文档完成 review 后，才修改用户可见公共头文件”、
  “推荐顺序”及编号列表结构，只取代从“尚未 promotion 的接口进入”至“experimental header”的命名空间条款，以及从“公共头文件冻结”至
  “项目负责人显式批准”的成熟度条款；编号列表中的“稳定 errno”和“flags 和稳定 enum”分别替换为“显式 errno”和“flags 和显式外部编码
  enum”，要求/退出条件中的“stable 变更确认旧 ABI 没有变化”“稳定未实现结果”“stable syscall、rights、object type 和 descriptor数值
  不变”按新稳定分叉模型替换；第6节“只有完成 doc/abi/lifecycle.md promotion Gate 才能标为 stable”；
  第7节“把 milestone snapshot 或 public header
  presence 当作 ABI promotion”；第8节关于checkpoint“不自动代表 stable”和lifecycle作为“promotion事实源”的两项。其余阶段工程、审查、
  Gate和文档职责条款继续有效。
- 所有新接口始终先在实验主线完成设计、公开声明、实现和验证。建立稳定分叉时，从一个精确实验契约修订创建新的稳定身份和带不可变
  目录版本标签的基线目录；新增可观察语义创建新身份，不在同一身份下递增版本。原实验身份和公开声明不迁移、不删除，继续在实验主线演进。
- 稳定基线目录最低保存职责与接口契约、公开声明、符合性测试和发布清单。具体实现可以共享、复制、独立维护或重写；工程流程不得要求
  通过复制实现来证明稳定，也不得让实现目录决定稳定身份。
- 同一稳定基线只允许保持可观察行为不变的澄清、缺陷修复、测试加强和实现替换。新增编号、字段、功能、结果或其他可观察语义必须创建
  新的稳定基线；无法安全保持旧语义时执行安全撤回。
- 实验编号、权限位或对象类型只有在审计证明不存在稳定基线、治理偏差、仓库外分发或独立升级消费方和持久数据，且旧构建工件与进程会被
  接口纪元验证拒绝时才能复用；证明缺失时永久占位或分配新编号，不能只依据“没有外部消费者”。
- 阶段退出、公共头文件冻结、验证关卡通过和里程碑快照都不会自动建立稳定分叉。只有`doc/abi/lifecycle.md`中的独立稳定分叉记录及维护者
  批准才能建立兼容义务。
