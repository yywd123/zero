# Zero 整体内核架构

状态：`ACTIVE; KARCH-001 THROUGH KARCH-012 CONFIRMED`

本文将成为Zero整体内核模型的唯一总纲。当前版本只固定讨论结构、问题边界和输入来源；除明确引用的既有
`CONFIRMED`决策外，不因本提纲创建新的架构约束。

## 文档范围

本文最终回答：

- 哪些职责必须位于kernel，哪些必须位于userspace。
- 内核中的执行上下文、权限、已建立作用、状态和生命周期如何组成一致模型。
- 各子系统如何在不建立第二事实源或隐式策略接口的前提下交互。
- 哪些架构不变量约束后续roadmap、ABI、implementation和Gate。

本文不决定syscall编号、wire layout、结构体大小、锁和数据结构、具体算法、阶段排期或测试命令。

## 待讨论领域

### 1. Kernel使命、TCB与职责边界

状态：`CONFIRMED`

本阶段只确认问题范围、核心术语、目标/非目标和总体职责模型。不在本阶段冻结具体kobject、ABI、执行上下文、
生命周期、device graph、bootstrap protocol或observability contract。

现有讨论输入：`../roadmap/principles.md`、`../roadmap/microkernel-boundary-audit.md`。

#### 问题与目标

Zero需要一个统一的内核职责准入规则，防止局部实现因性能、现有使用方或减少用户态往返而将策略、协议解释、
服务流程和第二份权威状态带回内核态。同时该规则必须允许启动建立、中断、硬件隔离、有界清理和终态证据等
无法作为普通用户态服务实现的窄机制。

目标：

- 最小化可绕过系统隔离的特权强制执行面和解析器表面。
- 使每项内核职责都能追溯到不可由非特权用户态等价执行的安全要求。
- 将普通服务、驱动、固件语义、兼容层和系统组合故障隔离在用户态。
- 允许窄的启动、硬件事实、诊断和终态机制，但不允许其演化为通用内核服务。
- 不因当前实验实现、部署时同进程组合或性能便利自动扩大长期kernel边界。

非目标：

- 不选择精确内核对象、系统调用、权限位、线格式、数据结构或算法。
- 不冻结权限/作用/撤销、进程/等待、设备图、引导和日志的详细契约。
- 不决定用户态服务必须拆成多少进程，也不把可用性要求等同于内核态职责。
- 不批准当前过渡接口或进行ABI promotion。

#### 术语提案

- **内核强制执行可信计算基**：一旦被攻破即可绕过CPU、内存、能力、中断、DMA/IOMMU或硬件所有权隔离的
  特权代码与不可变强制执行数据。
- **启动信任链**：建立初始组件身份、根策略和委托权限的组件与证据链；其中部分可以位于用户态，不自动属于
  内核强制执行可信计算基。
- **策略受信用户态**：可以选择驱动、服务、配置、布局、重启方式或用户可见结果，但仍不能绕过内核安全约束的受信组件。
- **可用性关键组件**：其失败会阻止系统继续提供目标功能，但不得因此获得修改内核权威安全事实或铸造硬件权限的能力。
- **机制**：执行或暴露必要安全属性的有界操作，不替系统选择可自由裁量的结果。
- **策略**：选择、解释、匹配、组合、重试、重启、呈现或兼容行为，默认属于用户态。
- **可信事实**：内核为权限或硬件安全验证建立的小型、有类型、有界事实，不是通用描述数据库。
- **特殊内核路径**：启动建立、硬中断、有界内部清理或不可恢复终态路径；不能承载普通服务逻辑。

#### Kernel准入测试提案

一项职责只有同时满足以下条件才允许进入kernel：

1. 它不可绕过地执行CPU、内存、能力、中断、DMA/IOMMU或硬件所有权安全约束，或者建立执行这些约束
   必需的最小可信事实。
2. 用户态无法在不失去隔离、不可绕过性或扩大等同于内核的强制执行可信计算基的情况下实现同等机制。
3. 输入和状态是小型、有类型、有界的事实、选择条件或计划，不是丰富策略语言或开放式协议解释器。
4. 成功、失败、所有者死亡、撤销和清理具有可验证且有界的内核后置条件。
5. 它不选择驱动、服务、软件包、ABI语义、重启策略、地址布局或用户可见行为。
6. 它不建立与用户态管理器/服务并行的第二份权威状态或权限数据库。
7. 它由真实内核职责和真实使用方证明，不为假想扩展预建注册表、多态后端或流程对象。

现有文档列出的调度、地址空间、IPC、能力、中断和资源隔离是该测试下的核心类别，
不是穷举清单。启动强制执行、最小可信硬件事实、有界内核诊断和仅用于终态的传输仍必须逐项
通过同一准入测试，不能作为无条件例外。

##### 准入测试与封闭清单的区别

**封闭清单**按“名称类别”决定是否允许进入内核。例如只允许调度、地址空间、IPC、能力、中断和资源隔离六类。
优点是表面简单，缺点是新机制必须被强行改名归类：终态串口究竟算中断、资源隔离还是第七类并不清楚，容易形成
“只要换个名称就合法”或“必要机制无处归类”的争论。

**七项准入测试**按“职责性质”逐项判定。候选机制必须同时通过上述七个条件，任一条件失败就不能进入内核。例如：

- 调度器执行不可绕过的CPU所有权约束，输入有界，不选择用户策略，能够通过测试。
- 仅在不可恢复终态由唯一所有者使用的有界串口传输，若不承担普通日志发布，也可以通过测试。
- 完整AML解释器需要丰富协议解析、设备语义和策略选择，会违反第2、3、5项，因此不能进入长期内核。
- 仅因“已有调用方”而保留的流程对象违反第7项，不能获得长期架构资格。

本提案推荐使用“双重约束”：七项测试负责正向准入，第二阶段再确认明确禁止清单负责封闭已知逃生口。这样既避免
封闭名称清单遗漏必要机制，也避免抽象准入测试被宽泛解释。

#### 总体职责模型提案

内核态负责：

- CPU特权切换、执行所有权、调度和地址空间隔离所需机制。
- 能力强制执行及受保护IPC/等待所需的最小原语。
- 安全用户访问/返回验证、中断投递安全和不可绕过的资源隔离。
- MMIO/PIO所有权、DMA/IOMMU约束及必要撤销屏障。
- 上述检查所需的最小启动关键事实和可信硬件事实。
- 有界内核自有诊断、仅用于终态的证据传输及有类型、有界的内部清理。

用户态负责：

- 所有普通可调度服务和驱动逻辑。
- 丰富模式、协议、清单、软件包、加载器和兼容层解释。
- 固件命名空间与语义解释、驱动/服务匹配和业务配置。
- 服务依赖、重启、降级模式、注册表呈现和系统组合。
- VFS、文件系统、块设备提供者、普通可观测性发布和调试授权策略。
- 地址布局、用户可见行为及其他可自由裁量的策略。

#### 第一阶段确认记录

第一阶段已于2026-08-16完成，确认范围仅限术语、目标/非目标和总体职责模型：

1. 采用四类信任划分：内核强制执行可信计算基、启动信任链、策略受信用户态、可用性关键组件。
2. 已确认采用“七项准入测试加第二阶段明确禁止清单”的双重约束，而不是六类名称的封闭清单。
3. 完整固件语义长期位于用户态；内核只保留启动隔离前不可缺少且通过准入测试的有界表事实和硬件强制机制。
   当前内核uACPI可以作为迁移实现保留，用户态接入、交接和故障降级由KARCH-007/KARCH-008继续设计。
4. 已确认当前实现与实验使用方不形成长期架构特权；可暂时保留以迁移，但必须重新通过架构准入。

#### 第二阶段提案：明确禁止模式

以下职责不得进入长期内核：

- 普通服务、普通驱动、文件系统、网络协议栈、固件语义解释器或兼容层业务逻辑。
- 驱动、服务、软件包、配置、ABI、地址布局、重启方式、依赖关系或用户体验选择。
- 丰富清单、配置语言、开放式协议、固件方法、兼容ABI和服务流程解释器。
- 只为扫描、提案、呈现、重试、收据、管理器流程或缓存镜像建立，且不拥有独立权限、生命周期、撤销关系、
  等待语义或硬件作用的公共内核对象。普通数据记录或用户态流程状态不属于此禁止项。
- 与用户态管理器、注册表、设备目录或服务框架并行的第二份权威状态或权限数据库。
- 普通日志发布后端、通用控制台、用户回调、普通IPC消费循环或可无界阻塞的内核工作线程。
- 依赖普通生产身份、cookie、配置字符串或运行时profile即可启用的故障注入、任意寄存器/内存修改、调试根权限、
  安全检查旁路或集成解析器。不可恢复终态由唯一所有者输出有界fatal dump属于终态证据机制，不属于测试权限。
- 仅以性能、减少用户态往返、已有实验使用方或“未来可能需要”为理由增加的特权职责。

#### 第二阶段提案：普通内核态线程与特殊路径

- 长期架构不提供承载普通子系统逻辑的可调度内核线程；普通可调度工作属于用户态进程/线程。
- 系统调用/故障期间的内核执行、硬中断、空闲上下文和内部维护上下文不是普通内核服务线程。
- 内部延后工作只能执行有类型、有界、不可无限递归、不会调用用户回调且不消费普通IPC的内核清理。
- 启动建立、硬中断、内部清理和不可恢复终态不是绕过准入测试的例外；其中每项职责仍须逐项通过七项测试。
- KARCH-002决定内部维护上下文如何调度、能否阻塞及预算，不在本决策中选择具体实现。

#### 第二阶段提案：失败与降级边界

- 策略受信用户态或可用性关键组件死亡可以导致服务不可用，但不得破坏内核权威安全事实或使内核接管其策略职责。
- Kernel只关闭新操作入口、撤销该组件持有的权限、完成必要安全屏障，并发布可观察的有界失败事实。
- 是否重启、替换、降级或终止系统由仍持有相应权限的用户态根策略决定；内核不内置服务特定恢复流程。
- 启动所需用户态服务尚未可用时，允许由已确认的最小启动闭包继续建立安全环境；该闭包的内容由KARCH-007冻结，
  不能以“启动需要”为由无限扩张内核职责。
- 无法满足安全后置条件时必须拒绝、撤销或进入不可恢复终态，不能降级为未隔离运行。

#### 第二阶段提案：术语约束

- 架构正文不使用含义模糊的“内核策略”。
- Kernel职责应明确表述为安全不变量、可信硬件事实、权限验证、所有权仲裁、世代检查、资源限制、强制执行配置或撤销后置条件。
- 现有代码标识和过渡文档中的`policy`名称不自动改变语义，但在相关专题review时必须分类并逐步更名或明确其用户态归属。

#### 第二阶段提案：跨专题边界

- KARCH-002冻结执行上下文、抢占、阻塞和内部维护工作。
- KARCH-003冻结公共内核对象准入、能力、权限、已建立作用和撤销。
- KARCH-004冻结权威状态、身份、世代和投影缓存。
- KARCH-005冻结等待、取消、死亡、清理和回收生命周期。
- KARCH-006至KARCH-010分别冻结硬件作用、启动闭包、设备/固件、服务和可观测性详细契约。
- 本决策只约束这些专题不得扩大内核职责，不替它们预先选择具体对象和协议。

#### 第二阶段提案：重评触发条件

只有出现以下情况之一，才能重开某项内核职责准入：

- 新硬件或特权级模型使现有用户态方案无法维持不可绕过的隔离。
- 可复现实证证明用户态实现无法满足明确的安全时限或硬件后置条件，而不是仅有一般性能差异。
- 威胁模型、启动信任模型或外部兼容承诺发生已确认变化。
- 已确认实现证明当前模型无法形成有界失败、撤销或清理后置条件。

重评必须重新展示威胁模型、用户态替代方案、最小特权面和失败边界；不能因已有代码或迁移成本直接保留职责。

高门槛不表示冻结未来发展。每项最终确认前必须检查可预见的硬件类型、规模增长、多架构需求、故障模型和性能上限，
并明确哪些变化由后续专题自然扩展、哪些变化需要重开整体职责准入。未来扩展优先通过有类型、有界、可版本化的机制完成，
但不得为了假想需求预建通用特权框架。

#### 第二阶段确认记录

第二阶段已于2026-08-16完成：

1. 已确认普通可调度内核线程不作为长期服务承载层，只允许后续KARCH-002定义的有界内部维护上下文。
2. 已确认禁止流程型公共内核对象、第二权威数据库、丰富解析器和普通日志/控制台后端。
3. 已确认普通生产身份不得隐式获得测试/调试特权；production fatal dump和显式debug boot的独立调试根权限不属于该禁止项。
4. 已确认用户态关键组件死亡只触发权限关闭/撤销/安全屏障和失败事实，内核不接管重启、替换或降级策略。
5. 已确认架构正文禁用“内核策略”这一模糊术语，并采用本节精确中文分类。
6. 已确认高门槛重评原则；同时要求最终确认前检查可预见扩展，保留明确重评入口而不预建通用特权框架。

#### 可预见扩展检查

- **多架构与非ACPI平台**：整体边界不依赖ACPI。架构相关的最小启动事实可以由各架构内核路径建立，完整固件语义仍由
  用户态提供者解释；具体事实类型和交接由KARCH-007/KARCH-008扩展。
- **虚拟化与机密计算**：hypervisor或可信执行环境提供的新硬件事实仍须通过准入测试；它们不能因来源可信而直接授予权限。
- **大规模CPU、内存与设备数量**：有界性可以按已确认上限、分片或世代化机制扩展，不能退化为无界内核工作流；具体伸缩模型
  由执行、状态和硬件专题冻结。
- **实时性和低延迟**：可以优化已有内核机制；只有可复现实证证明用户态方案无法满足安全时限时，才允许重开职责准入。
- **恢复与最小救援环境**：可以由受限启动闭包或用户态恢复组件承担。除非安全环境无法建立，不能把恢复策略搬入内核。
- **调试、认证和现场诊断**：通过显式调试权限、独立artifact和终态证据扩展，不允许普通production identity隐式获得特权。
- **高性能快速路径**：允许在不改变权限、所有权、失败和撤销语义的前提下优化机制；性能本身不产生新的内核职责。

这些检查保留未来扩展入口，但不提前决定后续专题的对象、协议或算法。

#### 对现有文档的采用与修正关系

- 采用`principles.md`的微内核机制边界、统一用户态执行方向和策略/安全区分。
- 将`principles.md`列出的六类内核机制解释为核心示例而非封闭清单；职责准入以本节七项测试和明确禁止清单为准。
- 采用`microkernel-boundary-audit.md`的唯一信任链、唯一事实源、窄解析器和禁止流程型内核对象方向。
- 采用`device-graph.md`的完整固件语义用户态化方向；`boot-environment.md`中把完整ACPI namespace/driver视为长期内核职责的
  表述需要在KARCH-007/KARCH-008 review时修正，当前实现记为迁移偏差。
- 现有`DEBUG_WRITE`、内核uACPI、Device workflow对象和builtin driver残留不获得长期架构特权，后续进入deviation register。
- 本决策不取代execution、capability、memory、IPC、device、services或observability专题的详细语义；它们必须在各自KARCH阶段
  review并服从本节职责边界。

#### 最终确认范围

KARCH-001已于2026-08-16获得最终确认。该确认冻结内核使命、信任分类、七项准入测试、总体职责边界、禁止模式、
失败边界、术语规则和重评门槛。它不确认KARCH-002至KARCH-011的详细模型，也不批准任何ABI或当前实现。

#### KARCH-001-R1回溯修订提案

状态：`CONFIRMED`

2026-08-17独立复审没有发现需要推翻KARCH-001职责模型的问题，但发现部分文字提前进入KARCH-003的权限/作用裁决，
或存在可被宽泛解释的边界。本修订已完成两阶段确认、最终独立复审和最终落盘确认。

##### 信任标签与准入测试适用性

- 内核强制执行可信计算基、启动信任链、策略受信用户态和可用性关键组件是四种可重叠的信任属性或角色标签，
  不是互斥且穷尽的组件分区。同一组件可以同时具有多个标签，但每项权限仍按其实际角色独立验证。
- 七项准入测试仍是同时满足的高门槛；某职责确实不存在所有者死亡、撤销、持久资源或清理事件时，可以将对应子项
  标记为不适用，但必须给出可审计理由，不能为通过测试虚构对象、owner或workflow。
- 第5项所禁止的“ABI语义”指foreign/compatibility ABI、用户态服务协议、profile和业务行为选择；kernel可以定义自身
  最小机制ABI及其不可绕过的安全验证语义。
- “有界”必须说明适用维度，例如容量、单项工作、单次量子、重试/重新入队、deadline或平台参数化拓扑上限。
  仅以“机器资源有限”不能证明有界，也不要求所有跨CPU/映射工作具有与平台规模无关的固定常数总量。
- 重评证据可以是可复现实证、可审计WCET/调度或形式分析、硬件规范保证或平台认证约束；一般吞吐差异、已有代码和
  迁移成本仍不足以扩大kernel职责。
- KARCH-001中的流程型公共对象禁止项只是必要条件，不构成公共对象准入。完整必要性测试由KARCH-003裁决。

##### 用户态所有者死亡的替代失败边界

- 用户态owner死亡后，kernel先关闭与该owner绑定的新authority使用和新effect commit入口，并发布有界死亡事实。
- 已建立作用只按KARCH-003及对应生命周期/硬件专题确认的owner、authority和revoke binding进入containment与settlement；
  不因“由该进程创建”或source capability曾位于该进程就统一追溯撤销。
- 已合法转移到其他进程、且没有绑定原owner lifetime/revoke domain的独立authority，不因原进程死亡自动递归撤销。
- 每个安全敏感作用必须具有不依赖死亡owner继续运行的kernel-owned settlement control。用户态prepare/quiesce可以优化
  正常关闭，但不能成为完成安全后置条件的必要条件。
- 是否重启、替换、降级或终止系统仍由持有相应authority的用户态根策略决定；kernel只执行已确认的安全切断、隔离、
  结算或不可恢复终态，不接管服务策略。

该修订不改变KARCH-001的微内核职责边界；它只移除对source capability、owner lifetime和established effect关系的提前冻结。
具体binding、终态和资源复用分别由KARCH-003、KARCH-005、KARCH-006和KARCH-008确认。

本修订在信任标签、七项准入测试适用性、“ABI语义”范围、“有界”维度、重评证据及用户态owner死亡后的
authority/effect边界上优先于KARCH-001原文字面表述；KARCH-001其余已确认职责模型继续有效。

KARCH-001-R1已于2026-08-17获得最终确认。

### 2. 执行上下文与异步工作

状态：`CONFIRMED`

本阶段只确认执行上下文分类、CPU/调度身份所有权、总体阻塞边界和内部维护的职责范围。不冻结队列结构、
调度算法、等待对象、硬件屏障时限、进程退出状态机或ABI。

现有讨论输入：`../roadmap/principles.md`、`../roadmap/execution.md`、`../roadmap/concurrency.md`。

#### 问题与目标

Zero需要区分“谁在执行”“借用什么栈和CPU状态”“是否具有普通线程身份”“能否阻塞”和“允许调用哪些内核接口”。
如果把所有内核态执行统称为“内核上下文”，硬中断、线程系统调用、空闲循环、回收路径和NMI会错误共享阻塞与析构规则；
如果把每类延后工作都做成线程，又会违反KARCH-001确认的用户态执行边界。

目标：

- 普通可调度执行始终只有一套进程/线程模型。
- 线程进入内核后仍保持唯一CPU、调度身份和内核恢复状态所有权。
- 每个内核接口可以依据明确上下文判断可阻塞、可重入和可执行清理范围。
- 中断、紧急路径和持锁路径不递归执行复杂析构。
- 内核安全后置条件和清理债务获得有界推进机会，但不形成普通内核服务线程。
- 用户可见异步操作与内核内部延后维护使用不同模型和术语。

非目标：

- 不创建公共“内核工作”对象或用户可提交的工作队列ABI。
- 不决定每CPU队列、全局队列、空闲协助、返回检查点或独立维护入口的具体组合。
- 不冻结进程/线程、等待、取消、撤销和清理债务的完整状态机。
- 不决定TLB、IPI、IRQ、DMA/IOMMU等硬件屏障的精确等待和失败协议。
- 不把当前`kernel_reap_deferred()`或任何现有reaper实现提升为长期架构。

#### 术语提案

- **执行上下文**：某段内核代码执行时，对CPU、栈、调度身份、可阻塞性、可重入性和允许接口的约束集合；
  它不等同于线程，也不一定是调度对象。
- **线程同步内核阶段**：普通线程通过系统调用或同步故障进入内核后，以同一线程身份和CPU所有权继续执行的阶段。
- **硬中断上下文**：由可屏蔽硬件中断、调度IPI或类似事件触发的非线程执行阶段。
- **空闲上下文**：CPU没有可运行普通线程时使用的每CPU内核执行状态，不属于进程或线程。
- **内部延后维护**：当前上下文不能安全完成时，由内核记录并在之后按预算推进的、有类型、有界的内核安全后置条件或清理步骤。
- **维护执行载体**：实际承载内部延后维护的执行位置，例如空闲路径、受控返回检查点或未来经确认的每CPU维护入口；
  它不是普通线程对象。
- **启动建立上下文**：普通调度和完整用户态服务可用前，用于建立安全运行环境的BSP/AP启动执行。
- **紧急上下文**：NMI、双重故障和机器检查等使用特殊入口并受更强限制的路径。
- **终态上下文**：内核完整性不可恢复时，由唯一所有者停止正常进展并输出有界终态证据的路径。
- **调度阻塞**：普通线程登记明确等待关系并完成`RUNNING -> BLOCKED`，之后由唯一终态事件使其恢复可运行。

“内部延后维护”描述工作职责，“维护执行载体”描述工作在哪里获得CPU时间。两者必须分开，避免把队列工作
误写成新的内核线程。

#### 顶级执行上下文提案

| 上下文 | 普通调度身份 | CPU/状态所有权 | 调度阻塞 | 主要职责 |
|---|---|---|---:|---|
| 普通线程用户阶段 | 普通线程 | 线程由单一CPU拥有 | 通过进入内核完成 | 用户代码 |
| 线程同步内核阶段 | 同一普通线程 | 保留线程及CPU所有权 | 条件允许 | 系统调用、可恢复故障、显式等待 |
| 硬中断上下文 | 非线程 | 当前CPU；不取得用户权限 | 否 | 有界确认、状态快照、完成发布、请求调度 |
| 空闲上下文 | 非线程、每CPU | 每CPU自有状态 | 否，`hlt`不是线程阻塞 | 无可运行线程时等待、提供维护机会 |
| 内部维护执行 | 非普通线程 | 明确载体和工作所有者 | 否 | 有类型、有界的安全后置条件和清理步骤 |
| 启动建立上下文 | 非普通线程 | BSP/AP及启动状态 | 不进入普通调度阻塞 | 建立安全运行环境所需最小机制 |
| 紧急/终态上下文 | 非普通线程 | 特殊入口或唯一终态所有者 | 否 | NMI/#DF/#MC、panic和终态证据 |

调度切换是线程同步内核阶段或中断出口中的受控提交事务，不单独成为普通调度对象。用户复制、持锁、内核SIMD、
关闭中断和显式不可抢占区属于“上下文限制修饰符”，不作为新的顶级上下文。

#### 总体所有权提案

- 普通线程的用户阶段和同步内核阶段共享同一调度身份、内核恢复状态和唯一CPU所有权；进入内核不会产生第二线程。
- CPU任一时刻最多拥有一个当前普通线程；线程任一时刻最多由一个CPU拥有。
- 硬中断由当前CPU执行，可以使用架构入口栈、当前线程栈或空闲栈，但不取得独立线程身份，也不继承被打断线程的用户权限。
- 空闲上下文由CPU永久拥有，不迁移、不进入普通等待队列、不拥有用户能力。
- 每个内部维护项必须具有唯一类型、逻辑所有者、来源、持久状态、最大工作量和单所有者或幂等执行规则。
- 维护执行载体只提供CPU时间，不因执行工作而获得业务权限；同一工作项不得在多个CPU并发执行，除非后续专题明确
  将其拆分为具有独立所有权的分片。

#### 总体阻塞提案

- 只有普通线程的同步内核阶段可以进入普通调度阻塞，并且必须先建立明确、唯一终态的等待登记。
- 硬中断、紧急/终态、空闲、内部维护和启动早期上下文不得进入`BLOCKED`。
- 持有自旋锁、关闭中断、活动用户复制、内核SIMD和显式不可抢占区内不得调度阻塞。
- 内部维护不得等待用户态回调、普通IPC回复、服务主动配合、自己持有锁所保护的条件或无界递归后继工作。
- 某些IPI、TLB或硬件撤销屏障可能需要有deadline的同步等待；是否允许及失败终态由KARCH-006逐类确认，
  不能据此泛化为“维护上下文可阻塞”。

#### 内部维护范围提案

内部维护不仅限于对象析构，但必须直接推进一项已通过KARCH-001准入的内核机制之安全后置条件，例如：

- 等待静默期后回收内核对象、页表、线程栈或其他内核自有资源。
- 推进有界撤销、引用释放、世代切换或已提交事务的内部完成步骤。
- 推进不依赖用户态策略的固定安全维护，例如静默期或有界元数据整理。

它不得执行普通驱动、文件系统、网络、AML、服务注册、日志发布、用户回调或普通IPC消费循环。每种工作类型仍须
单独登记生产者、所有者、队列上限、单项上限、单次执行预算、重新入队上限和失败方式。

#### 内核抢占方向提案

采用可扩展的安全点抢占模型：只有在明确满足栈、锁、用户复制、SIMD和架构提交条件的边界才允许调度切换。
后续可以增加安全点或缩小不可抢占区，但不默认允许任意内核指令位置被调度器切走。远端CPU只能请求抢占、停止或终止，
不能直接展开、迁移或丢弃另一CPU正在使用的线程内核栈。

#### 第一阶段待确认

第一阶段已于2026-08-16完成：

1. 已确认采用上述七类顶级执行上下文，并将调度提交和用户复制/持锁等视为阶段或限制修饰符。
2. 已确认线程用户阶段和同步内核阶段共享同一调度身份与CPU所有权；硬中断不继承被打断线程的用户权限。
3. 已确认只有线程同步内核阶段可以普通调度阻塞，内部维护上下文本身不进入`BLOCKED`。
4. 已确认“内部延后维护”与“维护执行载体”是两个独立概念，不冻结当前每CPU/全局队列方案。
5. 已确认内部维护可以涵盖通过准入测试的安全后置条件推进，而不只限析构，但禁止普通服务和策略逻辑。
6. 已确认采用可扩展安全点抢占，而不是任意内核指令位置的完全可抢占模型。

#### 第二阶段提案：抢占与重入

- 普通IRQ可以打断允许中断的维护执行载体；“可被中断抢占”不等于“允许同一工作或同一清理域重入”。
- 同一工作项任一时刻只能有一个执行所有者。同一清理域是否允许并行由其类型明确声明，默认禁止跨CPU并行进入。
- IRQ只能发布新债务、完成无阻塞终态竞争或设置重新调度/维护请求，不在IRQ栈上直接递归执行复杂维护。
- NMI、双重故障和机器检查不得取得普通维护所有权；终态路径只读取已提交状态，不等待维护系统推进。
- 被IRQ打断的维护步骤必须能从稳定检查点继续，或在进入不可重入区前关闭对应重入来源；不能暴露半提交权威状态。

#### 第二阶段提案：工作所有权与持久状态

每种内部维护类型必须定义：

- 生产者、逻辑所有者和允许的执行载体。
- 独立于提交者内核栈的持久状态和必要强引用/操作引用。
- 单所有者、幂等执行或可拆分分片中的一种明确并发模型。
- 单步完成、需要重新入队和永久无法完成的可区分结果。
- 成功后置条件、失败时保留的安全状态和债务可观察方式。

工作不得依赖提交线程继续存活，不得保存指向已退出线程栈的事务状态，也不得借维护载体身份绕过原对象权限检查。
精确工作状态机和取消语义由KARCH-004/KARCH-005冻结。

#### 第二阶段提案：四维预算

“有界”至少同时包含：

1. **队列容量上限**：每种债务及全局总债务均有明确上限和满载行为。
2. **单项工作上限**：一个工作项可触及的对象、页、映射、能力、CPU或硬件单元数量有上限或可分片边界。
3. **单次执行量子**：一次维护机会具有总步骤、操作或时间量子，不能给每个子域分别套同一预算后无界累加。
4. **重新入队上限**：重试次数、递归产生和未完成债务有上限、进度证据及最终失败处理。

预算耗尽时保留可恢复债务并让出CPU；不能在一次调用中强行完成，也不能通过无deadline自旋等待其他CPU释放维护所有权。
具体数值和计量单位属于实现/Gate，但四个维度不能缺失。

#### 第二阶段提案：进展保证

- 内部维护不能只依赖“未来某次CPU空闲”，因为持续有普通线程运行时会永久饥饿。
- 一旦存在必须推进的安全债务，调度器安全点、受控返回检查点或显式每CPU维护请求中至少有一种机制提供有界执行机会。
- 维护量子必须让出CPU，不能长期压制普通线程；普通线程持续繁忙也不能无限阻止维护债务推进。
- 允许按债务类型、风险和资源压力选择不同量子，但优先级不能由用户输入直接放大为无界内核执行。
- 精确承载组合由后续实现设计决定；KARCH-002只冻结“不依赖偶然空闲”和“双向不饥饿”的要求。

#### 第二阶段提案：CPU离线与工作迁移

- 主动下线是目标CPU仍可执行协议的协作过程：必须停止接收新工作，排空或受控迁移已有债务，完成必要静默/撤销屏障；
  条件未满足时阻止下线完成。
- 受迫离线表示目标CPU无法继续执行或确认。其余CPU必须停止向其分配线程和工作，关闭新引用/新操作入口，并隔离所有
  无法证明已静默的CPU本地状态。
- 可迁移工作必须具有独立持久状态，且在停止原执行所有权后，以身份/世代受控方式转交在线CPU或共享载体。
- 依赖丢失CPU活动栈、寄存器、未提交事务或本地硬件状态的工作不能伪装成已完成。相关资源在证明CPU已物理停止和全局静默前
  不得回收复用；无法证明时保持隔离，必要时升级为资源所有者失败或不可恢复终态。
- 主动或受迫离线都不得静默丢失维护债务；受迫离线允许把“无法完成”转化为有界、可观察的隔离债务，而不是等待不存在的CPU收尾。
- 具体身份、世代、队列迁移和硬件屏障由KARCH-004/KARCH-006冻结。

#### 第二阶段提案：失败与重新入队

- 重新入队必须观察到进度、外部状态变化或消耗明确重试预算；不能用重新入队包装busy wait。
- 暂时无法取得所有权时应有界退出并保留债务，不在维护入口无deadline争抢全局owner。
- 永久失败不能丢弃安全债务。工作类型必须预先定义拒绝新操作、隔离资源、升级为所有者失败或进入不可恢复终态中的
  一种安全结果；具体选择由对应生命周期/硬件专题确认。
- 维护失败事实必须有界可观察，但普通日志服务死亡不能阻止安全结果提交。

#### 第二阶段提案：启动、紧急与终态细分

- 启动建立上下文在普通调度可用前只能同步完成有界必需步骤；可延后的债务只有在不影响当前安全环境时才能转交后续维护。
- 硬中断和紧急上下文只能发布预分配、无阻塞的工作事实；队列满载不能转为无界等待。
- 不可恢复终态上下文不再创建依赖未来正常调度的维护债务，只读取已提交事实并完成有界终态处理。
- 启动闭包、NMI/IST和fatal owner的详细入口由KARCH-007/KARCH-010继续冻结。

#### 第二阶段提案：现有文档与实现关系

- 采用`defaults.md`中“有类型、有界、按预算推进”的方向，但不在架构层确认每CPU队列、全局溢出队列或特定返回路径组合。
- `concurrency.md`中“延后上下文是否可阻塞”的未决项由本节收口为不得普通调度阻塞。
- 当前主要由idle调用集中reaper、全局owner无deadline自旋、按子域重复预算和单项工作未量化均不形成长期架构事实，
  后续登记为实现偏差。
- Scheduler prepare/commit/deferred-finish、formal wait脱离syscall栈和线程栈静默后回收可作为符合方向的实现证据，
  但其具体代码结构不由本决策冻结。

#### 第二阶段提案：重评条件

只有在新架构执行级别、CPU离线模型、实时安全时限或已确认硬件后置条件无法由该模型满足时，才能重开上下文分类或
阻塞边界。普通吞吐优化可以增加安全点、量子或载体，但不能把维护变为普通内核线程或允许IRQ/终态进入调度阻塞。

#### 第二阶段待确认

第二阶段已于2026-08-16完成：

1. 已确认允许IRQ抢占维护载体，但默认禁止同一工作项和同一清理域重入。
2. 已确认每种工作必须具有唯一所有权、独立持久状态、明确重新入队/永久失败结果，且不依赖提交线程栈。
3. 已确认队列容量、单项工作、单次执行量子和重新入队四维预算。
4. 已确认维护进展不能只依赖CPU空闲，并要求维护与普通线程双向不饥饿。
5. 已确认主动下线协作排空/迁移、受迫离线关闭入口并隔离不可证明静默状态的细分模型。
6. 已确认重新入队必须有进度或预算，永久失败必须进入预定义安全结果而不能丢弃债务。
7. 已确认启动、硬中断、紧急和终态路径的债务发布限制，以及现有defaults只保留原则、不冻结具体队列方案。

#### 可预见扩展检查

- **CPU热插拔与大规模SMP**：工作所有权、迁移和四维预算允许按CPU、NUMA节点或清理域分片，但分片必须有独立身份与上限。
- **实时性**：可以增加维护安全点、保留量子和优先级类别；不能允许无界维护或任意位置抢占破坏内核栈/锁所有权。
- **独立中断栈与新异常入口**：物理栈选择可以按架构变化，七类逻辑上下文及权限/阻塞边界不变。
- **深度休眠与CPU电源状态**：进入不可执行状态前按主动下线规则处理本地债务；无法协作恢复时按受迫离线规则隔离。
- **机密计算、虚拟CPU和异构处理器**：只有能满足相同所有权、静默和失败证明的执行单元才能承载维护工作。
- **更低延迟抢占**：可以增加经证明的安全点或缩短量子；若要采用任意位置完全抢占，必须重开KARCH-002并重新证明
  栈、锁、用户复制、SIMD、架构提交和远端停止语义。

这些扩展通过细化载体、分片和预算实现，不需要预建通用内核线程或开放用户可提交的工作API。

#### 对现有文档的采用与修正关系

- 采用`principles.md`的统一用户态线程模型、内核阶段保持线程所有权、空闲/中断非线程和内部维护边界。
- 采用`execution.md`的`RUNNING`线程唯一CPU所有权及IRQ期间不产生第二线程的模型。
- 采用`defaults.md`的安全点抢占和有类型、有界、按预算维护方向；不采用其每CPU队列、全局溢出队列和具体载体组合为
  整体架构事实。
- `concurrency.md`原五类上下文表由本节七类模型细化；其中“延后上下文可否阻塞”的未决项收口为不得普通调度阻塞。
- 当前idle集中reaper、全局owner无deadline自旋、按子域重复预算和单项工作未量化进入后续偏差登记，不获得长期特权。
- 本决策不冻结formal wait、清理债务状态机、CPU世代、TLB/IPI/设备屏障和具体reaper算法；分别由KARCH-004至KARCH-006
  及实现契约继续决定。

#### 最终确认范围

KARCH-002已于2026-08-16获得最终确认。该确认冻结七类执行上下文、线程/CPU所有权、阻塞资格、内部维护职责与
载体分离、安全点抢占、重入规则、工作所有权、四维预算、双向不饥饿、CPU离线、失败/重试和特殊路径边界。
它不批准当前reaper实现、具体队列方案、等待ABI或后续KARCH模型。

#### KARCH-002-R1回溯修订提案

状态：`CONFIRMED`

2026-08-17独立复审维持七类总体上下文、阻塞边界、内部维护与普通线程分离及四维预算方向，但发现无条件
“双向不饥饿”、异常继承和“物理停止”字面要求在实时、虚拟化及多架构环境中不可满足或不完整。本修订已完成两阶段确认、
最终独立复审和最终落盘确认。

##### 条件化进展保证

- 内部维护与普通线程的双向不饥饿，在已接纳负载、已约束债务产生速率、已预留维护容量且相关执行资源健康的前提下成立。
- 会产生不可丢安全债务的effect admission必须预留最坏失败路径所需的metadata、队列和执行容量，或证明可以合并到已有
  有界债务。不能先无限接纳工作，再把不可满足的进展承诺留给reaper。
- 超出已确认负载或债务上限时，必须拒绝/回压新effect、隔离owner/resource domain或进入预定义失败终态；不能通过长期
  压制普通线程或无限增长维护债务伪装成进展。
- 平台参数化的CPU、映射或硬件目标集合可以作为单项上限，但目标snapshot必须有限且稳定，并按分片/层级推进；一次维护
  机会仍受独立总量子限制。
- 不可拒绝事件必须预先选择预留槽、合并状态位、同步完成最小安全步骤、拒绝后续effect或升级隔离/终态之一，不能在队列
  满载时静默丢弃。

##### 异常继承与紧急族

