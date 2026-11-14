# 工程代码与文档审查规范

本文用于指导 Zero 在提交、合并或发布一组代码与文档改动前的 review 和优化工作。
目标不是追求表面统一，而是在不牺牲正确性的前提下，让项目保持易学、架构清晰、
性能合理。

## 一、审查目标

按以下优先级判断改动质量：

1. **易学**：只有一些裸机基础的读者能否建立正确的心智模型。
2. **架构清晰**：职责、依赖、所有权、状态机和并发协议是否明确。
3. **性能合理**：不存在明显浪费，但不为微小收益破坏可读性和正确性。

审查不只检查“代码能不能运行”，还要检查：

- 正确行为是否容易从代码中验证。
- 错误路径是否和正常路径一样清楚。
- 文档是否描述当前实现，而不是更早版本或未来规划。
- 注释是否解释了必要原因，而不是重复代码。

对于ABI、transaction、revoke、跨CPU协议和硬件ownership等高风险改动，review必须遵循
`phase-workflow.md`的多视角独立审查流程。并行写代码不等于独立review；提出方案或实现核心机制的上下文不能
单独证明自己的设计完整。

Review还必须检查前提本身是否正确，不能只判断实现是否服从现有文档。维护者和AI都可能误判、钻牛角尖或因
经验边界遗漏现实约束；审查者应敢于用源码、反例和运行证据反驳任何一方。多个AI context的一致意见只属于辅助
技术输入，不能代替维护者对关键取舍的可质疑理解，也不能自行建立项目authority。

测试实现不得穿插在普通业务控制流中。优先把测试逻辑放入独立测试文件或独立 helper；只有
必须命中特定提交窗口的注入点可以留在业务函数中，而且调用点和 helper 都必须由测试专用
预处理条件包围，保证普通构建不包含测试分支、符号、字符串或测试 payload。

## 二、推荐审查顺序

### 0. 分配互补审查身份

开始高风险review前先分配角色和攻击面，避免所有审查者沿同一happy path重复阅读。常用身份：

| 身份 | 主要问题 |
|---|---|
| 普通消费者/学习者 | 调用流程能否在不猜kernel内部编排的情况下理解和正确使用 |
| ABI/契约审查者 | layout、framing、unknown input/output、errno、version/epoch和兼容边界是否唯一 |
| 安全批判者 | authority是否可扩大、伪造、重放、越权transfer，失败是否fail-open |
| 并发/生命周期攻击者 | close/revoke/death/timeout与commit、last-ref、callback、cleanup是否产生UAF、ABA或死锁 |
| 实现可行性审查者 | 当前primitive、锁序、quota和object model能否实现文档承诺，是否隐藏第二线性化点 |
| 调用方/集成审查者 | 两个不同消费者是否得到相同契约，是否需要私有rollback或绕过公共API |
| 测试审查者 | 每个危险窗口是否有确定性oracle、fault injection和资源基线，而非只靠长压测 |
| Artifact/发布审查者 | experimental/test/service代码是否泄漏production，Gate是否验证了实际启动artifact |

每次不要求使用全部身份，但必须覆盖本次风险。审查请求应要求finding优先、严重度、精确引用、最小修复和残余
风险；不得只要求“总结设计”或“看看有没有问题”。

独立审查结果由主协调者统一去重和处置。报告可能漏读或误判，必须回到代码和事实源验证；同样，主协调者不能
因为实现已经通过测试就无证据驳回契约finding。处置状态使用`ACCEPTED/DEFERRED/REJECTED/DUPLICATE`，阻断项
修复后执行定向复审。

### 1. 先确定改动边界

- 阅读改动文件及其直接调用者、被调用者和公共头文件。
- 区分本次改动与工作区中已有的无关修改，不覆盖或顺手重写无关代码。
- 涉及生命周期时，沿 create、install、lookup、close、exit、release 全链路检查。
- 涉及并发时，列出共享状态、保护锁、原子变量和 CPU 间发布顺序。

### 2. 不看 learning 文档阅读一次源码

以只有裸机基础的学生视角检查：

- 文件开头能否看出职责和主要不变量。
- 公共头文件能否说明 API 的输入、输出和所有权。
- 状态转换能否从枚举、函数名和控制流中理解。
- 复杂机制是否需要读者凭经验猜测。

如果实现正确但很难确认其正确性，应优先改善结构和命名，而不是用长注释掩盖。

### 2.1 检查接口归属与契约纯度

公共接口必须归属于它所表达的稳定职责，不能归属于最早的调用者、数据来源或历史fixture。Review时对每个
新增或扩散到第二个子系统的接口至少回答：

- 如果删掉当前首个调用者，这个接口仍属于当前文件和前缀吗？地址来自ACPI不等于地址可访问性属于ACPI，
  设备最初是synthetic fixture也不等于通用claim/MMIO/IRQ authority属于synthetic provider。
- 名字承诺的事实是否真的被实现验证？`mapped`必须检查当前页表presence，`in_direct_map_window`只能表达范围；
  `get`不应隐藏BAR写全1、关闭decode或bus master等硬件提交。
- 接口是否混合query、policy和commit？检查范围、改变cache type、建立mapping和发布authority应有可区分的
  名字与owner，不能用一个宽泛helper模糊副作用。
- 通用核心是否反向依赖具体provider或展示逻辑？generic device、scheduler、process等核心不应仅为诊断或
  历史fixture依赖PCI、ACPI、synthetic device实现。
- 文件归属是否让调用者包含无关头文件？PCI/显示/存储代码为了检查direct-map window而包含ACPI头文件，
  本身就是owner不匹配的信号。

发现归属错误时，先迁移最小稳定职责和唯一公共名字，再决定是否需要搬动整个实现文件。不得用兼容宏长期
保留两个名字掩盖未完成迁移；大型lifetime模块可以分阶段搬移，但新调用者必须立即依赖正确owner。