- 同步异常默认继承被打断的顶级执行上下文及其阻塞、重入、锁、用户访问和SIMD限制，不自动成为新的普通线程上下文。
- 明确的fault fixup可以在原上下文约束内恢复；无法安全恢复时只能单向升级到更严格的紧急或终态处理。
- “紧急/终态上下文”是一个共享入口限制的顶级族，至少区分可恢复紧急状态和`terminal committed`状态；后者选出唯一
  终态owner并停止正常进展，不得退回可恢复状态。
- IRQ不取得独立线程身份，也不继承用户authority；若它打断普通线程，被打断线程仍保持`RUNNING`调度状态、CPU ownership
  和内核恢复状态，直到受控scheduler commit改变所有权。

##### Owner术语、安全点与CPU fencing

- KARCH-002中的debt lifetime owner、单次execution owner和资源/effect owner是不同概念；维护执行载体不重新验证已经失效的
  source capability，也不能因此获得业务authority。创建债务时必须已取得KARCH-003要求的稳定结算关系。
- 声明实时、热插拔或远端stop能力的架构/配置必须给出可验证的最长不可抢占区、IRQ关闭、user-copy/SIMD限制区及到达安全点
  延迟；没有该证明时不得宣称相应能力，但不要求所有配置采用同一数值。
- 受迫CPU离线要求取得架构可信fencing证明：该执行单元不可能再次访问、修改或发布旧状态。物理停止、hypervisor fencing、
  coherency/power-domain隔离、可信reset或永久隔离可以在对应专题证明后满足该要求；单纯超时或失去响应不能视为fenced。
- Fencing前无法证明静默的栈、页表、CPU本地状态和维护债务继续隔离，不得回收复用；fencing后仍按世代和全局静默规则处理。

该修订不增加普通内核线程，不放宽IRQ/维护阻塞边界，也不改变安全点抢占方向。它只为既有不变量补充成立前提、异常覆盖和
多架构等价安全证明。

本修订在条件化双向进展、同步异常继承、紧急族内部单向升级、debt/execution/effect owner术语、安全点能力证明及
CPU可信fencing上优先于KARCH-002原文字面表述；KARCH-002其余七类上下文、阻塞和维护边界继续有效。

KARCH-002-R1已于2026-08-17获得最终确认。

### 3. 内核对象、能力、权限与已建立作用

状态：`CONFIRMED`

现有讨论输入：`../roadmap/capability.md`、`../roadmap/memory.md`、`../roadmap/device.md`。

#### 问题与目标

Zero需要统一公共内核对象、能力授权、一次操作引用、对象生命周期和已建立作用的关系。若这些概念混合，关闭一个handle
可能意外销毁远端作用，或撤销capability后MMIO、PIO、IRQ、DMA等硬件作用继续存在；若每个userspace workflow阶段都建立
对象，又会违反KARCH-001的内核职责边界。

目标：

- 只为必须跨操作稳定存在的内核强制身份建立公共对象，阻止workflow、扫描、提案、收据和投影缓存对象化。
- 使所有跨对象和硬件authority只能从正式capability关系产生，同时保留极窄且封闭的self intrinsic operation。
- 使rights、scope、期限、目标绑定和可转授性在委托中单调收窄，并支持跨进程递归撤销而不冻结具体树实现。
- 明确区分创建authority、在途operation、object lifetime和已建立effect，为每种effect固定owner、binding和终态。
- 使authority cutover与新effect commit原子排序，使owner死亡或revoke后kernel无需用户态配合即可完成安全containment。
- 为异步settlement、quarantine、owner transfer和unknown commit提供一致且有界的架构义务。
- 保留generation cache、分片、批量提交和合并硬件屏障等性能自由，不建立第二事实源。

非目标：

- 不冻结公共object type清单、rights bit、handle位布局、errno、syscall、wire layout或cap table数据结构。
- 不冻结对象生命周期、wait/cancel、owner death、mapping、TLB、PIO、IRQ、DMA/IOMMU的具体状态机和屏障算法。
- 不要求每个mapping、operation或内部effect record成为公共kobject。
- 不确认当前literal derivation tree、全局锁、reaper队列或Device workflow对象为长期架构。
- 不决定具体RAM mapping、session、claim和debug overlay采用哪一种binding；后续专题必须逐类确认。

#### 核心术语

- **公共内核对象**：具有内核强制执行的稳定类型和身份、必须跨操作保存且用户态通过capability引用的实体；不是所有内核
  结构体的统称。
- **能力授权实例**：内核记录的一份有类型、可衰减、可委托、可移动、可撤销的授权关系。用户handle只定位当前进程
  capability space中的持有位置，不是对象身份或全局authority identity。
- **授权血缘**：委托形成的逻辑父子和ancestor revoke关系。它冻结安全语义，不要求pointer tree、全局锁或特定存储结构。
- **授权实例标识**：在move、escrow和本地handle变化时保持稳定、且不能被旧实例ABA命中的内部identity/incarnation。
- **操作引用**：一次已通过authority检查的内核操作用于稳定对象内存和竞争结果的临时引用；它不是用户authority，不能委托。
- **创建权限**：允许建立或扩大mapping、PIO安装、IRQ binding、DMA attachment、session或其他持续关系的authority。
- **已建立作用**：操作提交后持续影响隔离、资源、执行或交互的内核强制关系。
- **作用所有者**：持有effect权威状态并负责其终止关系的对象、资源域或lifetime scope。
- **作用绑定**：effect与authority incarnation/revoke domain、owner lifetime/generation或独立lease之间明确记录的终止关系。
- **结算控制**：kernel为关闭、隔离并完成effect安全后置条件持有的内部强制执行关系；它不是第二份用户capability。

#### 公共对象严格准入

一个实体只有同时满足以下条件，才允许成为公共内核对象：

1. 必须存在跨syscall、线程或进程稳定引用的内核强制身份。
2. 该身份是执行独立authority、安全生命周期、撤销关系、终态等待/观察或hardware effect ownership所必需，而不只是
   “具有状态”“可以等待”或“需要重试”。
3. 普通不可伪造record、immutable result、现有对象上的有界operation或userspace状态无法等价表达该需求。
4. 它不表示扫描、proposal、receipt、presentation、manager workflow、重试记录或canonical state的投影缓存。
5. 它具有明确owner、终止条件、资源accounting和最坏失败边界。

未触发KARCH-001禁止项不自动通过该测试。当前`DEVICE_DISCOVERY_SCAN`、`DEVICE_CLAIM_PROPOSAL`、
`DEVICE_CLAIM_RECEIPT`等实现不因具有lifetime或waitability获得长期资格；最终保留、内部化或删除由KARCH-008和deviation
review处理。

#### Authority入口与self边界

- Capability是用户态请求创建、修改、转移、观察或撤销跨对象authority及hardware effect的唯一授权入口。
- PID/TID、debug ID、设备ID/路径、物理或虚拟地址、端口/IRQ号、cookie、签名、manifest和registry record都不能自行授权。
- 已建立的direct PIO、MMIO、IRQ和DMA effect可以由CPU/MMU/IOMMU/interrupt controller直接执行，不要求每次数据面访问重新
  lookup capability；其range、rights、target、generation和lifetime必须完全受kernel-installed state限制。
- Self identity本身不产生通用authority。无需self capability的封闭intrinsic operation只包括放弃当前执行机会、请求当前
  线程或进程自身终止，以及读取不授予authority的当前身份事实；精确终止语义由KARCH-005确认。
- Object creation、mapping、其他线程控制、capability安装/委托、service publication和任何hardware effect仍需普通target-bound
  capability。`process-self`/`thread-self`若提供，也是具有明确rights的普通capability，不是全能特殊handle。
- 同owner、domain或creator不等于self；debug、bootstrap、integration和production-root例外必须独立通过KARCH-001准入。

#### Rights、scope与逻辑授权血缘

- 每次operation从有效能力授权实例读取真实object type、rights、scope、期限、target binding、flags和revoke state；用户输入只能
  声明请求子集。
- Derive/copy创建受source ancestor revoke关系约束的新授权实例；rights、scope、期限、target binding、可转授性和资源上限
  单调不增。
- Move只改变同一授权实例的location和接收进程local handle，不创建平行authority，不改变ancestor、effect binding或owner。
- Close parent location不自动撤销已存在descendants。Revoke选定实例时覆盖其全部逻辑descendants，不影响ancestor和sibling。
- Move、escrow、owner transfer、serialization、cache或对象重建不得改变或洗白revoke ancestry；禁止reparent到更弱约束之外、
  合并lineage后取得权限并集或以新root替换旧descendant。
- Concurrent derive/revoke必须在线性化点决定新authority完整加入旧revoke domain，或不产生任何可见authority。
- 架构要求不可伪造authority incarnation和ancestor relation，但不冻结tree、epoch、domain gate或混合实现。

#### Operation reference与effect提交闸门

- Lookup与close/revoke竞争只有两个结果：operation取得稳定reference并进入已定义结算规则，或不能开始。Operation reference只
  保证对象内存和结算状态安全，不自动保证成功。
- 纯观察或不会建立持续作用的operation可以按其concrete规则完成、取消或失败。
- 会创建、扩大或迁移持续作用的operation必须在最终commit处与该事务涉及的全部cutover gate原子排序，包括source
  revoke domain、owner lifetime/generation、target lifecycle及transfer/migration gate：
  - 在全部gate cutover前把新effect原子登记为对应revoke/settlement participant后提交；或
  - 观察到任一gate已cutover并中止，不得建立或扩大effect。
- 仅在cutover前取得operation reference不授予任一相关gate切断后建立effect的资格。
- Mapping create/replace、PIO install、IRQ bind/arm、DMA map/enable、session建立、owner transfer和发布新capability的不可逆事务
  必须遵守该commit fence。
- Binding只在持续作用建立、改变或迁移时发生；已经建立的数据面不得每次访问通用lineage、执行全局effect登记或动态分配。

#### Effect owner、binding与provenance

每种持续作用在commit前必须固定：

- effect identity/incarnation或防止破坏性重试ABA的等价generation。
- 创建authority incarnation及其revoke dependency，或经后续专题确认允许脱离source revoke的明确例外。
- lifetime owner identity/generation和负责终止的authority。
- kernel-owned settlement control、accounting domain和最坏失败所需的债务容量。
- 关闭新使用入口、containment、terminal settlement和资源复用条件。

允许的总体binding类别为：

- **目标所有者持有**：effect提交后由target object/resource domain拥有，source close/revoke不追溯终止。普通RAM mapping是
  KARCH-006需要评估的候选，不因本例自动确认。
- **授权撤销域绑定**：effect持续依赖稳定authority incarnation或其revoke domain，revoke触发cutover和settlement。
- **所有者生命周期绑定**：effect绑定process、claim、service scope或其他owner generation；capability move/copy不改变owner。
- **独立effect object/lease持有**：需要独立capability、wait、观察、撤销或跨主体转移，并通过公共对象严格准入的effect。

安全敏感effect默认必须保留不可漂移的revoke/lifetime dependency；只有对应专题逐类确认后才允许脱离source revoke。
内部effect metadata不必成为公共kobject，也不消耗用户capability slot。

#### Close、revoke、shutdown、settlement与destroy

- `close`只放弃当前capability location，不递归撤销descendants，不自动shutdown对象，也不自动终止既有effect。
- `move`使旧handle失效，但不能被观察成owner death、revoke、shutdown或effect terminal。
- 需要主动关闭对象或作用时，使用显式shutdown/release/consume operation；对象可以定义“最后一个特定lifetime role消失”的
  独立规则，但任意普通handle close不能成为通用副作用触发器。
- `revoke`首先完成authority cutover：选定实例及逻辑descendants不能开始新lookup、derive、move、普通operation或effect commit。
- `shutdown`是concrete object停止活动并形成语义终态；`settlement`是既有effect完成containment和资源后置条件；`destroy`只在
  object已经安全终止、引用和债务消失后释放内存。
- Process cap-table teardown、escrow discard和普通close都是location relinquishment，不等于递归revoke；其是否触发最后role或
  owner lifetime规则必须由concrete contract明确。

#### Cutover、containment与终态

只有其已选binding被本次revoke、owner death、shutdown或migration failure触发结算的作用，才进入以下可观察语义里程碑。
已由后续专题确认脱离source revoke的作用，在source revoke时只产生authority terminal，不产生该作用的containment或settlement
terminal。

```text
CUTOVER_COMPLETE
    new lookup / derive / move / ordinary operation / effect commit closed

CONTAINED
    old owner can no longer produce the effect
    passive resource reclamation may remain

TYPED TERMINAL RECORD
    effect safety          contained or not contained
    resource disposition  none / released / retained / quarantined
    settlement outcome    success or failure + failure scope
    cleanup debt          none or remaining bounded debt
```

- 通用revoke成功不能同时模糊表示cutover和资源可复用。需要异步settlement时，必须提供稳定、可等待或可查询的terminal result。
- 具体ABI可以同步等待、返回completion或typed record，但有权observer必须无歧义判断是否提交、是否contained、是否可复用及
  是否仍有cleanup debt。
- `quarantined`是原结算operation的稳定resource disposition；后续reclaim使用新generation和独立operation，不改写旧terminal。
- 正常运行时可以通过原对象/effect incarnation、immutable record、bounded event/waitset source或caller-owned completion queue
  观察结果；只有通过公共对象严格准入时才建立completion kobject。普通revoke/settlement不默认分配新capability slot。
- 若结算升级为系统不可恢复终态，KARCH-010定义的已提交终态证据承载结果，不承诺普通查询服务继续运行。
- 破坏既有effect的异步或可重试operation必须验证expected effect incarnation，或同步给出无unknown-commit结果；裸地址、端口号
  或descriptor不能充当跨commit边界的effect identity。

#### Kernel-owned settlement control

- 每个安全敏感effect在建立时必须同时建立kernel-owned settlement control；该控制不位于将被撤销的capability subtree，
  不依赖owner继续存活，也不等待用户callback或普通IPC，并覆盖其已确认的revoke、owner death、shutdown、migration failure和
  hardware loss终止触发。
- 用户态prepare、quiesce、ack或reset可以在deadline前优化正常关闭，但不能成为完成安全后置条件的必要条件。
- Kernel必须能够按对应职责执行deny、mask、unmap、detach、reset、fence、quarantine或升级终态。无法预先建立该能力时，
  effect creation必须失败。
- Settlement control只执行已确认的安全后置条件，不选择restart、replacement、degradation或service-specific recovery策略。

#### Owner death与owner transfer

- Process teardown关闭本进程capability locations，但不自动递归撤销已合法派生给其他进程、且未绑定原owner lifetime/revoke
  domain的独立authority。
- Owner death只触发明确owner-bound的effect、lease和revoke domain；capability copy/move不自动迁移lifetime/effect owner。
- Owner transfer默认不支持。Concrete object若支持，必须由旧owner transfer authority和新owner accept authority双边授权，
  且target不能处于拒绝新关系的生命周期阶段。
- 只有cleanup debt、quota/quarantine charge和terminal observer通过有界、稳定的owner-responsibility anchor或等价间接层引用owner
  时，才允许transfer。线性化点原子切换该anchor的owner identity/generation及已预留accounting责任，不逐项扫描改写既有记录，
  也不允许可观察的no-owner或double-owner窗口。
- 与旧owner death、new owner death、revoke和shutdown竞争必须有唯一winner。未纳入同一显式migration transaction的既有effect
  保持原security/revoke/lifetime binding，原owner death仍可按该binding触发settlement。
- 需要迁移effect时使用独立、显式、commit-fenced且可结算的migration transaction；lineage revoke authority是否变化也必须明确决定。
- 所有不可逆authority/effect/owner operation必须避免unknown commit：同步结果无歧义，或提供稳定operation identity和可恢复
  terminal query。Operation identity必须绑定target/authority incarnation及规范化请求；同identity同请求返回同一结果，同identity
  不同请求稳定冲突。
- 可恢复结果在admission时预留有界状态，并由contract明确保留期限或ack释放条件、owner death处理、容量耗尽回压和过期后的
  安全语义；不得静默过期后让同一逻辑operation重复提交。
- 详细result可以在ack或期限后回收，但在已声明的防重放周期内必须保留有界coarse tombstone，或能从canonical state重建至少
  `committed/not committed`及已提交operation的terminal定位。Owner death/transfer不得使该恢复路径消失。防重放周期结束后，
  identity必须永久retire或通过新generation保证旧请求不能重新变成可提交身份。
- 组合事务可以只暴露一个top-level public identity，内部子步骤不因此各自要求用户可见identity。

#### Quarantine、accounting与失败边界

- 每类quarantine资源必须具有per-owner/accounting-domain及全局容量上限、不可伪造identity/generation和可观察原因。
- Effect admission必须分别核算可推进的settlement debt容量和可能永久占用的terminal quarantine资源容量，并在最坏失败路径
  预留必要metadata、terminal record和执行服务credit；高水位时拒绝或回压新effect。
- 共享全局资源必须具有domain quota、隔离分区、保留池或预定义类别禁用/fail-stop规则，使单一owner/domain不能消耗其他
  已接纳domain完成安全结算所需的保留容量。KARCH-002的进展可以是有界到达`quarantined`，不保证最终`released`。
- Admission不得基于“多个已接纳effect不会同时失败”的未经确认概率假设超售terminal quarantine credit。每个已接纳effect的
  最坏永久占用必须有独占credit，或由已确认故障模型证明与其他effect互斥后安全复用同一credit；无法证明时拒绝新effect。
- Owner death后quarantine债务和资源charge仍有稳定责任归属，不能成为无人承担的全局泄漏。
- Reclaim使用独立显式authority和新generation，不恢复旧owner、旧lineage或旧effect access。
- Quarantine exhaustion必须预先选择隔离owner/domain、禁用资源类别或不可恢复终态；不能按超时假设旧effect已消失并强制复用。
- Commit前失败不得留下visible child authority、半建立effect或source authority丢失。Cutover后cleanup失败不得恢复旧authority。
- 无法完成settlement时保持新入口关闭，在typed terminal record中把资源处置标为`quarantined`并记录失败范围；若局部安全
  进展无法维持则升级对应owner/domain或系统终态。仍可能生效的内存、vector、pin、IOVA、设备和metadata不得释放复用。

#### 有界撤销与性能可扩展性

- Recursive revoke的cutover线性化不得遍历全部descendants、cap table、process、cache副本、observer或已建立effect；触及的
  权威状态数量只由固定常数或admission时建立的有界revoke-domain metadata决定。
- Descendant通过有界ancestry、epoch/domain gate或等价机制观察失效。Entry detach、dependency wake、hardware containment和
  reference release属于settlement，按KARCH-002四维预算分片推进。
- 每个revoke settlement在admission时建立有上限的root debt，可拆为lineage、table、mapping、CPU-set、IRQ或IOMMU shard；
  每个shard具有identity/generation、可恢复的单调进度状态、最大触及量、进度证据和安全失败终态。
- Root debt在admission时预留或合并全部最坏路径所需的shard数量、排队metadata、terminal/quarantine record和执行服务容量。
  创建子shard必须消耗root预留的不可放大credit；全部shard共享root级总工作量上限、单次维护总量子和重新入队/失败预算。
  无法在这些上限内表达的effect不得提交。
- 同一effect、authority domain或资源关系因ancestor/descendant revoke、owner death、shutdown、migration failure或hardware loss
  同时触发结算时，必须竞争并合并到唯一settlement ownership/root debt；不得重复预留credit、重复执行shard或发布冲突terminal。
  Terminal可以记录多个触发原因，但只允许一个权威结算状态和资源处置结果。
- 任何用户数据面或内核控制路径，包括authority lookup/derive/copy/move/close/revoke、effect commit/containment/settlement、
  lifecycle shutdown、owner transfer/migration、quarantine/reclaim、observer query、terminal publication和accounting update，都不得
  取得由无关process、authority domain、device或resource domain共同争用的全局串行所有权；其算法工作量、共享状态触及范围和
  争用域由当前process、选定authority/effect及架构固定上限约束。
- 当前对象/domain内部的局部锁、原子状态和固定数量gate事务仍可使用；禁止项是让无关安全域共享单一串行owner，不是要求
  所有控制路径无锁。
- 实现可以使用generation-tagged cache、per-process/tree/NUMA/resource-domain sharding、batch capability transfer、coalesced
  TLB/IOTLB invalidation、CPU-set snapshot和DMA/IRQ batching。Positive cache hit必须有界验证权威domain gate/incarnation或等价证明；
  cutover不得依赖枚举或同步清除全部cache副本，主动shootdown只能作为settlement分片或有界优化。
- 普通路径依赖无关domain全局锁、cutover依赖descendant数量、owner transfer扫描已有cap/effect，或quarantine破坏已接纳无关domain
  的保留进展，均不符合本决策的长期实现；不能只以小规模Gate通过替代修正。

#### Public contract最低声明

所有公共对象的专题contract必须明确：

1. `close`只产生什么location效果。
2. 谁能触发生命周期终止，以及最终状态如何观察。

建立持续作用的operation或effect还必须明确：

1. Binding、source authority revoke后是否存活及其依据。
2. Containment、resource disposition、settlement outcome和cleanup debt如何观察，以及何时允许资源复用。

不可逆operation还必须明确commit/result delivery/retry规则。不适用项可以标记`N/A`并说明理由，不能为满足模板创造对象、状态或
completion。

具体errno、result record和completion object不由本决策冻结，但ABI不能把invalid input、authority denied、stale/revoked、object dead、
retryable pressure、not committed、pending settlement、released和quarantined压成无法安全补偿的单一结果。

#### 第一阶段确认记录

第一阶段已于2026-08-17完成：

1. 已确认公共对象必须证明独立稳定identity的必要性，不能只因lifetime、waitability或workflow状态获得资格。
2. 已确认capability是跨对象及hardware authority的唯一用户态授权入口，只保留极窄self intrinsic operation。
3. 已确认capability、operation reference、object lifetime和established effect显式分离。
4. 已确认每种持续作用必须显式选择owner和binding，source close/revoke没有统一追溯语义。
5. 已确认逻辑授权血缘、单调衰减和递归撤销，但不冻结literal tree实现。

#### 第二阶段确认与独立复审处置记录

第二阶段基础模型及独立复审修订已于2026-08-17完成：

1. 已确认close纯放弃、revoke cutover/effect settlement分离、capability transfer与owner transfer正交及fail-closed失败边界。
2. 已确认effect-establishing operation必须在commit点与cutover原子排序，operation reference不能授权cutover后建立新effect。
3. 已确认安全敏感effect必须预先建立kernel-owned settlement control，不依赖已撤销capability或用户owner配合。
4. 已确认`CUTOVER_COMPLETE`、`CONTAINED`及正交typed terminal record；terminal至少表达作用安全、资源处置、结算结果/失败
   范围和剩余清理债务。
5. 已确认quarantine容量、accounting、admission reserve、高水位回压和耗尽升级规则。
6. 已确认recursive revoke cutover不得依赖descendant遍历，物理摘除和硬件结算按KARCH-002预算分片。
7. 已确认极窄self allowlist、默认禁止owner transfer、双边原子adopt、分类型公共contract最低声明及unknown-commit恢复义务。
8. 已确认高频路径不随全系统对象总数增长，并允许generation cache、分片、批处理和合并屏障。
9. 后续独立复审修订中，已确认commit fence覆盖owner/target/migration gate、unknown-commit两级有界保留、root credit守恒、
   稳定owner responsibility anchor、全部数据/控制路径的无关domain全局串行禁令和quarantine保留容量。

独立复审分别覆盖架构健壮性、用户/API友好性、性能/可扩展性和KARCH-001/KARCH-002回溯一致性。复审发现的高风险项均已
回到第二阶段逐项确认，修订后的完整文本已通过最终独立复审，并于2026-08-17获得维护者最终落盘批准。

#### 对现有文档的采用与修正关系

- 采用`capability.md`的per-process capability space、handle非全局identity、rights attenuation、copy/move区分、逻辑recursive
  revoke、operation reference和close/revoke/shutdown/destroy分离方向。
- 将literal parent-pointer tree、全局derivation lock、32+32 handle、具体flags和`LIVE/CLOSING/DEAD`状态保留在roadmap/ABI/
  implementation层，不提升为本决策架构事实。
- 采用`principles.md`和`microkernel-boundary-audit.md`的capability/effect分离、唯一authority issuer、唯一事实源和流程型对象禁止；
  以本节严格公共对象准入取代“具有任一authority/lifetime/waitability即足够”的宽泛反向解释。
- 采用`memory.md`对普通RAM mapping creation authority与ongoing mapping effect的区分；具体RAM/MMIO mapping binding由KARCH-006
  逐类确认。
- 采用`device.md`对PIO/MMIO/IRQ/DMA硬件强制、claim generation和terminal revoke barrier方向；具体resource/effect object及
  containment顺序由KARCH-006/KARCH-008确认。
- 当前Device Catalog/Scan/View/Proposal/Receipt/Control/Bundle等公共对象只作为迁移实现存在，后续进入deviation review，
  不因已有consumer获得长期资格。
- `capability.md`中process death、detach/adopt、大subtree batching和hardware revoke completion未决项由本节给出总体约束，
  精确状态机继续留给KARCH-004至KARCH-006。

#### 主要替代方案及不采用原因

- 不采用close隐式递归revoke或shutdown：duplicate/move和临时location会产生不可预测远端副作用，并混淆引用与生命周期。
- 不采用cutover同步遍历全部descendants：延迟和锁范围随授权规模增长，无法满足KARCH-002预算及高频lookup隔离。
- 不采用依赖userspace owner完成安全清理：owner可能死亡或authority已撤销，无法形成不可绕过后置条件。
- 不采用所有revoke同步等待资源完全释放：硬件containment和被动回收可能需要有界异步推进，且失败必须表达quarantine。
- 不采用单一扁平terminal枚举：作用安全、资源处置、失败范围和清理债务是正交事实。
- 不采用timeout后强制复用quarantine资源：时间不能证明旧DMA、IRQ、mapping或CPU作用已经消失。
- 不采用ambient self-root或ID lookup authority：会形成capability之外的第二权限入口。
- 不采用直接改写owner pointer：无法原子迁移accounting、债务、observer和generation，也会要求扫描既有effect。

#### 假设、允许延后问题与后续专题保留裁决

- 本决策假设每个authority/effect domain可以建立明确容量和失败结果；具体数值、计量单位及平台目标规模留给implementation/Gate。
- KARCH-004决定canonical state owner、object/authority/effect identity分配与复用、generation回绕、stale/ABA和projection cache规则。
- KARCH-005决定等待、取消、death event排序、observer/result retention、shutdown/finalization及self termination精确语义。
- KARCH-006决定RAM/MMIO/PIO/IRQ/DMA逐类binding、containment步骤、TLB/IOTLB/CPU fencing屏障和资源复用证明。
- KARCH-007决定初始root authority和bootstrap capability安装。预期执行普通自管理runtime的process必须在首个thread start前
  获得所需attenuated process/thread capabilities；缺失时稳定拒绝，不回退到ambient self authority。
- KARCH-008/KARCH-009分别决定device claim/resource authority和IPC/session/peer-death具体对象及协议。
- 后续专题可以选择同步或异步结果、原对象查询或typed completion，但必须满足本节commit fence、可区分terminal、有界保留和
  公共对象严格准入，不能反向改变总体authority/effect关系。

#### 重评条件

只有出现以下情况之一，才能重开本模型：

- 新硬件或执行级别无法用capability加稳定effect binding维持不可绕过隔离。
- 已确认的跨机器或持久化authority需求无法用process-local handle和正式transfer表达。
- 可审计证据证明逻辑revoke relation无法在明确depth/domain上限内扩展，且epoch/domain gate等等价模型也不能保持递归撤销。
- 某类必要effect无法定义唯一owner、commit fence、kernel settlement control或安全terminal。
- 普通lookup/IPC/data-plane必须随全系统对象总数增长，或owner transfer必须扫描全部既有authority/effect。
- 威胁模型明确引入新的ambient authority；性能、兼容、已有ABI或迁移成本本身不足以增加例外。

#### 最终确认范围

KARCH-003已于2026-08-17获得最终确认。该确认冻结严格公共对象准入、capability/self authority边界、逻辑授权血缘、四层分离、
全部相关gate的effect commit fence、owner/binding/provenance、close/revoke/shutdown/settlement/destroy区分、cutover/containment及
typed terminal record、kernel-owned settlement control、owner transfer、unknown commit两级有界保留、quarantine/root credit
容量守恒、无关domain串行禁令和public contract最低声明。它不批准具体ABI、公共对象清单、精确状态机、硬件屏障算法、当前
derivation/reaper实现或后续KARCH决策。

### 4. 权威状态、身份与世代

状态：`CONFIRMED`

现有讨论输入：`../roadmap/microkernel-boundary-audit.md`、`../roadmap/device-graph.md`、`../roadmap/services.md`、
`../roadmap/capability.md`及当前实现证据。

#### 问题与目标

Zero需要在不建立全系统统一数据库、全局generation或全局事务协调器的前提下，明确每项安全或行为事实由谁最终裁决、
外部引用如何区分逻辑实体和具体实例，以及投影、缓存和跨服务workflow如何发现并拒绝过期证据。若只规定“使用identity和
generation”而不声明issuer、事实域和变化语义，不同子系统的同值计数会被错误比较，manager重启或slot复用也可能使旧引用
命中新实体；若为避免该问题建立全局registry、锁或snapshot，又会违反KARCH-003的无关domain串行禁令。

目标：

- 按**事实域**指定唯一规范所有者，使同一事实不能被kernel、manager、Registry和projection分别独立裁决。
- 区分名称、逻辑身份、具体实例、授权、作用、操作和调试身份，禁止以一个无类型标量承担多种职责。
- 区分incarnation/generation、epoch、revision、sequence和schema version，明确它们不能互相替代。
- 使所有跨操作保留的引用具有明确issuer、类型、作用域和复用边界，并为stale/ABA提供确定性拒绝语义。
- 允许按process、authority、device、resource、provider、Registry namespace或其他真实隔离域分片，不要求全局唯一标量或
  全局可比较顺序。
- 使投影和cache可高效使用，但所有安全提交最终回到对应规范所有者验证，不把projection提升为第二事实源。
- 明确跨事实域默认只提供有因果约束的组合流程和最终收敛，不隐式承诺全系统原子snapshot或分布式rollback。

非目标：

- 不冻结identity或counter的具体位宽、随机/单调编码、结构体layout、errno、syscall、wire schema或持久化格式。
- 不冻结每个事实域的锁、actor、RCU、MVCC、radix、hash、分片、复制或日志算法。
- 不在本项决定process/thread/object、service、device、claim、session和effect的完整状态机；KARCH-005至KARCH-009继续负责
  各自生命周期和协议。
- 不承诺所有identity跨boot稳定，也不因名称、路径、BDF、firmware handle或硬件坐标看似稳定而提升为持久身份。
- 不要求所有projection是原子snapshot；弱枚举、单事实域snapshot和历史副本可以是不同contract。
- 不把现有`debug_id`、`address_space.identity`、Device Catalog generation、Registry epoch或任何当前allocator自动提升为
  长期架构事实。

#### 候选核心术语

- **事实**：可影响安全、授权、生命周期、用户可见行为或恢复决策，且需要明确最终裁决者的命题。组合对象的不同属性可以
  属于不同事实域。
- **事实域**：由一个规范所有者以一致规则裁决的一组事实。它是语义和争用边界，不等于全系统singleton、单个进程、单张表
  或单把锁。
- **规范所有者**（canonical owner）：唯一有权接受该事实最终变更并判断当前值的kernel subsystem、对象/domain或受权
  userspace service domain。副本不能在脱离该owner验证时产生冲突事实。
- **发行者身份与发行者实例**：标识identity namespace由谁发行，以及该发行域的哪次具体存续；发行者实例是owner restart、
  replacement和旧namespace失效的权威维度。只在一个process、object或
  session内有效的引用可以从封闭上下文继承该作用域；一旦跨该边界保存或传输就必须显式或不可歧义地携带。
- **名称/查找键**：供人或policy发现逻辑实体的字符串、路径、编号或属性组合；除非另有独立authority，它不授权也不保证
  指向某个具体实例。
- **逻辑身份**：在已声明事实域和允许的replacement范围内表示“同一逻辑实体”的typed identity。
- **实例标识**（incarnation）：表示逻辑实体的一次具体存续、attachment、publication或replacement。旧实例引用不得重定向到
  新实例。
- **本地定位符**：slot、cursor或表内索引等只在封闭owner/context中定位状态的值；它不是全局对象或authority identity。
- **授权实例标识**：标识一份具体委托关系并在move/escrow/local handle变化时保持稳定。
- **撤销域标识/实例**：标识多个授权和作用共享的逻辑cutover gate；它与单个授权实例标识分离，不能用一个值含糊表示
  sibling、descendant和整个revoke domain。
- **作用标识/实例**：标识一个已建立mapping、IRQ、DMA、claim、session或其他持续作用，用于精确终止、ACK、重试和终态关联。
- **操作标识**：标识一次可幂等恢复的规范化请求，不是随机cookie、event sequence或authority。它服从KARCH-003的
  unknown-commit和terminal-query义务。
- **调试标识**：只用于日志、trace、exit/fault record和人工关联，不授予authority，不允许通用反查升级为对象引用。

版本与顺序词汇候选：

- **世代/实例世代**（generation/incarnation generation）：拒绝逻辑位置或实体被replacement/reuse后的旧引用；只在声明的
  issuer和identity作用域内比较。
- **域纪元**（epoch）：在同一发行者实例内分段projection、snapshot或event stream的typed revision namespace。Owner restart或
  replacement必须改变发行者实例，不能只重置epoch；具体contract若沿用`Registry epoch`、`boot epoch`等名称，必须明确它实际
  表示发行者实例还是流分段，并服从本节唯一语义，不能同时承担两者。
- **状态修订号**（revision）：表示同一实例的可观察事实已变化，支持read/validate/wait或cache freshness；不自动表示replacement。
- **事件序号**（sequence）：表示一个有界事件流中的交付顺序和gap/overflow；不能单独证明实体仍是同一实例。
- **模式版本**（schema version）：决定record如何解释；不能充当source freshness、entity generation或operation identity。

#### 候选总体职责模型

规范所有权按事实而不是按宽泛workflow分配。第一阶段候选至少采用以下边界：

| 事实 | 候选规范所有者 | 非权威副本或其他相关owner |
|---|---|---|
| kernel object、process、thread和address-space各自的存在、实例与终态事实 | 对应kernel object/lifecycle subsystem | capability-bound inspect、supervisor record、diagnostic record |
| capability location、授权实例、授权血缘和revoke-domain cutover | kernel capability/authority domain | userspace handle、不可升级audit关联 |
| mapping及其他kernel-established effect、硬件资源分配与安全settlement | 对应kernel VM/resource/effect owner | manager plan、claim result、terminal projection |
| reconciled device entity、operational relation和资源描述事实 | 独立于Catalog/manager生命周期的kernel operational graph domain | firmware evidence、Catalog projection、manager cache |
| firmware-native namespace和语义解释 | 对应firmware provider domain | kernel只保留已接纳typed evidence、provenance和attachment binding |
| driver选择、desired binding和恢复policy | owning userspace manager domain | audit/projection；不能改变kernel graph/resource事实 |
| service desired lifecycle、deployment/restart policy | owning supervisor domain | Registry和Service Record projection |
| logical service identity、deployment/service incarnation和desired dependency state | owning supervisor domain | module policy、Registry和Service Record引用精确supervisor-domain identity |
| provider instance对精确process/service incarnation的READY或FAILED事实 | provider instance；死亡事实由kernel process subsystem裁决 | supervisor观察结果，Registry只验证publication前置证据 |
| service名称/interface、namespace visibility和publication generation | Registry namespace domain | client cache/watch；不等于process、session或service lifecycle事实 |
| 实际process存在、死亡和执行终态 | kernel process subsystem | supervisor/Registry只引用精确process instance |
| session业务状态 | provider/session protocol的明确owner | Registry只返回connect authority，不拥有已建立session |
| package、ABI、compatibility和system-component policy identity | 对应userspace policy/trust domain | kernel只验证opaque identity binding和受限authority |
| debug/audit correlation | 对应observability producer/domain | 永不成为authority或canonical object lookup |

组合概念不得以单个共享状态副本掩盖上述所有权。例如“service state”至少拆为kernel process事实、provider READY事实、
supervisor desired lifecycle、Registry publication和session owner事实；“device state”至少拆为provider evidence、kernel graph、
resource/effect owner和manager policy。跨域不变量必须指定最终强制执行owner，不能以“各方最终一致”代替安全commit gate。

#### 候选身份和一致性总体模型

- Identity默认只在声明的issuer、type和boot/domain-incarnation作用域内有意义。需要跨boot连续性的逻辑身份必须由对应专题证明
  durable issuer、恢复、rollback/fork检测和generation-floor规则；没有该证明时默认boot-scoped。
- 稳定逻辑身份、具体实例、状态修订和事件交付是正交维度。新process、provider attachment、service publication、session、claim
  或effect不得因逻辑名称相同而继承旧实例身份。
- 身份保证唯一性和不复用，不保证秘密性。不可伪造authority来自capability或经认证的protocol binding，不来自难猜ID。
- 安全相关identity/generation不得静默回绕到旧有效值。耗尽时必须retire局部位置/identity、轮换不冲突的enclosing issuer
  incarnation，或使该有界domain fail closed；具体策略留待第二阶段按类别确认。