构建归属必须使用正向source group：production kernel、architecture production、kernel integration、
architecture integration、userspace guest和service分别列出自己的根。禁止先递归收集整个`src/`再用
`filter-out`排除测试或service目录；这种负向ownership会让新文件默认进入错误artifact。

模块实现默认收拢到以模块命名的目录。该目录是职责和私有实现的所有权边界，不只是文件分类：

- 模块自身的状态、存储、生命周期和通用不变量由该目录内的core实现拥有；core不得理解具体provider、
  总线、firmware、展示层或首个调用者的语义。
- 模块消费另一个模块的事实或向另一个模块投影结果时，每种交互使用独立translation unit；胶水代码归
  高层消费者或转换策略owner，不归原始数据provider。例如device graph消费PCI snapshot的转换属于
  `device_graph/pci.c`，PCI scanner不得反向依赖device graph。
- 同一模块对只能有一个明确的适配所有者。不得同时保留`A/b.c`和`B/a.c`两套相反方向的转换，也不得用
  forwarding wrapper、共享私有结构或循环include掩盖所有权不清。
- 模块目录内的交互文件可以使用本模块私有builder/API，但只能通过对方公共契约消费外部模块；不得读取
  对方internal record、保存borrowed内部指针或复制对方的validation policy。
- `core.c`不是剩余代码收容处。交互开始拥有独立状态机、authority、生命周期或多个消费者时，应提升为
  独立模块，而不是继续增加pairwise glue或引入`void *` payload、callback registry和假想plugin框架。

大型历史实现允许分阶段迁移，不要求一次性搬动全部文件。迁移顺序应先冻结依赖方向和唯一owner，再移动
胶水入口，随后拆分typed fact storage和core数据结构，最后删除旧文件、旧include和转发入口；任一阶段都
必须保持普通调用者只依赖当前正确owner。

### kernel顶层文件的归属提案

状态：归属判断已由维护者确认，搬迁按分批实施；下表记录归属依据，未实施的项在行内标注。

`src/kernel/`顶层原有21个`.c`，现已收拢至3个：`external_vector.c`、`global_state.c`、`production_init.c`。
已完成：`device_graph.c`/`device_graph_catalog.c`→`device_graph/`；`futex.c`→`wait/`；
`kobject.c`/`lifetime_anchor.c`→`object/`；`clocksource.c`/`deadline.c`→`time/`；
`meta.c`/`log.c`/`panic.c`→`debug/`；`capability.c`→`capability/`；
`syscall.c`/`syscall_descriptor.c`/`user_copy.c`/`user_output_transaction.c`→`syscall/`；
`deferred_cleanup.c`→`reaper/`；`physical_resource_registry.c`→`physres/`。
搬入`debug/`的`log.c`与`panic.c`同时更新了`Makefile`的`FATAL_CFLAGS`规则与`checkers.py`的路径引用，
两者由`check-restricted-flag`类检查交叉约束。该标志组是一个受限编译闭包，`Makefile`对10个`.o`显式设置
`$(FATAL_CFLAGS)`（= `$(filter-out -flto,$(CFLAGS)) -mgeneral-regs-only`）：
`arch/kernel/`下`intr.c.o`、`apic.c.o`、`terminal_dump.c.o`、`fatal_capture.c.o`、`boot_nonce.c.o`，
`arch/drv/`下`emergency_serial.c.o`，以及`debug/`下`panic.c.o`、`log.c.o`、`diagnostic_record.c.o`、
`formatted_message_record.c.o`。`checkers.py`逐项校验这10个object都带有该规则。

**零工具牵连（移动只需更新license-inventory路径摘要）**

| 文件 | 行数 | 建议归属 | 依据 |
|---|---|---|---|
| `kobject.c` | 156 | 新`object/` | 被55个文件引用，是全场被引用最多的基础设施；引用计数与object生命周期自成一层 |
| `lifetime_anchor.c` | 260 | 新`object/`（与kobject同层） | owner死亡回调与锚定，依赖`process.h`但不定义process |
| `deferred_cleanup.c` | 30 | 待定：`object/`或独立`reaper/` | 清理债务执行器，横跨kobject/process/sched/wait_operation/device_claim_authority；横跨多模块是它需要独立owner的证据，不是留在顶层的理由 |
| `clocksource.c` | 81 | 新`time/` | 时钟源注册与换算 |
| `deadline.c` | 226 | 新`time/` | 截止时间记账，依赖clocksource |
| `syscall_descriptor.c` | 35 | 新`syscall/` | 公共descriptor校验入口 |
| `user_copy.c` | 73 | 新`syscall/`或`mm/` | 用户内存访问原语；汇编实体在`arch/x86_64/kernel/user_copy.S` |
| `user_output_transaction.c` | 203 | 新`syscall/` | 用户输出事务；依赖paging/pmem/vmem |
| `meta.c` | 39 | `debug/`（已存在） | 构建元信息，唯一消费者是`terminal_dump.c` |
| `physical_resource_registry.c` | 545 | 待定 | 物理资源登记与租约；消费者是`device/claim*.c`（4处）与`mm/pmem.c`（2处），因此不属于device专属 |
| `production_init.c` | 171 | 待定：`boot/`或留顶层 | kernel侧bootstrap，依赖capability与clocksource |
| `global_state.c` | 12 | 留在顶层 | 启动期初始化全局链表头，没有模块归属 |

**有工具牵连（移动必须同步改工具，因此优先级更低）**

| 文件 | 行数 | 牵连 |
|---|---|---|
| `capability.c` | 2809 | `tools/scaffold/checkers.py`按路径读取 |
| `syscall.c` | 636 | 同上；且被dispatcher、`syscall_descriptor.h`、`registry_runtime.h`消费 |
| `external_vector.c` | 108 | `checkers.py`按路径读取 |
| `log.c` | 107 | `Makefile:259`为它的`.o`显式设置`FATAL_CFLAGS`，且`checkers.py`两处按路径读取 |
| `panic.c` | 71 | `Makefile:258`同样设置`FATAL_CFLAGS`，且`checkers.py`两处按路径读取 |

**判断规则**