- 用于后续canonical revalidation的projection、cache、snapshot和event必须声明source identity/incarnation、适用事实revision、schema
  及完整性语义。只用于aggregate、redacted display或诊断的record可以按rights省略entity identity，或使用purpose-bound opaque
  validation token；跨封闭上下文的裸`identity + generation`不足以证明来源。
- Projection是read-only evidence。建立、扩大、迁移或破坏authority/effect的提交必须回到全部相关kernel-enforced canonical gate，
  或验证在提交前已不可逆固定的capability-backed authorization/evidence，检查exact identity/incarnation和必要revision；live Registry、
  manager、provider或supervisor state不是同一安全线性化点的同步参与者。TTL、manager存活、签名或cache命中不能替代该验证。
- 单一事实域内部可以提供线性化mutation和一致snapshot；跨事实域默认不提供全局可比较generation或原子snapshot。需要跨域安全
  commit时只原子覆盖架构有界的canonical owners/gates；userspace policy publication和后续恢复默认使用显式operation、terminal
  record和compensation，而不是假设kernel/userspace共同rollback。
- Event overflow或source epoch变化使增量projection失去完整性，consumer必须rescan或取得新snapshot；旧session、cursor、handle、
  operation或projection不得静默重定向到replacement instance。

#### 第一阶段确认记录

第一阶段已于2026-08-17完成：

1. 已确认按事实域而不是按宽泛对象/workflow分配唯一规范所有者，不建立全系统统一canonical database。
2. 已确认名称、逻辑身份、具体实例、本地定位符、授权实例、撤销域、作用、操作和调试身份显式分离。
3. 已确认generation/incarnation、epoch、revision、sequence和schema version职责不同，不得因数值或字段名相同互换。
4. 已确认process和address space具有独立typed identity；当前一对一嵌入关系不是长期身份约束。
5. 已确认单个授权实例与共享revoke domain在语义上分离，具体实现可以压缩但不能丢失区分能力。
6. 已确认operational device graph独立于Catalog/manager lifetime，Registry、supervisor、provider和kernel分别只拥有其明确事实。
7. 已确认identity默认受issuer/type/boot或domain incarnation限制，跨boot连续性必须单独证明。
8. 已确认projection/cache不是authority，跨事实域默认不提供全局generation、全局原子snapshot或分布式rollback。

#### 第二阶段候选不变量

##### 规范所有权、路由与迁移

- 每项可变canonical fact在任一时刻只能有一个接受最终mutation的owner incarnation。Replica、journal、manager mirror和failover
  candidate可以保存恢复证据，但在完成显式fencing/ownership transfer前不能并行接受冲突提交。
- 每类可restart、replace或migrate的canonical fact owner必须由一个位于其声明故障域之外的上级fencing authority签发不可并存的
  owner lease/incarnation；常见userspace owner至少绑定kernel验证的精确process incarnation和可撤销owner capability。Owner不能
  自签新incarnation；revocable capability只是lease token，可能已经stale或失陷的owner代码自行检查lease不构成fencing证明。
- 上级隔离权限必须形成有向无环且架构有界的有限链，禁止两个可替换所有者互相签发或经间接环形成多个当前租约。链最终收敛到
  不依赖被隔离服务存活的稳定根：本机执行所有者通常收敛到内核进程生命周期与启动根委托；持久、共享或远程所有者收敛到经
  KARCH-007确认的持久信任/隔离根。稳定根不能证明唯一胜者时，禁止发布后继租约并进入不可用、隔离或系统终态。
- **执行fence的内存owner**：普通userspace process的private canonical state只能由当前可执行process incarnation修改。Kernel在dispatch/
  resume和owner-facing publication/channel入口绑定该incarnation；发布successor lease前必须停止/终止旧process并cutover全部外部
  mutation/publication/service channel。Private memory store不逐次经过外部gate，也不要求无关owner共享lease lookup。
- **外部commit-gated owner**：durable/shared/remote canonical state的每次权威storage/publication commit必须由该shard或commit sink本地
  验证current lease incarnation并拒绝旧owner。Lease state和validation必须按fact/shard隔离，不能建立无关domain共同争用的全局gate。
- 两种模式都只fence执行、storage和提交通道，不把service policy或业务状态解释移入kernel。
- Owner transfer的线性化点必须由上级fencing authority先阻止旧lease提交，再发布新lease；shared storage、replica或remote owner若
  可能越过本机process death继续写入，还必须有对应storage/network/hardware fencing证明。无法证明旧owner已被fence时，不允许
  延续同一canonical domain；只能保持不可用/隔离，或创建不继承旧事实连续性的新domain identity。
- 找到owner的directory、name service或routing cache不因此成为该事实的authority。最终operation必须通过capability、owner-issued
  reference或等价不可伪造binding到达当前owner并验证其incarnation。
- Fact domain可以分片或分层；每个shard具有typed identity、owner incarnation、容量、局部revision和fail-closed终态。常见operation
  的争用和工作量只能由相关shard及架构固定参与者上限决定。
- Shard split、merge、迁移或owner replacement必须形成新routing/owner incarnation并fence旧owner。迁移中不允许可观察的双owner
  写入窗口，旧reference不得静默forward后继续提交。
- 跨域不变量必须指定最终enforcement owner。Userspace policy可以拒绝或补偿，不能在kernel safety commit后通过改写projection
  宣称该作用从未建立。

##### Identity、复用与耗尽

- 任何可能跨当前封闭context保存、传输或稍后用于revalidation的reference必须具有不可歧义的`issuer/domain identity + issuer
  incarnation + identity kind + local/logical identity + required incarnation/revision`。字段可以由typed capability、session或record
  envelope隐含，但不能依赖进程外双方未冻结的环境假设。
- Zero值默认表示invalid/unset；某字段若允许zero表示absence或初始位置，必须在该typed contract中单独声明，不能由通用名称推断。
- 用于防止authority、object、effect、operation或local slot ABA的identity/incarnation不得回绕、随机碰撞后继续使用，或只依靠
  时间隔离。Allocator必须在发布重复值前retire该位置、轮换到不冲突的issuer incarnation，或使对应bounded domain fail closed。
- Random opaque value只允许作为确定性no-reuse allocator的编码、在完整且有界的issuer namespace中检查过的分配结果，或在可能
  忘记旧值前强制轮换issuer incarnation；本决策不接受概率唯一性作为security-relevant no-ABA证明。
- 耗尽应尽可能局部化。一个slot、entity或shard耗尽不得要求无关domain停止；只有其identity namespace确实不可安全轮换时才允许
  owner-domain或系统级终态。具体width和告警阈值属于implementation/Gate。
- Generation/revision分配失败必须发生在新值可见前。有限revision或event sequence必须属于由source incarnation/stream epoch限定的
  segment，并在耗尽前原子轮换segment或进入声明的fail-closed terminal；禁止counter先回绕修改内部状态、返回错误后又从旧值
  继续分配。轮换contract必须处理pending ACK/event、cursor失效、rescan和旧segment保留容量。
- 删除或replacement后的旧引用必须由永久不复用、retired slot、generation floor、coarse tombstone、issuer rotation或等价证明拒绝。
  Retention可以有界，但防ABA边界结束时必须同时永久retire旧identity，或进入旧引用不能与新实体同域比较的新issuer incarnation。
- 发现/过滤可以接受`minimum revision/generation`；任何建立、扩大、迁移、ACK、revoke、destroy或破坏性重试必须验证exact target/
  authority/effect incarnation及contract声明的全部依赖。
- Identity只要求确定唯一和不复用，不要求不可预测。Nonce、cookie、signature和caller tag若不满足typed issuer、scope、binding及
  reuse规则，只能承担freshness、correlation或provenance，不能冒充identity或bearer authority。

##### Projection、snapshot与event

- 每个供后续canonical revalidation的跨domain projection record必须具有或从envelope不可歧义继承：source domain identity、source
  incarnation、可选stream epoch、schema identity/version、entity identity/incarnation，以及本次用途真正依赖的fact revision集合。
  Schema必须冻结最大dependency数量、serialized size、validation work和participant closure；超限aggregate使用分页、hierarchical
  owner-issued digest/opaque validation token、弱枚举或拒绝admission。禁止用一个无关全局revision使任意局部mutation失效所有projection。
- Projection contract必须声明以下一致性类别之一，不得统称为snapshot：
  - **不可变历史副本**：保证内容不再变化，但不声明当前有效。
  - **弱枚举**：遍历期间允许新增、删除、重复或混合revision；consumer必须去重并在提交前revalidate。
  - **单事实域一致快照**：在一个明确owner/shard commit上内容一致。
  - **有界多域一致快照**：由显式snapshot transaction或有界dependency/version vector证明所列owner的一致点。
- 单事实域或有界多域一致快照必须具有immutable snapshot identity，或等价的source incarnation加cut-revision/dependency anchor；
  全部page和cursor replay必须绑定同一anchor，不能每页选择新的current revision后仍声称同一snapshot。
- Snapshot/page/cursor必须声明complete、truncated、overflow、ordering、expiry、cursor replay/idempotence、连续mutation下的终止上限和
  source-replacement语义。弱枚举若无法在声明bound内结束，必须返回显式truncation/restart状态。Index、cursor slot和record位置只在
  该snapshot/projection中定位，不能作为持久identity或authority selector。
- 每个分页authorized projection必须绑定visibility principal/authority incarnation和policy incarnation，并声明authorization revoke
  后立即停止后续披露，或由显式owner-bound snapshot lease保留已冻结可见集。Count、ordering、truncation、cursor validity和error不能
  向无权caller泄漏被隐藏实体；opaque cursor/token默认不是bearer authority。
- Retained snapshot lease必须具有finite architectural maximum lifetime或显式revocable/forced-expiration path，并共同核算pinned record、
  index、cursor、policy、schema和decoder state。Contract必须声明snapshot owner death、policy replacement和schema retirement时是继续到
  已有期限还是提前expire，并稳定返回`snapshot expired/restart required`。
- 所有有状态分页投影，包括弱枚举和一致快照，都必须选择至少一种丢失回复安全模型：确定性不可变续页位置、带页面操作标识且
  回复可重建的幂等请求，或确认后才推进且未确认页面可重放。游标寿命内必须固定模式标识/版本和必要解码语义；模式改变或过期后
  稳定返回“投影已变化/必须重新开始”，不能把重试解释为下一页。无状态重复扫描若允许重复或遗漏，也必须明确去重键和重启边界。
- Projection schema必须声明record framing、compatible extension、unknown version/type/flag、critical/optional、reserved field和tail
  handling，以及何种变化需要新schema identity而非兼容version递增。未知authority-critical语义必须fail closed；可证明不影响
  authority解释的unknown optional record可以跳过。
- Event sequence在单一source stream内单调且不得回绕成旧有效位置。Gap、overwrite或overflow必须显式使增量重建失效并要求rescan；
  event sequence不能替代entity incarnation或snapshot revision。
- Positive cache hit必须在有界工作内验证当前canonical owner/domain gate及相关incarnation/revision。Revocation和replacement不得依赖
  枚举或同步删除所有cache副本；主动invalidation只能是有界优化或settlement步骤。
- Negative cache同样需要namespace/range revision、source epoch或保守expiry，并始终不能作为authority denial之外的永久不存在证明。
- 已过期projection可以在rights允许时作为明确标记的历史诊断保留，但不能用于当前authority/effect commit。

##### 跨域commit、恢复与终态

- 普通跨domain workflow不承诺透明ACID transaction。Kernel对其拥有的安全事实完成原子commit；userspace manager、provider、
  supervisor和Registry随后通过精确instance reference发布policy/lifecycle事实，失败时执行显式compensation或settlement。
- 同步安全原子提交只能覆盖operation type预先声明、固定上限的kernel-resident gates或已不可逆固定的capability-backed evidence，
  并由一个明确linearization owner决定唯一commit。Live userspace canonical owner不得作为该同步原子提交参与者。
- 该bounded kernel transaction必须声明participant identity/incarnation、规范化请求、top-level operation identity、预留资源/
  cleanup容量、commit fence、唯一winner、recovery owner和participant失效结果。未来若必须原子覆盖独立故障域或live userspace owner，
  必须重开本模型并提供durable coordinator、decision record、fencing、partition语义和admission-reserved recovery capacity。
- 不得持有domain lock等待userspace、I/O、硬件无限响应或无界参与者。无法有界原子提交的fan-out使用异步workflow/saga和可恢复
  terminal record，不伪称rollback transaction。
- KARCH-003要求operation identity的不可逆operation必须把identity绑定operation kind、normalized request、target/effect instance、
  authority/revoke domain和accounting owner。同identity同请求返回同一逻辑operation；同identity不同请求稳定冲突。
- Caller必须在不可逆commit前已经持有稳定query locator和足够的query authority：caller-supplied operation identity、预安装completion/
  query capability，或提交前不可失败地发布到既有caller-owned channel均可。Commit后才生成且可能无法交付的kernel identity不得是
  唯一恢复定位符。
- Public operation identity不自动授予terminal query authority。查询必须通过在commit前固定的原authority保留关系、caller-owned completion/
  query channel或对应专题确认的等价机制；具体独立签发、撤销和跨执行面保留模型由其后续专题决策定义，本节不自行增加authority类型。
- 每个允许unknown commit的operation在admission时必须绑定一个在其声明owner-restart故障模型之外仍存在的canonical recovery anchor，
  并预留result/tombstone容量。没有该anchor时，operation必须同步给出无歧义结果或在commit前拒绝。
- Owner restart、transfer和observability service failure不得截短KARCH-003声明的详细结果及coarse tombstone/replay-protection窗口。
  该有界窗口结束后可以返回稳定expired/retired结果并回收query detail，但只有在旧operation identity已永久retire或进入不冲突的新
  issuer incarnation后才允许停止区分；本项不建立无限期query或history保留义务。
- 操作查询至少具有以下独立语义状态，不冻结数值布局：`确定未接纳`、`未知或不可披露`、`决定前待定`、`已提交并结算中`、
  `已形成终态`、`确定未提交`、`标识/请求冲突`和`已过期/已退役`。有权结果必须绑定操作种类、规范化请求标识/摘要、目标实例和
  安全后续动作。
- `未知或不可披露`永远不得建议重新提交，只能建议继续查询、重新取得查询权限或不得重试。为保护隐私而把未授权与未知合并时，
  回复不得携带规范记录中的真实操作种类、请求摘要、目标实例或存在性差异，只能回显调用者输入或返回不透明通用结果，且错误、
  时序和后续动作不得泄漏是否存在真实操作。
- `已过期/已退役`只证明旧操作标识不能再次使用，不证明以新标识重复同一逻辑作用安全。该状态默认后续动作为“不得重试”；只有
  contract提供并完成canonical state重新发现、已建立作用核对或等价防重复证明后，才能明确允许提交新的逻辑操作。
- Registry publication只证明namespace visibility，不能证明kernel claim/effect已提交；kernel claim/effect terminal也不自动证明
  provider READY或Registry publication成功。后一步失败不得静默回滚或改写前一步immutable terminal。

##### Public contract与stale语义

- 每个公共identity、generation、revision、sequence、epoch、cookie和cursor字段必须声明kind、issuer、scope、zero语义、comparison、
  replacement/restart行为、耗尽行为及其是否可用于authority、revalidation、ordering或仅correlation。
- 公共字段应按语义命名；只有包含它的typed record已经使scope不可歧义时才允许裸`generation`或`identity`。不同domain的counter
  不存在隐式大小或先后关系。
- API必须至少给caller稳定且安全的恢复分类，例如`重新发现/重新授权`、`rescan`、`查询既有operation`、`等待`、`不得重试`或
  `提交新operation`；在contract声明的diagnostic retention和inspect authority仍有效时，应进一步区分invalid locator、stale
  incarnation/revision、authority revoked、object/entity dead/removed、operation pending/conflict和event gap。History已安全retire、
  原因本质不可知或披露会泄漏未授权存在性时，可以有意合并原因，但不能误导caller采取可能重复commit的动作。
- Stale reference不得自动升级、重绑或redirect到current replacement。API可以在rights允许且不泄露authority state时返回当前
  revision或rescan hint，但调用者必须显式重新发现并取得新authority/session。
- 每个支持canonical fact owner迁移或replacement的公共contract必须提供受权rediscovery/rebinding route，或明确声明旧reference为
  terminal且该API不提供逻辑实体连续性；不能既拒绝旧owner reference又不给合法caller任何可判定恢复路径。
- 若contract承诺replacement后可rediscover，该discovery locator/authority必须在失败前建立并位于replaced owner声明故障域之外；
  discovery按logical identity和显式constraints返回fresh independently authorized reference，不继承旧authority，不形成redirect loop，
  也不向缺少discovery authority的caller披露replacement是否存在。
- 重新发现权限的授权来源、撤销域和生命周期不得依赖被替换所有者；若其自身可以替换，必须由更外层已预建发现权限或boot/root
  handoff锚定，直到到达不依赖可替换服务的稳定根。Contract必须给出该有限恢复链及每层终态；不能由旧所有者签发唯一发现权限，
  也不能形成“通过已失效服务重新发现该服务”的循环。
- Debug identity原则上只出现在输出和诊断/终态记录中。需要用于target binding、weak upgrade或控制operation的process/thread/object
  identity必须是独立typed architectural identity，不能复用`debug_id`。

##### Boot与持久身份

- Kernel object、process、thread、address space、capability authority、effect、operation和session identity默认boot-scoped；输出到
  持久日志、远端系统或跨boot存储时必须携带boot/source issuer incarnation或由enclosing artifact不可歧义绑定。
- 跨boot持久逻辑身份只为真实持续事实建立，例如经确认的physical device、system component、durable namespace或anti-rollback
  state。其contract必须指定durable issuer、namespace/schema、恢复、删除、replacement、rollback/fork检测和generation floor owner。
- Firmware path、BDF、DT phandle、ACPI handle、service name或package filename只能作为reconciliation evidence/name。Reconciliation可以
  把持久provenance关联到新boot-local entity，但不能使该值成为ambient authority。
- Security-relevant prior-boot revalidation必须具有durable monotonic/fork-resistant issuer或等价确定性不复用证明。没有该设施时，
  所有外部保留的prior-boot reference必须视为不可验证并拒绝比较/revalidation；collision-resistant fresh boot/source value只允许
  标记当前boot内新建立、明确不继承旧连续性的关系或用于correlation，不能证明它与全部历史issuer identity确定不同，也不能恢复
  旧authority。需要旧连续性的operation必须拒绝或进入已声明degraded/fail-closed状态。
- 在没有durable issuer时，security-relevant current-boot revalidation必须来自不可持久化且由kernel安装的current-boot provenance，
  例如capability/session envelope或等价live binding。Caller-supplied serialized boot-scoped identity/incarnation即使数值等于current
  source，也必须视为可能跨boot保留，不能单独用于canonical revalidation；boot/source scalar equality不是freshness证明。

##### 性能、容量与失败边界

- 架构不要求全局identity allocator、全局generation、全局graph revision或全系统snapshot lock。Identity可以是确定性no-reuse
  allocation的opaque/randomized encoding、shard-local monotonic、slot+generation或其他形式，只要issuer qualification、唯一性和
  no-ABA成立。
- 普通lookup、projection validation、publication、claim、revoke和event消费不得取得由无关fact domain共同争用的全局串行owner。
  真正全局硬件资源可以有bounded central arbitration，但不得顺带串行化无关identity/state mutation。
- Tombstone、snapshot、cursor、event、operation result和projection history都必须有owner、quota、backpressure及耗尽终态。不能为防ABA
  保留无界metadata，也不能在容量耗尽时通过静默复用旧identity恢复服务。
- Live fact domain、shard及其retained metadata/failure reserve必须纳入hierarchical accounting，具有per-owner/domain和system/root
  aggregate bounds。Enforcement可以分布式、分片或保守近似，但必须在admission前防止通过创建大量各自合规domain/shard耗尽全局
  资源，且普通路径不能因此取得无关domain共同争用的全局串行锁。
- Source owner死亡或不可达时，projection不能晋升为authority。已建立kernel effect继续按KARCH-003 binding/settlement处理；userspace
  policy事实进入其owner contract定义的unavailable、replacement或degraded流程。

#### 第二阶段候选例外和允许延后问题

- 封闭在一个capability table、object、session或immutable envelope中的local identity可以省略重复source字段，但一旦脱离该envelope
  单独保存或传输就必须重新取得不可歧义scope；该压缩是编码自由，不是authority例外。
- Aggregate、redacted listing和纯诊断projection若不用于后续canonical mutation，可以省略canonical entity identity/revision；需要
  revalidation但不宜披露内部tuple时，可以使用purpose-bound opaque validation token或capability-bound server state，前提是其
  validation work、expiry、source incarnation和no-ABA语义同样有界明确。
- 极低频、真实全局硬件事实可以采用central owner；必须证明参与者和work bounded，且不成为其他domain identity/state路径的
  必经串行点。
- 一个实现字段可以编码多个逻辑维度，前提是contract仍能独立验证每个维度所需的不变量，且任一维度变化都会使所有相关旧引用
  失效；不能因节省字段而把授权实例和revoke domain、entity replacement和state revision等语义合并。
- Snapshot精确wire framing、公共stale detail layout、各类retention数值、persistent storage机制、graph shard边界和Registry durability
  继续留给roadmap/ABI/implementation专题；不可逆commit前query locator/authority已经可用这一语义不再延后。
- KARCH-005决定对象/observer terminal retention和death ordering；KARCH-006决定mapping/hardware effect具体generation和barrier；
  KARCH-007决定boot/source epoch及持久trust root；KARCH-008/KARCH-009决定device graph、Registry、service和session具体contract；
  KARCH-010决定证据产生、保存、披露、传输和调试权限。KARCH-004只冻结这些记录的身份、来源、过期和非权威边界。
- 本节对所有公共投影冻结的最小授权、不可泄漏存在性和安全后续动作规则，是防止绕过能力与重复提交的通用安全基线，不等同于
  可观测性或调试策略。KARCH-010仍决定哪些证据可以产生、由谁保存、向哪些主体披露、采用何种传输及调试授权；它不得放宽本节
  的非权威、来源绑定和未授权不泄漏基线。

#### 主要替代方案及不采用原因

- 不采用全系统统一object registry或canonical database：会把不相关事实和故障域绑定到一个authority、容量和串行瓶颈。
- 不采用全局单调generation或把所有revision放入一个clock：无关mutation会造成全局cache失效，且数值顺序不能证明跨owner原子性。
- 不采用“全局唯一随机ID即可省略issuer/generation”：概率唯一不定义owner、type、replacement、restart和stale recovery语义。
- 不采用名称、路径、PID/TID、BDF、firmware handle、地址、cookie或signature作为identity/authority合一token：这些值可能重用、
  重命名、来自不同issuer或只证明provenance。
- 不采用TTL、延迟复用或cache flush作为ABA/revocation安全边界：时间和副本清除不能证明旧引用不再存在。
- 不采用Catalog、Registry、Service Record、receipt、journal或diagnostic tree作为failover authority：它们缺少当前canonical gate并会形成
  第二事实源。
- 不采用默认跨kernel/userspace分布式rollback或无durable coordinator的two-phase commit：participant death后无法保证唯一winner和
  有界恢复，且会阻塞无关domain。
- 不采用旧session/handle/projection透明重定向到replacement：会把旧authority和状态假设转移到未经重新确认的新实例。

#### 对现有文档的采用与修正关系

- 采用`microkernel-boundary-audit.md`的唯一事实源和kernel、firmware provider、manager、supervisor、Registry职责方向；本节 materially
  refines并部分取代其宽泛“service lifecycle归supervisor”和combined Service Record表述，以per-field canonical owner及typed issuer/
  incarnation/revision模型替代，但不改变KARCH-001的kernel/userspace职责边界。
- 采用`principles.md`的canonical owner和projection source binding原则；将宽泛`source identity/generation`细化为只有用于后续
  revalidation的projection必须绑定typed source identity/incarnation和相关fact revision，aggregate/redacted diagnostic不因此强制
  暴露canonical entity identity。
- 采用`device-graph.md`的provider evidence、kernel operational graph、resource/effect enforcement和Catalog projection分离。该文档现有
  `graph generation`是待拆分的umbrella term，不表示全系统单一counter或所有device共同失效：替代contract必须分别表达provider
  inventory transaction revision、graph/reconciliation shard commit revision、entity incarnation、resource-set/relation revision和
  snapshot anchor。一次transaction触及的shard/dependency必须有固定上限。
- `services.md`中“等待required graph generation”和claim验证仍保留启动barrier及commit-time exact revalidation语义，但必须改写为等待
  明确reconciliation domain/snapshot barrier并提交有界精确dependency集合或owner-issued validation token，不允许依赖无关全局graph
  revision。
- 采用`device.md`的discovery不授予authority、kernel独立验证graph/resource/safety事实和claim/effect generation方向；其中裸
  `source generation`、`device-graph generation`和通用`generation`检查改为精确source/entity incarnation、有界resource/relation
  dependency或owner-issued validation token。
- 采用`services.md`的supervisor拥有restart policy、Registry拥有name/interface/publication、kernel拥有process/capability事实及restart创建
  新process/publication/session。其共享Service Record改释为带per-field source的projection envelope，不是一个拥有全部lifecycle事实的
  canonical object：supervisor拥有logical service identity、deployment incarnation、desired lifecycle/dependency；provider instance拥有
  对精确process/deployment的READY/FAILED；Registry拥有publication incarnation；kernel拥有process incarnation/death；session owner拥有
  session incarnation。既有`READY -> PUBLISHED`枚举只能作为组合workflow projection，不能使Registry或record接管provider/supervisor事实。
- 采用`capability.md`的process-local handle location generation、no-wrap slot retirement、move保持授权实例及debug ID非authority方向；
  以本节明确区分授权实例和revoke-domain identity，并要求用于target binding的object/process/thread identity独立于debug ID。
- 本节只采用上述已确认roadmap的canonical ownership作为identity、provenance、stale detection和projection边界。Device object type、
  lifecycle、claim/IRQ protocol由KARCH-008决定；Registry、service state machine、session及IPC protocol由KARCH-009决定；本节不提前
  冻结其具体ABI或状态转换。
- `principles.md`、`microkernel-boundary-audit.md`、`device-graph.md`、`services.md`和`device.md`的同步修订已于2026-08-18随联合package
  共同确认并生效，取代其明确冲突的旧语义。
- KARCH-004只取代上述枚举的canonical ownership、identity/generation、projection和claim revalidation表述。各roadmap中不冲突的
  firmware/provider边界、device lifecycle、安全revoke、service deployment、Registry、restart和session规则继续有效，直到
  KARCH-008/KARCH-009按正式流程复审，不因本次同步修订静默失效。

#### 第二阶段重评条件候选

只有出现以下证据之一，才应重开本模型而不是增加局部例外：

- 必要安全事实无法指定唯一canonical owner，且bounded multi-owner commit也无法形成唯一winner。
- 真实跨机器或跨boot authority需要不能由durable issuer、typed identity和正式capability/protocol binding表达。
- 普通数据面或控制面必须依赖全系统可比较generation、全局snapshot或无关domain共同串行owner才能保证正确性。
- 某类identity无法在可接受容量内通过retire、issuer rotation或fail-closed避免ABA，且概率复用成为唯一可实施选择。
- Projection commit-time revalidation在真实目标规模无法有界完成，且更细fact/shard dependency也无法解决。
- 必要crash-durable跨domain事务无法用operation identity、terminal recovery和compensation满足，必须引入durable coordinator/fencing。

#### 当前实现偏差输入

以下当前事实只形成deviation输入，不构成候选的反例豁免：

1. 当前process对外identity实际取自`address_space.identity`，而已确认候选要求process和address space具有独立typed identity。
2. 当前`capability_authority_ref.incarnation`注释和实现更接近derivation tree/revoke-domain incarnation，尚未清楚表达单个授权
   实例与共享revoke domain的语义区分。
3. 当前Experimental Device Catalog object持有discovery domain，且projection缺少独立graph source identity/incarnation；候选要求
   operational graph不依赖Catalog/manager lifetime，Catalog只投影带来源的graph事实。
4. 当前Device discovery与physical resource registry分别保存重叠device/resource描述；候选建议graph唯一拥有已接纳描述，
   resource/effect arbiter拥有allocation、lease和enforcement状态，不再独立接受冲突描述。
5. 当前Registry epoch和generation floor的restart连续性没有长期issuer规则；候选默认restart产生新Registry domain incarnation，
   除非未来持久化contract证明连续恢复。
6. 当前多个debug、state sequence和supervisor generation allocator没有统一scope/exhaustion语义，需要在后续deviation review按
   本节no-wrap、retire、domain rotation和stale要求分类。

#### 第二阶段确认记录

第二阶段已于2026-08-17完成：

1. 已确认单canonical owner、owner incarnation fencing、分片身份和迁移不得双写或静默forward。
2. 已确认跨context reference的source qualification、zero显式语义、确定性no-wrap/no-ABA和局部化耗尽处理。
3. 已确认不可变历史副本、弱枚举、单事实域一致快照和有界多域一致快照四类projection consistency。
4. 已确认positive/negative cache provenance、event overflow/rescan和安全提交回到canonical owner进行有界exact revalidation。
5. 已确认跨domain安全operation的有界参与者、operation identity、terminal recovery和compensation边界，不默认分布式rollback。
6. 已确认public contract必须声明identity/version字段语义并让有权caller区分安全恢复动作，不冻结具体errno/layout。
7. 已确认boot-scoped默认、持久身份的durable issuer/rollback义务，以及持久设施不可用时不得伪造连续性。
8. 已确认无关domain串行禁令、retained metadata quota/backpressure、owner failure不提升projection及当前实现偏差分类。
9. 已确认允许的封闭context编码压缩、真实全局硬件owner例外、后续专题依赖、主要替代方案及重评条件。

该阶段KARCH-004仍保持`PROPOSED`；后续完整复审和2026-08-18联合package最终确认已满足生效条件。

首轮独立复审随后从架构健壮性、用户/API友好性、性能/可扩展性和治理一致性四个视角均返回`NOT READY`，发现owner fencing、
operation recovery、service/graph ownership映射、aggregate capacity和public snapshot/stale语义存在第二阶段阻塞项。因此上述确认
不覆盖以下实质修订，修订内容必须重新获得第二阶段确认：

1. 增加位于owner声明故障域之外的fencing authority/lease、commit-time lease validation、迁移线性化及无法fence时禁止连续failover。
2. 将同步multi-owner安全commit收窄为单linearization owner下固定上限的kernel-resident gates/precommitted evidence；live userspace
   owner明确排除，未来分布式原子需求必须重开并提供durable coordinator。
3. Unknown-commit增加commit前query locator/authority、跨声明restart故障域canonical recovery anchor和admission reserve，并明确只保证
   KARCH-003有界retention/replay window，不形成无限history。
4. 修正无可信boot/source freshness时的循环fallback：无法取得fresh identity则prior-boot reference全部不可验证。
5. 补全logical service、deployment、provider READY、Registry publication、process和session identity owner，并把Service Record明确为
   per-field projection。
6. 把现有`graph generation`映射为待拆分umbrella term，保留startup barrier和exact claim validation但禁止全局revision/invalidations。
7. 增加system/root hierarchical aggregate accounting、projection dependency/size/work bound及高churn sequence分段轮换。
8. 增加consistent snapshot跨页anchor、cursor replay/termination、schema evolution、redacted/opaque projection和owner replacement
   rediscovery规则。
9. 将public stale义务改为稳定安全恢复分类；在retention、knowledge或disclosure不允许时可合并具体原因。
10. 明确random opaque identity仍需确定性no-reuse证明，并补充对现有roadmap的采用、修正和后续KARCH保留范围。

上述修订改变第二阶段不变量、失败边界和跨专题采用关系，必须重新获得维护者第二阶段确认，并在确认后执行全新四视角复审。

#### 修订后第二阶段重新确认记录

维护者已于2026-08-17重新确认上述十项处置、修订后的完整第二阶段不变量、例外、失败/降级边界、跨专题采用关系和重评条件。
该确认不恢复首轮`NOT READY`复审的Gate效力；只有全新独立上下文对当前完整文本复审并处理全部新发现后，才能请求最终落盘确认。

修订后的首轮全新复审中，性能/可扩展性返回`READY`，架构健壮性、用户/API和治理一致性返回`NOT READY`。第二轮处置进一步：

1. 明确revocable capability只是lease token，userspace owner fencing必须由kernel-proven process stop/channel cutover或外部权威
   commit sink拒绝旧lease完成，不能依赖stale owner cooperative check。
2. 取消collision-resistant random value承担cross-boot security no-ABA；无durable monotonic/fork-resistant issuer时拒绝全部prior-boot
   revalidation，fresh random只服务当前boot新关系/correlation。
3. Paged projection绑定visibility principal/policy incarnation、revoke/snapshot lease和side-channel边界，并要求lost-reply安全page retry及
   snapshot-lifetime schema pin。
4. Rediscovery locator/authority必须预先建立并位于replaced owner故障域之外，返回fresh authority而非隐式rebinding。
5. Operation query冻结独立于wire的八类最低语义状态、request/target binding和安全next action。
6. 将`principles.md`、`microkernel-boundary-audit.md`、`device-graph.md`、`services.md`和`device.md`的精确同步修订纳入同一候选
   package，并明确只取代
   枚举的ownership/identity/generation/projection表述，其他CONFIRMED规则继续有效。

这些变化再次修改第二阶段fencing、持久身份、public contract和roadmap生效边界，必须获得最终第二阶段重新确认后重新执行完整复审。

#### 最终修订后第二阶段重新确认记录

维护者已于2026-08-17确认第二轮六项处置、当前完整第二阶段文本及五份同步roadmap修订候选。该确认仍不使KARCH-004或
同步roadmap文本生效；当前完整package必须通过全新架构健壮性、用户/API、性能/可扩展性和治理一致性复审后，才能请求最终落盘批准。

该次全新复审中用户/API返回`READY`，其他视角仍发现以下需返回第二阶段的遗漏，当前已修订：

1. Fencing分为kernel停止旧process和channel cutover的execution-fenced in-memory owner，以及shard-local authoritative sink验证lease的
   external/durable owner；private memory mutation不逐次跨外部gate，也不建立全局lease lookup。
2. 无durable issuer时，caller-supplied serialized boot-scoped reference一律不能用于security revalidation；只有kernel-installed
   non-persistable current-boot capability/session provenance可建立新关系。
3. Snapshot lease增加finite maximum或forced expiration，并共同account pinned policy/schema/decoder state及owner/policy/schema终止语义。
4. Operational graph补齐typed routing shard、split/merge/migration fencing和capacity守恒；interrupt sequence补齐pre-exhaustion
   stream/event incarnation rotation或masked terminal及old ACK retention。
5. TSS IOPB cache从process/debug ID改为exact typed process identity/incarnation加PIO-policy incarnation。
6. 同步roadmap补齐source identity/incarnation、provider-instance owner及剩余bare generation表述。

这些修订仍不改变第一阶段事实域总体模型，但改变第二阶段fencing实现边界和snapshot retention义务，必须再次确认后执行全新复审。

#### 纠正后第二阶段再次确认记录

维护者已于2026-08-17确认上述六项最终复审处置、纠正后的完整KARCH-004文本和同步roadmap package。该确认仍不产生
`CONFIRMED`效力；必须由四个全新独立视角对当前文本全部返回`READY`并完成处置后，才能请求最终落盘批准。

后续独立复审发现的隔离权限链、弱枚举恢复、操作查询隐私/过期、重新发现链、KARCH-010保留范围及历史Device边界均已修订。
最终定向健壮性和治理核验结果为`READY`；接口和扩展性完整复审亦为`READY`。按维护者要求不在此阶段请求或推定最终确认，
KARCH-004及同步路线已于2026-08-18随联合package最终确认并生效。

### 5. 生命周期、等待、取消、死亡与清理

状态：`CONFIRMED`

现有讨论输入：`../roadmap/execution.md`、`../roadmap/ipc.md`、`../roadmap/concurrency.md`、
`../roadmap/capability.md`及当前实现证据。另参考本地Linux 6.14源码中的任务退出、稳定进程引用、完成量、工作取消和宽限期机制，
只提炼阶段分离与反例，不采用其信号、僵尸进程、文件描述符或通用工作队列模型。

#### 问题、目标与非目标

Zero需要统一对象关闭、线程/进程退出、正式等待、取消、所有者死亡、作用结算、被动回收和最终内存释放的关系。一个`DEAD`位、
一个`cancel`操作或“回收器已经运行”都无法同时证明执行已停止、结果已冻结、硬件作用已隔离、资源可复用和对象内存可释放。

目标：

- 为所有生命周期关系固定“关闭入口、提交唯一终态、发布结果、安全结算、运行资源回收、宽限后释放”六个正交里程碑。
- 使正式等待只有一个终态胜者，且等待源、期限、显式取消、权限撤销和线程死亡使用同一有界参与者模型。
- 区分取消观察、取消未提交操作、终止已提交作用、关闭能力位置和撤销授权，禁止用一个词隐含回滚。
- 分离进程“已退出”与“已回收”，使监督者低延迟观察死亡而不等待页表、能力表和被动引用全部释放。
- 使所有者死亡只触发显式绑定关系；清理不依赖死亡所有者、旧内核栈、普通进程间通信或无限重试。
- 为终态记录、观察者、等待参与者和清理债务建立分域及系统根级容量、背压和失败终态。