- 归属由职责和消费者决定，不由文件大小或搬迁难度决定。
- 新建目录等于声明一个新模块owner，属于架构职责判断，需要维护者确认；把文件归入已存在目录同样改变模块边界声明，只是牵连面更小。
- `capability.c`与`kobject.c`被数十个文件引用这一事实，本身就是它们应当成为独立底层模块的证据；继续让它们留在顶层会让每个新模块看起来都"依赖kernel"。
- `log.c`/`panic.c`/`diagnostic_record.c`/`formatted_message_record.c`的`FATAL_CFLAGS`规则说明它们属于fatal C闭包（共10个`.o`，完整清单见上），搬迁必须同时更新`Makefile`与`checkers.py`，且两者必须一致。

**验证**

- 每次搬迁后`make`、`./scaffold check repository`、`./scaffold debug-matrix host-unittest`必须全绿。
- 文件移动后必须复查`search_files`全仓路径引用，递归编译通过不能证明脚本、manifest和Gate中的路径已同步。

### 通用层不得暴露架构与具体provider类型

状态：`PROPOSED`。本节登记规则与现状违反，不授权直接改实现。

**规则**

`include/kernel/`与`include/mm/`的头不得命名`include/arch/`或`include/drv/`定义的类型，也不得include它们的头。
理由：这类头是通用机制契约，一旦命名架构或具体总线类型，每个消费者都被迫了解具体实现，"core不懂provider"就只剩声明。

**补充**：`src/utils/`的实现同样不得依赖`kernel`或`arch`层。它是被所有人依赖的最底层，一旦反向依赖，分层方向就反转了。
实测`include/utils/`的10个头**全部零include**，头层保持干净；违反只出现在`src/utils/lock.c`。
反向依赖比正向暴露更难发现：它不表现为"通用头命名了具体类型"，而表现为"基础层include了上层头"。

**现状五处违反**

| 位置 | 命名了 | 该类型定义于 | 消费者 | 处置 |
|---|---|---|---|---|
| `include/kernel/device_graph.h:3-4,25,64-72` | `pci_function_fact_t`、`pci_topology_snapshot_t` | `drv/pci.h` | `arch/x86_64/acpi/acpi.c`、`device_subsystem-boundaries.md` | 已有独立提案，见`device-subsystem-boundaries.md`的"core与PCI解耦的具体形态" |
| `include/kernel/firmware/fact.h:3,25`、`relation.h:3,26` | `pci_function_fact_t`、`acpi_pci_fact_t` | `drv/pci.h`、自身 | `acpi.c`、`device_graph/firmware.c` | 见下 |
| `include/kernel/sched.h:84` | `guarded_stack_mapping_t` | `arch/x86_64/kernel/paging.h:93` | `arch/x86_64/kernel/sched.c`、`terminal_dump.c` | 见下 |
| `include/kernel/address_space.h:23` | `pgd_t` | `arch/x86_64/kernel/paging.h` | 见下 | 见下 |
| `src/utils/lock.c:11-12`（**反向**：基础层依赖上层） | `lockdep_depth`/`lockdep_held`/`LOCKDEP_MAX_HELD`、`panic` | `include/arch/x86_64/kernel/cpu.h:82,135`、`include/kernel/panic.h` | 自身 | 见下 |

**处置方向**

- `firmware`：这是`DEV-001`（uACPI迁入userspace）的前置。`firmware/fact.h`声明了以`pci_function_fact_t`为参数的validator，
  `relation.h`的构造函数也直接吃PCI类型。方向应是firmware侧只定义provider-neutral的occupant描述与provider key，
  PCI facet由pci侧adapter提供；具体形态与`device_graph`的facet提案同源，应当一起设计而不是各做一套。
- `sched`：`thread`结构体已经同时持有`stack_bottom`/`stack_top`两个`uintptr_t`通用表示，`guarded_stack_mapping_t kernel_stack`
  是额外的架构明细。可行方向是通用层只保留栈的通用归属（范围与owner），完整映射由arch侧用不透明句柄管理。
  注意该字段位于并发核心路径（线程切换、reaper），改动必须证明不引入新的生命周期或锁序问题。
- `address_space`：`pgd`字段被多个模块直接用于页表操作 —— `mm/memory/memory_object.c`、
  `kernel/address_space/address_space.c`、`arch/x86_64/kernel/sched.c`（含CR3装载）、
  `kernel/device/claim_mmio.c`、`kernel/wait/futex.c`、`kernel/syscall/user_output_transaction.c`
  （实测全仓 28 处）。解耦需要把整组`paging_*`接口抽象化。`doc/status/current.md`的"当前限制"已把这件事与resident mask、
  per-AS generation、range batching、PCID一起登记为未做，因此**不应单独修**，应作为该组工作的入口一并设计。
- `utils`反向依赖：`lock.c`有两处，性质不同。`<kernel/panic.h>`属**可接受** —— `panic()`是全层可用的终止原语，
  且`panic.h`自身正向依赖`utils/lock.h`（头层面不成环，因为`utils/lock.h`零include）。
  `<kernel/cpu.h>`是**真问题**：lockdep记账状态（`lockdep_depth`/`lockdep_held`/`LOCKDEP_MAX_HELD 16`）
  定义在arch的per-CPU结构里，而`lock.c`的文件头注释自述它是"架构无关的ranked spinlock层"。
  方向：把lockdep状态搬到utils自己拥有的存储（代价是每条锁路径多一次间接，需实测），
  或明确承认utils是kernel-aware层并写进文档。两者必须选一个。

**优先级**

1. `device_graph`（已有提案，且属于`DEV-002`）
2. `firmware`（`DEV-001`前置，与1共用同一facet设计）
3. `sched`（并发风险，需要独立证明）
4. `address_space`（成本最大，且已被登记为"当前限制"的一部分，不单独立项）
5. `utils`反向依赖（成本最小，但改动落在每条锁路径上，需先测开销）

**验证**

- 每处的完成判据都可以机检：对应的通用头不得匹配违反表中的类型名或其include路径。
- 不得以"目录已分开"或"编译通过"作为解耦完成的证据；判据是通用头不再能看到该类型。

本轮Phase 5接口审查形成以下固定流程，以后review不得只看声明名或首个调用点：

1. 静态搜索声明、定义、全部调用者、测试和文档，给每个调用者写出它真正需要的事实，例如window
   containment、当前PTE presence、identity translation、cache-type commit或authority publication。
2. 把名字拆成query、policy、hardware probe、commit和publication五类；任何`get`/`mapped`/`map`同时执行
   另一类动作都视为契约风险，必须改名或拆分。
3. 检查首次调用与后续调用是否语义不同。PCI BAR首次读取可能是破坏性sizing transaction，缓存命中只是
   query；公共契约必须同时说明两者和硬件恢复责任。
4. 检查错误owner是否留下forwarding wrapper、typedef alias、旧文件名或无关include。迁移完成的标准不是
   新API可用，而是普通调用者不再依赖旧owner；无外部兼容需求时删除旧入口。
5. 检查generic core是否通过字符串、downcast或展示逻辑识别provider。诊断细节应由provider callback提供，
   generic traversal不包含PCI、ACPI或fixture头文件。
6. 为最危险的名字误导增加反例验证。例如quarantine后UC重标必须失败，不能因为物理地址仍在bootstrap
   window内就重新创建direct-map alias。

Review结论必须区分“已迁移公共owner”“实现文件仍是历史名字”“仅保留ABI兼容名”三种状态，不能用
“已抽象”概括未完成的职责迁移。

### 3. 再对照文档

- 仓库根`../../README.md`描述当前项目能力和推荐阅读顺序；本目录`README.md`只导航工程规范。
- `doc/learning/` 只描述已经存在的实现。
- `doc/roadmap/` 描述长期决策和未来计划，必须明确其规划性质。
- `doc/engineering/` 记录开发流程和通用 review 规范。
- `doc/status/current.md` 记录实际迁移状态和验证结果。

重点核对枚举状态、API、syscall、返回值、初始化顺序、限制和测试命令。

### 4. 对照历史问题模式

`doc/status/current.md` 中已经修复的问题不是只供追溯的事故列表。每次 review 都应把与
本次改动相邻的历史失效模式重新应用到新代码，至少检查：

- 最后引用、最后 active operation 或最后 CPU residency 发布为零后，返回路径是否仍访问
  owner、对象字段或嵌入结构。
- prepare/PICK/validate 与硬件 COMMIT 之间，合法的 close、terminate、unmap、protect 或
  cancellation 是否会被误判成内核不变量损坏。
- 失败回滚是否在解锁、摘链或释放对象后继续读取 mapping、device、handler 或 descriptor。
- teardown 是否把“已发停止请求”误当成“硬件已停止”，随后释放 DMA backing、恢复 bus
  mastering、注销 IRQ 或释放 controller state。
- 跨多个原子字段的 snapshot 是否可能混合新旧状态；等待稳定 snapshot 的代码是否可能运行在
  IRQ/NMI 或被观察者自身的提交窗口中，从而等待被自己中断的执行流。
- 外部整数、offset、长度、BAR index、BDF、port 和 physical address 是否在窄化、相加、移位或
  用作索引之前完成范围和保留位验证。
- 复合硬件资源是否被误当作独立槽处理，例如 64-bit BAR 的高半、descriptor 的 continuation
  entry 或多寄存器事务的一部分。
- 测试 variant、ESP、artifact、seed、iteration 和 injection 配置是否真正隔离，日志中的配置
  是否就是实际启动的镜像配置。

历史问题已经修复不代表规则可以删除。只要相同的状态机、硬件资源或测试设施仍存在，就应把
对应模式作为回归检查项。

外部报告提出“缺少某接口、预算或检查”时，先静态搜索声明、定义和全部调用点，再决定是否
采纳。例如已经存在的`kobject_reap(size_t budget)`不能因为报告漏读而重复实现；应改为检查预算是否由
调用者正确传入、执行context是否安全。`kobject_reap()`是kobject domain primitive；普通全域cleanup caller
还应检查是否应使用`kernel_reap_deferred()`。报告结论不是代码事实源。

## 三、代码结构检查

### 函数内部按职能分段

一个函数通常按以下阶段组织，并用空行分隔：

```text
参数检查
输出参数初始化
资源准备
加锁与状态验证
提交状态变化
解锁
失败回滚或延迟清理
返回
```

不要把声明、加锁、验证、提交和清理全部黏在一起。空行表达职能边界，不需要为每个
边界增加标题注释。

### 控制流应表达真实语义

- 不可恢复的不变量破坏应 `panic`，不要把坏对象重新入队并反复重试。
- 可预期的资源不足或权限错误应返回错误，不应由底层通用组件擅自 panic。
- 不要用瞬时并发状态编写无锁断言，例如要求刚唤醒的 thread 必须仍是
  `THREAD_READY`。
- `printk` 应说明发生了什么和关键上下文，避免 `keeping current` 这类与真实路径
  不完全一致的描述。
- skip、unsupported、not-present 和 best-effort 分支也必须执行完整 cleanup。不能因为主功能
  不继续，就忽略停止硬件、撤销发布、释放临时资源或传播 cleanup failure。
- cleanup helper 返回失败时，调用者必须明确选择传播、重试、保持 ownership 或 fail-stop；
  不允许用 `(void)`、无条件成功或后续普通 cleanup 掩盖“资源仍被硬件使用”。
- 成功路径和失败路径应在相同生命周期边界保存后续所需值。若解锁后仍需要地址、长度或状态，
  必须在锁内复制稳定标量或持有有效 reference，不能继续解引用可能被并发释放的对象。

### 返回类型和错误约定

- 内核内部状态型 API 使用 `int`，成功严格返回 `0`，失败返回负 errno。
- 这类 API 的调用者使用 `ret != 0`，避免把意外的正返回值当作成功。
- syscall 成功时可能返回 64-bit handle、token 或长度，可使用 `int64_t`，以后可引入
  语义明确的 `syscall_result_t`。