非目标：

- 不冻结系统调用编号、错误码、结构布局、锁顺序、队列实现、具体回收器或宽限期算法。
- 不引入父进程独占等待、信号、僵尸进程、进程号命名空间或兼容系统语义。
- 不冻结页表、DMA、中断和设备静默的具体屏障；这些由KARCH-006/KARCH-008决定。
- 不冻结会话、对端死亡和服务重启协议；这些由KARCH-009决定。
- 不要求每个异步操作创建公共完成对象；仍服从KARCH-003的公共对象严格准入。

#### 核心术语与总体里程碑

- **关闭提交**：不可逆关闭新业务、新授权使用或新作用提交入口的线性化点。
- **关闭主原因**：对象类型定义的有界仲裁规则冻结的关闭触发原因；它不是业务结果或作用结算结果。
- **生命周期主结果**：对象语义定义的不可变退出、终止或完成结果；它可以与关闭主原因不同。
- **结果发布**：使有权观察者可等待或重复查询生命周期主结果，不代表作用结算或资源回收已经完成。
- **安全结算**：终止在途关系、隔离既有作用并形成释放、保留或隔离保留的资源处置。
- **运行资源回收**：移除调度、地址空间、能力表、等待关系和主动运行资源；可以在终态发布后异步完成。
- **宽限与最终释放**：等待引用、回调、处理器、读者和硬件屏障静默后释放对象存储。
- **清理债务**：关闭提交后仍需有界推进的持久、有类型结算状态；它不是工作线程栈上的临时变量。
- **观察者保留**：为重复读取终态保留的对象引用、记录或恢复锚；它与资源回收权分离。

这些是共同里程碑，不是所有对象必须遵循的一条严格总序。每类对象必须冻结允许的偏序和每个可观察接口的证明范围：

```text
可活动
    -> 关闭提交
    -> 生命周期主结果提交 -> 结果发布
    -> 安全结算 -> 作用结算终态
    -> 运行资源已回收
    -> 退役入口关闭 -> 有限宽限集合静默 -> 存储已释放
```

生命周期结果可以在部分结算前发布，但对于KARCH-003的已建立作用，安全顺序仍是入口关闭、隔离作用、形成有类型结算终态；
早期只能发布“关闭已提交”或“结算中”，不能提前宣称作用已经结算。简单对象可以在同一有界临界区完成多个里程碑；任何接口
必须说明自己等待的是生命周期结果、执行隔离、作用结算、运行资源回收还是最终释放，不能用“死亡”或“完成”含糊覆盖。

#### 对象、线程与进程生命周期

- 公共对象的活动、关闭中和语义终止只表示业务入口及主结果，不自动表示引用归零或存储已释放。
- 关闭提交后，已有操作引用按具体契约完成、取消或结算；不得重新开放普通业务入口。
- 关闭提交必须原子冻结精确对象实例和关闭主原因、选出唯一生命周期推进所有者、建立或合并内核持有的结算根，并兑现预留的
  结果发布与失败终态容量。发起线程随后死亡不能让对象永久停在只有入口关闭而无人推进的状态。
- 每类对象以有界、可线性化的规则仲裁生命周期主结果；关闭触发的先后不能自动替代业务结果或作用结算结果。后续触发不能改写
  已提交结果、恢复旧状态或产生第二结算根；附加证据的内容、保留和披露由KARCH-010决定。

线程至少区分：

```text
可调度或等待
    -> 退出已请求
    -> 执行已隔离
    -> 已退出
    -> 已脱离调度器
    -> 栈宽限完成
    -> 存储可释放
```

- 远端处理器只能请求正在运行的线程退出；执行所有者在安全点提交不再运行。
- 线程退出必须结束其调度关联和当前正式等待，但等待参与者、回调和结算不得依赖旧系统调用栈继续存在。
- 线程对象引用不等于内核栈访问权。释放前必须先原子关闭新的栈访问取得入口；既有栈访问者持有独立存储保护，处理器在最终切换
  后归还执行保护。只有栈访问保护归零、对应处理器切换世代完成且特殊上下文静默后才能释放；不能用超时替代这些证明。

进程至少公开区分：

```text
已构造 / 运行中
    -> 退出已请求
    -> 用户执行已隔离
    -> 进程已退出
    -> 进程已回收
    -> 对象存储最终释放
```

- **进程已退出**：所有用户线程已不能再次执行，主死亡记录不可变并可观察；不要求地址空间、能力表和被动元数据已经释放。
- **进程已回收**：线程调度资源、地址空间、能力位置、进程所有的被动资源和费用已释放，或已形成明确隔离保留终态。
- 进程能力和观察者可以在已回收后继续保留主死亡记录；观察者自身引用不能阻止“已退出”发布。
- 接口不得把“已退出”和“已回收”作为同一无区分语义；具体实验接口迁移方式由KARCH-011决定。
- 最后存活线程移除、进程关闭提交以及线程创建/首次启动入口使用同一同步域和线性化事务。创建先胜则新线程计入存活集合；关闭
  先胜则创建和启动稳定失败。不允许已运行进程在零线程后恢复为可运行空壳。

#### 正式等待

正式等待使用独立于线程内核栈、具有稳定生命周期和有界参与关系的等待操作；引用计数、世代保护或其他存储保护机制属于实现选择：

```text
创建
    -> 准备参与者
    -> 已布防
    -> 唯一终态胜者
    -> 参与者脱离
    -> 参与者全部结算
    -> 结果释放
    -> 存储释放
```

- 等待源、期限、显式取消令牌、已声明权限依赖、线程/进程生命周期和具体等待源声明的终止事件是可能的参与者类别；具体契约
  必须只启用所需类别，每个已公开参与者在可触发前先取得独立存储保护。
- 唯一原子转换或等价线性化点选出终态；失败参与者只执行幂等脱离，不能覆盖结果。
- 调度器只认识线程与等待操作的关联，不认识端点、进程、期限、缺页或设备专用析构。
- 终态可以先发布，等待操作存储必须等全部参与者、回调读者、调度关联和显式引用归还后才能释放。
- 普通条件就绪唤醒只表示应重新检查，不预留消息、锁、容量或业务结果；虚假唤醒和竞争失败必须安全。具体进程间通信源可以在
  自身有界提交闸门内原子提交有类型消费结果后以该结果赢得等待，但必须预留容量、选出唯一消费者并为失败参与者定义幂等清理；
  KARCH-009决定是否采用。
- 布防遵循“准备私有状态、公开参与者、提交完整布防、提交调度阻塞”的协议。参与者在完整布防前触发时必须锁存结果或使等待
  立即终态；任一公开失败都要整体幂等脱离。终态胜者与调度阻塞提交原子协调：胜者先发生则禁止睡眠，阻塞先发生则至多一次
  转为可运行；暂停或退出只改变调度关联，不能覆盖等待结果。
- 条件检查与布防提交必须关闭丢失唤醒窗口；进入阻塞前不能持有源锁、半移动能力、长期用户内存访问区或无界预留。
- 每个等待必须声明参与者上限、单源等待者上限、每进程/资源域和系统总量、期限项容量及满载时的准入失败。

#### 取消与期限

取消按对象和提交阶段分类：

| 取消类型 | 架构语义 |
|---|---|
| 取消一次等待 | 结束本次观察，不改变被等待对象或条件 |
| 取消未提交操作 | 取消胜出时必须证明该操作未跨越提交点 |
| 取消已提交操作 | 不回滚历史提交，只触发明确终止或结算 |
| 取消订阅 | 停止未来通知，不消费对象主终态 |
| 线程死亡 | 结束调度等待关联，并让独立参与者继续结算 |
| 进程死亡 | 解除进程内调度关联，并触发已显式声明的生命周期参与者 |
| 权限撤销 | 仅在等待或操作显式绑定该授权实例/撤销域时参与竞争 |
| 期限到达 | 只说明期限参与者赢得等待；除非另有证明，不表示远端操作未提交 |

- `close`默认只放弃能力位置，不能隐式解释为取消、撤销、关闭对象或消费结果。
- 等待终态与被观察操作终态是不同事实。只有取消参与者与KARCH-003操作提交闸门在同一线性化协议竞争时，才能返回“确定未提交”；
  取消先胜必须关闭后续提交，提交先胜则只能终止或结算。普通等待取消和期限到达只结束本地观察，不证明远端操作未提交。
- 取消与操作提交竞争必须返回“确定未提交”“已经提交并结算中”“已经终态”或等价安全分类，不能返回含糊成功。
- 期限使用绝对单调时间。已到期限在布防时立即参与竞争且不得阻塞；时钟不可用或期限容量准入失败必须在布防提交前失败，不能
  伪装为超时。迟到回调持有独立保护，只能观察自己已失败并完成脱离，不能访问已释放状态。
- 取消令牌是绑定精确等待/操作实例且不可复用的一次性授权，不得用可复用数值或调用者标签代替。提前取消必须锁存，后续布防
  立即观察；能力位置关闭不触发取消。复制、移动、派生和撤销能否保留取消资格由具体契约声明，但不能制造多次成功取消权。
- 布防时冻结本次操作仍依赖的精确授权实例和撤销域。已取得且不再依赖授权的普通操作引用不因能力位置关闭而失效；未知提交
  查询与恢复锚必须保持到KARCH-003规定的恢复窗口结束，撤销某观察者的披露权不能删除规范记录。

#### 所有者死亡与生命周期绑定

- 区分**所有者关闭中**与**所有者已退出**：前者表示新关系入口已关闭，后者要求执行已隔离且不可变死亡结果已发布。每种作用、
  租约、等待和订阅必须明确绑定哪一个事件，不能统称“死亡”。
- 生命周期事件不可丢失：新订阅要么在对应事件提交前完整加入并最终观察该事件，要么绑定失败。事件提交只以固定工作发布共享、
  不可变事实并冻结订阅世代；逐观察者唤醒、投递和脱离使用预留信用按稳定游标和固定触及量分片推进。
- 生命周期回调只做有界、不可阻塞的入口关闭和债务转交；不得等待普通进程间通信、调用用户回调或执行未知对象析构。
- 能力复制或移动不改变生命周期所有者。只有显式所有者转移事务可以改变责任锚，且必须满足KARCH-003的双边授权；若共同审阅
  最终批准KARCH-004，还必须满足其隔离链和权威提交要求。在此之前，本节不以KARCH-004候选替代既有已确认约束。
- 进程退出关闭本进程能力位置，但不自动撤销已合法转移且未绑定原进程生命周期的独立授权。
- 对端死亡、服务发布撤销、监督者重启和会话终止不是同一事实；KARCH-009必须逐类绑定。

#### 清理债务与回收

每项清理债务至少记录：

```text
债务类型和实例
生命周期关系所有者
清理执行所有者
KARCH-003唯一结算根
最大分片数和总工作量
单次工作量子
重试与重新排队预算
单调进度标记
资源处置
结果定位与授权锚
预留的队列、元数据和隔离保留额度
```

- 生命周期关系所有者只管理该绑定关系，不等于授权所有者、作用所有者或清理执行所有者。结果定位与授权锚只定位规范事实并控制
  披露，不能拥有或改写结果。
- 每个可能产生不可丢结果或清理工作的关系在准入时建立唯一结算根。等待参与者、死亡订阅、回调、脱离分片、终态/墓碑及宽限
  记录共同消耗该根预留的不可放大信用；关闭后不得派生未预留信用。信用转移和释放具有唯一线性化点，不能重复记账。
- 多个关闭、撤销、死亡、硬件失效触发同一关系时，通过原子“加入或观察”操作合并到一个结算根和唯一资源处置结果。根已终态时，
  迟到触发只能返回既有结果并按KARCH-010规则附加有界证据，不得重新收费、重新隔离、重新排队、重复释放或发布第二终态。
- 每次非终态重新排队必须使有限单调剩余量下降，或消耗根级有限重试信用。外部条件变化只能使债务重新具备执行资格，不能补充
  或重置信用；信用耗尽必须以单一线性化点进入预留的隔离保留、域失败或系统终态，之后不得再次排队原债务。
- 一次维护调用具有系统级总工作量子，不能给每个子域重新发放完整预算而使总工作量随域数量增长。
- 无法完成安全结算时保持入口关闭，进入隔离保留、所有者/域失败或系统终态；时间经过不能证明资源可复用。
- 所有延迟生命周期动作携带并验证精确的源、订阅、债务、作用和资源实例；过期动作只能结算自身参与关系，不能触碰复用后的实例。
- 逻辑退役必须先关闭全部新强引用、回调和宽限读者入口，再冻结有限宽限成员集合。每类成员具有有界身份和完成证明；退役后不得
  新增扩大该集合的成员。无法静默的处理器服从KARCH-002隔离，其他成员保持对象及目标隔离并占用原根信用，禁止按超时释放。
- 最后引用消失只允许进入退役队列；最终释放仍需对象终态、冻结成员集合静默、调度/处理器宽限和对象专用屏障。
- 通用宽限期只证明声明的读者集合静默，不替代对象引用、页表刷新、中断处理函数排空或设备静默。

#### 终态记录与观察者

- 生命周期主结果记录不可变、可重复读取且不因一次等待成功而消费。
- 若某专题需要消费式观察，必须用独立原子权利选出唯一消费者；不得改变规范主记录。
- 关闭主原因和生命周期主结果是不可变事实；“已退出、已结算、已回收、宽限已完成”是独立、只前进的里程碑；KARCH-003的作用
  结算终态另行记录资源处置和剩余债务。更新里程碑不能改写前两者。
- 详细记录保留服从KARCH-003；若共同审阅最终批准KARCH-004，粗粒度墓碑和身份退役还服从其保留规则。观察者关闭不能让未知
  提交恢复路径提前消失。
- 每类等待必须明确目标是生命周期主结果、某个单调里程碑还是作用结算终态，并返回安全后续动作。
- 终态、观察者、等待参与者、回调和墓碑均纳入分域与系统根级容量；容量不足必须在可能产生不可丢终态的关系准入时拒绝。

#### 性能与扩展性

- 无关进程、等待源、对象或资源域不得共享一个全局生命周期串行所有者。
- 允许每对象/分片锁、处理器本地退役队列、引用计数、读者宽限期和分批结算；任何选择都必须保持固定触及范围和系统总量子。
- 关闭提交、等待胜者选择和生命周期事件发布不得遍历全部观察者、能力、子对象或清理债务；提交只冻结订阅世代和共享事实，
  后续唤醒、投递和物理脱离由具有唯一执行所有者、稳定游标和固定最大触及量的预留分片推进。
- 不可丢死亡和终态事件的容量在订阅、等待、作用或所有者关系接纳时预留，不能在事件发生后才尝试分配。

#### 主要替代方案及不采用原因

- 不采用单一`DEAD`状态覆盖退出、结算、回收和释放：不同观察者需要不同证明，且硬件作用可能已隔离但资源仍被保留。
- 不采用全类型统一严格总序：共同里程碑之间存在必须保持的安全偏序，但生命周期结果发布、作用结算和运行资源回收的合法顺序
  依对象类型而异；强制总序会混淆生命周期结果和KARCH-003结算终态。
- 不采用线程栈内嵌全部等待事务：线程死亡和回调竞态会使参与者引用已释放栈。
- 不采用`close`自动取消或递归撤销：能力位置、授权血缘、对象生命周期和操作终态是不同关系。
- 不采用期限后强制成功或资源复用：期限只是一种等待结果，不是远端静默证明。
- 不采用通用内核工作队列承载任意业务清理：清理必须有类型、有界并具有安全失败终态。
- 不采用全系统统一宽限期替代对象屏障：处理器读者静默不证明页表、中断或DMA作用消失。

#### 与既有文档的关系和同步要求

- 采用`execution.md`的进程/线程分离、最后线程退出触发进程退出、不可逆退出入口和退出记录方向；以本节“已退出/已回收”分离
  细化原`DEAD`语义。
- 采用`ipc.md`独立等待操作、唯一终态胜者、参与者结算和阻塞前不保留半事务方向。
- 采用`capability.md`关闭、撤销、对象关闭、作用结算和销毁分离，以及`lifetime_anchor`按类型订阅方向。
- 采用`concurrency.md`退役、宽限、回收分离和处理器切换后释放旧栈方向；不提升全局锁、全局队列或当前回收器为长期事实。
- 本候选最终确认时必须以同一package同步`execution.md`、`ipc.md`、`capability.md`和`concurrency.md`：旧`DEAD`总括语义不得继续
  混合已退出与已回收；订阅排空阻塞回收而非退出结果发布；独立等待操作的生命周期要求保留，但引用计数降为实现选择；清理预算
  改为不可放大的根信用。同步文本在KARCH-005最终确认前不生效。
- 当前实现差异必须在后续deviation register建立稳定编号、责任范围和关闭条件；本架构正文不把当前实现进度提升为长期事实。

#### 后续专题与重评条件

- KARCH-006补充页表、映射、固定页、DMA、中断的具体结算与复用证明。
- KARCH-008补充设备移除、声明撤销和中断事件终态；KARCH-009补充对端死亡、调用和会话取消；KARCH-010补充死亡/终态证据披露。
- 若KARCH-006/008证明硬件隔离无法适配上述偏序，KARCH-009必须引入无法区分本地等待与远端协议的结果，KARCH-010的保留/披露
  无法与观察者模型兼容，或根信用无法在关系准入时有界建立，必须重开本模型。
- 只有出现无法由唯一生命周期结果、显式结算和分阶段回收表达的必要对象，或普通路径必须随全系统等待者/对象数量增长，才重开
  本模型。
- 兼容系统的信号、父子等待或僵尸进程需求由用户态兼容服务实现；只有无法在能力与稳定终态记录上实现时才触发重评。

#### 独立复审结果

首轮生命周期竞态、等待/取消接口、清理有界性和跨专题治理复审均返回`NOT READY`。候选据此改用共同里程碑偏序，拆分关闭主原因、
生命周期主结果、作用结算终态和单调回收阶段，并补充关闭推进所有者、栈访问退役、正式等待四阶段布防、取消/提交共同闸门、
不可放大根信用和有限宽限成员集合。四份受影响路线已形成仅随KARCH-005最终确认生效的同步候选。

修订后的全新健壮性及治理复审返回`READY`；等待/清理复审发现既有路线仍把引用计数写成唯一算法，条件替代语句补齐后定向复核
返回`READY`。该阶段KARCH-005及四份同步路线保持`PROPOSED`；后续已于2026-08-18随联合package最终确认并生效。

### 6. 内存、映射与硬件作用

状态：`CONFIRMED`

现有讨论输入：`../roadmap/memory.md`、`../roadmap/device.md`、`../roadmap/device-graph.md`、
`../roadmap/concurrency.md`、`../roadmap/execution.md`和`../roadmap/capability.md`。另参考本地Linux 6.14源码中的
`mmu_gather`、固定页、IOMMU、IRQ和MSI机制，只提炼屏障分离与反例，不采用其通用回调注册、资源树、页引用编码或设备框架。

#### 问题、目标与非目标

本节固定物理页、内存对象、地址空间、映射、固定页和硬件可达性的规范所有权，以及RAM映射、MMIO、PIO、中断和DMA作用的
提交、隔离、结算与资源复用证明。

目标：

- 按事实域分离物理页分配、对象后备、虚拟地址映射、处理器转换、固定页、设备转换和资源区间所有者。
- 使映射、缺页安装、固定页、直接PIO、MMIO、中断路由和DMA均服从KARCH-003的作用提交闸门与有类型结算终态。
- 为处理器TLB、软件页表读者、IOMMU/设备转换、设备来源、控制器路由和处理函数建立不同静默证明。
- 只有完整复用合取证明成立时才把页、页表页、IOVA、向量、物理/端口区间或请求者交给新实例。
- 在作用准入时预留最坏结算和隔离保留容量，使撤销失败不依赖临时分配、无限扫描或超时强制复用。

非目标：

- 不冻结页表层级、页大小、分配器、反向映射、TLB队列、IOMMU驱动、向量分配算法或锁结构。
- 不决定固件提供者、设备图、声明组、重置组、驱动匹配、设备启动和具体静默步骤；这些由KARCH-008决定。
- 不冻结公共ABI编号、结构布局、错误码、分页编码或兼容迁移；这些由KARCH-011决定。
- 不在内核引入通用设备策略、Linux式任意MMU回调注册或把每个映射/固定页都做成公共对象。
- 不在基础缺页路径引入文件系统、驱动或无界普通进程间通信依赖。

#### 规范事实与对象分类

| 事实 | 规范所有者 |
|---|---|
| 物理页分配实例、类别、费用域和分配器复用资格 | 物理内存域 |
| 内存对象大小、承诺、封印及对象页到物理页实例绑定 | 内存对象 |
| 虚拟地址区间、映射实例、对象偏移、权限和缺页模式 | 地址空间映射所有者 |
| 已安装的处理器页表转换 | 地址空间映射作用所有者 |
| 页表页分配实例、层级/角色、父边、共享属性和读者域 | 地址空间私有页表所有者或独立共享内核映射所有者 |
| 处理器驻留、TLB世代、目标快照、确认和处理器隔离 | 体系结构内存管理域 |
| 固定页、方向、页实例、费用和生命周期绑定 | 固定页作用所有者 |
| IOVA、设备转换、请求者和域绑定 | DMA/IOMMU作用所有者 |
| MMIO、PIO、路由、向量和中断重映射资源分配 | 对应有类型资源域 |

- 物理地址、虚拟地址、IOVA、端口号、中断号、向量、页表项地址和内核指针都不是跨操作身份。
- 内存对象和地址空间满足公共对象准入。内存切片可以由独立对象或带不可扩大范围的作用域授权表示；只有需要独立身份、生命周期、
  撤销或跨主体保留时才必须对象化。普通RAM映射默认是地址空间拥有的可查询作用，不要求独立能力对象；只有确有独立转移、
  撤销、等待或跨主体观察需求的映射租约才重新通过KARCH-003准入。
- 固定页是内部持续作用，不提供任意用户地址固定页公共对象。DMA对象具有独立权限、生命周期、结算和查询时可以是公共对象；
  DMA域只有真实共享IOVA名字空间、多请求者或独立故障所有者需求时才公开。
- 资源描述、目录记录、声明建议和工作流回执不是物理资源授权。KARCH-008提供绑定精确实例和世代的有类型资源/声明授权，本节只
  消费该授权建立硬件作用并返回提交与结算结果。

#### 通用硬件作用协议

每个持续作用在提交前固定：

```text
作用类型和精确实例
规范资源域和分片
来源授权及撤销依赖
生命周期所有者实例
目标实例
资源区间或有限成员集合
KARCH-003唯一结算根及预留信用
隔离步骤类别和版本
复用证明要求
有类型终态定位
```

共同偏序为：

```text
资源与授权准入
    -> 准备作用及反向隔离控制
    -> 作用提交
    -> 最后激活或解除屏蔽
    -> 关闭新提交入口
    -> 隔离既有作用
    -> 资源处置证明
    -> 有类型终态
    -> 仅已释放资源进入新复用操作
```

- 资源声明提交只表示安全基线下的授权和容量已建立，不表示设备已激活、可用或就绪。
- 任何硬件启用、解除屏蔽或用户返回必须是最后激活步骤；此前内核拥有的反向隔离控制、终态记录和最坏失败容量已经建立。
- 所有者死亡、撤销、移除、故障和关闭同时触发时，只能加入同一作用结算根，不得重复释放、重复收费或发布第二终态。
- 延迟缺页、确认、中断、故障、解除固定和清理动作必须核验精确作用与资源实例；过期动作不能作用于复用后的资源。
- 隔离必须明确证明的范围。“旧转换不可再命中”“设备不能产生新请求”和“历史写入已经完成”是不同事实。
- 资源处置证明完整时发布`RELEASED`，不完整时发布`RETAINED`或`QUARANTINED`；隔离保留后的回收使用新操作和新实例，不能改写
  原终态。只有`RELEASED`资源可以进入新复用操作。

#### RAM映射与缺页

普通RAM映射默认采用**目标地址空间持有**：来源内存对象/切片能力位置关闭或授权撤销不追溯拆除已合法提交的映射。显式
所有者绑定租约、流式交接、MMIO和DMA使用各自不同绑定。

映射创建、权限收窄、后备替换和缺页时页表安装必须：

- 验证精确地址空间、映射、内存对象、对象页和物理页分配实例，以及权限、封印、W^X和生命周期入口。
- 在任何用户或处理器可达转换出现前，预留虚拟区间、映射元数据、页表、结算、查询和隔离保留容量。
- 与取消、地址空间关闭、映射拆除、对象页替换、固定页和授权闸门共同线性化；提交失败不遗留部分公开映射。
- 使用映射实例定位破坏性重试；只提供裸虚拟地址不能排除拆除/复用后的ABA。
- 可能丢失回复的映射操作在提交前建立稳定操作身份和查询授权；终态查询返回实际映射实例、所选虚拟地址、规范化范围/权限、提交
  与结算状态。查询路径不能依赖首次回复成功交付唯一定位符。

基础缺页只分类无映射、权限/NX/W^X错误、已承诺后备异常、陈旧实例和显式有类型延迟模式。普通内存对象未承诺页默认不能通过
缺页隐式进行无配额分配。缺页安装与拆除竞争时，安装先胜则纳入同一映射作用，关闭先胜则不能重新建立转换；即使旧安装者已
取得普通操作引用，也必须受映射变更世代和最终安装闸门约束。需要等待的未来
分页器或流式缺页使用KARCH-005独立等待操作，并在映射准入时冻结参与者、后备/配额、取消、所有者死亡和未知提交边界。

映射拆除至少遵循：

```text
关闭新缺页、映射变更和固定页取得
    -> 推进映射变更世代并冻结关闭前参与者集合
    -> 排空或接管关闭前缺页/安装参与者；胜者写入纳入本次收集，失败者在发布前回滚
    -> 从虚拟地址规范索引摘除映射
    -> 执行最终页表项清除或替换；此后禁止旧参与者写页表
    -> 发布处理器TLB世代并冻结有限目标集合
    -> 完成确认或可信处理器隔离
    -> 完成软件/硬件页表读者宽限
    -> 释放映射持有的后备与固定页保护
    -> 退役映射和页表元数据
```

- 从索引摘除或清除页表项后，旧TLB仍可能访问后备；TLB确认后，软件或硬件页表读者仍可能访问页表页。
- 新增到经证明从未映射的地址是否需要刷新由体系结构实现决定；拆除、权限收窄、后备替换、写到执行转换、页表层级释放和同一
  虚拟地址/作用实例复用必须完成对应证明。
- 地址空间拆除使用带稳定游标和根信用的收集事务分片推进，不得逐映射同步发送并等待全体处理器。批次容量不足时执行有界中间
  刷新或使用预留应急槽，不能丢失退役记录。
- 处理器失联只有KARCH-002可信隔离后才能移出目标集合；超时不是确认。
- TLB目标证明覆盖驻留、正在切换以及仍可能保留旧上下文标签的处理器。附接与刷新快照必须共享串行化域，或使用经过内存模型
  证明的全序栅栏/等价握手关闭双漏；在不同原子位置上仅做普通release/acquire不足以证明发送者或附接者必有一方观察到对方。
  确认不能跳过未知世代，缺代必须执行覆盖旧代的刷新。地址空间或上下文标签复用前完成全上下文失效，或使用不可混淆的新实例。

地址空间根拆除另需：

```text
提交地址空间生命周期关闭
    -> 禁止新调度附接、用户返回、缺页、映射变更和固定页取得
    -> 撤销或结算已准备但未提交的附接
    -> 所有处理器脱离；正在切换者按最坏情况刷新或可信隔离
    -> 驻留集合为空且活动/转换事务保护归零
    -> 完成全地址空间收集和页表读者宽限
    -> 释放私有页表及地址空间根
```

普通区间拆除不要求全部处理器脱离地址空间；地址空间根和上下文身份复用必须满足上述全部条件。

页表页复用遵循：先关闭新父边和新读者，原子清除全部父级项或根引用，完成覆盖该层级页表结构缓存的体系结构失效，再完成软件
读者宽限并退役精确页表页实例。地址空间只能释放其私有分支；共享内核映射分支服从独立所有者和生命周期。

#### 物理页与页表页复用

物理页可复用是合取证明：

```text
分配实例仍匹配
&& 不再属于任何对象页绑定
&& 新映射/固定页入口已关闭
&& 旧处理器映射已隔离
&& 旧辅助/设备转换已隔离
&& 固定页作用均已终态
&& 必要缓存和历史写入已完成
&& 页表读者及其他存储访问保护已静默
&& 不处于隔离保留
```

- 页表页和数据页具有不同复用证明；单一引用归零、进程已退出、TLB确认或时间经过都不充分。
- 映射在转换隔离前继续保护后备；固定页在其作用终态前继续保护物理页和对象页绑定。
- 隔离保留页不得回到普通分配器。分配器复用时推进不会回绕到旧实例的分配身份；身份空间耗尽时退役对应槽或资源域。
- 物理内存域只消费各作用所有者形成的释放证明，不扫描其他子系统猜测是否安全。
- 基础版本禁止替换或解除承诺仍有映射或固定页的对象页。未来若允许，必须在对象页准入时建立有上限的反向参与者集合，并由
  一个跨地址空间结算根冻结全部别名、缺页和固定页，完成所有相关转换世代后才释放旧页。

#### 固定页与DMA/IOMMU

固定页作用至少绑定对象/对象页、精确物理页分配实例、范围、访问方向、作用所有者、撤销关系、费用域和结算控制。

- 从用户虚拟地址取得固定页时，必须在稳定映射下解析后备并在释放映射闸门前提交固定页关系；不能先保存裸物理页再补检查。
- 固定页访问方式必须同时受映射权限、切片/对象授权、封印和对象页状态约束。会修改内存的固定页拒绝只读、已封印可执行或正在
  交接的页；方向以“设备/内核是否读或写内存”定义，不使用主体不明的简称。
- 固定页与对象页替换、解除承诺、交接、销毁和映射关闭共同线性化。解除处理器映射不自动解除合法固定页。
- 长期固定页具有每所有者、DMA域和系统根级页数/字节/数量上限；不能隐式固定未承诺页或用多个对象绕过总量。
- 无法证明设备停止访问时保持固定并隔离保留，不能为恢复容量强制解除固定。

DMA至少分为固定页、IOVA映射和请求者附接/启用三个作用。提交必须满足以下证明类别；具体平台步骤由KARCH-008提供的有类型
作用计划选择，可以明确不适用或提供等价证明：

```text
验证请求者、安全组、域、方向和实例
    -> 预留固定页、IOVA、页表、失效和隔离保留信用
    -> 固定精确页
    -> 安装最小方向权限的IOMMU转换
    -> 完成映射侧缓存/失效协议
    -> 证明请求者在不能产生目标DMA的安全基线下附接
    -> 最后提交设备可产生DMA的激活步骤
```

撤销必须取得以下偏序证明，不能假定平台具有总线主控位、阻塞域或设备重置：

```text
关闭新映射、提交和控制入口
    -> 隔离驱动控制面并屏蔽相关中断来源
    -> 证明设备不能产生新的目标DMA请求
    -> 证明请求者不能再解析旧域/上下文
    -> 完成上下文、IOTLB及设备转换失效和历史写入排空
    -> 排空旧故障来源、处理路径和故障记录并交接故障世代
    -> 拆除IOVA
    -> 完成最终失效及缓存/脏页结算
    -> 解除固定页
```

- IOTLB失效完成只证明声明的转换缓存协议，不自动证明DMA引擎、设备转换缓存、历史已翻译写入或对等请求已静默。
- 请求者、域和IOVA复用还要求旧故障中断/处理者静默、故障记录已持久化或确认、故障世代已经交接，且迟到记录不能归属新声明实例。
- 页、IOVA、域标识和请求者重新分配分别需要各自复用证明；任何一项失败只隔离相应资源或更大安全域，不能把`QUARANTINED`
  解释为`RELEASED`。
- 首版不接纳ATS、PASID、PRI/SVA、可重放设备缺页或对等DMA；引入任一机制前必须增加对应设备转换、请求队列、标识复用、
  故障恢复和隔离保留证明。

#### MMIO与PIO

MMIO作用同时依赖有类型物理区间租约、缓存别名约束、资源/声明撤销域、目标地址空间和有界映射容量。

- 物理区间必须是规范化半开范围，验证加法溢出、对齐、父窗口覆盖、RAM/固件/内核冲突和缓存类型别名。
- MMIO页表只允许明确读写权限、不可执行和固定缓存类型；映射提交前建立撤销控制，拆除后完成目标处理器TLB证明。
- TLB证明只阻止旧主体发起新MMIO指令，不证明先前的总线延迟写已经到达设备。交给新主体前需要KARCH-008提供的平台/设备读回、
  总线屏障、重置或等价证明；无法证明则隔离设备或区间。
- MMIO交接还要求每个可能发出旧MMIO或写合并访问的处理器到达体系结构规定的本地排序点，或取得覆盖其未完成写入的可信隔离；
  此后再完成相关总线/设备排序域证明。由另一处理器单独读回不能自动排序远端处理器尚未推出的写入。

PIO分为受控调用和直接处理器权限安装：

- 受控调用在能力和作用入口关闭后拒绝新操作，已取得操作引用的单次有界I/O按契约完成或结算；活动操作归零前不释放端口区间。
- 直接PIO安装是进程拥有且资源撤销域绑定的作用。策略实例提交与调度派遣、恢复和用户返回闸门共同线性化；新进入目标进程的
  处理器必须加入冻结目标集合或观察新实例。撤销时禁止任何处理器以旧策略返回用户态，进入可信安全点、安装拒绝策略并确认
  精确策略实例，或取得KARCH-002可信隔离。
- 只更新进程元数据或等待自然上下文切换不构成直接PIO撤销；处理器无法可信隔离时不得把端口区间交给不兼容主体。

#### 中断、路由与向量

中断作用至少分为：设备来源、控制器/重映射路由、处理器向量与处理函数、持久中断事件投递。KARCH-008定义具体来源静默和
面向驱动的事件/确认协议；本节固定通用作用与复用条件。

提交必须满足以下平台无关证明类别；具体MSI、MSI-X或控制器步骤由KARCH-008作用计划决定：

```text
预留来源、路由、向量、事件和隔离保留容量
    -> 分配精确向量实例
    -> 安装处理函数与事件状态
    -> 在安全屏蔽基线安装路由/重映射和来源配置
    -> 完成路由、重映射、消息和屏蔽状态的硬件可见读回或平台等价确认
    -> 清理可证明的陈旧路由、处理器投递和事件状态
    -> 发布已布防
    -> 最后解除来源或路由屏蔽
```

撤销必须取得以下联合静默证明；具体设备命令可以不适用或由等价平台机制替代：

```text
关闭布防、确认、重启和新投递入口
    -> 发布终止就绪
    -> 证明设备来源不能产生新投递
    -> 证明控制器/重映射路由已关闭
    -> 排空重映射、控制器和目标处理器的旧待处理/服务中投递
    -> 最终排空硬中断处理函数及内核拥有的延后处理参与者
    -> 结算旧事件、确认和合并状态
    -> 退役路由与向量实例
```

- 处理函数排空不等于设备来源静默：电平来源可继续置位，设备可继续发出MSI写，旧投递可仍在控制器/重映射路径，事件记录也可
  尚未结算。缺少完整来源、路由、投递和实例隔离证明时，向量保持隔离保留。
- 若排空控制器可能再次触发处理函数，必须迭代到“无旧待处理/服务中投递且无在途处理函数”的同一稳定点；无法闭合时隔离保留向量。
- 修改MSI-X表项必须保持对应项屏蔽并完成设备可见读回；不支持逐向量屏蔽的MSI需要设备禁止、重置或更强路由隔离。
- 软件事件和确认必须携带路由/向量/事件实例。裸硬件投递不能假定携带软件实例；除非重映射或平台机制提供可验证实例标签，
  向量复用前必须证明旧来源、路由、控制器、处理器待处理/服务中状态和处理函数全部静默，否则保持有费用隔离保留。

#### 资源仲裁、查询与披露

- MMIO、PIO、IOVA、固定页和中断资源可以共享有验证的区间/集合原语，但保持不同的有类型账本、冲突规则和结算所有者。
- 无关物理域、IOMMU域、地址空间或中断域不得共享一个全局串行所有者；真正平台全局资源可以集中仲裁，但准入和单次触及量有界。
- 映射定位符、物理地址、IOVA、中断序号和操作身份都不是持有者授权。查询授权与操作身份分离，无权与不存在可以使用统一不可披露
  结果，且响应长度、时序、分页和恢复动作不能泄漏隐藏资源。
- 可能丢失回复或异步结算的操作服从KARCH-003未知提交查询；查询至少区分未准入、未知或不可披露、决策中、已提交结算中、终态、
  确定未提交、身份冲突和已退役，并返回等待、继续查询、重新授权、重新发现、重新扫描、提交新操作或禁止重试等安全动作。
  “未知或不可披露”不能建议提交新操作；只有重新取得授权并排除重复作用后才可新建操作身份。
- 分页只用于同一授权/快照锚下的映射、故障或终态详情投影，不能拆分安全提交；游标不是身份或授权。

#### 容量、性能与失败边界