- EFI API 使用 `efi_status_t`，不要用通用的 `status_t` 混淆不同返回域。
- 不返回的函数使用 `[[noreturn]] void`。
- 上层循环不得把 child probe/init/teardown 的 `-ENOMEM`、`-EFAULT`、`-ETIMEDOUT` 等错误静默
  降级为“没有设备”或整体成功。必须区分可忽略的不匹配、可恢复的单设备失败和破坏全局安全的
  fatal failure。
- `atomic_compare_exchange_weak()` 只允许在正确重试循环中使用。一次性状态转换使用 strong
  CAS，或显式处理 weak CAS 的伪失败，不能把伪失败当作状态损坏。

### 字符串与外部缓冲区

`strlen()`、`strcmp()`、`strdup()` 和 `%s` 都隐含两个前提：输入地址在扫描期间始终
可访问，并且可访问范围内一定存在 `NUL`。它们不是输入验证工具，只能用于已经证明
满足这两个前提的可信内核字符串。

- 编译期字面量、内核静态字符串和由有界 `snprintf()` 正确生成的字符串，可以使用
  传统 C 字符串 API。
- 用户、固件、ACPI、设备和文件系统数据进入内核时，优先保留“指针 + 长度”表示；
  先验证长度、溢出和可访问范围，再复制或解析。
- 结构已经提供长度字段时，不能丢弃长度后退化为 `strlen()`/`strcmp()`。相等比较应
  先比较有效长度，再对已验证范围执行 `memcmp()`。
- `strnlen()` 只能限制最多扫描多少字节，不能证明这段地址可访问；上限必须来自已经
  验证的映射、对象大小或已成功复制到内核的缓冲区。
- 用户指针不能直接传给 `strlen()`、`strcmp()`、`strdup()`、`%s` 或其他会隐式扫描
  的接口。应通过 user-copy helper 有界复制，并把“没有在上限内找到 `NUL`”作为明确
  错误处理。
- 第三方库返回字符串时，应优先使用其公开的长度字段和生命周期契约。即使当前实现
  会补 `NUL`，也不要依赖未写入公共接口的实现细节。
- 内核字符串复制 API 必须显式可失败。`strdup()`/`kstrdup()` 返回 `NULL` 后，调用者
  必须回滚或传播 `-ENOMEM`，不能把半初始化对象继续发布。
- 初始化函数内部如果需要分配字符串，应返回 `int` 或对象指针，使分配失败能够传到
  调用者；不要用 `void` 隐藏 OOM。
- `%s` 日志和诊断路径同样属于字符串读取，不能因为“只用于打印”而绕过长度和地址
  验证。对不可信数据应使用已验证副本或显式长度格式。

审查字符串调用点时，至少回答：数据来自哪里、最大长度是什么、谁保证终止、整段
地址为何可访问、复制失败由谁回滚。任何一个问题无法从 API 或局部控制流回答，都应
视为需要收紧的契约。

### 命名约定

- 名字优先表达角色，不只表达类型。
- 单锁作用域中的中断状态变量统一使用：

```c
irq_flags_t irq_flags = spinlock_acquire(&lock);
spinlock_release(&lock, irq_flags);
```

- 同一作用域同时持有多把锁时使用 `<lock>_irq_flags`：

```c
irq_flags_t state_irq_flags = spinlock_acquire(&process->state_lock);
irq_flags_t object_irq_flags = spinlock_acquire(&process->object_lock);
```

- 不通过变量遮蔽强行让多个 lock token 同名。
- 避免没有公认含义的缩写；硬件寄存器、ABI 和标准内核术语可以保留标准名称。

## 四、注释检查

### 语言

- 项目自有代码的注释以中文为主。
- syscall、thread、process、TLB、CR3、IPI、UEFI 等标准名称可以保留英文。
- 第三方代码不因项目风格做大规模翻译。

### 内容

注释优先解释：

- 为什么需要这一特殊路径。
- 哪个不变量依赖这段代码。
- 不这样处理会出现什么竞态或生命周期错误。
- 硬件或 ABI 规定来自哪里。

删除以下注释：

- 只重复下一行代码。
- 只写来源文件名。
- 已被注释掉的旧调试代码。
- 与当前实现不符的历史说明。
- 用复杂文字补救本可通过结构和命名表达的逻辑。

## 五、生命周期与所有权检查

对 process、thread、kobject、capability 和 memory object，至少检查：

- 谁创建初始 strong reference。
- 谁在成功路径接管 reference。
- lookup 返回的 operation reference 在哪里释放。
- capability 安装失败时资源如何回滚。
- 最后一个 reference 释放时 release 回调允许访问哪些对象。
- 子对象存活期间，其 owner 是否始终有效。
- `kobject_put` 顺序是否符合所有权方向。
- `lifecycle`、具体对象 state 和内存释放是否按正确顺序发布。
- 引用或 active counter 的 `1 -> 0` 是否本身就是 finalizer/reaper 的释放条件；如果是，归零前
  必须完成返回路径需要的 ownership handoff，或与 finalizer 通过同一把锁/状态事务串行。
- operation reference 是否覆盖最后一次对象访问，而不是只覆盖 PTE/entry 修改；远端 flush、
  rollback、callback 返回和日志读取都可能仍需要对象存活。
- logical close、从索引摘除、停止新 operation、等待 in-flight operation 和物理释放是否被明确
  分成不同阶段，不能由一个 bool 或一次 last-put 同时猜测完成。
- parent/table/process 销毁时，descendant authority、已返回 inspect reference、mapping 和
  deferred retire record 的 ownership 是否仍然成立。
- interrupt frame、scheduler frame 和 syscall frame 的 owner 是否唯一；退出路径不能额外构造
  一个缺失硬件字段的 ring-0 frame 来替代已经存在的外层 frame。

如果引用计数只能靠逐行心算确认，应考虑抽取清理 helper、缩短错误路径或增加契约说明。

## 六、锁与多核并发检查

### 锁规则

- 在公共头文件或实现文件头写清每把锁保护的字段。
- 写清多锁获取顺序，例如 `state_lock` 先于 `object_lock`。
- acquire 与 release 必须使用同一个 `irq_flags` token。
- 不在持有 spinlock 时执行可能长期阻塞、递归获取未知锁或进行昂贵清理的操作。
- 逻辑失效可以在锁内完成，`kfree`、`kobject_put` 等物理清理尽量移到锁外。
- 同一对象或页表不能同时由两套互不协调的锁域保护。公共 wrapper、`*_unlocked()` helper 和
  managed object API 必须写清各自适用 domain；发现裸指针 API 时应检查它是否能绕过 owner lock。
- raw/IRQ-safe lock 即使不进入 ranked lockdep，也必须记录与 allocator、driver、console 和其他
  raw lock 的顺序。不能把“lockdep 没报错”当作没有反向锁序的证明。
- 注销 handler、destroy queue 或等待 active count 归零前，要确认当前调用是否就在被等待的
  callback/handler 内；不能等待由自己返回后才会减少的计数。
- 关中断临界区不得包含大块清零、批量 allocator 调用、设备轮询或不受硬上限约束的树/链表遍历。

### 原子与发布协议

- 不只检查使用了原子操作，还要检查 acquire/release 是否与实际发布者配对。
- 汇编写入、CR3 切换和 IPI 协议必须结合目标架构内存序检查。
- 对切换窗口逐项检查旧状态、新状态和“状态尚未稳定”的标志。
- 删除看似冗余的保护条件前，必须证明所有状态转换路径都被其他条件覆盖。
- 明确实现是否依赖 x86 TSO；若依赖，应避免把它误写成架构无关保证。
- 多字段状态必须定义单一 snapshot 协议，例如 sequence generation、三态 switching marker 或
  同一把锁。分别 acquire-load 多个字段不能自动组成一致快照。
- snapshot reader 要区分普通线程观察者和 IRQ/NMI/目标 CPU 自身观察者。后者不能等待被当前
  interrupt 打断的 odd/in-progress commit 结束；安全做法通常是保守执行，而不是等待稳定。
- ACK 必须表示接收方需要完成的动作已经完成，不能在日志、cache/TLB flush、DMA stop 或状态
  落盘之前提前发布 ACK。
- sender 等待 remote ACK 时不能持有目标可能需要的 IRQ-off lock；多 sender 协议还要分析
  A 等 B、B 等 A 时本地 request 由谁 service。
- 固定 spin count 不是可移植的时间 deadline。正常运行期等待优先使用 monotonic deadline，并
  为时钟不可用的 early/fatal path 保留独立有界 fallback。
- target selection 只允许在稳定且明确不匹配时跳过 CPU/device；看到 switching、odd generation
  或前后变化时必须保守纳入。

### 提交窗口

对所有 `prepare -> publish -> commit -> finish` 协议，逐个列出窗口内允许发生的并发事件：

- 选中的 thread/process 是否可以被 terminate、suspend 或 close。
- 已验证的 RIP/RSP、mapping 或 capability 是否可以被 revoke、unmap 或降权。
- 尚未硬件提交的选择能否安全 abort，并恢复 queue、owner、reference 和 transaction stage。
- 已硬件提交但尚未 finish 的旧 stack/address space 由什么 generation 或 grace condition 保活。

合法远程操作导致 COMMIT 前提失效时，应取消或延迟提交，不能直接 panic。只有无法由协议允许的
状态组合才属于不变量损坏。

### TLB 与页表

- 区分用户低半、共享 kernel 高半和 standalone PGD 的锁域；不能把一个全局 paging lock 误写成
  所有 address space 的共同锁，也不能让 managed PGD 被另一套 wrapper lock 修改。
- PTE 修改、mapping index 更新和失败回滚必须是同一个 page-table transaction。
- shootdown 必须在释放 IRQ-off mutation lock 后执行；页表页和 backing page 只能在所需 ACK 或
  quiescence 证明完成后归还 allocator。
- reclaim batch 只代表延迟释放，不等于已经完成 TLB range batching。文档和代码必须分别说明
  PTE 摘除、remote invalidation 和物理页回收的边界。
- remote test 应证明实际 ACK 和旧 translation 失效，不能只证明 map/unmap API 返回成功。
- generation 的语义必须逐个命名：全局单调值可以只用于区分 mailbox request/ACK identity；只有
  per-address-space coherence generation 才能表达 attach 后缺代、range 合并或 PCID context 是否
  需要 full flush。不能因为变量都叫 generation，就错误要求 request identity counter 承担缺代检测。

## 七、内存管理检查

- allocator 的通用失败策略应是返回 `NULL`，由调用者决定返回错误还是 panic。
- 只有系统无法继续启动的基础资源初始化失败才应明确 panic。
- page flags 与 union 私有字段必须保持一致，转换用途时先清理旧元数据。
- helper 名称应与真实职责一致；名为 `return` 的函数不应只准备元数据并要求调用者
  再执行实际释放。
- 分配、回滚、整页归还和统计计数必须一起验证。
- 分配失败必须在每一层保持事务性：未发布的私有结构可直接释放；已经发布的 entry 必须先摘除、
  完成可见性/flush barrier，再归还 backing。
- buddy/SLUB 的 ownership flag、order、zone 和 union metadata 必须在同一 allocator 线性化点验证并
  消费，不能在锁外先修改成“看起来已释放”。
- 大对象 commit 或清零不得长时间持有 IRQ-off object lock。优先锁内取得唯一提交权，锁外分配、
  清零和失败回滚，最后锁内一次发布。
- size-to-order、page count、metadata size 和地址区间计算都要检查加法、乘法、移位和向上取整
  溢出；超过实现能力必须返回明确错误，不能不足额成功。

## 八、硬件、固件与 DMA 检查