准入必须覆盖每地址空间映射/页表、单次操作范围、收集批次、TLB目标快照与在途世代、对象承诺页、固定页、DMA对象/IOVA/IOMMU项、
MMIO/PIO区间、路由/向量/事件、失效描述符、故障记录、终态、墓碑和永久隔离保留。每类同时具有所有者、资源域和系统根级上限。

- 子步骤只消费顶层结算根不可放大的信用，不得假设所有设备或处理器不会同时故障而概率超售隔离容量。
- 普通映射、缺页、固定页和撤销不能遍历全系统地址空间、对象、处理器或设备；目标集合在提交时形成有限稳定快照并可分片完成。
- 地址空间拆除总工作可与该地址空间已准入资源成比例，但单次量子、重试和失败预算固定；批处理只能改善性能，不能改变所有者、
  终态或复用证明。
- 无法隔离但仍可能破坏内存的作用升级到资源域失败或系统终态；无法证明安全复用但已经阻止进一步破坏时进入有费用所有者的
  隔离保留。时间、日志静默或重启次数不能改变终态。

#### 主要替代方案及不采用原因

- 不把RAM、MMIO和DMA统一为一种“内存对象”：缓存、固定、撤销和复用条件不同。
- 不让每个映射或固定页成为公共对象：普通地址空间操作和内部作用记录足以表达，额外对象会放大能力与生命周期开销。
- 不用裸虚拟地址、物理地址、IOVA、端口或向量作为作用身份：资源复用会产生ABA。
- 不让普通RAM来源授权撤销递归扫描并拆除全部映射：已提交映射由目标地址空间持有，且撤销工作不能随别名总量无界增长。
- 不用单一引用计数、TLB确认、IOTLB完成、处理函数排空或超时替代完整复用证明。
- 不建立可注册任意回调的通用辅助MMU或硬件资源框架：参与者必须有类型、在作用准入时有界登记并加入唯一结算根。
- 不在基础版接纳无法给出设备转换和请求队列隔离证明的高级IOMMU功能。

#### 与其他专题的关系和同步要求

- 本节具体化KARCH-002的处理器隔离、KARCH-003的作用/提交闸门/结算终态，以及KARCH-004候选的事实所有者、实例、快照和墓碑
  方向；KARCH-004未确认前，本节自身明确所需身份和目标集合规则，不把其候选当作已生效前提。
- 本节以KARCH-005候选的独立等待和退出/回收里程碑表达地址空间清理。KARCH-006最终确认必须晚于KARCH-005确认，或由维护者
  明确作为同一package共同批准；否则相关同步文本不得取代既有已确认路线。
- KARCH-008提供资源真实性、最小安全组、来源静默、重置和设备特定屏障；它不得用设备图移除、驱动死亡或声明终态替代本节
  硬件隔离与复用证明。
- KARCH-006同步已于2026-08-18随联合package在`memory.md`、`device.md`、`device-graph.md`、`concurrency.md`、`execution.md`和
  `capability.md`生效。测试专题另需覆盖缺页/拆除、固定页/替换、TLB/页表读者、迟到DMA、处理器隔离、
  中断来源/处理函数、实例ABA和批次容量耗尽。

#### 后续专题与重评条件

- KARCH-008决定设备资源授权、声明/重置/IOMMU安全组和具体来源静默步骤；KARCH-009决定远端服务如何交付操作查询；KARCH-010
  决定故障、隔离和终态证据的保存与披露；KARCH-011决定实验接口迁移。
- 若真实消费者需要独立可转移映射租约、共享多请求者DMA域、用户分页器/COW/远程内存、高级IOMMU设备缺页、设备迁移或可转移
  MMIO/中断租约，必须重新评估公共对象和绑定边界。
- 若普通RAM目标地址空间持有导致必要撤销无法表达、类型化参与者无法替代真实通用辅助MMU消费者，或根信用/隔离保留在真实
  平台容量下无法准入，必须重评相应核心选择，不能通过隐藏扫描或概率超售绕过。
- 若平台不能提供可信处理器、TLB、中断、IOMMU或请求者隔离证明，则缩小支持范围、永久隔离对应资源或进入系统终态，不能降低
  复用证明标准。

#### 独立复审结果

首轮内存正确性、硬件隔离、用户/API和治理复审均返回`NOT READY`。候选据此补充关闭前缺页安装者排空、页表层级/父边和地址空间
根复用、TLB附接/刷新正式握手、对象页别名限制、固定页权限、资源处置证明先于终态、MMIO处理器本地排序、PIO调度闸门、DMA
故障世代及中断控制器/处理函数联合静默，并把PCI/IOMMU具体命令降为KARCH-008提供的平台作用计划。

六份条件生效路线候选形成后，全新API/治理复审返回`READY`；内存复审发现旧TLB附接协议仍可能发生内存模型双漏，硬件复审发现
两处旧设备路线顺序冲突。同步候选明确改用共享串行化域或经证明的全序握手，并取代旧中断/DMA简化顺序后，定向复核均返回
`READY`。该阶段KARCH-006及同步路线保持`PROPOSED`；后续已于2026-08-18随联合package最终确认并生效。

### 7. 启动信任链与引导闭包

状态：`CONFIRMED`

KARCH-012已由`root-bundle-and-kernel-closure.md`确认统一production/test Root Bundle transport、禁止`init`/test dispatcher进入Kernel closure，并要求
同仓外部component对Kernel production closure零反向依赖；与本节冲突时以KARCH-012的精确认证root tuple、atomic launch和closure契约为准。

现有讨论输入：`../roadmap/boot-environment.md`、`../roadmap/storage-manifest-bootstrap.md`、
`../roadmap/microkernel-boundary-audit.md`、`../roadmap/principles.md`和`../roadmap/services.md`。另参考本地Linux 6.14源码中的
EFI stub、initramfs、IMA/keyring和kexec机制，只提炼有界加载、不可变交接及反例，不采用其内核丰富策略解析、多来源准入根、
延迟验证、可变命令行或跨内核权限延续。

#### 问题、目标与非目标

本节固定一个启动期间建立的根策略域、首个可信用户态组件、启动强制元数据、引导权限闭包和内核到用户态的不可逆交接。它区分
外部认证来源、组件身份、验证结论和Zero权限，防止“已签名”“由固件加载”“是init”或“处于恢复模式”被解释成环境权限。

目标：

- 一个启动实例只有一个根策略域；全部管理器、验证器、加载器、服务和恢复组件都是其有界、可衰减委托。
- 内核只解释不可由用户态等价强制的小型、有类型、有上限元数据，并精确固定首个验证器身份。
- 把丰富清单、签名/密钥策略、依赖、组件选择、镜像加载、服务编排、更新和恢复留在可信用户态。
- 在首个用户态线程运行前原子安装完整最小权限闭包，失败不留下半启动实例或环境权限。
- 对启动来源、调试/恢复模式、命令行、秘密和跨启动连续性给出关闭式失败规则。

非目标：

- 不冻结密码算法、证书/清单/包/镜像格式、TPM PCR布局、启动介质、文件路径或密钥轮换流程。
- 不决定验证器、加载器、模块管理器和监督者必须拆成几个进程；只固定逻辑权限和失败边界。
- 不决定A/B槽、回滚选择、救援界面、自动重启、降级运行或服务组合策略。
- 不提供内核文件系统、包管理器、通用镜像加载器、依赖解析器或设备驱动选择器。
- 不冻结启动ABI、能力编号、记录布局、摘要字段或兼容迁移；这些由KARCH-011决定。
- 不决定普通服务会话/发布/重启和证据保存/传输；分别留给KARCH-009/KARCH-010。

#### 根策略域与信任术语

- **外部认证根**：固件、平台、硬件或介质提供的来源/完整性证明；它不能直接发行Zero能力。
- **根策略域**：当前启动中唯一的Zero授权委托根，绑定系统身份、启动实例、最小强制元数据和初始权限计划。
- **组件身份**：精确字节或由已认证外层不可歧义绑定的有类型身份；它不等于来源、验证结果或权限。
- **验证结论**：可信验证器对身份、签名域、世代、依赖和策略的判断；它只允许请求启动，不能铸造权限。
- **权限发行者**：内核能力系统；它独立验证目标、根策略域、权限、资源、配额和委托关系后才安装能力。
- **引导执行闭包**：首个可信用户态运行时开始自管理前不可缺少的固定代码、只读资源和初始能力；不是系统包依赖图。

每次启动只建立一个根策略域实例。固件密钥、平台密钥、恢复密钥、组件签名密钥和用户态局部密钥必须作为同一根策略的有作用域
委托，不能形成互相替代的平行准入根。根策略域默认仅在当前启动有效；没有持久、单调且抗分叉发行者时，先前启动的身份、权限、
世代或序列化引用一律不能重验证为当前权限。

外部来源只认证一个不可变的**根策略描述元组**，至少绑定系统身份、启动模式、根策略/密钥集合身份、首验证器构件与启动描述身份、
初始能力计划身份及适用世代约束。内核中的一次性引导权限构造器是该元组的规范消费者和根策略域唯一创建者：它在同一线性化点
验证规范化元组、选出唯一启动实例并关闭全部替代创建入口。多个来源给出不一致元组、组合规则不唯一或无法证明同一元组时关闭式
失败；外部密钥之间是认证关系，不是Zero能力委托，只有根策略域建立后产生的能力派生才是权限委托。

#### 内核强制元数据

首个可信用户态线程启动前，内核只可信消费以下类别：

```text
当前启动/来源实例
内核及最小引导构件的精确身份
根策略/密钥集合身份和时期
系统身份及最低允许世代（若有可信持久来源）
封闭启动模式
首个可信组件身份
首个可信组件的固定启动描述身份
内嵌、有版本且有上限的初始能力计划身份
引导内存范围、所有者、不可变性和回收条件
固件退出、最终内存图和不可逆交接状态
启动用户态前必须成立的隔离前置条件
恢复或调试根能力是否允许创建及精确接收者身份
```

- 每个字段固定类型、长度/数量上限、默认值、重复/未知处理、发行者、生命周期和失败语义。未知关键字段、重复字段、范围错误、
  不满足可信世代下限或来源不明时，在根权限发布前关闭式失败。
- 内核强制元数据是封闭模式和能力计划的索引，不是可序列化能力列表；清单不能直接携带能力句柄、任意权限位、物理地址、设备标识
  或环境权限。
- 驱动、包、服务、兼容、布局、依赖、重启和用户体验字段不得进入内核强制模式。新增字段必须证明用户态无法等价强制并重新接受
  TCB审查。

#### 启动环境规范化

- 启动环境只把提供者特定输入规范化为有类型、有上限、不可变的范围、所有者、可寻址性、缓存类别、固件生命周期、资源账本和
  交接完成事实。无法无歧义规范化的输入标为未知、保留或拒绝，不能由下游猜测。
- `boot_env_finalize()`或等价提交后，查询入口、固件分配、最终内存图和所有权交接不可回退；用户态只接收已导入的不可变值、
  封印内存视图和能力。
- 启动环境不是系统构件目录、服务定位器、驱动注册表或丰富策略语言。Production早期策略默认空白。
- 外置引导包仅作为边界明确、只读、不可执行、封印的候选构件交接；来自EFI系统分区、网络或其他介质不自动获得执行权。

#### 首个验证器与丰富验证

- 内核从已认证外层构件中精确固定一个首个验证器身份；不能先相信待验证包内的清单，再由该清单选择验证它自己的验证器。
- 首个验证器要么嵌入已认证内核/引导构件，要么作为由外层精确身份绑定的独立有类型构件交接。
- 首个验证器使用固定预链接引导ABI，或由根策略描述元组精确绑定完整启动描述：可执行范围、入口、加载地址约束、初始栈/只读数据、
  页权限和初始上下文。启动它不得解析待验证包中的ELF/PE头、入口、重定位或布局建议；丰富加载器只在首验证器运行后可信。
- 内核验证候选范围、页所有权、精确字节长度、不可变只读后备和首个验证器精确身份；用户态验证器解析包封装、成员清单、签名、
  密钥域、系统身份、世代、依赖和配置。
- 验证器使用自身受限授权请求内核签发**已验证启动授权**：可信加载器可以先从已验证候选构造最终封印执行映像，验证器再把该
  映像的精确可执行/只读范围、入口、初始上下文约束和来源候选一并纳入请求。该一次性、不可扩权授权绑定根策略实例、验证器实例、
  精确封印候选与最终执行映像、组件身份、规范化能力计划、允许的管理器范围、有效期和消费实例。
- 消费提交时，内核把授权绑定到精确目标进程实例，并验证全部初始可执行页、入口和初始上下文来自该封印执行映像及授权范围；
  不允许额外可执行页、替换入口或未授权运行时。后续动态装载需要新的已验证启动/装载授权，不能借首个授权扩大代码来源。
- 内核只验证这些结构、安全范围和调用者委托，不解析丰富签名策略；管理器不能自行构造或扩大该授权。需要转移、撤销、等待或
  查询时它按KARCH-003严格准入成为公共对象，否则可作为有作用域能力节点。消费、取消和失效均只有一个终态。
- 验证成功只允许持有者请求启动；内核仍验证目标进程、根策略实例、权限、配额、范围和能力派生。“签名有效”不能成为直接启动、
  硬件声明或环境权限。
- 验证器负责信任判断，加载器负责镜像格式、重定位、TLS、栈和地址布局，管理器负责组件集合、启动顺序、委托和恢复。三者可以
  暂时同进程，但不能混合规范事实或让加载/管理策略进入内核。

#### 引导权限闭包与交接提交

首线程提交前的引导执行闭包只包含：首验证器精确代码与固定启动描述、其只读根策略描述、待验证候选的封印只读视图，以及使该
验证器能够验证并请求后续启动的枚举式初始能力计划。固件服务、设备管理器、驱动、存储/文件系统提供者、普通模块及其依赖图均
不是内核引导执行闭包；它们在首线程提交后由可信用户态验证和组合。

首个进程只获得内嵌能力计划逐项允许的最小集合：

```text
精确进程/线程自管理授权
受限的后续进程构造授权
根策略明确授予的管理器授权
只读封印引导资源视图
必要的固件快照或发现入口
预留的能力表、结果和结算容量
可选且衰减的内核诊断读取授权
仅经认证调试模式存在的调试根授权
```

- 不存在因PID、启动顺序、文件路径、签名或`init`身份自动获得的全能句柄。
- 根进程构造、映射、能力安装、初始上下文和所有容量验证完成后，以首线程首次启动作为不可逆内核到用户态交接提交。
- 初始根权限没有来源持有者能力，它是一次性内核引导构造器消费已认证根策略描述后创建的封闭内在授权，不构成普通环境权限例外。
- 同一提交事务绑定根策略域实例、目标进程/线程实例、固定启动描述、规范化能力计划、全部映射/作用闸门、撤销域、结果和结算根；
  在所有容量及失败终态已预留后，能力安装和首线程可运行性只允许全有或全无。
- 提交原子选出唯一推进所有者并关闭根构造入口。提交前失败不得留下可运行进程、部分能力或第二根策略实例；提交后失败按普通
  进程死亡和作用结算处理，不能回滚成“未启动”。
- 预期自管理的首个进程必须在首次启动前取得全部必要且受限的自身/加载/发现权限；缺失时稳定失败，不能退回环境self权限。
- 交接终态只证明精确根进程实例已经启动且初始能力完整安装，不证明模块、驱动、服务、目录或系统已经就绪。
- 根交接没有外部调用者回复模型：内核内部唯一引导状态始终可判定未提交、提交中、已提交或终态，任何重入路径只继续或观察同一
  根结算，不会创建第二个根进程。首线程开始执行后证据输出失败不能触发重试。
- 已验证启动授权的签发和消费若对用户态可能出现未知提交，必须完整使用KARCH-003操作身份、规范化请求、预先存在的查询授权、
  终态保留和防重复消费；不得把普通回执或首次返回值当作唯一恢复锚。

#### 启动模式、命令行与调试

- 启动模式是封闭枚举，例如生产、调试、集成和恢复；模式来源必须被外部认证链或根强制元数据绑定。每种模式有独立、不可临时
  扩权的能力计划。
- 普通命令行不是根策略来源，只能携带非秘密、非安全的有界选择项。它不能关闭验证、替换根密钥、降低世代、启用调试、授予能力
  或选择任意待执行路径。
- 命令行不得包含密钥、令牌、凭据或解锁材料；普通日志只允许输出白名单字段或摘要，不能完整打印原始命令行。
- 调试模式只有在认证选择成立时才允许创建调试根。若调试管理器就是首验证器，调试根在其首线程前直接绑定；若它是后续独立进程，
  根提交只安装绑定精确调试管理器身份和能力计划的一次性启动授权，实际调试根在该管理器首线程前由内核直接安装。普通初始化
  进程永不临时持有可转移的调试根；身份不符、授权消费失败或安装失败时关闭式失败。
- 调试/集成模式不关闭NX、W^X、能力验证、处理器隔离或IOMMU安全；测试清单不能申请调试根或故障注入根权限。

#### 密钥、秘密与抗回滚

- 私有签名密钥不进入内核、引导构件、系统分区包或普通引导内存。公开验证密钥可以位于已认证闭包，但内核只固定密钥集合身份、
  时期、系统身份和最低世代，不解释包签名策略或轮换流程。
- 签名只证明来源/完整性，不提供保密。秘密使用目的绑定、单消费者、封印交接；消费后清零临时后备和失败路径副本，不进入命令行、
  普通包明文、日志、转储、回执或可重复查询投影。
- 没有TPM密封、设备密钥或等价秘密根时，不能声称系统分区上的明文秘密安全。
- 没有可信持久单调状态时，当前构件携带的最低世代只能约束该已认证构件内部选择，不能宣称跨旧引导构件抗回滚。随机新鲜值不能
  替代持久抗回滚证明。
- 若平台声明跨启动抗回滚，必须在根提交前提供有事务语义的持久世代所有者：读取当前下限、取得并发启动隔离、决定候选世代、
  原子推进或保留可恢复决策记录，再允许根策略域发布。先发布根后推进下限不安全；先推进后启动失败必须形成不会静默回退的明确
  不可用/恢复终态。掉电和丢失回复恢复锚位于易失引导进程故障域之外。
- 抗回滚允许同一获准软件世代多次独立启动；抗重放另行保护一次性启动授权、旧能力和旧操作不被再次消费。两者不能共用一个
  含糊世代计数器。
- 恢复模式若允许旧版本或修改世代/密钥，必须由预先认证的独立受限能力计划明确授权；验证失败不能临时降低生产要求。

#### 恢复与跨内核交接

- 根验证器/管理器死亡后的自动恢复只有在故障前已把受限恢复授权委托给同一根策略域中、位于失败所有者故障域之外的监督者时
  才受支持；失败组件不能发行自己唯一的恢复权限，也不能形成循环重新发现。若验证器、管理器和监督者同进程且没有外部恢复主体，
  自动恢复明确不受支持，死亡后进入安全不可用或系统终态。
- 恢复提交必须与旧根管理租约入口关闭、旧管理器提交隔离、新管理器实例发布和恢复授权消费共同线性化。普通派生授权只有显式
  设计为跨管理器存活时才保留；其余委托结算或重新授权，不能让旧、新管理器同时拥有可提交根策略权力。
- 恢复创建新的进程、发布、会话和作用实例，重新验证组件身份和权限；旧能力、会话、投影或操作不能透明重定向。
- 内核只关闭入口、撤销显式绑定授权、隔离作用并形成终态；备用槽、回滚、修复、降级、重启或停机由仍有权的用户态或外部平台决定。
- 无存活恢复主体时系统可以保持安全但不可用，或进入系统终态；内核不能通过启动未验证后备组件恢复可用性。
- 基础版本不支持`kexec`式跨内核继续运行。未来若引入，后继内核、引导包、根策略身份、配置和命令行组成一个认证元组，并建立
  新启动实例；不继承能力、声明、DMA、会话、秘密或未经认证策略。继承测量日志只能作为证据。

#### 容量、失败终态与可扩展性

- 内核强制元数据、候选构件、引导范围、能力计划、首进程映射/能力、验证结果、查询、结算和恢复委托均有编译期/平台/根策略上限。
- 根提交前原子预留最坏启动结果、已验证启动授权、可选外部恢复委托、进程/映射/能力结算、终态和隔离保留容量；固件退出后容量
  或身份失败进入封闭安全停止、等待预认证外部恢复或系统终态之一，不能继续未验证启动或返回固件。
- 引导闭包不能按包依赖动态无限增长；丰富系统依赖闭包在用户态受配额验证。内核不扫描全部包、密钥、服务或设备形成根提交。
- 任一范围、身份、强制字段、隔离前置条件、首进程能力或容量无法证明时，不建立根策略域或不提交首线程；固件退出后不能回退。
- 引导包验证失败可以由有权管理器选择另一个预授权候选；首个验证器身份失败时不能解析同一未可信包寻找替代验证器。
- 作用已隔离但资源不可复用时保留KARCH-003/KARCH-006有类型隔离终态；重启或恢复不能强制释放。

#### 主要替代方案及不采用原因

- 不在内核解析丰富清单、密码策略、依赖和恢复流程：扩大TCB并把可更新策略固化为内核配置语言。
- 不完全信任固件验证后的任意包：外部认证来源不等于Zero权限计划，且平台来源和撤销语义不同。
- 不让清单序列化能力句柄或任意权限：这会形成环境权限和ABI耦合。
- 不允许普通命令行启用调试、跳过验证或降低世代：测量输入不等于授权输入。
- 不在验证失败时自动选择旧版本或未签名后备：恢复策略属于受限用户态且必须预认证。
- 不永久把全部系统构件嵌入内核构件：可以作为过渡基线，但长期会放大闭包、更新和密钥轮换成本。
- 不继承前一内核的能力和硬件作用：测量历史或后继内核签名不能证明旧权限可安全延续。

#### 与其他专题的关系和同步要求

- 本节建立KARCH-001微内核边界和KARCH-003权限发行模型下的唯一启动根；采用KARCH-004候选的启动实例/持久发行者方向，但在其
  未确认前由本节自身明确禁止无持久发行者的跨启动重验证。KARCH-007最终确认必须晚于KARCH-004确认，或与其共同批准。
- 首进程交接使用KARCH-005候选的启动/死亡里程碑和KARCH-006候选的映射封印/资源结算；KARCH-007最终确认必须晚于这些依赖
  确认，或由维护者明确作为同一package共同批准。
- KARCH-009从首个可信用户态首线程成功启动后接管普通IPC、发布、会话、服务启动和监督恢复；KARCH-010决定启动/验证/调试证据
  的记录、脱敏和披露，证据不能反向成为根权限。
- KARCH-007同步已于2026-08-18随联合package在`principles.md`、`microkernel-boundary-audit.md`、`boot-environment.md`、
  `storage-manifest-bootstrap.md`、`services.md`、`device.md`和`debugging.md`生效。

#### 后续专题与重评条件

- 若首个验证器必须外置且无法由已认证外层精确绑定、引入持久TPM/DICE/远程证明、加密根盘需在可信用户态前使用秘密、支持网络
  启动/多个来源、多个独立根策略域、远程调试授权、动态无限引导闭包、休眠恢复或跨内核交接，必须重评相应边界。
- 若实证证明用户态验证器无法在不扩大未验证执行面的前提下建立首个可信组件，才重新评估把最小密码验证纳入内核；不得以实现
  便利为理由提前扩大TCB。

#### 独立复审结果

首轮信任链、安全、用户/API和治理复审均返回`NOT READY`。候选据此增加已认证根策略描述元组与一次性内核构造器、首验证器固定
启动描述、一次性已验证启动授权、全有全无根提交、内部唯一引导状态、持久世代事务、旧/新管理租约切换、精确引导执行闭包和
独立调试管理器启动授权，并形成七份条件生效同步路线。

全新复审发现同步路线一处误把验证器写成授权发行者，且启动授权尚未绑定最终执行映像，服务路线仍保留管理器自行验证的旧职责。
修订为验证器只请求内核签发、授权绑定最终封印执行映像/入口/初始上下文/目标进程，并明确取代旧双重验证职责后，信任链、接口和
治理定向复核均返回`READY`。KARCH-007及同步路线已于2026-08-18随联合package最终确认并生效。

### 8. 固件、设备、中断与驱动

状态：`CONFIRMED`

现有讨论输入：`../roadmap/device-graph.md`、`../roadmap/device.md`、`../roadmap/boot-environment.md`和
`../roadmap/services.md`。另参考本地Linux 6.14源码中的irqdomain、共享中断、UIO/VFIO及MSI机制，只提炼分层路由、屏蔽和反例，
不采用其全局IRQ编号、任意回调注册、内核驱动框架或把eventfd当作完整中断协议。

#### 问题、目标与非目标

本节固定固件提供者、规范化证据、运行设备图、资源描述、安全声明组、声明生命周期、中断事件和用户态驱动权限的关系。

目标：

- 分离固件证据、设备图事实、Catalog投影、声明所有权、资源授权、KARCH-006硬件作用和驱动/服务生命周期。
- 使提供者替换、热移除、拓扑变化、驱动死亡和声明撤销关闭新入口并有界结算，不透明复用旧实例。
- 让最小安全声明组由内核可信事实计算，扩大范围由管理器完整、显式接受，提交全有或全无。
- 为中断事件固定持久投递、精确确认、重启、溢出、撤销和来源静默边界，不为每次投递创建能力对象。
- 让驱动在安全基线取得声明和资源授权后启动，独立发布就绪，再由Registry发布服务；各阶段互不替代。

非目标：

- 不冻结ACPI/DT解释器、PCI枚举器、特定总线、设备类、驱动协议、寄存器脚本或平台静默步骤。
- 不重开KARCH-006的MMIO/PIO/DMA/路由/向量隔离与复用证明。
- 不决定普通服务会话、对端死亡、Registry协议或客户端迁移；这些由KARCH-009决定。
- 不冻结公共ABI、记录布局、错误码、能力位、schema编号或现有实验Device对象兼容；这些由KARCH-011决定。
- 不把扫描、视图、建议、回执、资源包、READY或工作流阶段默认对象化。

#### 规范事实与分层所有者

| 事实 | 规范所有者 |
|---|---|
| 启动期不可变固件表和关键有类型事实 | 启动环境/引导来源 |
| ACPI/DT等原生命名空间、方法、Notify/GPE语义 | 对应用户态固件提供者实例 |
| 提供者清单、原生关系和资源候选证据 | 提供者清单实例 |
| 已协调实体、关系和规范资源描述 | 内核运行设备图分片 |
| IOMMU、请求者、重置、共享控制器和路由安全事实 | 内核可信扫描/协调所有者 |
| 最小安全声明组与声明实例 | 内核声明/资源仲裁器 |
| MMIO、PIO、中断和DMA实际作用及资源处置 | KARCH-006有类型作用所有者 |
| 驱动选择、组合、启动顺序和恢复策略 | 用户态设备/系统管理器 |
| 精确驱动进程就绪 | 该驱动/提供者进程实例 |
| 服务发布 | KARCH-009 Registry名字空间所有者 |

固件证据、设备描述和资源授权始终分离。原生指针、ACPI对象、DT偏移/phandle和UEFI句柄只存在于提供者私有attachment，不能
跨边界充当身份或授权。Catalog、管理器缓存和日志是投影，不是第二设备数据库。

#### 固件提供者与证据

本文所称**附着关系**（attachment）是提供者私有原生对象与内核接纳事实的实例绑定；**记录模式**（schema）是有版本的有类型记录
契约；**原生说明符**（specifier）是尚未被错误压平的提供者本地域描述；**验证令牌**是目的绑定、不可转作权限的事实重验证凭据；
**快照锚**是同一投影切面的不可变定位事实。

提供者是证据适配器，不是驱动、声明所有者或硬件权限发行者。每项证据至少绑定：

```text
提供者身份和实例
提供者本地稳定键及attachment实例
schema身份/版本、关键性、长度上限
不可变证据修订和来源
有类型原生关系
资源候选及有界原生扩展
```

- 未知可选记录可以跳过；未知且影响权限/安全的关键记录关闭式失败。
- 规范化字段不能过早丢弃地址域、窗口/翻译、缓存、共享、控制器、重置和路由语义；必要原生扩展必须有类型、有版本且有上限。
- 提供者声明不能直接铸造物理区间、端口、GSI/BDF、配置空间、IOVA、DMA或中断权限。
- 启动环境交付不可变表快照和关键事实；运行固件服务解释完整命名空间和动态语义。运行提供者不能把启动期裸指针重新提升为权限。
- 已复制并由内核接纳的不可变事实可以在提供者死亡后继续存在；依赖提供者在线执行的方法/事件立即不可用，并按明确绑定触发
  受影响声明/作用关闭或降级。

提供者清单事务明确声明**完整替换**或**增量变更**。完整替换中缺失的旧记录等价显式撤回；增量变更必须列出新增、替换和撤回
集合，缺失项保持不变。事件缺口、修订不连续或撤回集合不完整时冻结该来源的新声明入口并要求重新提交完整清单，不能沿用旧
`PRESENT`事实猜测设备仍存在。事务只在一个有界提供者/协调分片原子提交：验证全部记录、关系、资源和容量后发布新修订；失败
保留上一完整修订，不能发布部分清单。任何撤回/替换提交必须与受影响实体的新评估、声明和作用入口关闭共同线性化；后续声明
重验证必须包含提供者清单实例/修订，不能在清单新、图旧的窗口提交。替换创建新来源实例，旧attachment、游标、验证令牌和事件
不能透明重定向。

#### 运行设备图与协调

运行设备图不是固件命名空间副本，也不是单父子树。实体绑定图来源/所有者实例、内核实体身份、实体实例、生命周期、资源集修订和
关系修订；关系至少可表达总线、固件包含、中断、IOMMU、供电、时钟、重置、DMA和依赖。

- 不使用全系统单一图世代。提供者清单修订、协调分片提交修订、实体实例、资源集修订、关系修订和快照锚分开。
- 实体和关系路由到有类型分片；分片迁移、拆分或合并创建新路由实例并隔离旧路由。
- 跨分片关系按关系类型和来源实体路由到唯一规范关系分片；每个端点还按关系类别拥有一个**关联完整性所有者**，规范记录全部
  已提交入边/出边集合的切面和修订。关系创建/撤回必须以有界多所有者协议同时提交关系事实和端点关联切面；失败时安全查询只
  观察旧完整切面或关闭相关声明入口，不能观察半更新。反向缓存仍只是投影；证明“没有其他入边”必须查询关联完整性所有者或
  消费其目的绑定完整性令牌。协议不能引入全局图锁。
- 协调提交冻结有界参与者/依赖集合，验证提供者与图来源实例、可信扫描事实和证据冲突，然后原子发布该分片锚。
- 影响资源真实性、安全组、重置、路由或隔离证明的变化必须同步关闭新声明/作用提交入口；纯展示变化只使相关投影陈旧。
- 无法把固件PCI证据与可信功能匹配时保持未解析并阻止声明，不能猜测为平台设备。

实体生命周期至少区分：

```text
已发现 -> 当前存在 -> 静默/结算中 -> 已移除
               \-> 被阻止或未解析
```

“当前存在”只表示图已接纳存在事实；**存在性墓碑**记录旧实体已移除，是独立不可变生命周期事实，可以在作用结算中发布并标记
“结算中”。声明/作用终态另行发布，不能改写存在性墓碑或被墓碑替代。“已移除”不证明KARCH-006资源已经`RELEASED`。相同物理
设备重新出现时创建新的来源、实体、资源和声明实例。

#### 资源描述与Catalog投影

资源描述至少保留资源身份/实例、资源集修订、生产者/消费者角色、来源地址域、处理器翻译地址、范围/窗口、缓存/粒度、共享约束、
可请求权限、来源、有界原生扩展和控制器/依赖关系。中断身份是中断域实体、原生specifier和规范属性，不是裸GSI或IRQ号。

- 资源描述不是权限；其中可请求权限和最大范围必须由内核资源仲裁器根据可信资源类型、安全事实和根约束派生，提供者字段只能
  缩小候选用途，不能扩大权限。资源能力必须绑定精确来源、实体、资源和声明实例。
- 资源事实由图拥有，分配/租约/作用状态由KARCH-006资源域拥有，不能保存两份可冲突状态。
- Catalog是按能力衰减的只读投影，可分别授权实体概要、关系、可请求资源、声明组原因、验证依赖和敏感原生细节。
- 普通驱动不需要看到裸物理地址、端口、GSI、BDF到权限映射或其他成员隐藏资源。原始值即使披露也不是再次请求权限的凭据。
- 分页绑定可见性授权、策略实例和同一快照锚；游标/验证令牌不是持有者权限。计数、排序、截断、错误和时序不能泄漏隐藏实体。
- 聚合/脱敏视图不能用于声明提交；提交使用精确依赖集合或目的绑定验证令牌重新核验规范事实。

#### 最小安全声明组

内核分别维护请求者/IOMMU隔离、ACS/对等访问、多功能/共享请求者、重置、共享MMIO/PIO/中断/控制器、保留内存和桥/热插拔依赖。
最小安全声明组是在精确图/关系修订及每项可信扫描事实所有者实例/修订上对相关约束求出的有界闭包，不是永久独立组对象。

- 调用者可以请求单实体，但不能决定最终声明单位。
- 评估返回完整组成员及实例、逐项扩大原因、共享资源影响、重置/IOMMU风险、内核派生的最大资源/权限、依赖指纹、schema和期限。
  依赖指纹覆盖提供者清单、图/关系/关联完整性/资源修订，以及IOMMU、请求者、ACS、重置、共享控制器、保留内存和热插拔事实
  的规范所有者实例与精确修订。
- 扩大接受必须携带完整成员集合和评估指纹，不能只传布尔“接受扩大”。未知关键原因、成员/关系变化或过期均稳定返回陈旧。
- 管理器拒绝扩大时不得退回不安全单实体声明；超过成员/依赖上限时整体拒绝，不能分页后分批提交。
- 管理器只有持有覆盖全部组成员和扩大原因的**组审查授权**时才能接受扩大；若安全闭包包含不可披露成员，系统必须提升到有权
  审查者或关闭式拒绝，不能用不透明布尔接受绕过知情同意。脱敏Catalog的存在隐私不得削弱声明安全审查。
- 同一不可隔离组不能交给不兼容所有者域。基础版本一个组由一个驱动故障/权限域拥有；多进程协作需真实消费者后重评。
- 重置若影响声明外实体，必须扩大协调范围或拒绝操作。无法证明请求者隔离时，不可信驱动声明失败；受信未隔离模式必须独立、
  显式且不可作为自动后备。

#### 声明操作与生命周期

声明评估是不可变结果或目的绑定验证令牌，不是公共建议对象。声明本身满足公共对象准入，因为它拥有稳定所有权、资源派生、撤销、
等待、结算和终态。

```text
未声明 -> 提交中 -> 已声明 -> 撤销/结算中 -> 终态
```

声明提交必须：

- 使用提交前由管理器及本声明已选择的可选故障域外监督者共同可发现的操作身份/查询锚，绑定规范化请求、管理器授权、精确评估、完整接受组、未运行
  目标进程，以及管理器控制授权、目标声明授权、成员资源授权和可选监督/接管授权的确定预留槽/实例。
- 重新验证来源/实体/资源/关系实例、最小安全组、目标、权限、范围、配额和最坏结算/隔离保留容量。
- 在一个有界内核事务中全有或全无地发布声明、管理器/监督控制授权和有类型成员资源授权；设备仍保持安全、屏蔽、未激活基线。
- 同操作身份同请求返回同一结果，不同请求冲突。未知或不可披露不能建议重提；保留到期后需重新发现并排除旧声明才能新建操作。
- 丢失回复后，管理器或预定监督者通过共享查询锚取得是否已提交、精确声明实例、各预安装授权的槽/实例、目标进程和安全后续动作。
  已提交结果保证这些预定授权已完整安装；未完整安装则不得提交。任一主体因此可以按其权限继续控制、接管或撤销，不依赖首次
  回复交付唯一句柄。

声明公共契约为：

- 普通能力位置`close`只放弃该位置，不释放或撤销声明。
- 持有声明控制/释放权的所有者可以请求正常释放；持有撤销父授权、明确管理租约或资源安全授权的主体可以请求撤销。驱动死亡、
  图移除、拓扑变化和故障也是有类型触发；全部触发通过原子加入或观察选出一个关闭主原因和唯一结算根。
- 等待/查询分别选择声明生命周期主结果、入口关闭、总体结算终态或具体成员资源终态；结果不可消费，保留与墓碑遵守KARCH-003。
- 声明生命周期主结果不等于KARCH-006作用结算。总体终态内联入口关闭、总体作用安全、结算结果/失败范围、剩余有界债务和每种
  资源处置计数，并以有界不可变明细定位各成员资源/作用终态。混合`RELEASED/RETAINED/QUARANTINED`不能压成单一成功值。
- 资源重新签发需重新计算当前安全组，并证明新组所需的全部旧资源终态为`RELEASED`；单个已释放成员不能绕过仍共享的重置、
  路由或隔离闭包。图移除、驱动死亡或声明撤销只触发结算，不是复用证明。

管理器死亡默认关闭新评估/声明入口。每个声明在准入时必须二选一：绑定管理器租约并在其死亡时撤销，或作为独立声明绑定一个
位于管理器故障域之外、预先安装的监督/接管授权。没有后继控制主体的独立声明不得接纳。替代管理器只可通过该授权查询、接管或
撤销精确声明实例；通用滚动升级/adopt超出基础模型，真实需求出现时重评。