- 固件表和设备 descriptor 必须先验证 declared length、stride、checksum、alignment、reserved
  bits 和完整 range，再读取可选字段或窄化到内部类型。
- `_ADR`、BDF、BAR、PCI config offset、SystemIO port、MMIO range 和 DMA address 必须验证目标
  位宽；不能依赖 C cast 截断非法高位。
- 64-bit BAR 等复合资源必须从定义它的起始槽统一解析。直接查询 continuation/high-half slot
  应在任何破坏性 sizing 写入前拒绝。
- DMA cleanup 顺序至少回答：谁停止 engine、如何证明 CR/FR/active bit 已静默、何时撤销 bus
  mastering、何时释放 command table/PRDT/data backing。无法证明 quiescence 时不得释放 backing。
- IRQ install/uninstall 必须包含 mask、发布 handler、unmask、阻止新 dispatch、等待已进入 handler
  返回和释放 context 的完整顺序。
- boot-only probe 也要按 runtime driver 的标准检查分配失败、部分初始化和 teardown；“启动后不再
  使用”不能替代 ownership 和硬件停止证明。

## 九、文档一致性检查

原生ABI review还必须先读取`doc/abi/lifecycle.md`，区分implementation checkpoint、validation Gate、milestone receipt、独立稳定基线
分叉和正式硬件发布。Public header presence、clean commit、`V1`名称或receipt均不能单独证明stable identity。

发布前搜索并核对：

- 所有 enum 状态是否在 learning 文档中完整出现。
- create、start、exit、reap 的实际状态转换是否一致。
- 当前 syscall 表是否与 `enum syscall_number` 一致。
- capability rights、flags 和已开放操作是否一致。
- allocator OOM 行为是否一致。
- 单线程、多线程、单映射等限制是否仍然存在。
- 示例命令、输出路径和测试目标是否仍可运行。
- 测试项数量、executed/skipped/failure 和页数必须对应当前测试表。历史结果要标为历史证据，
  新增测试后不能继续把旧计数写成当前 Gate。
- 概念结构和当前 C backend 要区分清楚，例如 `atomic_uint` 概念字段与 fixed-width + atomic helper
  实现、roadmap resident mask 与当前 CPU scan，不能让示意代码冒充 ABI 或当前布局。
- roadmap 的语义状态可以和内部提交状态使用不同名称，但必须给出明确映射，例如长期 `DYING`
  对应实现 `THREAD_EXITED`，内部 `PROCESS_FINALIZING` 仍属于不可逆 teardown；不得把内部 ordinal
  当作 ABI，也不能让两个同义状态长期并存。
- 报告声称字段需要 atomic/volatile 时，先确认它是否始终由同一 lock 保护。受锁字段不应为了
  “看起来线程安全”改成分散 atomics；文档应写清同步域和唯一无锁观察者。
- roadmap 中的 endpoint、futex、weak reference、resident mask、adaptive allocator 等未来功能要
  明确标记阶段；未实现的长期目标不能被 review 当作当前发布缺陷，也不能被 learning 文档写成
  已存在功能。
- 对内部原型要分别核对“当前是否安全”和“是否可作为用户ABI”。正式替代物完成且原型已无consumer时，
  应物理退役旧实现和专属测试，不继续维护双重事实源；不能因旧实现经过安全加固就把它升级为用户ABI。

同一文档的开头、正文和“当前限制”也必须互相一致，不能一处说尚未实现，另一处又
详细描述当前实现。

## 十、验证要求

根据改动风险依次执行：

```sh
./scaffold check repository
./scaffold build production-generic
./scaffold debug-matrix host-unittest
./scaffold debug qemu-integration
```

按改动范围增加focused和artifact验证：

```sh
./scaffold check repository
./scaffold build integration-validated --mode release --cc gcc
./scaffold build integration-validated --mode release --cc clang
./scaffold build production-generic --mode release
./scaffold debug qemu-active-device
```

Repository CheckSpec当前组合early direct map、AP fatal entry、interrupt lifecycle、integration hook/vector/layout/catalog、
VT-d capability、EFI relocator、boot environment、test manifest、public header、
production include、license inventory、shell syntax、diff和generated-source artifact等检查。每个checker只证明其声明的
窄事实；不要把幸存Gate外推为已退役checker原先尝试覆盖的全仓语义。

还应执行针对性静态检查：

```sh
git diff --check
grep -R -n "需要清理的旧名称或旧约定" src include doc
```

注意：`git diff --check` 可能报告工作区中原有的无关问题。应区分本次引入的问题和
已有修改，不擅自清理用户的无关工作。

验证结果至少记录：

- 构建是否通过。
- 单元测试是否通过。
- QEMU 集成测试是否正常由 guest 退出。
- 涉及资源生命周期时，测试前后页数或对象数是否恢复基线。
- 未执行某项测试时，说明原因和剩余风险。

### 定向竞态与错误注入

普通压力测试 PASS 不能关闭一个未被命中的窗口。发现问题时必须把触发条件转成确定性或高信号
测试，尤其包括：

- last-reference `1 -> 0` 与 finalizer/reaper 交错。
- scheduler PICK/COMMIT 与 terminate、unmap、protect 交错。
- blocked waiter 与 wake、destroy、terminate 交错。
- handler unregister 与已进入 callback 交错。
- TLB sender/receiver、odd-generation commit 和 remote ACK。
- allocator 各层分配失败、partial publication 和 rollback。
- DMA engine 无法 quiesce、timeout 和 skip-device cleanup。

测试夹具本身也要 review：不能靠持续权限抖动或无限重试制造不代表产品负载的 storm；应把
“协议 ACK 已发生”和“最终行为正确”拆成独立断言。

### 测试与产物隔离

- 当前过渡阶段，compiler、mode、personality、focused宏、ELF/EFI/ESP和日志路径必须纳入variant；seed、iterations和
  named injection selection不得重新参与预处理或形成长期variant。
- 目标架构是canonical kernel artifact加runtime manifest和userspace payload：seed、iterations、named injection selection、suite
  selection和测试数据属于runtime identity，不应改变kernel artifact。相同runtime矩阵必须校验kernel hash一致，并
  单独记录manifest/payload hash。