#### 中断事件对象与投递

`INTERRUPT_EVENT`满足公共对象准入：它绑定精确来源/资源/声明/路由/向量/作用实例和流时期，跨等待、确认、重启、撤销和终态稳定
存在。路由租约、向量和处理函数是内部作用；每次投递只是不可变记录，不创建能力对象。

状态至少区分：

```text
屏蔽空闲 -> 布防中 -> 已布防 -> 已投递并屏蔽
                               -> 确认保持屏蔽 -> 屏蔽空闲
                               -> 确认并重启 -> 已布防或故障屏蔽
任一非终态 -> 撤销中 -> 来源静默 -> 路由排空 -> 作用终态
```

投递记录至少包含事件实例、流时期、不可回绕序号、触发/服务模型、计数精度、观察计数或饱和下限、合并、粘性溢出、是否需要服务、
首末时间、来源/路由快照和可选有类型提供者快照。

- 电平投递表示来源需要服务/排空，不表示发生一次。驱动完成设备级清除后请求重启；来源仍断言时可立即形成下一投递。
- 边沿来源只有在具备可靠计数/队列、粘性待处理及可检测溢出，或设备状态可重新扫描时，才可采用长期“投递后屏蔽至用户确认”
  模式。无法观察屏蔽期间丢失且不可重新发现的边沿必须拒绝、由可信内核有界捕获机制处理，或保持关闭式屏蔽；不能声称未知丢失
  已被合并/溢出标记。只有提供者证明可靠硬件计数/队列时声明精确计数，否则明确为合并或仅需服务。
- 计数饱和不回绕，容量耗尽设置粘性溢出；读取不能清除溢出。不可重新发现来源在恢复证明前保持屏蔽或进入终态。
- 序号重复前轮换流时期/事件实例，或保持来源屏蔽进入关闭式终态。旧确认绑定旧分段，保留有界结果/墓碑。
- 粘性溢出只能由绑定精确事件/流时期的有权恢复操作清除：该操作必须完成设备/提供者重新扫描、结算旧投递并轮换恢复世代，或
  保持屏蔽进入终态；普通读取和确认不能清除。

确认必须验证事件授权、事件实例、流时期、精确序号和规范处置：

- 同一投递同一处置重试返回冻结结果，不同处置返回冲突；序号本身不授权确认。
- 确认/重启、硬件解除屏蔽、来源屏蔽/禁止和路由撤销共享串行化域，或使用经证明的全序握手。重启在硬件后置条件读回前保持在途
  结算参与者，不得提前发布`ARMED`或冻结成功。撤销先胜时取消或等待在途重启；重启先胜时撤销在其完成后重新屏蔽并验证，迟到
  硬件写不能在终态后解除旧来源。
- 读取、复制失败、等待取消、线程死亡和能力位置关闭都不隐式确认、消费或重启。
- 驱动死亡不是隐式确认。撤销先隔离驱动控制面，再取得KARCH-006要求的来源、路由、控制器、处理函数和事件联合静默证明。

基础版不把互不信任驱动的共享物理电平线拆成独立事件。支持共享线时二选一：一个`INTERRUPT_EVENT`代表整条线，由同一安全域
可信适配器判源/服务；或建立内核拥有的物理线父状态，子事件只在各来源可独立屏蔽/判源时存在。父状态只有在本轮全部子来源已
结算、重新判源完成且无兄弟撤销阻塞时才解除整线屏蔽；成员撤销、父线重启和路由结算共同线性化。普通MSI无逐向量屏蔽时按整个
MSI块/设备来源结算。

#### 驱动启动、就绪与发布

```text
取得KARCH-007已验证启动授权
    -> 构造未运行驱动进程
    -> Catalog发现和声明评估
    -> 预留声明/结果/资源安装容量
    -> 原子提交声明，硬件保持安全基线
    -> 启动驱动
    -> 驱动建立必要KARCH-006作用
    -> 以一次性、声明绑定授权发布精确进程+声明的就绪/失败
    -> 管理器验证就绪
    -> 请求KARCH-009服务发布
```

- 驱动映像、签名、匹配、路径和profile不授予硬件权限；内核独立验证启动授权、声明、目标、资源、权限和配额。
- 声明成功不等于驱动已执行、设备已激活、驱动就绪或服务已发布。就绪只表示用户态profile定义的初始化完成，不证明资源可复用。
- 声明提交时，内核向精确驱动进程预安装一次性、声明绑定的就绪发布授权，并向管理器及可选预定监督者预安装衰减查询授权。驱动以操作身份发布不可变
  `READY`或`FAILED`主结果；结果由声明/驱动生命周期所有者保留，可幂等查询，回复丢失不允许第二个矛盾结果。授权发行者是内核，
  具体profile语义由可信用户态定义。
- 发布失败不回滚声明或就绪；管理器选择重试发布或撤销声明。KARCH-009定义客户端会话，不在本节继承旧连接。
- 驱动死亡关闭明确所有者绑定作用并触发声明结算；重启创建新进程、声明、作用、就绪和发布实例。`RETAINED/QUARANTINED`
  禁止普通重绑。

#### 热移除、提供者替换与恢复

```text
暂存来源/拓扑变化
    -> 计算有界受影响实体、关系和资源
    -> 关闭受影响新评估/声明/作用提交
    -> 发布实体静默/来源替换入口关闭
    -> 撤销受影响声明/资源授权
    -> 由KARCH-006隔离既有作用并收集资源处置
    -> 发布后继实例或已移除墓碑
```

- Surprise removal不等待驱动确认。可以先发布“已移除、结算中”，但不能提前宣称资源可复用。
- 仅提供者进程替换时，已经复制并接纳且不依赖在线方法的图事实、实体和声明可以保持；在线attachment/method创建新提供者实例并
  使相关操作陈旧。只有物理存在/资源/安全事实变化或在线提供者依赖是声明前提时，才进入上述移除/撤销流程。
- Tombstone保留足够来源/实体/资源实例拒绝旧声明、确认和破坏性重试。
- 热增加扩大既有声明安全组时，优先阻止新实体；若平台不能维持旧声明边界，则撤销整个旧声明闭包。
- 事件缺口、溢出或来源替换要求重新扫描，不能由序号推断实体仍有效。

#### 容量、性能与失败边界

准入必须覆盖提供者/attachment、单清单记录/字节、协调参与者/依赖、图分片实体/关系/资源/墓碑、快照/游标/schema/验证令牌、单实体
资源数、安全组成员/原因、在途声明及查询保留、每声明资源/作用/结算分片、不可丢移除/终态事件、中断投递/旧分段/确认，以及
每提供者、管理器、声明域和系统根级结算/永久隔离保留。

- 容量耗尽在准入前拒绝/背压，或冻结受影响来源/声明域；不能截断安全组、覆盖墓碑、丢弃移除/终态或概率超售隔离信用。
- 提供者或管理器不能耗尽无关域完成结算的根保留。单图/协调操作只触及已声明分片和有限依赖，不遍历全系统。
- 规范身份空间耗尽时轮换不可混淆实例；无法轮换则局部关闭式失败，不能回绕。

#### 主要替代方案及不采用原因

- 不保留扫描、视图、建议、回执、控制和资源包等工作流公共对象：它们主要表达用户态步骤并放大能力/生命周期开销。
- 不让内核在单次`claim(device)`中静默扩大组：管理器必须在提交前审查完整成员和风险。
- 不建立永久安全组对象：组是随拓扑/资源事实变化的计算闭包，独立对象会增加陈旧和ABA；真实多进程所有者域出现后重评。
- 不把声明、驱动启动、就绪和Registry发布做成跨故障域原子事务：它会把用户态工作流提升为内核策略并需要持久协调器。
- 不先启动驱动再请求声明：会产生可运行但缺少完整硬件权限的补偿窗口。
- 不把提供者或Catalog作为设备图权威，也不让用户态“已静默”替代KARCH-006证明。
- 不用eventfd、可回绕计数器或每投递能力替代中断事件对象：缺少来源、确认、实例和终态语义。

#### 与其他专题的关系和同步要求

- 本节具体化KARCH-003作用/终态、KARCH-004候选事实/实例/投影、KARCH-005候选生命周期、KARCH-006候选硬件隔离和KARCH-007
  候选已验证启动授权。KARCH-008最终确认必须晚于这些依赖确认，或由维护者明确作为同一package共同批准。
- KARCH-006消费本节有类型声明/资源授权和设备特定隔离计划，返回作用身份、提交状态、隔离范围和资源处置；计划只能选择内核实现
  的封闭、有版本、有上限安全原语，不能包含AML、任意寄存器脚本、驱动回调或普通IPC。
- KARCH-009定义Registry、会话、客户端故障和服务替换；KARCH-010定义设备/声明/中断证据长期保存与披露。
- KARCH-008同步已于2026-08-18随联合package在`device-graph.md`、`device.md`、`boot-environment.md`和`services.md`生效。

#### 后续专题与重评条件

- 若一个安全组必须由多个不同故障域协作、管理器滚动升级需现有声明显式adopt、SR-IOV/PASID/SVA/ATS/设备迁移改变所有者模型、
  安全闭包无法维持固定上限、提供者需跨启动保持同一来源连续性、热插拔控制器需独立所有权，必须重评对应边界。
- 若Registry发布必须与声明跨故障域原子可见，必须与KARCH-009共同重开，而不是增加隐式内核事务。
- 若`INTERRUPT_EVENT`对象吞吐/容量实证不可接受，可以重评批量共享表示，但不能放宽精确实例、确认、溢出和终态语义。

#### 独立复审结果

首轮设备图、中断协议、用户/API和治理复审均返回`NOT READY`。候选据此补充清单完整/增量撤回、关系与端点关联完整性所有者、内核
派生资源权限、全事实依赖指纹、组审查授权、声明公共契约和成员终态明细、预安装管理/监督恢复授权、READY结果查询、重启/撤销
硬件串行化、边沿准入、溢出恢复和共享线父状态，并形成四份条件生效同步路线。

全新复审发现提供者撤回与声明闸门、跨分片入边完整性、监督者未知提交恢复及旧manager-death/provider-replacement规则仍未完全
闭合。修订为撤回共同线性化、端点关联完整性切面、可选监督授权/共享查询锚原子安装并明确取代旧规则后，设备图、声明恢复和中断
协议定向复核均返回`READY`。KARCH-008及同步路线已于2026-08-18随联合package最终确认并生效。

### 9. IPC、服务与故障隔离

状态：`CONFIRMED`

现有讨论输入：`../roadmap/ipc.md`、`../roadmap/services.md`、`../roadmap/execution.md`和
`../roadmap/capability.md`。

#### 问题、目标与非目标

本节固定基础消息传递、调用/完成、会话、服务发布、发现、观察、监督、重启和故障隔离的层次关系。

目标：

- 让内核只提供有界Endpoint、正式等待、能力附件和按需完成对象；业务会话、Registry和监督策略留在用户态。
- 为消息/附件、调用/回复、会话建立和发布/connect固定不可歧义提交、取消、对端死亡和未知提交恢复。
- 分离期望生命周期、进程、READY、Publication和Session的规范所有者/实例，不建立统一service state或generation。
- 使服务替换创建新实例、旧会话不重定向；客户端只有在旧操作安全分类后才可重新发现和重连。
- 为队列、等待者、调用、会话、发布、观察、结果/墓碑和清理建立分域及系统根级容量和有限公平性。

非目标：

- 不把业务协议、服务依赖、重试、降级或状态迁移放入内核。
- 不建立通用内核Session、Publication、Watch、Registry或每次Call对象。
- 不冻结消息wire、ABI编号、句柄布局、错误码、schema或现有实验epoch兼容；这些由KARCH-011决定。
- 不决定日志、审计、追踪和证据披露；这些由KARCH-010决定。
- 不承诺分布式、跨启动或跨机器Registry/Session连续性。

#### 规范所有者与对象分类

本文使用以下规范术语：**消息端点**（Endpoint）、**调用**（Call）、**完成结果**（Completion）、**会话**（Session）、
**服务发布**（Publication）、**观察订阅**（Watch）、**部署实例**（Deployment）、**分页游标**（Cursor）和**稳定前门**（Gateway）。
后文英文仅作为既有代码/协议标识。

| 事实 | 规范所有者 |
|---|---|
| Endpoint生命周期、角色、队列、准入和shutdown | 内核Endpoint域 |
| 能力附件血缘、COPY/MOVE和托管 | 内核能力域 |
| 正式等待终态和调度关联 | 内核等待/调度域 |
| Call传输提交、唯一回复和Completion结果 | 内核Call/Completion域 |
| Session业务状态和实例 | 提供者/会话协议所有者 |
| 服务期望生命周期、依赖、重启/降级策略 | 监督者域 |
| 精确Provider的READY/FAILED | Provider/部署实例 |
| 名称、接口、可见性和Publication实例 | Registry名字空间分片 |
| Watch序列、溢出和重扫锚 | Registry分片/观察源 |

- Endpoint是公共对象。创建时固定消息端点或调用监听端点模式，禁止不同接收API的消息混入同一FIFO造成队头永久阻塞。
- 用户可见Call在提交前必须具有调用者已知的Completion公共对象；内部不可观察同步调用不属于该公共协议。Call本身仍是内部事务。
- 一次性回复授权只能派生自该Completion并引用同一严格准入对象，不能隐式把Call事务变成第二公共对象。
- Session是用户态协议中的不透明能力/端点组合，Publication和Watch是Registry协议状态；它们不因可等待或存在工作流就成为内核对象。
- Message、delivery、Registry page和watch event是记录，不是能力对象。

#### Endpoint角色、所有权与关闭

每个Endpoint契约明确区分：对象生命周期所有者、发送/接收授权、发送侧shutdown权、接收侧shutdown权、生命周期绑定、队列/附件
所有者、对端身份和Publication lease。能力复制/移动不改变生命周期所有者。

- 普通能力位置`close`只放弃位置，不自动shutdown、取消、确认、撤销或终止会话。
- 发送shutdown拒绝新send，并按契约允许接收者排空已排队消息；接收shutdown与新send/enqueue提交使用同一闸门，拒绝新receive和
  新消息提交并丢弃/结算既有队列，不能在discard后重新形成无人可收的消息。双向shutdown、对象关闭、owner closing、owner exited
  和授权撤销是不同触发。
- Endpoint owner death只触发创建时明确选择的关闭关系；Publication撤销或Registry死亡不自动关闭未显式绑定的普通Endpoint。
- 所有关闭触发加入一个关闭主原因和结算根；已成功MOVE到队列托管的权限在消息被丢弃时结算，不返还发送者。
- 调用监听端点的发送shutdown拒绝新Call提交；接收shutdown也与新Call提交共同线性化，拒绝新Server接收和新Call，并把尚未接收的
  排队Call结算为稳定未接收终态。
  已经转交回复授权的Call不因监听端点关闭自动回滚，其结果服从精确Server死亡、回复授权撤销或协议绑定。双向/owner关闭只通过
  同一闸门选出唯一终态，不能遗漏Completion或回复授权。

#### 消息与附件提交

默认操作为非阻塞；队列满/空返回可重试压力。阻塞只使用KARCH-005正式等待，且进入阻塞前不得持有Endpoint/调度锁、半移动能力、
半完成托管、无界槽预留或用户访问区。

发送提交必须原子完成：

```text
验证Endpoint模式、权限、消息和附件
    -> 预留队列、字节、附件、托管、终态和结算容量
    -> 准备全部COPY/MOVE托管
    -> 在同一线性化点发布完整消息并失效MOVE来源
```

提交前失败不改变来源权限；提交后Endpoint持有消息，能力域持有不反向引用transport存储的opaque escrow。消息不能部分可见。

基础同步Send必须给出“确定未提交”或“已提交”的无歧义结果；取消、期限、线程/进程退出、Endpoint shutdown与消息提交使用同一
闸门。任何可能在提交后因调用者退出、代理故障或结果复制失败而失去返回值的Send，在发布/MOVE失效前必须建立调用者故障域外的
操作身份、查询授权、结果/墓碑和安全重试动作；同步系统调用返回不是该竞态的替代证明。

接收提交必须原子完成目标配额/槽/输出预留、托管安装和消息出队。用户输出、配额、目标槽或类型失败时，消息保持队头且目标能力
不可用；除非接收shutdown/discard已赢得关闭闸门。Session建立等多能力结果使用有界结果包全有或全无安装，不能逐句柄手工补偿。

- 基础附件只接纳已通过KARCH-003审查的不可变内存视图和能力COPY/MOVE。Call附件在请求/回复两侧的取消、死亡、循环和未知提交
  契约完整前不开放。
- Queue中的消息、附件托管、Call和Completion持有稳定生命周期保护，不能依赖发送/接收线程栈。

#### Call、Reply与Completion

Call传输至少区分：

```text
未提交
    -> 已提交待接收
    -> 精确Server接收并取得唯一回复资格
    -> 已回复 | 传输取消/超时 | Caller死亡 | Server死亡 | 协议终止
    -> Completion终态
```

- Call提交绑定精确监听Endpoint、Provider/Deployment入口、Caller/Call实例、规范请求和调用者已知Completion；准入与把
  `PRISTINE` Completion一次性认领为该Call在同一闸门提交，已绑定或正在并发认领的Completion稳定拒绝复用。此时尚不绑定实际
  Server线程/进程。Server接收提交才原子绑定精确Server进程实例并转交由Completion派生的一次性回复授权。
- Call admission前Completion能力、查询定位、结果/墓碑、期限和结算容量已经交付/预留。已接纳Call不能成为无观察者的孤儿；
  Completion是传输unknown-commit的规范查询锚。
- Reply、传输取消/超时、Caller死亡、Server死亡、Endpoint shutdown和回复授权撤销共同竞争同一个Completion终态闸门。唯一胜者
  原子消费/终止回复资格、冻结一种不可变传输结果并发布Completion；late/重复转换返回既有终态，不能出现两个终态或终态后活回复权。
- Reply胜出时全部输出/附件/容量验证已完成，并在不可失败线性化点同时消耗唯一回复授权、冻结回复和发布Completion。
- Caller等待取消或期限到达只结束本地观察/回复通道，不证明Server业务作用未提交。Transport `TIMED_OUT`不能作为有副作用RPC重试依据。
- 取消未提交Call只有与Call提交闸门共同线性化时才返回确定未提交；已提交Call的取消只进入传输/协议定义的终止和结算。
- Caller death、Server death、Endpoint shutdown、权限撤销和业务终态分别绑定；它们按上项竞争传输终态，但任何传输终态都不能
  推断外部业务作用未提交。
- `close(completion)`只放弃观察。Completion是正式等待源，并重复返回不可变传输结果、安全后续动作和可选业务操作查询定位。

有副作用业务请求必须由协议在业务提交前提供独立业务操作身份、规范请求绑定、查询授权、结果容量和位于Server重启故障域之外的
查询/幂等恢复锚。查询至少区分未准入、未知或不可披露、决定中、已提交结算中、终态、确定未提交、请求冲突和已退役，并返回安全
动作。Transport Call身份或用户cookie不能替代业务操作身份；Caller/Server死亡只终止传输资格，重连前查询旧业务终态，只有确定
未提交或协议明确幂等时才可重新提交。

#### 等待、取消、公平和背压

- 条件就绪唤醒只要求重新检查，不预留消息或容量；消费式Call/receive结果在自身提交闸门内原子提交后可以赢得等待。
- Deadline使用绝对单调时间并在准入时预留容量。取消令牌一次性绑定精确Wait/Call/Watch/Connect操作，支持取消先于布防。
- 在依赖处理器/内存/对端仍健康、负载处于准入上限且请求所需容量会以有限间隔可用的条件下，同优先级已接纳竞争者不能无限饥饿；
  公平范围是单Endpoint或费用分片，不是全系统。等待年龄/次序必须跨唤醒和重试保持，单次释放只唤醒固定上限参与者。
- 大请求在其所需容量确实周期性可用时不能被持续小请求无限跨越；若容量从不同时满足，只能返回/保持背压，不能伪造进展。实现可
  选择FIFO、最老可满足、预留轮次或分级队列，但必须给出条件化有界饥饿证据；优先级扩展必须显式。
- 满载只允许准入失败、背压、显式overflow/rescan、域隔离或预定义终态，不能忙等、无界worker或静默丢不可丢终态。

#### Session建立与生命周期

Session建立是用户态协议持续作用，至少绑定精确Client、Provider、Session、Deployment、Publication和接口/schema实例，以及衰减后的
会话授权、owner/revoke binding和容量账户。

推荐建立流程：

```text
Registry发现Publication
    -> 返回绑定Publication/Provider/Service-scope撤销域的内核Connect租约授权
    -> Client向精确Provider提交Connect请求
    -> Provider选择接受和权限衰减
    -> Provider准备私有Session状态、确定结果槽和Provider查询/激活授权
    -> 内核最终提交重新验证Connect租约及全部入口
    -> 原子安装全新Session能力/Endpoint结果包和不可变接纳结果
    -> Provider按同一结果锚幂等查询并把对应私有状态发布为活动或结算为终态
```

- 名称和Publication只负责发现，不授权业务访问。Connect租约不是Session；其内核撤销域由Registry Publication、精确Provider
  Process生命周期和Service-scope lease共同控制。最终结果包提交、Client取消/closing/exited、unpublish、Provider exit和Manager
  lease cutover在同一闸门竞争，旧租约不能越过任一关闭建立新Session；非提交胜者负责确定结算已准备Provider状态。
- Session规范业务状态仍由Provider协议拥有；内核提交锚只证明能力包和接纳结果已经安装，不解释业务状态。Provider在内核提交前
  死亡则无Session；提交后、私有状态发布前死亡时，Session以Provider-death终态关闭，不能重复建立或假装未提交。
- Connect在提交前建立操作身份、Client和Provider各自衰减的查询授权、确定结果槽和结果/墓碑。Provider激活使用同一结果锚，重复
  查询只得到`COMMITTED`并激活精确prepared state，或得到确定非提交/终态并结算；不能永久停在未知prepared状态。Client丢失回复
  可重建同一Session能力包定位或查询终态；放弃/过期只按明确契约释放，不能形成不可定位Session。
- Registry不拥有已建立Session，默认不参与数据面。Publication撤销只阻止新发现/连接，不自动终止既有Session；需要此行为时
  Session明确绑定Publication lease。
- Session明确单/双向shutdown、能力位置close、Client/Provider closing或exited、显式协议close、撤销、终态查询和资源结算。
- Provider替换创建新Publication和Session。旧Session不能redirect、upgrade、adopt或透明接管新Provider。
- 稳定前门只可由真实Gateway服务提供；此时Client的Session peer是Gateway，Gateway拥有业务状态和后端恢复，不是Registry特例。

#### Registry Publication、Connect与Watch

Publication绑定Registry名字空间所有者实例、Publication实例、逻辑服务/Deployment、精确Provider/Process、接口约束、Provider准入
入口和可选Service-scope管理租约。

- READY只是精确Provider初始化结果；Publication只是可发现事实；Connect接受和Session是后续独立事实。不存在统一service generation。
- Publication最终提交必须验证精确Deployment/Provider/Process绑定的不可变READY结果、Process尚未`EXITED`、Service-scope/管理租约
  仍有效及接口约束；`FAILED`或已退出Provider不能发布。Publication lease直接绑定内核Process生命周期锚，关闭入口不依赖
  Manager/Supervisor存活后主动通知。
- Publication提交/撤销和Connect提交均使用提交前操作身份、规范请求、结果/墓碑预留和查询授权。丢失回复后重复查询/回放返回同一
  Publication或预安装Session结果；补偿性unpublish不能抹掉“曾提交”的不可变操作终态。
- Registry名字空间在准入时选择fail-stop或外部监督模式。Fail-stop模式由该Registry进程拥有namespace domain，死亡即控制面不可用
  终态。外部监督模式由故障域外稳定namespace domain唯一拥有规范状态、操作结果/墓碑、旧引用终态及写入commit sink；Registry
  进程只是持有有期限执行租约的唯一writer。Successor必须由该domain授权、先fence旧执行租约，再取得新issuer写入租约。
- Registry死亡关闭新发现和未提交Connect；默认不终止已建立Session。外部监督替换创建新Registry executor/issuer但保留同一
  namespace domain incarnation；旧issuer的Publication引用、Connect授权、Watch和Cursor稳定陈旧/终态，规范名字空间事实可由
  Successor恢复。Fail-stop后的重新启动只能创建全新namespace domain，Provider使用故障域外发现/发布授权重新发现并重新发布。
- Watch具有显式创建、取消/关闭和终态查询；Client死亡、Registry替换、Publication源关闭和授权撤销逐类绑定。事件Endpoint关闭
  默认只停止投递，不隐式改变Registry规范状态，除非Watch契约明确绑定。
- Watch序号不可回绕；容量不足设置粘性`OVERFLOW`并要求全量重扫。事件缺口、源替换或overflow不能由增量推断当前状态。成功全量
  重扫必须覆盖该授权下全部可见记录并以`COMPLETE`结束；不能把`TRUNCATED`当作恢复成功。
- 重扫使用不可消费快照页：创建前按该授权的可见集合预留足以完成的页/记录/字节上限；不足时不创建部分“成功”快照，而返回不泄漏
  隐藏记录的容量结果，或使用预先声明且每分区完整、最终有全局`COMPLETE`的确定分区协议。快照绑定可见性主体/授权实例、策略实例、
  namespace domain/issuer、schema pin、不可变切面、排序、期限和连续变更下终止边界。
- 所有者死亡、授权撤销、策略替换和schema退役立即使快照租约过期；后续首读、继续、ACK和丢失回复回放统一返回不可区分的稳定
  `SNAPSHOT_EXPIRED`，不披露是否曾存在隐藏记录。已交付数据无法收回，但不得继续通过保留快照扩大披露；schema兼容保留需另行审查。
- 快照锚加不可变页索引和操作身份必须重建同一页面。若使用有状态Cursor，推进需要页面ACK或等价回放协议，回放缓存与快照租约
  共同计费/释放；不能仅因Endpoint enqueue成功不可逆推进位置。
- 未授权与不存在可合并为不可披露结果；状态、数量、排序、截断、Cursor错误和时序不能泄漏隐藏Publication或操作。

#### 监督、故障域与重启

服务事实分为监督者期望生命周期/Deployment、内核Process、Provider READY、Registry Publication和Session。逻辑模块只有落在
独立进程、管理租约和故障域外恢复授权后，才能宣称独立故障域。

每个Deployment在准入时选择：

- **管理租约绑定**：Manager死亡关闭管理入口并撤销Service scope/Publication，终止或结算Provider。
- **外部监督**：在Provider启动前原子安装位于Manager故障域外的控制、查询、隔离和恢复授权；Successor先隔离旧Manager lease，
  再接管精确Deployment或启动新实例。

每个Supervisor/Deployment所有权也在准入时选择Supervisor进程租约绑定或故障域外稳定supervisor domain。后一模式由稳定domain唯一
拥有期望生命周期和Deployment commit sink；Successor必须先fence旧Supervisor执行租约，才能保留精确Deployment管理记录。未预装
该锚时Supervisor死亡终止其期望状态与新重启动作，不能由按名称找到的新进程接管。

若Manager、Registry和Supervisor同在一个init进程，则它们是一个故障域；该进程死亡且无外部恢复主体时不自动恢复，进入安全不可用、
降级或系统终态。

- Provider死亡由`PROCESS_EXITED`快速触发Publication/Connect入口关闭和明确绑定Session终态；资源回收/重绑仍等待各自结算证明。
- Manager替换可以在预安装监督授权下接管仍存活的Deployment管理记录和明确声明跨Manager存活的Provider/Publication/Session；
  它不改变这些实例身份。若Provider需要重启，则创建新Process、Provider、READY、Publication和Session，不能把“接管Deployment”
  解释为旧Session转移到新Provider。
- Restart创建新Process、Provider、READY、Publication和Session实例。旧Session、Call、Watch、Cursor和Operation不能自动升级。
- Registry/Manager按名称、PID或数值generation不能接管旧Provider；必须持有精确Deployment和管理租约授权。
- Degraded mode是监督者按依赖域拥有的策略事实，不通过虚假READY或陈旧Publication表达。安全依赖缺失时关闭式失败，不能选择
  未验证Provider、未隔离Driver或更弱权限模式。
- Restart budget、backoff和crash-loop策略在用户态；日志/观测服务死亡不能阻止正确性结算或成为唯一恢复锚。

#### Client重新发现与恢复

```text
旧Session终态
    -> 分类在途Call/业务Operation
    -> 使用旧Provider故障域外的Discovery授权
    -> 重扫/查找逻辑服务和明确约束
    -> 取得全新Publication/Connect授权
    -> 建立全新Session
    -> 业务协议恢复状态
```

- Timeout、取消或Peer disconnect都不能证明远端未提交。自动重试仅限确定未提交或协议证明幂等。
- Discovery授权若承诺Registry替换恢复，也必须位于旧Registry故障域外，并能重新发现当前Registry issuer；否则Registry死亡是控制面
  不可用终态。
- Watch通知只提示重新发现，不迁移Session或Operation。旧结果/查询锚按原实例保留到安全恢复窗口结束。

#### 容量、隐私与失败终态

准入至少覆盖每Endpoint消息/字节/附件、发送/接收等待者、正式等待参与者/期限/取消令牌、目标能力槽、待处理/已接收Call、Completion、
Session、peer-death订阅、Publication/Connect操作与结果/墓碑、Watch事件/旧序列、快照/页/Cursor、清理债务和隔离保留。每类同时
具有Client/Provider/名字空间分片和系统根级上限。

- 不可丢死亡、终态、overflow和未知提交结果在原关系准入时预留。单个Client/Provider/Registry分片不能耗尽无关域结算保留。
- Endpoint生命周期及每个Message、Call/Completion、Connect、Session、Publication、Watch/快照和业务Operation关系在首次准入时
  各建立一个KARCH-003/KARCH-005不可放大的结算根；因双方死亡、shutdown、撤销、期限和取消产生的队列、托管、等待、结果、
  墓碑、快照和清理子项共同消费对应根，子层不能重新收费、重置重试或另建隔离预算。
- Connect提交为Session时只能原子转移/合并剩余结算信用且总量不增加；Completion认领、Watch创建快照和业务Operation附着Call同样
  只能转移或合并既有信用。Endpoint容器费用与每条消息/调用关系费用分别准入，不能互相重复承担同一终态。
- 每类容量在契约中绑定确定满载结果：消息/调用/会话/发布在准入前背压或拒绝，Watch使用预留粘性overflow后重扫，不可丢死亡/
  终态使用预留槽或升级故障域，结算/隔离信用耗尽进入预定域失败或系统终态。
- 失败结果正交表达提交状态、交互终态、作用安全、资源处置、结算结果/失败范围和剩余债务；Queue pressure不是Peer death，
  Watch overflow不是Publication终态，Call timeout不是业务未提交。
- 无法完成结算时入口保持关闭并进入`RETAINED/QUARANTINED`、故障域失败或系统终态；时间、重启和日志静默不能改写资源处置。

#### 主要替代方案及不采用原因

- 不建立内核Session/Publication/Watch对象：业务终止、重启和发现策略不同，用户态协议足以组合。
- 不为内部不可观察同步调用默认创建Completion；用户可见Call必须持有Completion。高并发真实压力出现后可重评有界共享完成队列。
- 不用纯reply Endpoint+cookie替代有副作用调用恢复：缺少唯一回复、死亡、结果保留和业务unknown-commit语义。
- 不把READY、Publication和Session合成统一service状态或generation：事实所有者和生命周期不同。
- 不让Publication撤销自动终止全部Session，也不让已发Connect授权越过撤销继续连接。
- 不透明重定向旧Session到新Provider；需要连续性时建立显式Gateway作为真正Session peer。
- 不使用消费式Cursor而无回放协议，也不让watch事件承担规范状态。

#### 与其他专题的关系和同步要求

- 本节具体化KARCH-003消息/作用/unknown-commit、KARCH-004候选事实/投影/查询、KARCH-005候选等待/取消/死亡、KARCH-007候选
  启动/恢复和KARCH-008候选READY/声明边界。KARCH-009最终确认必须晚于这些依赖确认，或共同批准。
- KARCH-010只决定附加服务/会话/重启证据的生产、保存、脱敏和披露；正确性所需主结果、查询锚和最低墓碑保留由本节所有者维护，
  不能由日志代替。
- KARCH-009同步已于2026-08-18随联合package在`ipc.md`、`services.md`、`execution.md`、`capability.md`和`concurrency.md`生效。
- `observability.md`旧统一`service generation`规则已由KARCH-010裁决为legacy composite projection；新记录使用typed incarnation。

#### 后续专题与重评条件

- 若每Call Completion对象在真实并发下造成不可接受开销、至少两个协议需要相同内核half-close/迁移语义、Registry需跨启动/机器持久
  连续性、需要Registry/Provider/内核作用跨故障域原子事务、不可消费快照超出内存上限、Call附件无法在单向托管下闭合，必须重评。
- 若兼容承诺阻止对实验Endpoint/Call/Registry epoch做必要破坏性修订，应在KARCH-011裁决，不能保留不安全语义。

### 10. 可观测性、调试与终态证据

状态：`CONFIRMED`

本节候选只在维护者按`document-authority.md`完成两阶段确认、依赖裁决、独立复审和最终落盘确认后生效；当前不覆盖既有
`CONFIRMED`路线。本轮在逐项确认暂停期间执行的复审只评估候选质量，不能替代第二阶段后的正式最终复审Gate。

确认阶段：维护者已于2026-08-18将KARCH-004至KARCH-010作为同一package完成两阶段确认、修订后复确认、正式独立复审和最终落盘确认。

#### 问题、范围与非目标

系统需要同时支持低开销普通诊断、敏感操作审计、按需trace、目标调试、进程/操作终态查询、不可恢复内核终态证据和自动化测试回执。
这些信息的正确性重要性、保密性、保留期、生产者、传输故障和授权边界不同，不能合并为一个“日志系统”或让某份转储成为第二规范状态。

本节决定：

- 证据平面、规范所有者、生产/保留/披露/传输/失败职责。
- 普通内核诊断、强制审计、trace和用户态日志的边界。
- 调试根的使用、目标绑定、披露提交、写入作用、撤销和安全脱离模型。
- Fatal、集成完成和授权诊断快照的唯一终态所有者、证据优先级及主机回执边界。
- 证据身份/schema、隐私、容量、丢失/损坏和跨启动解释。
- `service generation`冲突的裁决及同步要求。

本节不决定具体ring布局、压缩/索引算法、日志文本格式、串口寄存器、GDB协议、debug syscall编号、audit持久化产品、密码学证明格式、
默认容量数值或每个dump section字段布局。它不把日志可用性提升为正确性前置条件，也不承诺普通运行中的内核console。

#### 术语与证据平面

- **规范主记录**：KARCH-003至009所有者维护的作用、生命周期、操作结果、READY、Publication、Session、claim等不可变结果/墓碑。
- **诊断记录**：帮助定位行为但允许按契约丢失的kernel或userspace附加记录。
- **强制审计记录**：敏感授权/作用在准入时要求预留的内核真实性事件；其本地提交可成为该操作的准入条件。
- **Trace**：默认关闭或采样的高频行为投影，不承担正确性、审计完整性或终态查询。
- **调试会话证据**：attach、grant、inspect、write、patch、control、revoke和detach的授权及结果投影。
- **终态证据**：正常执行不可继续后，由唯一terminal owner有界捕获和导出的内核自有现场。
- **主机回执**：host runner对artifact、attempt、输入动作、transport和parser verdict的记录；不能伪装成guest事实或attestation。

日志、trace、转储、debug ID、PID/TID、名称、数值generation、地址、host token和序列化record都不是bearer authority，不能重建对象引用、
批准重试、改变资源处置或替代规范查询锚。证据可引用规范结果，但不得反向改写它。

#### 所有者与职责分离

| 事实/职责 | 规范所有者 | 允许的消费者/投影 |
|---|---|---|
| 作用、生命周期、操作和服务主结果 | KARCH-003至009对应事实域 | observability保存有界附加证据，不能延长/缩短主记录保留 |
| 内核诊断record生产及有界暂存 | 内核诊断域 | 持有衰减reader授权的用户态observability service |
| 普通用户态日志 | 产生记录的用户态主体/日志协议 | 用户态日志服务按策略持久化/发布 |
| 敏感机制audit真实性事件 | 内核对应commit sink | 用户态audit/observability service持久化、索引和披露 |
| Evidence reader授权、字段投影和披露租约 | root policy授权的分域evidence disclosure manager；内核lease commit sink执行 | 精确reader/sink；无通用全系统reader root |
| 用户态policy/deployment audit | 对应用户态权威域 | 可与内核事件关联，但不能冒充内核commit事实 |
| Debug caller policy和授权衰减 | debug manager授权域 | 内核只执行已授权的目标绑定机制 |
| Debug目标停止、读取、写入和作用结果 | 内核debug/effect域 | debugger通过目标绑定授权观察结果 |
| Fatal/diagnostic terminal状态和guest dump | 唯一内核terminal owner | 预认证终态sink与离线parser |
| Host intent、QMP/GDB动作、transport receipt和verdict | host attempt域 | Gate/维护者；不升级为guest completion |

证据的生产者、保留者、披露者、传输者和失败处理者必须分别声明。把record发送给服务不转移规范事实所有权；服务死亡、磁盘满、网络
断开或日志覆盖不能回滚已提交操作、把未知变为未提交，或阻止KARCH-003/005结算。

#### 身份、Schema与关联

每个结构化证据模块至少自描述：record kind、schema identity/version、producer/issuer incarnation、boot/source incarnation、局部单调
sequence、完整/缺失/截断/覆盖/损坏状态、可选目标typed identity及适用披露级别。Envelope版本不能替代模块版本。未知optional模块
可以原样保留但不能冒充已解析事实，只限制依赖该模块的附加声明；未知或缺失required模块才降级整体verdict。

- `debug_id`保持boot-scoped、non-upgradeable人工关联标识；持久/远端记录必须由外层artifact明确绑定boot/source issuer。
- PID/TID、handle location、地址、端口、向量和序号只用于展示或定位候选；安全关联使用带type和issuer的精确实例身份或衰减token。
- 跨CPU记录默认只声明每个source内的偏序；若无共同commit sink或同步证明，不从时间戳推断全局总序。
- 完整性校验只能发现部分损坏，不自动证明真实性。只有显式attestation根、测量范围和验证协议成立时，证据才可称为attested。

`service generation`冲突裁决如下：

- 新schema不再使用可互换的统一`service generation`。按需要分别记录带issuer/type的逻辑服务、Deployment、Process/Provider、READY、
  Publication、Session和Registry namespace incarnation；缺少的字段显式为不可用，不能用零或另一个generation代填。
- 旧schema中的`service_generation`只解释为`legacy composite projection`。它可以显示或关联同一旧record集合，但不能与任一新
  incarnation比较、证明陈旧/新鲜、授权lookup、跨重启join或驱动安全动作。
- Parser必须按原schema保留旧字段名称和语义；迁移产生新schema或显式双写映射，不能静默重命名旧字段。`services.md`和testing中的
  统一generation语义随本节及KARCH-004/009共同批准后条件替代。

#### 普通诊断、用户日志、Audit与Trace

内核只生产内核拥有机制的有界结构化诊断，写入一个或多个有界分片/ring；不维护console registry、动态publisher、普通日志后端、
每reader订阅状态或同步UART路径。写入不得无界分配或等待用户态、设备、存储、网络、reader及普通格式化服务。

- 诊断满载可以按声明优先级覆盖/丢弃并累计精确gap/drop/overwrite摘要。IRQ/NMI和正确性提交不能因普通诊断容量阻塞。
- Reader使用衰减能力按sequence获取有界快照；落后时收到稳定gap，reader/observability service死亡不改变producer进展。
- 普通userspace日志只走用户态IPC。临时`SYSCALL_DEBUG_WRITE`不能提升为长期应用日志ABI；替代路径闭合后删除。
- 外部文本、firmware字符串和用户payload是有界不可信字节，需限长、转义/控制字符过滤和截断状态；不能成为format string。

下列敏感机制至少产生内核真实性audit：根/调试/evidence-reader授权grant/delegate/renew/revoke、debug attach/sensitive-read/write/patch/control/terminate/detach、
已建立硬件作用的claim/revoke/reset/quarantine、跨目标syscall interception及其他由对应架构条目标记的特权提交。

- 强制audit槽、真实性元数据、终态和结算费用在敏感操作准入时从同一关系根预留。无法预留时操作确定未提交，或按预先声明进入
  安全域终态；不能提交操作后静默丢失其强制audit。
- “内核生成”只保证内核本地真实性record与操作commit有定义顺序，不保证用户态持久化、远端交付或人工查看。Delivery失败产生独立
  gap/health证据，不回滚原操作。
- 用户态audit service可以附加调用者认证、policy decision和持久化回执，但不能伪造kernel producer/issuer。
- Trace容量、采样和过滤独立于强制audit；trace关闭、丢失或服务死亡不影响正确性与audit准入。
- 强制audit按producer/authority domain使用不可覆盖sequence journal。Record保留到授权audit collector提交持久化ACK，或该domain进入
  明确boot终态；ACK后内核仍保留有界chain/range摘要以证明已转移区间。Collector缺失时停止新的grant/write/control等敏感准入，
  不能用普通overwrite继续运行。
- Grant/delegate/attach在每次创建新authority/lease/session时同时预留其最终revoke/expire/detach、descendant invalidation、结果和audit容量；
  renew不得消费这份关闭保留，
  延长或扩展授权必须补足新窗口。因损坏等原因无法使用已预留关闭槽时，debug/authority domain原子关闭全部入口和descendant lease，
  保持目标安全状态并升级到预定义域或系统终态，不能让audit耗尽阻止撤销。

#### 披露、隐私与保留

每类record在产生时绑定披露类别，例如公开运行摘要、运维受限、敏感身份、调试敏感和终态受限；reader capability同时绑定来源、类别、
字段投影、期限和可选target scope。知道event ID、sequence、debug ID或record存在不构成读取授权。

Root policy只授权有限、分域的evidence disclosure manager，例如kernel diagnostics、security audit或特定target debug disclosure domain。
Manager负责caller policy和字段衰减；内核lease commit sink验证manager实例、来源/类别上限、target scope和期限并发布reader authority。
Manager死亡/revoke关闭其派生租约；replacement不能接管旧reader。不存在按名称、debug ID或“observability service”身份自动获得的全读权限。

Evidence reader的grant/delegate/renew/revoke和debug attach/detach是有规范结果的授权/关系操作：不可逆提交前建立operation identity、规范
请求、查询授权、结果/墓碑和结算容量，丢失回复后返回同一终态。Grant/delegate/attach同时预留最终revoke/detach、descendant invalidation和
强制audit容量；audit投影不能替代这些操作的查询锚。

- 默认普通记录不含capability值/内容、密钥、凭据、完整命令行、任意用户内存、kernel pointer、未过滤硬件唯一标识或不相关目标状态。
- 未授权与不存在可以合并；count、gap范围、排序、错误和时序不能泄漏隐藏类别。授权撤销与下一字段/page披露提交共同线性化；撤销后
  不继续复制新字节，已经提交给reader的数据无法收回。
- 对持久/远端sink，记录全有或全无进入由reader授权控制的有界sink queue是披露提交点；已提交queue item可继续传输且无法收回，
  revoke胜出后不能再enqueue新item。Sink不得把部分网络发送或formatter进度冒充披露提交。
- 正确性主记录/最低墓碑按KARCH-003至009保留；撤销观察权只停止披露，不删除规范结果。附加诊断/trace可以独立过期或覆盖。
- 持久化/远端sink按root policy执行删除、轮换和加密策略；没有已验证密钥/持久存储时稳定降级为不持久化，不能阻塞内核。

#### Debug授权、操作与安全脱离

KARCH-007唯一决定认证启动模式和`DEBUG_ROOT`是否创建/安装。KARCH-010从该根开始决定使用：ring 3 debug manager进行caller认证、
目标选择、policy和rights衰减；内核派生绑定精确Process/Thread实例及authorization lease的debug capability。PID/TID只用于发现。

Debug grant/delegate/renew/revoke本身是有规范结果的授权操作，不是audit event的副作用。不可逆提交前建立operation identity、规范请求、
manager/必要恢复主体的查询授权、结果/墓碑和结算容量；内核authorization lease commit sink原子发布唯一结果。丢失回复后查询至少区分
确定未提交、决定中、已提交及终态；revoke提交原子关闭lease/descendant准入并发布结果，audit只附加证明，不能作为其查询锚。
Debug attach/detach使用同一operation/result规则；attach提交原子建立target-bound session/lease并预留最终detach，未知返回不能靠PID/TID
重复attach。Detach提交关闭新debug操作并发布唯一关闭结果，后续作用结算按本节安全脱离规则推进。该查询锚同时返回不可变close结果
和单调settlement状态/剩余债务；`RETAINED/QUARANTINED`、已安全移除或目标终态都必须关联回同一detach operation，不能只通知Supervisor。
Attach准入时已经建立该唯一canonical close operation及debugger、manager和故障域外恢复主体的衰减查询授权。显式detach、manager death、
parent revoke/close、expiry和target death共同竞争其close-cause闸门；唯一胜者发布不可变关闭主结果，其余触发只附加secondary evidence。
Manager死亡不能删除debugger/恢复主体查询路径，target死亡也不能跳过overlay/token/作用结算或建立第二关闭根。

Rights至少按inspect、read memory/register、write data/register、control、patch code和terminate分离；write/control/patch/terminate默认不授予。
授权只能衰减并默认禁止普通转移。Debug manager死亡、parent lease revoke/close、绝对单调期限到达或target死亡使派生授权失效；重启不能
接管旧session。

- 每个debug session、suspend token、overlay、breakpoint和in-flight operation在准入时共享不可放大结算根及确定cleanup owner。
- Read disclosure的输出预留/复制提交与revoke/expiry共同闸门；revoke胜出后不能继续披露新字节。明确声明的racy inspect可以返回带
  incoherent标记的有界读，不可冒充一致snapshot。
- Register/data/code write和resume/terminate服从KARCH-003作用提交：若effect commit胜出，即使随后revoke也必须结算并可查询；若
  revoke先胜出则确定不产生新作用。取消不能把已提交patch写成未提交。
- 写寄存器前安全停止目标Thread；修改可执行映射前停止所有可能执行该页的目标线程。Patch使用目标私有RX overlay或等价机制，
  不修改共享sealed backing、不产生目标可写RX/RWX映射，并完成转换/指令同步后才恢复执行。
- 每个暂停原因由独立token表示；detach只释放本session持有的原因。多个session的overlay只有在精确目标页、expected bytes、作用范围
  和合并规则可证明兼容时组合，否则拒绝冲突操作。
- Revoke/detach先关闭新操作，结算in-flight，安全移除本session作用，再按其余暂停原因和目标生命周期决定resume。若无法证明overlay
  移除/转换同步或作用结算，目标保持安全暂停，关系进入`RETAINED/QUARANTINED`并通知Supervisor；只有预先持有terminate authority且
  policy明确时才可终止目标，不能为“恢复可用性”盲目resume。

Debug API不能读取/修改kernel地址空间、kernel stack、页表/能力表backing、kernel object bytes或原始kernel trap frame，也不因目标是
Driver自动授予MMIO/PIO/IRQ/DMA/reset权限。所有敏感debug提交产生上述强制audit。

#### Terminal状态、证据与传输

Terminal reason至少分为：不可恢复kernel fatal（panic、未处理内核异常、double fault、machine check、nested fatal）、显式集成
completion/test-fail，以及经认证模式预装的一次性diagnostic snapshot。它们可以共用terminal机制，但reason、verdict和primary module不同。

- 只有KARCH-007认证的integration/diagnostic/recovery策略可预装diagnostic terminal授权；普通production身份、QMP命令、NMI来源猜测、
  timeout或test manifest不能临时创建该授权。授权绑定指定入口/CPU集合、披露profile、一次性nonce和有效阶段；非目标NMI不能消费。
- Diagnostic NMI只证明guest发生architectural NMI entry，不能证明QMP、watchdog或硬件来源。它一旦消费预装授权就进入不可返回终态，
  结果只能是诊断/不完整/失败，永不产生guest PASS。由于来源不可知，授权模式明确把指定CPU/阶段上的首个eligible NMI都视为
  diagnostic candidate；来自其他物理来源的同类NMI也会消费授权，这是该隔离测试/恢复模式接受的fail-closed终止语义。
- Guest PASS只来自host在持久化diagnostic intent之前已经完整接收、绑定attempt并验证的typed guest completion。无法观察guest内部commit
  与host intent的真实先后时采用保守结果；intent之后才观察到的completion永久标记为tainted。QMP/GDB/raw register/partial dump不能制造PASS。

所有terminal入口共享一个仲裁记录，关闭顺序固定：

```text
入口先提交本CPU最小静态现场
    -> 分类existing-owner reentry | targeted fatal-stop | organic fatal | authorized diagnostic | unclassified
    -> 有界仲裁原子冻结owner、披露profile、初始reason及可选diagnostic authorization消费
    -> organic fatal可在reason冻结前把diagnostic candidate单调升级为fatal，永不反向降级
    -> owner冻结最终reason并停止/收集目标CPU
```

- Targeted fatal-stop NMI只capture/ACK/halt，不竞争owner或消费diagnostic授权。已有owner上的普通NMI返回原terminal路径；nested fatal记录
  secondary fatal并保持同一owner，不能启动第二dump。Organic fatal优先于尚未冻结的diagnostic candidate；final reason冻结后发生的
  新fatal只作为terminal期间secondary/nested事实，不改写已导出的初始原因。
- 这明确取代“先选fatal owner、后保存owner context”的旧执行顺序：每个候选CPU先提交可取得的最小固定现场，再参与仲裁。非owner
  不写terminal sink。正常调度、用户态和普通设备栈一旦被terminal owner不可逆关闭就不能恢复。

证据优先级固定为：

```text
versioned envelope / reason / build+boot identity
    -> owner primary context
    -> terminal ownership、CPU target/capture/ACK证明
    -> correctness-critical phase/result摘要
    -> outstanding mandatory-audit sequence/range/chain及collector-ACK摘要
    -> bounded kernel diagnostic records及gap/drop摘要
    -> optional stack、其他CPU细节、scheduler/memory/device/service摘要
    -> best-effort guest transport/end status；独立host receipt记录缺失
```

这取代“primary后先完整导出ring、再尝试CPU stop/capture摘要”的旧顺序：唯一writer和已停止CPU的证明先于附加日志。每个module独立
version、长度/数量预算、完整/截断/损坏状态；optional module失败或transport预算耗尽不能阻止halt，不承诺仍能写guest end marker，
其缺失由host transport receipt明确表达。

- Terminal路径不依赖普通allocator、scheduler、用户服务、日志锁、对象全图遍历或设备驱动。它只使用启动时预留的固定存储、有限
  指令/轮询/字节/record/stack预算和已认证sink配置。
- 正常运行期间内核不拥有COM1。若root policy允许本地串口terminal sink，唯一owner可在正常进展永久停止后有界接管/重初始化；
  UART不存在或永久busy时锁存transport failure并继续halt/reboot策略。
- Root policy在启动时选择production-minimal、authenticated-debug/integration或等价披露profile；terminal时不能升级。默认production
  profile不输出密钥、capability、任意用户内存或无关硬件唯一标识，并优先输出image-relative位置；raw地址/寄存器只在预认证受限
  profile允许时出现并明确标记。
- 在认证root policy安装前只允许编译期fail-closed minimal profile；profile identity/version进入terminal envelope。全部module必须经唯一
  terminal evidence builder执行字段过滤和预算，禁止section formatter或早期异常路径绕过builder直接写sink；profile无效时降级minimal。
- Terminal dump是诊断证据，不自动是远程attestation。Terminal seizure不可撤销，输出失败不能恢复系统或继续测试。

#### Host Attempt、回执与Gate边界

Host attempt用唯一attempt identity绑定artifact/build/symbol、boot nonce、runner/process、控制通道、serial字节范围、diagnostic intent和
parser版本。Host在动作前持久化intent/command ID/stream offset，并分别记录command accepted、delivery unknown、guest evidence和transport
outcome；QMP接受命令不证明vCPU收到NMI。

Host receipt只能声明host观察和关联强度，例如`associated`或`unproven`。Guest record只能声明guest可观察事实。Required证据缺失/截断、
CPU ownership未证明、transport损坏或required parser schema未知时整体结果降级为`INCOMPLETE/ERROR/FAIL`；unknown optional schema只禁止
依赖该section的附加声明。任何情况都不能从fallback、日志marker或“没有看到失败”推出PASS。Gate证明给定artifact/profile/环境中的
声明，不提升ABI或架构状态。

#### 容量、失败终态与主要替代方案

普通诊断、强制audit、trace、debug关系、terminal固定槽/module及host journal分别有来源/主体/域/系统根上限和每项工作上限。Audit、
debug cleanup和terminal证据使用原关系结算根或启动时预留终态根，不能由子模块重新收费。容量不足的确定结果为：普通诊断drop/gap，
trace drop/disable，敏感操作准入拒绝或域终态，debug保持安全暂停/隔离，terminal module截断/跳过后halt，host verdict降级。

- 不让observability service成为内核日志同步后端或正确性查询owner：服务故障会扩大TCB和故障传播。
- 不把全部audit当普通可丢日志：敏感commit会失去可审计真实性；也不要求远端持久化成功才提交内核作用。
- 不让debug mode全局关闭seal、W^X、SMEP/SMAP、能力验证或硬件隔离；调试例外必须目标绑定且可撤销。
- 不让host注入、partial dump或自由文本marker成为PASS；guest与host事实所有者不同。
- 不建立一个统一证据schema/generation：模块和事实所有者独立演进，关联使用typed issuer-qualified identity。

#### 与其他专题的关系、同步与重评

- 本节依赖KARCH-003作用/unknown-commit、KARCH-004候选身份/投影、KARCH-005候选死亡/清理、KARCH-006候选转换/设备静默、
  KARCH-007候选认证模式/调试根、KARCH-008候选claim/中断证据及KARCH-009候选服务/Session恢复。最终确认须晚于这些候选确认或共同批准。
- KARCH-010同步已于2026-08-18随联合package在`observability.md`、`debugging.md`、`services.md`、`testing.md`、
  `logging-diagnostics.md`、`silent-boot-diagnostics.md`、`capability.md`、`execution.md`和`memory.md`生效。
- 若需要跨机器可信审计、受法律约束的不可删除日志、production远程内存调试、跨重启debug session、可恢复kernel panic、无串口平台的
  强制终态传输，或固定槽/模块预算无法覆盖最低安全证据，必须重开本节而不是增加隐式后门或无界路径。

#### KARCH-004至KARCH-010联合确认记录

维护者于2026-08-18对KARCH-004至KARCH-010完成两阶段确认、KARCH-010实质修订后的第二阶段复确认、正式独立复审和最终落盘确认。
各节及其标记同步路线在同一package中原子生效。正文中保留的“候选”“未确认前”和“最终确认时”只记录设计阶段的依赖/生效条件，
不再表示当前状态；若与本联合确认记录冲突，以各节`CONFIRMED`状态和已生效同步路线为准。实现与验证偏差继续另行登记。

### 11. 架构演进与兼容边界

状态：`CONFIRMED; EFFECTIVE`

待确认修订：KARCH-013正在`abi-revision-identity.md`提议以每责任域`(base_revision, unstable_epoch)`替代本节单一接口纪元规则；保留
promotion创建新身份、历史实验身份不重命名及稳定语义不可原地修改。候选确认和逐责任域迁移前，本节当前规则继续生效。

维护者已完成第一阶段确认、实质修订后的多轮第二阶段复确认及完整正式独立复审。最终文本覆盖项目root/domain ledger分片、
transition identity与额度/清理守恒、hazard-stop撤回线性化、KARCH-003 canonical owner query准入、容量非零维度、跨文档契约边界和
ABI静态闭集；完整正式四视角均为`READY`，并于2026-08-19完成最终落盘确认。历史推进和发现处置见本节末尾及
`decision-register.md`，不再构成当前Gate。

#### 问题、范围与非目标

Zero需要持续修正实验接口、保存历史证据、从成熟的实验契约建立稳定基线，并提供外部用户态兼容。这些行为不能把当前实现冻结成
架构，也不能让兼容成本迫使系统保留不安全语义。需要明确实验主线与稳定分叉的关系、谁能批准破坏性换代或安全撤回、旧构建工件
如何拒绝不匹配输入、稳定契约与新架构冲突时如何处置，以及外部兼容配置档与Zero原生ABI如何独立演进。

本节使用以下术语：

- **实验主线**：所有新接口、职责和实现首先演进的开发主线。当前仓库的原生ABI、服务协议、线格式和兼容功能全部属于实验主线；
  版本名、低编号、生产环境使用或验证通过都不改变这一事实。
- **稳定分叉**：从实验主线的一个精确契约修订建立新的、独立的稳定契约身份。它是语义分叉，不默认要求源代码分支或实现副本；
  原实验身份不原地变成稳定身份，也不因分叉而删除，仍可继续破坏性演进。
- **稳定基线**：稳定分叉在版本化目录中保存的不可变外部不变量，最低包括职责与接口契约、公开声明、符合性测试和发布清单。
  具体实现可以共享、复制、独立维护或重写，只要保持基线规定的可观察行为和安全边界。
- **破坏性换代**：实验主线内建立新接口纪元并停止旧纪元执行面的受控迁移。文中的“接口纪元”对应代码标识中的`epoch`。
- **数据格式规范**：需要跨构建、跨启动或独立生产方/消费方解释的线格式或持久数据规则；代码和文件名中的`schema`保留原名。
- **兼容配置档**：对Linux、Windows等外部用户态行为范围的版本化说明；代码标识中的`profile`保留原名。
- **应用前缀**：固定某个应用兼容环境、权限和软件组合的隔离实例；既有路径和代码标识中的`prefix`保留原名。
- **兼容特例规则**：针对精确应用内容身份修正外部兼容行为的有作用域规则；既有代码标识中的`quirk`保留原名。

本节决定：

- 架构确认、实现检查点、验证关卡、稳定基线、数据格式规范、兼容配置档和硬件发布的独立状态轴。
- 实验ABI接口纪元、破坏性换代、编号复用、构建工件/进程绑定和迁移规则。
- 稳定分叉的建立、同一基线允许的修订、预先声明的支持期、停止支持和安全撤回。
- 线格式/持久数据格式规范和跨版本迁移的独立承诺。
- 外部兼容配置档、应用前缀固定、兼容特例规则和原生Zero协议依赖的生命周期。
- 架构修订及`SUPERSEDED`替代关系与既有稳定基线发生冲突时的优先级和处置。

本节不为任何具体系统调用、权限位、对象类型、描述符、线格式、兼容配置档或硬件平台建立稳定基线，不设置支持年限/版本数，不决定
软件包许可证、发布渠道、具体兼容适配层、数值编号或当前迁移进度。

#### 独立状态轴

以下状态必须分别记录，任何一轴不能推导另一轴：

| 轴 | 规范所有者 | 只证明 |
|---|---|---|
| 架构决策 | `architecture/`及维护者确认流程 | 长期职责和不变量已选定 |
| 实现检查点 | 代码提交及实现文档 | 该提交存在某种实现 |
| 验证关卡 | 对应关卡和验证回执 | 指定构建工件、环境和声明通过 |
| 里程碑快照 | 检查点、清单和证据归档 | 历史提交可复现 |
| 原生ABI/服务协议稳定基线 | `abi/lifecycle.md`及稳定分叉记录 | 对独立稳定身份建立兼容义务 |
| 线格式/持久数据格式基线 | 数据格式责任主体及读写兼容矩阵 | 已发布字节或数据的读取写入承诺 |
| 外部兼容配置档基线 | 配置档责任主体及支持矩阵 | 指定外部ABI行为集合受支持 |
| 硬件发布 | 平台发布及验证关卡责任主体 | 指定硬件配置受支持 |

架构进入`CONFIRMED`不等于建立稳定基线；验证关卡、里程碑、`V1`名称、生产环境使用、公开头文件、低编号或真实消费方也不会自动建立
稳定分叉。反之，稳定基线不能自行扩大架构允许的内核职责。

#### 兼容承诺登记与所有者

`abi/lifecycle.md`维护全局兼容承诺索引和编号分配清单；原生ABI、服务协议、数据格式和外部兼容配置档的责任主体分别维护精确语义记录。
KARCH-007根策略授权的项目治理root只拥有有界项目级准入：登记/退役责任域、批准项目配额修订、分配子额度和最终批准稳定分叉；这些低频操作
可以由唯一owner串行化，但普通业务入口不得读取或争用“最新项目链头”。每个责任域另有唯一domain ledger owner、不回绕domain generation和
已接受domain chain head；稳定/实验身份、实验ABI纪元、签发者、query domain纪元/序列、迁移决定、编号退役、支持/fence epoch、
`WITHDRAWAL_PREPARED`、`WITHDRAWAL_FROZEN`及撤回状态只进入其责任域子链，并绑定创建该域/分配额度的不可变项目准入证明。

项目root和每个domain ledger分别由普通迁移/恢复不能回滚或分叉的持久锚原子保存已接受generation下限和对应链头摘要；只保存世代数不合格。
实现可以使用硬件单调状态或根策略批准的故障域外仲裁账本，但稳定分叉提案必须为其项目root及涉及责任域冻结一种机制并证明跨启动可用。
项目root故障只封锁新责任域、配额修订和稳定分叉等项目治理准入；已经准入的责任域凭不可变项目证明和自身可用domain anchor继续普通业务，
不能因无关domain变化或项目root暂时不可用而失效。某domain发现低于下限、同父分叉、链断裂、签名不符、链头与锚定摘要不符或本域锚不可用
时，只使该domain治理写入、准入和受影响业务fail closed；其他domain不读取该链头。每个责任域清单必须枚举其治理记录控制的entry/commit/use
gate，这些gate只重验本域链头、锚定摘要、世代下限及所引用项目准入证明。不能恢复旧配额、撤销冻结、复用身份或选择任一分叉。

每个责任域清单必须实例化下表全部适用行；不适用项要显式记为`NONE`并给出责任边界，不能省略：

| 治理记录 | entry gate | commit gate | use gate |
|---|---|---|---|
| 稳定/实验身份及实验ABI纪元 | 分配身份、建立稳定分叉、创建绑定对象/会话/数据前 | 提交目录、编号或纪元修订前 | 分派、解析、发布、连接或恢复该身份前 |
| 项目配额修订及责任域子额度 | 创建/迁移/撤回操作预留前 | 激活修订或额度状态转换前 | 消耗槽、字节、工作单位或释放额度前 |
| 签发者及query domain纪元/序列 | 登记签发者、分配连续序列和`PENDING`槽前 | 签发凭据、提交结果/过期摘要或退役域前 | 验证凭据、披露结果、委托或撤销查询路径前 |
| 迁移、编号退役及历史段根 | 开始审计、排空、复用判定或封存前 | 发布切换/中止、退役标记或段根前 | 接受新纪元、审计旧身份或证明不可复用前 |
| 支持/fence epoch及配置档/应用前缀 | 签发发布/启动请求或准备前缀commit前 | 激活支持集、fence或前缀切换前 | 启动、加载、系统调用、服务连接及恢复前 |
| `WITHDRAWAL_PREPARED`、`WITHDRAWAL_FROZEN`和撤回终态 | 建立撤回事务或新危险作用前 | 推进准备、hazard-stop证明、冻结或终态前 | MMIO/PIO/DMA/IRQ等既有直接作用commit/dispatch及重新签发前 |

责任域可以增加更窄gate，但不能删除表中适用gate；任何一项未绑定本域链头、锚定摘要、世代下限和不可变项目准入证明时，对应entry、commit
和use均确定拒绝。项目root仅在创建/退役domain、批准配额修订/子额度或稳定分叉时重验，不进入普通业务路径。
项目root退役责任域或减少/撤销其子额度采用跨root/domain的有界两阶段治理：一个不可变transition identity同时绑定root proposal、目标domain
generation、project quota revision、domain acknowledgement和最终commit；root先持久记录带该identity的提案，目标domain owner必须在自身子链提交
并锚定`DOMAIN_RETIRING`或新有效上限，关闭后续普通准入并使既有清理债务继续收费，然后root才能提交提案完成。两阶段各自预留entry/commit/use、
恢复记录、abort/cleanup索引、证明、字节和工作费用。root提案在domain确认前可进入`ABORT_FENCING`并前向终止；domain一旦锚定
`DOMAIN_RETIRING`或新上限，事务不得回到旧状态，只能由同一identity重试root完成或提交不可逆`TRANSITION_FROZEN`终态并继续按新domain事实
拒绝普通准入。状态格固定为`PROPOSED -> ACK_IN_FLIGHT -> DOMAIN_ACKED -> ROOT_COMMITTED -> SETTLING -> ARCHIVED`，domain确认后无法完成root commit时为
`DOMAIN_ACKED -> TRANSITION_FROZEN -> SETTLING -> ARCHIVED`，或在ack未落盘时
`PROPOSED -> ABORT_FENCING -> ABORTED -> ARCHIVED`及
`ACK_IN_FLIGHT --[恢复owner独占排空domain ack gate且证明无锚定ack]--> ABORT_FENCING -> ABORTED -> ARCHIVED`。root签发绑定identity/generation的一次性ack token；domain提交前必须在root治理gate原子消费
该token并建立`ACK_IN_FLIGHT`，abort先撤销未消费token并等待该gate在途者排空，不能与迟到ack并发越过。domain锚定后，故障域外恢复owner凭已消费
token和domain证明只前向补交`DOMAIN_ACKED/ROOT_COMMITTED`；`TRANSITION_FROZEN`也必须进入有界`SETTLING`，把proposal/ack/final记录封存到历史段后
释放活动transition槽但保留归档收费。任一阶段都保持原子收费，不能另起identity重复收费。目标domain
`ACK_IN_FLIGHT`具有配额修订冻结的非零期限和恢复工作上限；期限后恢复owner先独占并排空目标domain治理ack gate，再读取锚定子链。若已存在该
identity的domain ack则只前向进入`DOMAIN_ACKED`；若不存在且gate已证明无在途提交，则撤销token并进入`ABORT_FENCING -> ABORTED`。无法取得排他
证明时保持fail closed但按预留恢复预算继续，超过预算进入项目定义的系统级安全停止，不能无限占用普通transition槽。
不可用、generation不符或本地锚未确认时，root操作保持未完成且不能宣称退役/缩额生效；紧急安全停止必须走本节安全撤回fence，不能把项目root
记录当作普通业务可见的撤销旁路。额度增加或新domain创建则先由root提交不可变准入证明，再由domain子链显式接受后才可使用。
索引按类型化责任域分段追加：初始根必须显式列出`NONE`（表示没有记录），后续修订只提交有界变更集、父根摘要和新根摘要，不能重写或扫描
全部历史，也不能依赖搜索头文件推断。在线活动集只包含受支持、已公告后继、停止新分发或安全撤回但尚未结算的基线，并按责任主体冻结
同时存在上限和费用预算；额度不足时拒绝建立新基线。已结算/退役记录进入不可变历史段，在线只保留段根和有界目录，精确审计按身份携带
证明读取对应版本化记录。不可变契约目录和历史段消耗项目级硬归档额度；每次稳定分叉必须预留其最大记录/证明空间，额度不足时拒绝建立，
扩容是独立治理操作而不是运行时自动增长。责任主体/签发者登记同样具有有界活动集；退役签发者合并进签名历史段根，不要求在线保留
逐签发者状态。

项目维护者批准的唯一项目配额清单拥有全局活动集、历史分段和硬归档池，并以不可变配额修订身份参与每次准入；责任域清单只能在该权威
修订分配给本域的子额度内进一步收紧，不能自行声明不同的“全局”值。项目配额清单和每个责任域清单必须给出适用的非零数值上限：单次
索引delta的条目数、编码字节数、证明数和触及责任域数；全局及逐责任主体活动责任域、活动基线、活动签发者和活动查询域数，以及全局/逐
query domain活动query数、可用query slot数、`PENDING` slot数和每域最大在途query数；transition proposal/ack/final记录数、并行transition数
及其恢复索引数；未封历史段数，
以及每个未封段的记录数、编码字节数、证明数、规范工作单位数和触发封存的确定阈值；已封历史段数、段根/归档目录条目数、逐证明编码字节/
节点数、单次精确查询的证明数和验证工作、单次封存/压实的输入记录/输出节点/工作单位；项目硬归档字节数且每类记录冻结非零最小编码收费。
还必须给出全局及逐责任主体活动额度事务总数、`RESERVED`、`COMMITTED_ACTIVE`、`COMMITTED_CLEANUP`、`ABORTING`各状态数、恢复记录/活动索引
条目/证明/编码字节/恢复工作单位和最大并行恢复数。规范工作单位至少逐项计费记录
解码/验证、摘要节点处理和证明生成步骤，责任域可为更昂贵操作冻结更高固定费用，不能把它们记为零成本。创建/修订操作必须绑定同一项目配额修订并在准入时
向其权威owner原子预留对应槽、工作预算和字节，缺失上限、修订不符或任何维度超限都确定拒绝。治理事务、实验纪元/编号退役标记、签发者和
查询域历史段、审计/撤回记录及稳定目录全部从同一硬归档额度扣减，不存在旁路类别。该额度内部预留不可被普通记录消耗的治理余量；扩容
只能在物理容量已落实后使用该余量提交新配额修订，不能按尚未生效的新上限自举，余量不足时扩容确定失败。

项目配额修订只是同一权威账本上的单调配置链，不创建平行额度池。新修订激活时必须原子承接全部活动、预留、清理债务和治理余量；若新上限
不能覆盖现有使用、最坏恢复和治理余量则拒绝激活。每个活动operation仍保留创建revision identity，但新revision的carried-charge索引按operation
identity原子接管其全部收费；后续use/cleanup/release gate接受“创建revision是当前revision已验证祖先且carried-charge存在”这一唯一例外，所有
计数修改只提交到当前账本。缺少祖先证明或承接索引时拒绝，不得把旧池与新池同时扣减或释放。

所有额度预留都属于绑定操作身份和项目配额修订的持久事务：`RESERVED -> COMMITTED_ACTIVE -> COMMITTED_CLEANUP -> RELEASED`，或
`RESERVED -> ABORTING -> ABORTED_RELEASED`。创建/修订事实提交与额度进入`COMMITTED_ACTIVE`使用同一权威提交。提交前失败只进入
`ABORTING`；目标/暂存副本、锁、快照和其他作用完成幂等回收后才逐项释放并进入`ABORTED_RELEASED`。提交后的临时双版本费用同样保留到
前滚清理证明后才进入`RELEASED`。结果不明时保持原收费且拒绝重复收费，由配额owner从持久操作/清理记录恢复；责任主体死亡或崩溃不能
提前释放、永久泄漏或重复收费。
每个额度事务在创建前必须从上述活动事务、目标状态、恢复记录、活动索引、证明、字节、最坏恢复工作以及最坏abort/cleanup索引、证明、字节和
工作额度中原子收费；状态转换先预留目标状态费用再释放来源状态费用。`ABORTING`和`COMMITTED_CLEANUP`不能成为独立无界债务池，owner死亡
恢复也不得绕过最大并行数或证明/工作预算。每个项目配额修订必须以十进制`uint64`字段落盘每个适用维度的实际正整数上限；`0`只允许
与显式`NONE`责任边界同时出现，不能作为默认值。修订提交前必须验证并持久保存以下峰值不等式，任何一项溢出或缺字段即拒绝：
`project_peak = active + reserved + pending_query + query_result + cleanup + recovery + transition + fork_overlap + withdrawal <= project_limit`；
`domain_peak = active_domain + reserved + pending_query + query_result + transition + cleanup + recovery + fork_overlap + withdrawal <= domain_limit`；
`archive_peak = unsealed + sealing_overlap + sealed + compaction_overlap + failed_retention <= archive_limit`。
计数分区固定为互斥持久状态：业务已提交事实只计`active`；未提交预留只计`reserved`；query凭据/locator/结果/revoke/retention按终态前后只计
`pending_query`或`query_result`之一；transition proposal至root commit只计`transition`，之后只计`cleanup`，封存后只计`sealed`；恢复副本、封存
输入/输出重叠、稳定分叉和撤回并存由对应`recovery/sealing_overlap/fork_overlap/withdrawal`额外保守收费。状态转换先收费目标项再释放来源项，
同一记录只有在明确声明的重叠阶段才可同时收费。每个加数都必须绑定记录数、编码字节、证明数、索引节点和工作单位的同类向量，按逐责任主体和逐稳定基线分别求和；不能用平均值、按需分配或
运行时自动扩容替代最坏峰值。transition、query、封存、撤回和owner-death恢复各自必须有并发数上限、阶段记录上限和对应向量收费，容量耗尽
时该阶段保持不可用并进入已有前向终态，不能开放新作用或释放未完成收费。
每项稳定基线至少绑定：

- 每个基线独有的类型化稳定身份、签发者、不可变目录版本标签和精确契约内容摘要。目录版本只用于展示、归档和工具定位，不表示同一
  稳定身份可原地演进；任何新增可观察语义都建立新的稳定身份。入口、编号路由和迁移必须使用完整身份元组，不能只按版本字符串选择。
- 编号、名称、字段范围、成功与终止语义、目标消费方类别和支持矩阵。
- 稳定分叉/发布日期、批准者、预先声明的最低支持与停止新分发规则、已知安全限制和迁移责任主体。
- 依赖的架构决策、公开声明、符合性测试、验证关卡和发布清单。具体实现身份只属于某次发布的复现信息，不自动成为基线不变量。

建立稳定分叉、破坏性换代、声明后继、停止新分发和安全撤回都是有记录的治理操作，只有项目维护者可最终批准。ABI文档责任主体准备
候选并维护登记，接口责任主体提供精确契约，发布责任主体声明实际分发；验证关卡只能提供证据。

破坏性换代的兼容承诺审计不是可过期的人工检查结果。它是具有操作身份、持久决策记录和查询入口的治理事务，绑定精确的兼容承诺
索引修订、编号分配清单修订、接口区域、旧/新契约内容摘要、发布/持久数据责任主体证明和换代计划。审计提交后，各责任主体对该区域
安装变更封锁，禁止产生新的外部分发、独立升级关系或持久数据承诺；任何修订或证明变化都会使审计失效并阻止切换。封锁只在换代
提交或明确中止后释放。