- 并行 runner 不能共享并覆盖 `bootx64.efi`、临时 object、manifest token 或输出日志。
- guest启动时打印的seed/canonical `inject=[...]`/test count必须与runner请求一致，必要时校验artifact hash。
- 普通 production ELF 必须拒绝 integration helper、test marker、ring3 payload 和注入字符串；只有
  明确的 test artifact Gate 可以有范围受限的例外。
- production和active integration是不同artifact personalities。分别使用`production-generic`的release validation和
  `build.integration-validated`验证；`qemu-integration`通过本身不能
  证明production artifact隔离。
- kernel/userspace service边界由`check-kernel-service-isolation`验证，不能只靠source目录名推断。
- Clean-commit milestone receipt、QEMU软件证据和正式硬件发布证据必须分开声明。

## 十一、发布前 Checklist

### 代码

- [ ] 文件职责和主要不变量清楚。
- [ ] 公共接口归属于稳定职责，而不是首个调用者、数据来源或历史fixture。
- [ ] `mapped`、`present`、`get`、`map`、`probe`等名字没有承诺实现未验证的事实或隐藏硬件提交。
- [ ] query、policy、commit和publication没有被混入一个副作用不透明的helper。
- [ ] 通用核心没有为具体ACPI/PCI/provider诊断反向依赖具体子系统。
- [ ] 已检查声明、定义、全部调用者、测试和文档，而不是根据首个调用点猜测契约。
- [ ] 首次调用和缓存命中语义不同的接口明确说明probe、restore和cache责任。
- [ ] owner迁移后没有无必要的forwarding wrapper、typedef alias、旧文件名或无关include。
- [ ] generic traversal通过provider hook扩展，不使用字符串识别后再downcast具体类型。
- [ ] 范围containment不能替代当前PTE/translation检查；quarantine/absent反例有实现或测试保护。
- [ ] 函数按职能分段，错误路径可读。
- [ ] 返回类型与错误约定正确。
- [ ] 无界字符串 API 只接收已证明可访问且以 `NUL` 终止的可信内核字符串。
- [ ] 用户、固件和设备字符串保留并校验长度，字符串复制 OOM 能传播和回滚。
- [ ] 注释以必要的中文说明为主，没有重复代码。
- [ ] 单锁变量使用 `irq_flags`，多锁变量使用明确前缀。
- [ ] acquire/release、引用获取/释放和资源回滚成对。
- [ ] 不可恢复错误与可传播错误处理方式正确。
- [ ] 没有依赖瞬时并发状态的脆弱断言。
- [ ] 日志能准确说明错误，而不是描述模糊 fallback。
- [ ] last reference/active count 归零前已完成返回路径所需的 ownership handoff。
- [ ] prepare/commit 窗口中的合法 close/terminate/unmap/protect 可安全 abort 或 defer。
- [ ] 错误路径解锁后不再访问可能失效的对象；所需标量已提前快照或由 reference 保活。
- [ ] cleanup failure 没有被忽略，DMA/IRQ/device 无法 quiesce 时不会释放仍在使用的 backing。
- [ ] 多字段 snapshot 有一致协议，IRQ/NMI 路径不会等待被自己中断的 commit。
- [ ] 外部值在窄化、索引、相加和移位前完成范围、保留位与溢出检查。
- [ ] 复合硬件资源不会从 continuation/high-half slot 被当作独立资源操作。

### 文档

- [ ] README 与当前能力一致。
- [ ] learning 文档与代码状态、API 和限制一致。
- [ ] roadmap 明确表示未来计划。
- [ ] 新概念有合适的阅读入口，但没有逐行解释代码。
- [ ] 文档内部没有前后矛盾。
- [ ] 当前测试数量和结果数字来自当前测试表，历史证据已明确标记。
- [ ] roadmap 未来功能没有混入 learning 当前实现说明。
- [ ] ABI maturity已明确，milestone receipt没有被误写为独立稳定基线分叉。
- [ ] 实验主线header/symbol/epoch与独立稳定基线目录隔离，未增加旧epoch兼容层。
- [ ] `V1/V2` 只用于确需长期共存的 wire/persistence schema，而不是内部迭代编号。

### 验证

- [ ] 普通构建通过。
- [ ] 单元测试通过。
- [ ] QEMU 集成测试通过，或明确记录未执行原因。
- [ ] `./scaffold check repository`通过；新增或移动source/layout时已同步适用的manifest/layout Gate。
- [ ] 静态搜索没有遗留旧名称和旧约定。
- [ ] 本次改动没有覆盖或清理无关工作区修改。
- [ ] 已为具体竞态、失败回滚或硬件 stuck 路径运行定向测试/注入，而非只依赖普通压力。
- [ ] test variant 和 ESP/artifact/log 路径隔离，实际启动配置与请求一致。
- [ ] production artifact 不包含测试符号、payload、marker 或注入逻辑。
- [ ] integration和production artifact使用各自权威artifact target验证。
- [ ] 高风险改动已完成互补身份的独立审查，不以并行实现代替review。
- [ ] 所有阻断finding已有`ACCEPTED/DEFERRED/REJECTED/DUPLICATE`处置和证据。
- [ ] 影响ABI、线性化点、ownership或锁序的修复已完成fresh-context定向复审。
- [ ] 已接受的review finding尽可能转化为自动测试、静态检查或artifact Gate。

## 十二、审查结论格式

最终 review 结论建议按以下顺序输出：

1. 已确认的问题，按正确性、架构、可读性排序。
2. 多视角审查身份、各自范围和finding处置表。
3. 已实施的修改及其设计理由。
4. 文档同步范围。
5. 已执行的验证和结果。
6. 尚未解决的问题、原因、重新打开条件和后续建议。

不要只写“优化了代码”或“测试通过”。结论应让下一位读者知道改了什么、为什么这样
改，以及哪些不变量已经得到验证。