只有维护者批准并登记的稳定分叉才能建立稳定兼容义务。实验构建工件即使对外分发也不得被描述为稳定；其发布清单必须明确实验状态、
精确接口纪元和拒绝矩阵。仓库外分发、独立升级的生产方/消费方、跨版本持久数据、公开兼容保证或维护者书面承诺若未进入稳定基线，
属于治理偏差并立即阻止破坏性换代、旧契约删除及编号复用，直到审计完成；它们不会把实验身份静默变成稳定身份。

#### 实验ABI与接口纪元换代

每个实验接口区域具有独立的类型化身份和单调、不回绕的ABI接口纪元。接口纪元只表示同一区域的不兼容契约实例，不是描述符版本、
线格式版本、责任主体纪元、数据格式修订或持久数据世代。

实验主线规则：

- 默认只允许同一构建工件或明确共同发布的软件包中的生产方和消费方；不承诺旧、新接口纪元共存。
- 每个`Process`在首线程前消费KARCH-007已验证启动链中由验证器请求、内核签发的已验证启动授权；ABI执行清单是该授权不可分割的
  子记录，不是发布签发者或用户态验证器可以自行构造的第二授权根。软件包责任主体必须为可执行映像、运行时、静态模块和允许动态装入的
  模块声明有界直接依赖；项目配额修订及软件包责任域清单必须冻结依赖闭包的非零最大节点数、边数、深度、编码字节数和解析/验证工作单位。
  “使用”指在封印的软件包配置下静态链接、启动或通过任一允许动态模块/功能分支可能到达，不以某次运行是否实际
  调用为准。构建/发布事务解析原生ABI、运行时API和服务协议的传递闭包，拒绝循环、未登记或超出上限的依赖，并把闭包及软件包内容摘要、
  原生执行配置、发布签发者、目标`Process`和一次性启动授权一同封印。只有选定配置证明不可达且不包含于任何允许动态模块的区域才算未使用；
  功能选择不同则形成不同软件包清单和启动授权。装入闭包外模块或首次使用未声明契约时确定拒绝且不产生作用，增加依赖也必须形成新清单和
  启动授权。线格式/持久格式绑定属于对应操作、会话或数据责任主体，
  兼容配置档及完整发布依赖闭包属于应用前缀清单，不能用Process原生执行清单替代。
- 清单中的每项按契约类别类型化选择“实验身份、接口纪元、契约内容摘要”或“稳定身份、签发者、不可变目录版本标签、契约内容摘要”；
  缺失、混用两类绑定或任何绑定不符时不启动首线程。验证器验证软件包声明和闭包，内核只签发并强制执行已验证结果，不自行扫描模块或
  猜测依赖。闭包解析在签发启动授权前按同一持久额度事务预留并完成；循环或任一计数/字节/工作上限超限时原子中止、释放预留且不签发授权。
- 内核、运行时和服务端在首次入口或会话建立前验证`Process`绑定的精确契约。不得缺省选择、协商“最近版本”、从稳定基线回退到实验纪元
  或跨稳定基线复用编号；不匹配时整项拒绝且不产生作用。对象、会话、操作和已建立作用固定所选绑定直到终止或显式迁移。
- 破坏性换代先完成兼容承诺审计，再创建新接口纪元。进入`DRAINING_OLD`（排空旧纪元）后关闭旧`Process`和会话准入，封锁旧签发者，
  停止全部旧纪元`Process`，并把旧会话、操作、句柄和已建立作用按原契约推进到终止结果或安全隔离。只有证明不存在仍可执行的旧入口、
  关系和可产生新作用的权限，且旧结果、查询凭据与有界防重放摘要已转入纪元中立的结果查询存储，才能发布新纪元并删除旧分派器或服务端。
- 换代完成后同步更新区域ABI文档、公开声明、运行时、分派器/服务端、全部仓库内消费方、测试和命名空间验证关卡。旧纪元可执行代码和
  声明从当前构建删除，只保留历史检查点及只读结果解码器；后者不能接受旧业务操作或成为兼容适配层。
- 每个需要跨旧执行面删除后查询的操作或会话在准入时获得类型化、带签发者、不会发生旧身份复用的操作身份和独立查询凭据。查询凭据
  只能按调用方原有操作authority及其准入时明确授权的恢复委托衰减披露范围。KARCH-003对应业务authority的唯一canonical owner必须在业务
  准入线性化点验证精确source authority identity/incarnation、目标对象/操作、允许披露字段集合和恢复委托，并把不可变query issuance
  authorization、连续query序列、查询槽、query capability安装槽及`PENDING`写入同一准入事务。类型化query issuer只能按该授权预先物化签名凭据到
  caller-owned事务槽。业务authority canonical owner只提交不可变授权；KARCH-003 capability/authority domain的唯一owner按该授权建立有界prepared
  install branch，把衰减后的query capability安装到同一caller-owned事务槽。业务operation的canonical owner是唯一最终协调和恢复记录owner，
  原子消费业务授权和prepared branch并持久记录提交/中止；capability owner只恢复、提交或回滚同一branch，不能独立发布业务结果。任一owner失败、
  签名/写槽/能力安装或交付准备失败时事务在业务不可逆commit前中止并结算branch。签名凭据和locator只是结果定位证明，不是KARCH-003业务authority或独立query capability本身。
  最终业务准入commit原子发布操作、稳定query locator/凭据和已经安装的query capability，commit后不再依赖issuer运行或可失败消息交付。授权记录把只读
  范围安装到独立、冻结期限和费用的query revoke domain，原执行authority/签发者撤销不追溯删除已承诺查询路径。调用方持有自己的查询能力及独立query revoke控制，故障域外后继只能通过
  同一独立域中的预授权委托或原查询能力的显式move/derive取得，迁移控制面、Provider、管理员和查询存储都不能扩大可见结果集合。期限到达、
  调用方显式撤销query domain或结果按规则过期可终止查询，但执行authority撤销不能。旧契约缺少该能力时，换代
  必须在关闭准入后、撤销执行权限前从同一既有授权血缘原子补装；无法无扩权补装时不接纳换代。
- 纪元中立查询责任主体只获得持久提交、保管、恢复和按所呈查询凭据执行披露的权限，不因保管记录自动取得业务结果读取权。迁移记录提供
  类型化查询入口身份和恢复锚；责任主体死亡后由其故障域外恢复主体接续同一存储和提交点。该存储记录`PENDING`（尚未终止）或不可变终止
  结果、冻结保留期限、确认回收和容量。`PENDING`占用准入时预留的有限槽，必须在换代完成前转为终止或`ISOLATED`终态，不能到期或永久悬挂。
  终止详细载荷在确认回收或期限到达后返回粗粒度终态`RESULT_EXPIRED`；调用方不得按原操作重试，必须重新发现当前契约和资源后建立新操作。
  每个有界活动查询域由登记责任主体分配不回绕纪元和严格连续的单调操作序列；操作准入必须把下一序列、查询槽和`PENDING`原子提交，不允许
  稀疏或脱离槽位预分配身份。由此退役高水位和有界在途例外集可以证明某个身份曾被签发并已过期，同时防止重放，而不要求永久保存逐操作
  身份或终止类别。查询域退役后并入责任域不可变历史段根，在线只保留有界
  活动域目录、当前段根和最近未封段摘要；新责任主体或签发者不能创建绕过该登记和预算的平行无限域。
- 每个实验ABI/服务/数据换代清单必须冻结旧纪元操作、会话、句柄、映射、已建立作用、查询记录、保留构建工件/读取器和签发者的逐类别计数、
  编码字节、保留窗口、最大并行数，以及活动索引枚举、验证、排空、转交和清理工作单位。所有关系在准入时登记到有界活动索引，换代只遍历
  该索引；缺失上限、索引不完整或最坏扫描/恢复预算不足时不进入`DRAINING_OLD`。
- 只有证明不存在稳定基线、治理偏差、独立升级消费方和持久数据，且构建工件/进程的接口纪元验证能够拒绝旧二进制时，实验编号、权限位
  或对象类型才可复用。证明缺失时永久占位或分配新编号，不能依据“未发现用户”冒险复用。
- 不保留旧实验接口的转发包装、类型别名、数值别名、双布局分派器、兼容系统调用或内核转换适配层。
- 已建立会话、操作和句柄固定在创建它们的接口纪元和签发者。换代不能透明升级不透明句柄、`Call`、`Cursor`、`Publication`或已建立
  作用；需要迁移时使用显式授权的导出/导入或业务恢复协议。排空无法在预算内闭合时，新纪元不得发布。

实验构建工件对外分发时，发布清单必须明确“实验接口、不提供跨版本兼容”、精确接口纪元和拒绝矩阵；该分发不建立稳定分叉，但仍进入
换代审计，防止实际外部分发事实被遗漏。

#### 建立稳定分叉

原生接口区域、服务协议或数据格式只有在独立稳定分叉提案中满足`abi/lifecycle.md`的安全、终止结果、容量、真实消费方和验证关卡门槛，
存在真实跨版本或第三方需求，明确长期维护责任主体，并获得维护者最终批准后，才能从指定实验修订建立新的稳定基线。技术完成本身
不会触发稳定分叉，实验身份也不会原地改变状态。

稳定基线包至少原子冻结：

- 独立稳定身份、不可变目录版本标签、来源实验身份/接口纪元/契约内容摘要，以及精确编码、权限、对象、状态、事务、成功提交点、错误和终止结果。
- 兼容范围、未知字段/标志/版本规则、最小读写兼容矩阵及可观察的资源和安全边界。
- 编号分配、永久占位、预先声明的支持期与停止新分发规则、迁移和安全撤回路径。
- 版本化目录中的职责与接口契约、公开声明、符合性测试和发布清单。实现、内部运行时结构和具体算法不属于最低冻结集合。

稳定分叉准入还必须绑定项目配额修订，从项目级硬归档额度预留上述目录、索引delta、历史证明、停止支持后的永久最小记录，以及该基线全部
活动关系进入安全撤回时所需的最坏结算、隔离、结果查询、审计、通知和清理槽/字节/工作预算；并从责任主体预算预留同时支持和测试成本。
任一额度不足时提案确定拒绝；不得依赖未来删除既有稳定记录释放空间。

该准入还必须冻结并原子预留稳定分叉建立期的完整峰值共存集合：来源实验修订仍运行所需的执行面/软件包/测试与活动关系，所有既有受支持或
已公告后继稳定基线及其发布工件/符合性矩阵，新稳定身份的实现、独立包、公开声明、发布工件、读写/支持/撤回矩阵，以及项目允许同时进行的
独立消费方迁移最大数及其双版本暂存、验证、回退/前滚、结果查询和清理。逐类别必须给出非零计数、编码字节、证明和工作单位上限；稳定分叉
建立本身不结算来源关系，不能借用普通迁移排空额度或假定后续迁移串行来降低峰值。

每个稳定基线还必须冻结逐类别活动上限：会话、操作、句柄、映射、MMIO/PIO/DMA/IRQ/设备授权、持久作用、`PENDING`/查询记录及其他
withdrawal-affected关系。每次建立关系必须登记到可直接枚举的有界活动索引，并原子证明剩余撤回额度仍覆盖达到各类别上限时的结算、
containment、查询、审计和清理；无法维持该不变量时拒绝新关系，不能让运行期活动集超过建立基线时的撤回预留。

稳定分叉建立后，实验主线继续演进。稳定实现可以与实验实现共享代码、复制代码、独立维护或完全重写；任何实现都必须通过该基线的
符合性测试并保持可观察行为、安全边界和兼容承诺。同一稳定基线只允许不改变可观察行为的文字澄清、缺陷修复、测试加强和实现替换。
新增编号、新字段、新功能协商、新成功或错误结果、权限变化及其他可观察语义变化都必须建立新的稳定基线，不能以“兼容新增”为由修改
原基线。稳定公开声明不能依赖实验公开声明；内部实现共享不受此限制。

建立稳定分叉是并行发布操作，不是实验接口纪元换代。它只原子登记新稳定身份、独立编号、契约、支持责任和发布清单，不关闭或删除来源
实验纪元，也不关闭仍在支持期内的其他稳定基线。消费方改用新稳定基线是独立、显式的迁移事务；原绑定继续按其实验换代规则或稳定支持
规则服务、排空或撤回，不能因新基线存在而被透明重绑定。

#### 支持状态与安全撤回

稳定基线的发布支持状态至少为：

```text
STABLE_SUPPORTED -> STABLE_DEPRECATED -> STABLE_RETIRED
        |                    |
        +--------------------+-> WITHDRAWN_UNSAFE
```

- `STABLE_DEPRECATED`表示已公告后继，但原基线仍按建立时预先声明的支持期完整履约；告警不能改变语义。
- `STABLE_RETIRED`表示预先声明的支持期已结束并停止新的分发或安装。原版本化目录、编号、字段、身份和行为契约仍永久保留，既有已安装
  实例的处置必须按原基线预先声明的规则执行，不能把同一身份解释为新操作。
- 支持状态变化只执行基线建立时已经冻结的时间或触发规则，不修改基线语义。若原基线没有预先声明某项停止规则，后续不能补写该规则
  来减少承诺；只能继续支持、协商建立新基线，或在安全条件成立时执行安全撤回。
- 若已确认架构或安全分析证明旧语义无法安全实现，架构优先。首选建立新稳定基线并提供用户态或服务化兼容提供者；只要不扩大权限且
  能保持旧基线的可观察语义，就可以更换任何具体实现。
- 若任何实现都会违反权限、隔离、未知提交恢复、终止结果或有界清理，必须发布`WITHDRAWN_UNSAFE`（因不安全而撤回）。安全撤回复用
  破坏性换代的持久治理事务和迁移容量模型。安全判定获批后先持久进入`WITHDRAWAL_PREPARED`，占用基线建立时已预留的全部撤回容量并关闭
  新分发/签发者/准入，但它不是撤回决定的不可逆线性化点。fence owner随后停止所有可逐次进入的旧commit/use/dispatch gate，并对已经授予的
  MMIO/PIO/DMA/IRQ等直接作用完成页表/TLB、I/O权限、IOMMU/总线主控/中断隔离；若硬件containment不可完成，必须先进入能证明不再执行或
  发出危险事务的域级/系统级平台安全停止。只有全部危险直接事务已经停止且恢复锚保存逐项证明时，第一不可逆线性化点才能原子持久提交
  `WITHDRAWAL_FROZEN`、推进fence epoch并撤销旧lease。该commit以hazard-stop证明为前置条件，不能先冻结后contain；失败或崩溃只能保持
  `WITHDRAWAL_PREPARED`并在任何受影响代码/设备重新运行前继续containment，不能恢复普通业务。
  `WITHDRAWAL_PREPARED`锚是早期启动的最高优先级安全输入：在固件交接、设备驱动、IOMMU/总线主控、IRQ路由或受影响物理页重新分配前，
  启动代码必须读取该锚并建立平台级bus-master禁止、IOMMU隔离、中断封锁和页分配保留；无法读取或建立containment时保持平台安全停止，不能
  进入受影响代码、恢复设备或复用旧映射。自治DMA即使没有可运行的旧Process也视为持续危险作用，必须逐项写入hazard-stop证明。
  若平台不能提供跨warm reset保持的硬件bus-master/IOMMU fence、在固件之前消费恢复锚的可信启动级，或证明复位会物理停止全部相关DMA，
  则任何依赖自治DMA撤回的稳定基线不得在该平台建立或发布；软件取得控制后才执行的“早期”检查不构成该证明。
  `WITHDRAWAL_FROZEN`尚不发布`WITHDRAWN_UNSAFE`，但全部受影响业务保持不可用；完成非危险结算、隔离、结果转交和清理后，第二线性化点才
  持久发布`WITHDRAWN_UNSAFE`。已经提交的作用只能结算或隔离，只读终态查询可按原授权继续。不得在安全判定获批后临时申请结算、安全隔离、
  结果查询、审计或清理容量。原因和结果提交到故障域外的纪元中立
  查询锚后，才允许删除不安全执行面。若完整容量无法预留，旧基线必须保持封锁和不可用，不能以“保持旧版本”重新开放；责任主体按预先
  冻结的域级或系统级失败策略升级，直到可安全结算、隔离或进入明确终态。编号和身份永久占位，责任主体死亡后继续同一持久决定。该操作
  必须经过架构影响复审、维护者批准和发布/安全通知。

每个稳定基线在建立时必须指定故障域外的规范撤回fence owner、单调不回绕的fence epoch，并枚举安全性依赖该基线仍受支持的
withdrawal-affected commit类别、持续使用/分派类别及其事实域权威gate。每个事实域继续只有自己的唯一权威commit sink，不因撤回共享业务
事实或建立跨域数据提交点；但全部受影响sink和use/dispatch gate，包括撤回前已存在会话/操作及已经授予的MMIO映射、PIO权限、DMA、IRQ和
设备执行权，都必须服从同一fence epoch。能逐次进入内核/服务的作用在线性化点重验当前epoch lease；直接数据面作用必须在提交
`WITHDRAWAL_FROZEN`前完成页表撤销与TLB同步、I/O权限撤销、IOMMU/总线主控/中断隔离或平台安全停止，并证明旧持有者不能继续使用或发出事务。
纯只读且撤回后仍安全的查询以及不依赖该基线安全性的其他事实域不经过该fence；类别遗漏使稳定分叉准入失败。Provider本地缓存、启动时
检查或可与owner分区后继续提交/使用受影响作用的gate不合格。`WITHDRAWAL_FROZEN`提交后任何旧epoch操作都不能重新建立或分派作用；若存在
直接作用，`WITHDRAWAL_PREPARED`期间责任域或系统保持安全停止直到containment完成。准备状态、冻结状态、epoch和逐项containment进度都写入
故障域外持久恢复锚；责任主体死亡或重启只能幂等继续containment、提交冻结并最终发布撤回，不能回滚、重新开放或重新收费。epoch不得回退；失联或旧Provider无法访问fence owner时，
受影响sink/use gate只能fail closed。原生内核作用可由内核持久规范状态承担对应
事实域gate，服务/格式作用由各自故障域外提交责任主体承担；无法证明所有受影响commit和持续使用gate服从统一fence的契约不得建立稳定分叉。

架构修订使用新决策ID和`SUPERSEDED`关系保留历史。若修订影响稳定基线的可观察语义，必须建立新基线或执行安全撤回，不能修改原基线；
兼容成本、已有代码或单一应用需求本身不足以重开安全不变量。

#### 线格式与持久数据格式

线格式或持久数据格式的稳定基线独立于原生应用编程接口（API）。`V1/V2`只标识格式身份，不表示其生产方API已经建立稳定分叉。

- 实验数据默认只能存在于与构建工件绑定的临时介质，并由接口纪元拒绝不匹配输入；禁止写入需要跨升级读取的持久状态。
- 一旦需要独立升级生产方/消费方、跨版本或跨启动读取、外部交换，必须从指定实验格式修订建立独立稳定基线，记录类型化身份、签发者、
  版本、契约内容摘要、读写兼容矩阵、未知权限关键字段的拒绝规则、容量/完整性和迁移责任主体。
- 持久迁移由唯一、可封锁的迁移域拥有持久决策记录和命名空间/路由唯一提交点。准入原子预留源/目标副本、复制与验证、写入者封锁、
  决策与查询、永久占位、提交前回退、提交后前滚、审计和清理全部信用；子步骤不能重复收费。
- 迁移先封锁旧写入者并冻结规范源快照，再复制和验证。提交原子切换命名空间/路由到目标并发布持久结果；提交前允许回退且旧数据保持
  可恢复，提交后禁止恢复旧写入者，只能前滚或以新操作恢复。责任主体死亡后，故障域外恢复主体从持久决策/查询锚继续同一结果。
- 失败不能留下同一名字下不可区分的半迁移状态；容量或恢复锚无法预留时迁移确定未准入。
- 格式基线的读取、写入和删除停止规则必须在建立时冻结。同一基线只允许保持行为不变的澄清和修复；新增字段、改变解释或改变停止规则
  都建立新基线。旧版本身份永不复用，无法安全解释时返回明确“不支持”或“需要迁移”。

#### 外部兼容配置档

Linux、Windows等兼容配置档是用户态兼容产品契约，不是Zero原生ABI或内核执行配置语义。实验配置档始终在实验主线迭代；受支持配置档
必须从一个精确实验修订建立独立稳定分叉，获得新的类型化身份、签发者、契约内容摘要和版本化基线目录。该目录至少完整覆盖可执行格式、
处理器执行模型、加载器与运行时、系统调用/API、命名空间、凭据与安全、进程与同步、线程与异常、时间与随机数、区域设置与环境、文件、
注册表、网络、图形、音频、已知限制和符合性测试矩阵。

项目配额修订和配置档/应用前缀责任域清单必须冻结非零数值上限：配置档职责/接口条目和编码字节；依赖节点/边/深度/字节；前缀清单条目和
总字节；特例规则、参数、目标和逐规则字节；暂存参与者、可变数据集、源数据字节、目标数据字节、同时暂存字节、事务总复制/验证字节、
源/目标软件包和构建工件字节、保留旧运行时/读取器/兼容提供者字节、路由/权限元数据字节、查询记录字节、整个排空窗口的峰值活动字节、
旧`Process`/`Session`关系和最大并行迁移数；解析、摘要验证、规则排序
比较、复制/验证、写入者排空、提交前回退、提交后恢复和清理的规范工作单位。完整前缀/迁移事务必须在任何暂存、封锁或复制前绑定同一配额
修订，按最坏输入和恢复路径原子预留全部槽、字节和工作单位；缺失上限、超限或预留失败时确定拒绝并不产生准备状态。

实验配置档状态`EXPERIMENTAL_PROFILE`不会原地变成受支持状态。稳定配置档建立后，其发布支持状态为：

```text
SUPPORTED_PROFILE -> DEPRECATED_PROFILE -> RETIRED_PROFILE
          |                    |
          +--------------------+-> WITHDRAWN_UNSAFE
```

这些状态分别表示正常支持、已公告后继、按预先声明规则停止新分发，以及因不安全而撤回。稳定配置档身份不得反向、重新激活或变成实验身份；
永久占位保留配置档名称/版本、类型化身份、签发者和契约内容摘要。

- 应用前缀的不可变清单固定所选实验或稳定配置档的类型化身份、实验修订/纪元或稳定身份的不可变目录版本标签、签发者和契约内容摘要，进程执行配置的类型化
  身份、版本和契约内容摘要，所选运行时/
  服务端/兼容提供者的发布内容身份和签发者、完整依赖闭包、特例规则解析器契约
  摘要及每条已解析规则的内容摘要/参数、原生协议、独立线格式和持久数据格式的类型化身份/签发者/契约摘要/读写矩阵、命名空间
  权限，以及影响行为的
  用户输入和外部依赖内容身份。这里固定的是该应用前缀选择的可复现发布实例，不表示稳定基线永久冻结某个实现。
- 应用前缀的目标权限必须由调用者显式提供的迁移授权派生，并按KARCH-003衰减和安装；旧应用前缀、外部系统管理员身份或配置档名称不
  自动授予新权限。新增权限需要单独可审计授权，升级不得扩大调用者授权闭包。
- 规范应用前缀责任主体是唯一提交点。软件包、数据副本和权限先在不可见暂存区准备；所有参与者必须有有界集合、持久准备/中止/提交
  结果和变更封锁，不能独立发布。提交只原子替换一个命名空间可见的不可变前缀实例指针；所有运行时解析从该指针取得同一软件包、数据
  格式、路由和权限闭包，因此不要求跨普通用户态责任主体执行通用分布式原子事务。每个可变数据参与者必须采用前述持久迁移顺序：先
  封锁旧写入者并等待已接纳写入终止，再冻结规范源快照、复制并验证，最后才允许提交实例指针；未完成该顺序时迁移不得提交。
 新`Process`只从新前缀实例启动。既有`Process`/`Session`固定旧实例；升级准入时必须为其完整旧软件包、数据读取器、路由、权限和结果
  查询预留到排空期限，或由显式授权终止/隔离。旧实例排空前不能清理，运行中对象不会观察新指针。提交前可回退且新写入者不可见；
  提交后只允许前滚或以新操作恢复。
- 应用前缀迁移准入时同时创建类型化迁移操作身份、持久决策/查询锚、独立查询权限、写入租约封锁和故障域外恢复主体。规范责任主体死亡
  后，恢复主体按同一持久决定执行提交前中止或提交后前滚；旧写入者在提交后不得重新开放，暂存、封锁和排空不能因责任主体死亡悬挂。
- 兼容特例规则使用有版本的确定性解析器。只接受精确二进制内容摘要，不允许通配规则；发布者/版本存在时必须与内容摘要同时匹配。
  规则作用域必须是整个应用前缀，或绑定精确主程序、模块、子进程目标身份；同一目标按优先级数值升序应用，较大值覆盖较小值，精确目标
  在同优先级覆盖前缀默认。同一目标、优先级和作用域对同一参数给出不同值时失败；相同值去重。继承只把前缀默认复制到未显式覆盖的
  目标，不跨子进程或应用前缀传播。最终按`(目标身份, 参数键, 规则内容摘要)`排序并固定，运行时不得重新选择。
- `SUPPORTED_PROFILE`在承诺期内必须持续提供至少一个符合该稳定基线的实现和依赖组合；具体实现可以替换，只要通过同一符合性测试并
  保持可观察行为。`DEPRECATED_PROFILE`仍完整履约到预先声明的期限，之后按原规则进入`RETIRED_PROFILE`。只有安全撤回可以提前终止。
- 每个受支持或已公告后继的配置档绑定发布责任主体和规范构建工件查询入口。查询只返回`AVAILABLE`（可取得）、
  `TEMPORARILY_UNAVAILABLE`（暂时不可取得，带期限和重试规则）、`INCOMPATIBLE`（不兼容）、`RETIRED_PROFILE`或`WITHDRAWN_UNSAFE`；
  支持期内永久缺失是可审计的契约违约，不能回退到“最新”或“最接近”的基线。每种结果都必须由查询入口责任主体签发并绑定查询授权、
  精确配置档稳定身份、当前单调支持/fence epoch、结果状态、签发时间、到期时间和查询nonce；旧epoch、过期或签名不符一律拒绝。`AVAILABLE`
  还必须绑定不可变目录版本标签/签发者/契约摘要、发布实例身份与内容摘要、完整依赖清单及其摘要，以及取得工件的期限和完整性条件。调用者
  只能把这一精确结果写入应用前缀暂存清单；规范前缀owner在最终实例指针commit线性化点向支持/fence owner重验epoch和状态，
  `WITHDRAWAL_FROZEN`会使所有旧`AVAILABLE`结果失效，缓存结果不能越过该gate。
- 稳定配置档若依赖尚未建立稳定分叉的Zero协议，只能绑定精确共同发布组合，不能宣称跨Zero版本兼容。跨版本兼容提供者必须自身具有
  稳定北向契约基线、责任主体、支持/依赖矩阵、安全撤回规则和确定的不可用/死亡/不兼容结果；其具体实现可以替换，但应用前缀必须固定
  所选发布实例。共同发布的适配器吸收底层接口纪元换代，不能把变化泄漏为同一稳定配置档的不同行为。
- 配置档支持状态变化不透明迁移运行中的`Process`/`Session`；外部root、Administrator、文件描述符或`HANDLE`永不升级为Zero权限。

#### 迁移、容量与失败终态

每个ABI、数据格式、兼容配置档或应用前缀迁移由明确的迁移域和费用责任主体在准入时原子预留受影响消费方、构建工件、会话和数据、最大并行数、
旧结果的冻结保留窗口、编号/纪元退役标记与有界防重放摘要、双版本暂存、复制与验证、持久决策与查询、提交前回退、提交后前滚、审计和
清理债务的唯一不可放大结算根。
容量不足时拒绝新迁移或保持旧版本，不允许子层增费、无界双栈、后台扫描或逐调用猜测升级。该普通迁移规则不适用于已持久提交的
`WITHDRAWN_UNSAFE`安全撤回；后者必须保持封锁和不可用，并按前述安全撤回失败策略升级。

- 实验接口纪元破坏性换代先关闭旧准入并封锁旧签发者，满足排空、结果转交或持久迁移提交条件后才发布新实验纪元并删除旧执行面。
  建立并行稳定分叉不关闭来源实验纪元或受支持稳定基线，只原子登记新身份、分配、契约和支持责任；消费方迁移另行显式执行。两类操作
  不能共用排空边界：稳定分叉建立本身不结算任何来源关系；只有后续获准的消费方迁移事务才结算其明确列出的旧绑定关系，并把终止结果
  转入纪元中立查询存储。破坏性换代则必须结算或隔离该旧纪元的全部关系。丢失回复和责任主体死亡由故障域外稳定查询/决策锚恢复。
- 多个稳定基线并存时，每个基线必须有明确责任主体、费用域和预先声明的支持规则；不能把兼容层留成无人管理的永久可信计算基扩张。
- 历史检查点、公开声明和解析器可以保留证据读取，但不要求生产分派器执行旧实验契约。
- 未知或过期的构建工件、接口纪元、数据格式、兼容配置档或功能协商一律返回不产生作用的确定失败，不能回退到“最接近”语义。

#### 已知冲突裁决与同步

- `entry-abi.md`中的“stable low core”没有稳定分叉记录，不能视为稳定基线。包括`CLOCK_MONOTONIC=38`在内，当前所有原生接口、V1线格式
  格式和生产环境使用接口都属于实验主线；低编号和长期存在不产生兼容义务。
- KARCH-005要求`Process` ABI区分`PROCESS_EXITED`和`PROCESS_REAPED`；KARCH-011只决定下一实验接口纪元的迁移和编号规则，不允许旧
  检查编码重新合并两者，也不因此建立稳定分叉。
- KARCH-006至009确认的映射、引导、设备图/声明/中断、`Endpoint`/`Call`/`Registry`语义通过各区域的新实验接口纪元破坏性迁移；旧纪元
  检查点保留历史，不建立内核兼容适配层。具体编号和布局由各ABI复审决定。

#### 与其他专题的关系、同步和重评

- KARCH-011最终确认已同步`abi/lifecycle.md`、`abi/README.md`、`entry-abi.md`、`compatibility.md`、`roadmap/README.md`、`phases.md`、
  `defaults.md`、`status/current.md`、`engineering/phase-workflow.md`和`doc/README.md`；Process、Device、IPC和Registry迁移边界同步
  `execution.md`、`device.md`、`device-graph.md`、`ipc.md`和`services.md`。十五份同步规则已原子生效。
- 实际代码和消费方迁移、编号清理及验证关卡状态进入`status/`、区域ABI、实现和验证关卡文档，不写入本节架构事实。
- 若出现内核/用户态独立长期升级、第三方原生SDK、跨机器协议、不可中断持久数据、法律支持义务、热升级/回滚或在线迁移需求，须重评
  默认的共同构建实验换代、支持期和迁移协调模型。多个稳定基线在已冻结活动集、支持预算和硬归档额度内并存是正常结果；达到任一阈值
  必须拒绝新基线或执行独立容量治理，不允许以无界历史增长绕过重评。

#### 十五份同步采用与取代矩阵

最终落盘确认已原子采用下表全部行，没有按文件头或排版部分生效。表中“确认前规则”只用于解释历史，“已采用/取代”列是对应文件的
长期规则；未列出的既有`CONFIRMED`职责边界继续有效，实现状态和历史证据不因本次采用自动改变。

| 文件 | 确认前规则 | 已采用/取代 |
|---|---|---|
| `abi/lifecycle.md` | 第0节自包含的pre-final当前有效规则快照 | 第9节及其明确列出的内联实验主线、稳定分叉、状态轴、换代、查询和安全撤回改写，并取代第0节 |
| `abi/README.md` | 现有ABI文档导航和“精确ABI需独立主题文档” | `KARCH-011同步规则`及稳定身份/目录版本、生命周期入口和查询转交说明 |
| `roadmap/entry-abi.md` | 既有已确认入口、编号空间和历史占位规则 | `KARCH-011编号与接口纪元同步规则`明确列出的旧单一空间/宽松复用规则替代 |
| `roadmap/compatibility.md` | 已确认用户态兼容职责、规划顺序和规划名称 | `KARCH-011兼容配置档生命周期同步规则`及“规划字符串不是身份”的内联澄清 |
| `roadmap/README.md` | 既有文档权威和决策状态规则 | `KARCH-011文档状态同步规则`及里程碑不自动建立稳定分叉的内联说明 |
| `roadmap/phases.md` | 当前实现阶段、历史checkpoint和Gate事实 | Phase 3/4中的KARCH-011长期成熟度解释，以及仅对Device稳定分叉适用的硬件矩阵顺序 |
| `roadmap/defaults.md` | 当前`PROCESS_START -> unknown syscall -ENOSYS`墓碑、单一32位syscall namespace及既有Device promotion措辞 | 已采用的逐稳定身份独立编号空间和Device稳定分叉规则；PROCESS_START当前规则不受本次切换 |
| `status/current.md` | 当前代码、分派器、登记`NONE`、目录/符号名称和验证事实 | “项目与ABI状态”中的实验主线、稳定分叉、墓碑及生命周期owner规则；实现事实本身不被取代 |
| `engineering/phase-workflow.md` | 既有阶段开发流程和旧promotion/复用说明 | `KARCH-011稳定分叉流程同步规则`按章节和原文短语枚举的精确旧规则替代 |
| `doc/README.md` | 既有文档导航和权威顺序 | 已采用的项目级成熟度替代段 |
| `roadmap/execution.md` | KARCH-005/006/009/010已确认执行与生命周期规则 | `KARCH-011 Process ABI迁移同步规则` |
| `roadmap/device.md` | KARCH-006/008已确认声明、作用和终态规则 | `KARCH-011 Device ABI重置同步规则` |
| `roadmap/device-graph.md` | KARCH-008已确认提供者、图、声明和中断规则 | `KARCH-011设备图投影ABI迁移同步规则` |
| `roadmap/ipc.md` | KARCH-005/009已确认Endpoint、Call、Completion和Session规则 | `KARCH-011 IPC ABI重置同步规则` |
| `roadmap/services.md` | KARCH-004/007/008/009/010已确认服务、Registry和监督规则 | `KARCH-011 Registry与服务协议演进同步规则` |

#### 第二阶段确认与复确认记录

维护者于2026-08-18明确确认当前完整候选的不变量、例外、跨专题依赖、失败与降级边界及重评条件。确认范围包括实验主线与稳定分叉
保持独立身份、稳定基线最低冻结集合、实验接口纪元的fail-closed绑定与破坏性换代、稳定分叉和消费方迁移分离、安全撤回、线格式与
持久数据迁移、兼容配置档及应用前缀迁移，以及有界容量和纪元中立终态查询责任。

本次确认同时保留实践优先边界：完整ABI DSL不并入本节，也不作为实施前置条件；C公开头和显式Codec继续作为事实源，只有真实漂移、
稳定分叉或跨语言消费证据出现时才引入窄工具。该确认不使本节或十五份条件同步候选生效；必须先由全新独立上下文完成正式复审并处置
全部发现，再请求维护者最终落盘确认。

正式复审随后发现并已修订：不可逆安全撤回必须同时关闭既有危险作用commit gate；跨纪元查询必须保持调用方授权血缘并分离存储与披露
权限；Process清单必须封闭实际软件包依赖；稳定目录版本不能形成同身份演进歧义；逐操作永久墓碑改为有界退役摘要；十五份同步增加精确
采用/取代矩阵。这些修改触及第二阶段不变量和失败边界，因此原确认不覆盖修订文本。

维护者于2026-08-18对当时修订后的完整候选明确完成第二阶段复确认，范围包括统一撤回fence但保留逐事实域权威commit sink、唯一项目配额
修订和稳定分叉准入时预留最坏撤回容量、有界索引/历史工作、按封印配置闭合的软件包依赖、连续签发的过期结果证明，以及十五份同步的精确
条件采用边界。候选仍为`PROPOSED`且不生效；该确认后的全新正式四视角已返回`NOT READY`，其直接作用撤回、额度事务和逐类预算修订再次改变
第二阶段不变量。当时下一Gate是修订候选质量复核，随后须再次取得第二阶段复确认和完整正式复审，不能直接进入最终落盘。

维护者随后对包含不可逆`WITHDRAWAL_FROZEN`两阶段撤回、持久额度事务、依赖/配置档/应用前缀完整预算和low-core ABI闭集治理的当时候选
再次明确完成第二阶段复确认。其后的完整正式四视角仍返回`NOT READY`；当前修订进一步加入防回滚/分叉治理链头及逐类gate清单、由类型化
issuer另行签发的独立query authority、跨修订额度承接、完整迁移峰值预算和全局唯一owner静态闭集。这些修改再次超出前次复确认范围。
上述记录均为历史正式复审结果。维护者已完成当前修订候选质量复核后的第二阶段复确认，完整正式四视角均为`READY`，并于2026-08-19完成最终
落盘确认；KARCH-011及十五份同步规则现为`CONFIRMED`并生效。

## 复核完成条件

- 每个领域具有明确的`CONFIRMED`、`DEFERRED`或`SUPERSEDED`结论，不保留无负责人归属的模糊陈述。
- 跨领域术语和权限/状态/生命周期关系一致。
- 所有公共内核职责都能追溯到至少一个整体架构不变量。
- 所有用户态职责不会因局部ABI方便重新流入内核。
- 当前实现偏差另行登记，不污染本文的长期模型。
