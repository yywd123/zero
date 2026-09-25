# Zero 整体内核架构

状态：`ACTIVE; KARCH-001 THROUGH KARCH-011 CONFIRMED; KARCH-013/014 CONFIRMED`

本文是Zero整体内核模型的唯一总纲，直接表达KARCH-001至KARCH-011当前有效的跨专题职责边界和高层不变量。
下层roadmap、ABI和implementation必须服从本文对应条目，不得建立平行架构authority。

## 文档范围

本文回答：

- 哪些职责必须位于kernel，哪些必须位于userspace。
- 内核中的执行上下文、权限、已建立作用、状态和生命周期如何组成一致模型。
- 各子系统如何在不建立第二事实源或隐式策略接口的前提下交互。
- 哪些架构不变量约束下层roadmap、ABI和implementation。

本文不决定ABI数值与layout、锁和数据结构、具体算法、checker或Gate策略、测试命令及当前实现进度。

## 已确认架构领域

### 1. Kernel使命、TCB与职责边界
状态：`CONFIRMED`
上次语义基线：`fffc78db39b4`

#### 使命与边界

Kernel只拥有不可绕过的安全机制，以及建立、验证和维持这些机制所必需的最小可信事实。其职责是强制执行
CPU执行所有权、地址空间隔离、capability、受保护IPC、中断安全、资源仲裁、硬件隔离和撤销后置条件，
而不是替系统选择可自由裁量的结果。

Kernel保存的可信事实必须小型、有类型、有界，并直接服务于authority validation、对象与执行身份、资源范围、
硬件状态约束或安全结算。它们不是设备目录、服务注册表、配置数据库、策略镜像或通用系统模型。

Rich policy、开放式协议解释、普通driver、service、manager、文件系统、网络协议、固件语义、兼容层、服务编排、
重启与降级选择、用户可见展示以及普通日志发布均属于userspace。可用性重要、启动较早或被多个组件依赖，
都不会自动把一项职责提升为Kernel职责。

Kernel可以提供完成上述安全机制所需的窄接口和有界事实，但不得解释业务含义、选择provider、匹配driver、
决定服务拓扑，或在userspace组件失效后接管这些选择。

#### TCB分类

系统信任边界至少区分以下类别：

- **Kernel强制执行TCB**：一旦被攻破即可绕过CPU、内存、capability、中断、DMA/IOMMU或硬件所有权隔离的
  特权代码与强制执行状态。
- **Boot-established受信userspace**：由启动链建立的root policy、首验证器以及获得明确委托的早期组件。
  它们可以认证系统输入、解释policy并分配初始authority，但仍受Kernel机制约束。
- **普通隔离userspace**：driver、service、manager、应用及其他只持有显式capability的组件。组件之间默认互不信任，
  其失效不得绕过Kernel隔离。
- **外部输入与外部主体**：firmware资料、设备输入、持久介质、网络对端、包内容、manifest及其他尚未由相应
  trust domain验证的来源。

这些类别可以因一项组件承担多个角色而重叠，但每项authority仍按实际来源、scope和委托关系独立验证。
受信userspace不等于Kernel authority，也不能修改Kernel的canonical安全事实、铸造capability或绕过硬件隔离。
可用性关键性同样不产生额外authority。

#### 职责准入判据

一项职责只有全部满足以下七项性质，才可以进入Kernel：

1. **不可绕过安全事实**：该职责直接强制执行CPU、内存、capability、中断、DMA/IOMMU、硬件所有权或其他
   不可绕过安全约束，或者建立执行该约束不可缺少的最小可信事实。
2. **无法由userspace同等强制**：把该职责放在userspace会失去隔离或不可绕过性，或者要求赋予userspace与
   Kernel等价的强制执行权限；普通可靠性、延迟或往返成本不足以满足本项。
3. **Small、typed、bounded输入**：输入、状态和输出是小型、有类型、有明确范围及资源上限的事实、selector或plan，
   不接受开放式语言、无限扩展对象图或由输入驱动的无界工作。
4. **失败fail closed**：拒绝、资源不足、超时、硬件异常和无法证明后置条件时保持或恢复安全隔离；不得猜测、
   静默放宽authority或退化为未隔离运行。
5. **Owner与生命周期完整**：该职责涉及的authority、lifetime、revoke、已建立作用和安全结算具有明确owner、
   终止条件及不依赖失效userspace继续执行的后置条件。
6. **不解释rich policy**：该职责不选择driver、service、package、配置、布局、重启方式、兼容行为或用户可见结果，
   也不解释完整固件语义、业务协议或服务流程。
7. **可验证且唯一权威**：安全提交点、失败边界和资源约束能够由Kernel独立验证，并且不会建立与既有owner、
   manager、Registry或service并行的第二authority。

拟进入Kernel的职责必须逐项说明为何满足以上性质。某项子义务因该职责确实不存在对应owner、持久作用、撤销或
清理事件而不适用时，必须说明事实依据；不得为满足判据虚构对象、生命周期或工作流，也不得省略其余性质。

调度、地址空间、IPC、capability、中断和资源隔离是典型职责，不构成按名称准入的封闭清单。任何新增职责仍按其
真实安全性质判断，不能通过改名归入既有类别。

#### 明确禁止

Kernel不得包含以下职责或入口：

- Rich parser，包括完整固件方法、配置语言、开放式manifest、兼容协议和业务消息解释器。
- 与canonical owner并行保存或裁决同一安全、生命周期、设备、服务或权限事实的第二authority database。
- 承载普通driver、service、manager、日志发布、用户回调或普通IPC消费循环的可调度内核服务线程。
- 由普通production identity、配置开关、cookie或隐式mode启用的test-only特权、故障注入、安全检查旁路或调试根权限。
- 为假想backend、未来plugin或尚无真实消费者的扩展预建通用registry、callback框架、多态流程对象或第二生命周期模型。
- 仅为减少IPC、避免userspace切换、复用已有代码或改善一般吞吐而增加的特权职责。

不可恢复终态的有界证据输出不等于普通日志服务；它只能由唯一终态owner使用，不得恢复为通用控制台、发布后端
或测试控制面。

#### 特殊执行路径

启动建立、中断、内部维护和fatal terminal路径不是职责准入的例外。每条路径中的每项工作仍须满足全部七项判据，
并保持输入、状态、执行量和失败后置条件有界。

启动路径只建立后续隔离和受信userspace启动不可缺少的最小机制与事实，不解释完整系统policy。中断路径只完成
不可延迟的硬件确认、安全状态发布和有界控制。内部维护只推进已准入机制的安全后置条件。Fatal terminal只在
正常安全进展不可恢复时停止正常执行并输出有界证据。任何路径都不得借特殊上下文承载普通服务逻辑。

#### Userspace owner死亡

Userspace owner死亡时，Kernel关闭与该owner及其明确binding关联的新authority使用和新effect commit入口，阻止死亡
owner继续产生安全影响。已经合法转移且不绑定原owner lifetime或revoke domain的独立authority，不因来源进程死亡
而被隐式扩大撤销范围。

Kernel依据既定owner、authority、lifetime和effect binding推进已建立作用的containment与安全结算，必要时保持资源
隔离或进入预定义fail-closed终态。安全结算不得依赖死亡owner继续运行、响应callback或完成普通IPC。

Kernel只发布有类型、有界的死亡、切断、结算或隔离事实。Driver重新匹配、service重启或替换、降级方式、依赖重组、
日志展示和用户可见恢复结果由仍持有相应authority的userspace root policy、supervisor或manager决定；Kernel不接管这些策略。

#### 重评条件

只有以下事实可以触发Kernel职责边界重评：

- 威胁模型、信任根或特权级模型发生变化，使既有隔离依据不再成立。
- 新硬件安全机制或硬件隔离事实无法由既有Kernel机制安全建立、验证或撤销。
- 真实消费者和可复现证据证明既有边界无法形成不可绕过、fail-closed且有界的安全后置条件。

重评必须重新说明具体威胁、不可由userspace完成的强制点、最小特权面、owner与失败边界。一般性能便利、减少IPC、
减少上下文切换、已有代码、迁移成本或对未来需求的猜测都不是扩大Kernel职责的理由。

### 2. 执行上下文与异步工作
状态：`CONFIRMED`
上次语义基线：`fffc78db39b4`

#### 分类原则

执行上下文按authority、CPU与状态owner、阻塞资格、可重入边界和允许机制分类，不按入口函数名、所用栈、代码目录或提交子系统分类。

普通调度实体只有thread及其所属process。Thread进入Kernel不会产生第二个调度实体；其他上下文也不会成为隐式thread或公共service。

#### 执行上下文

| 上下文 | 执行owner与authority | 普通调度阻塞 | 允许职责 |
|---|---|---:|---|
| Userspace | 当前thread；只持有显式userspace authority | 通过进入Kernel请求 | 用户代码与userspace policy |
| Thread同步Kernel阶段 | 同一thread与当前CPU；保留该thread的调用与恢复状态 | 条件满足时允许 | 系统调用、同步等待、可恢复用户故障 |
| IRQ | 当前CPU；无独立thread身份，不继承被打断thread的userspace authority | 否 | 不可延迟确认、有界事实发布、安全完成通知 |
| Exception | 继承被打断上下文的owner与全部限制 | 否 | 有界分类、修复、拒绝或单向升级 |
| Emergency/fatal | 特殊入口或唯一fatal owner；authority最小化 | 否 | 紧急隔离与不可恢复终态处理 |
| Idle | 当前CPU的非thread执行状态；不拥有userspace authority | 否 | 无可运行thread时等待并提供受控执行机会 |
| Internal maintenance | 明确工作owner与执行载体；不取得提交者的业务authority | 否 | 已准入Kernel机制的安全后置条件 |

用户复制、持锁、关闭中断、不可抢占区、架构状态使用及其他局部限制是上下文修饰条件。它们可以进一步收窄
可调用机制和切换资格，但不创建新的顶级上下文，也不能放宽原上下文限制。

#### 执行所有权

任一thread在同一时刻最多由一个CPU执行，任一CPU在同一时刻最多拥有一个当前普通thread。Thread的userspace阶段
与同步Kernel阶段共享同一调度身份、恢复状态和CPU执行owner，直到scheduler的受控提交改变该关系。

IRQ打断thread时，被打断thread仍保持其调度身份和恢复状态；IRQ只临时取得该CPU上的入口执行权，不取得thread的
userspace authority。Exception同样不产生第二thread，其处理必须保留原上下文的锁、可重入、用户访问和架构状态限制。

Idle由CPU拥有，但不是process或thread。Internal maintenance的执行载体只提供受约束的CPU时间，不因执行某项债务而
取得该债务来源对象、process或service的额外authority。

#### 阻塞边界

只有thread同步Kernel阶段可以通过scheduler进入普通阻塞，并且必须先建立由该thread拥有、具有明确唤醒或终止结果的
等待关系。是否允许阻塞还受持锁、不可抢占、用户访问、架构状态和具体安全提交阶段约束。

IRQ、exception、emergency/fatal、idle和internal maintenance不得进入普通调度阻塞，不得等待userspace callback、普通IPC回复、
service主动配合或无期限硬件响应，也不得在这些上下文中执行userspace policy。

Exception只能在原上下文限制内完成有界修复或拒绝；无法恢复时可以单向升级到更严格的emergency或fatal处理。
Fatal terminal一旦完成唯一终态提交，就停止正常系统进展，不得返回可恢复执行或依赖未来普通调度完成终态。

#### IRQ与紧急路径

IRQ和emergency路径只发布有类型、有界、无需阻塞的事实或维护债务，或者完成不能延迟且可在该上下文安全执行的
最小硬件确认、隔离与终态动作。它们不得递归展开复杂析构、遍历无界对象关系或接管普通维护职责。

无法接纳新债务时不得静默丢弃安全事件或转为无界等待。相关机制必须使用已预留容量完成最小安全动作，或者关闭
后续影响、隔离对应owner/resource domain或进入预定义fail-closed终态。

#### Internal maintenance

Internal maintenance只推进已通过KARCH-001职责准入的Kernel机制之安全后置条件，例如已提交撤销、作用结算、
生命周期终止、静默等待后的资源释放或Kernel自有状态收敛。每项工作必须typed、bounded、nonblocking，并在有限执行
机会后让出CPU或形成明确终态。

Internal maintenance不得执行普通driver、service、manager、文件系统、网络协议、固件语义、日志发布、用户callback或
普通IPC消费循环。它不是公共service、普通内核thread、用户可提交对象或绕过原authority检查的执行身份。

#### 持久工作

跨调用、返回点或原执行栈继续存在的工作必须具有明确类型、lifetime owner、独立持久状态、资源预算、成功或失败终态，
以及不会重复产生安全作用的重试规则。执行owner与债务lifetime owner必须可区分；执行载体失效不等于债务消失。

持久工作不得保存裸stack地址、已返回调用帧中的状态、无稳定lifetime的callback指针或依赖提交thread继续存活的引用。
重新执行必须观察到进展条件、状态变化或消耗已接纳预算；不得用重新调度包装busy wait，也不得在失败后丢弃安全债务。

#### 条件化进展

进展保证只对已通过admission、已为最坏安全结算路径预留容量、债务产生受约束且相关执行资源健康的负载成立。
Internal maintenance必须获得不只依赖偶然idle的受控执行机会，同时不得无限压制普通thread。

容量或健康执行资源不足时，Kernel必须拒绝或回压新的authority/effect、隔离受影响domain，或进入预定义fail-closed终态。
架构不承诺已经失联、失效或无法取得CPU时间的执行资源继续推进工作，也不允许用无限积累债务伪装进展。

#### CPU失联与fencing

CPU进入offline、lost或fault状态时，停止收到响应、观察不到进展或等待超时都不等于fence。只有可信证据证明旧CPU
不可能再次访问、修改或发布受保护状态后，才能把其执行owner关系视为已切断。

无法取得该证明时，与旧CPU活动栈、未提交状态、CPU本地资源或维护工作关联的内容必须继续隔离，不得迁移为新的
唯一owner，不得释放复用，也不得把未知状态报告为已完成。可恢复工作只有在旧执行owner已被可靠排除且持久状态足以
独立继续时，才可由健康执行资源承载。

#### 隔离与扩展性

无关process、authority、device或resource domain不得因共享全局maintenance执行owner而互相阻塞。实现可以按CPU、domain、
资源类别或其他真实隔离边界分片，也可以合并有相同安全后置条件的工作，但不得因此建立第二authority或跨无关domain的
全局串行瓶颈。本节不指定队列、调度点、迁移或分片算法。

#### 重评条件

只有新执行级别、可信fencing能力、实时安全约束或真实消费者证明该分类无法形成安全后置条件时，才重评上下文或阻塞边界。
一般性能便利不能把internal maintenance变为普通内核thread，也不能放宽IRQ、exception或fatal路径的阻塞边界。

### 3. 内核对象、能力、权限与已建立作用
状态：`CONFIRMED`
上次语义基线：`fffc78db39b4`

#### 四层模型
Kernel必须分别表达authority、operation、lifetime和effect，不能用handle、对象引用或单一状态位替代四者：

- **Authority**：允许主体对目标执行哪些操作、覆盖什么scope、能否委托以及受哪个revoke lineage约束。
- **Operation**：一次已经开始的有界执行及其临时引用、竞争结果和提交边界；它不产生可委托authority。
- **Lifetime**：对象或owner从可接受新关系到终止和释放的存续关系；引用存在不等于对象仍接受新操作。
- **Effect**：提交后持续影响隔离、资源、执行或交互的关系，例如mapping、IRQ、DMA或session binding。

关闭authority location、完成operation、终止object lifetime和消除effect是不同事件。任何接口或内部路径不得把其中一个事件
隐式解释为其他事件，也不得因共享同一内核结构而合并其owner或终态。

#### Public kobject严格准入
公共kobject是具有Kernel强制稳定identity、必须跨operation保存并由userspace通过capability引用的实体。内部记录、临时事务、
不可变结果和已建立effect metadata不因位于Kernel而自动成为公共kobject。

一个实体只有全部满足以下条件才可成为公共kobject：

1. 它需要跨syscall、thread或process稳定存在的Kernel强制identity。
2. 该identity是独立authority、lifetime、revoke、terminal observation或effect ownership不可缺少的安全边界。
3. 现有kobject上的有界operation、不可伪造record或userspace状态无法等价表达该边界。
4. 它不是扫描、发现、流转方案、receipt、展示、manager workflow、重试记录、cache或canonical fact projection。
5. 它具有明确owner、终止条件、资源归属和最坏失败边界，且不会建立第二authority。

“具有状态”“可以等待”“需要重试”或“已有多个消费者”都不足以建立公共kobject。每个公共类型必须由真实安全职责和
真实消费者证明；不得为userspace流程或未来扩展预建公共对象层。

#### Capability与self边界
Capability是userspace创建、修改、转移、观察或撤销跨对象authority，以及请求建立或改变hardware effect的唯一授权入口。
PID、TID、名称、路径、地址、设备坐标、端口号、IRQ号、cookie、签名、manifest和registry record都不能自行授权。

已由Kernel安装的effect可以在其固定rights、range、target、generation和lifetime内直接执行数据面访问，不要求每次访问重新
提交capability lookup；这不创建capability之外的第二authority入口。

Self identity只允许极窄、封闭且不影响其他主体的intrinsic operation，例如放弃当前执行机会、请求当前thread或process自身终止，
以及读取不授予authority的自身identity事实。创建对象、建立mapping、控制其他thread、安装或委托capability、发布service和
建立hardware effect仍须target-bound capability。同owner、creator、domain或特权启动角色都不等于self authority。

#### Rights、scope与lineage
每次operation必须从有效authority读取目标类型、rights、scope、期限、target binding和revoke状态；caller只能请求其子集。
任何derive或COPY产生的authority在rights、scope、期限、目标范围、可转授性和资源上限上只能单调衰减。

MOVE只改变同一authority实例的持有位置，不创建平行authority，不改变owner、binding或lineage。COPY、MOVE、escrow、
serialization、cache、owner transfer和对象重建都不得洗白来源、切断ancestor revoke关系、把descendant提升为新root，或合并
不同lineage取得权限并集。

并发derive与revoke必须形成唯一排序：新authority要么完整加入原revoke domain，要么完全不可见。关闭parent location不自动
撤销已存在descendant；递归revoke只沿已建立的逻辑lineage生效，不扩大到ancestor、sibling或无关domain。

#### Operation reference
Operation reference是在authority检查通过后，为一次operation稳定对象内存、lifetime竞争和结算状态的临时引用。它不能委托，
不能替代原authority，也不保证operation最终成功。

Operation与close、revoke、shutdown或owner death竞争时，要么在相应cutover前取得执行资格并进入既定提交规则，要么不能开始。
仅取得reference不允许在authority、owner lifetime、target lifetime或迁移边界切断后建立、扩大或转移effect。

#### Effect commit fence
任何建立、扩大或迁移持续effect的operation，都必须在唯一commit点与全部相关cutover原子排序，包括source authority、
revoke domain、effect owner lifetime、target lifetime以及参与的transfer边界。

Commit只有两种结果：在全部边界仍开放时登记完整effect及其settlement责任并提交，或者观察到任一边界已关闭而不产生effect。
不得出现authority已撤销但新effect仍可提交、effect已生效却没有owner或settlement control，或部分资源可见而身份尚未固定的窗口。

Commit前失败必须能够回滚到无新增authority、无半建立effect且原有authority未被意外消耗的状态。Commit后不得恢复旧authority
或假装effect从未存在，只能前滚完成containment、settlement和typed terminal。

#### Effect身份与绑定
每种effect在commit前必须固定以下架构事实：

- 不可与旧实例混淆的typed identity与incarnation。
- 建立它的authority provenance及适用的revoke lineage。
- 唯一lifetime owner及其identity/incarnation。
- Effect与authority revoke、owner death、target lifetime和hardware loss之间的binding。
- 不依赖userspace继续运行的Kernel-owned settlement control。
- Containment、terminal settlement、资源处置和允许复用的证明条件。

Effect可以由target owner持有、绑定authority revoke domain、绑定owner lifetime，或在通过公共kobject准入时由独立effect object持有。
每类effect必须明确选择一种关系；source capability的close、COPY或MOVE不得隐式改变binding。

Effect metadata可以是Kernel内部状态。只有需要独立userspace authority、lifetime、transfer或terminal observation且通过严格准入时，
effect本身才成为公共kobject。

#### Close、revoke、shutdown、settlement与destroy
- `close`只放弃一个capability location，不递归revoke，不自动shutdown object，也不自动消除既有effect。
- `revoke`切断选定authority及其逻辑descendant的新lookup、derive、transfer、ordinary operation和effect commit资格。
- `shutdown`使一个object停止接受新活动并推进其语义终态，不等于释放对象内存。
- `settlement`使既有effect完成containment和安全资源后置条件，可以在authority cutover后继续有界推进。
- `destroy`只在object已终止、引用消失、effect已安全处置且维护债务结束后释放其存储。

Capability MOVE使旧location失效，但不是owner death、revoke、shutdown或effect terminal。Process退出时关闭其location，也不自动
递归撤销已经合法转移且未绑定该process lifetime或revoke domain的独立authority。

#### Cutover、containment与terminal
Authority cutover只证明不能开始新的authority使用或effect commit；它不自动证明旧effect已停止，也不证明资源可复用。
Containment证明旧owner或旧authority不能继续产生该effect。Settlement进一步完成资源与硬件安全后置条件。

Typed terminal必须稳定区分operation是否提交、effect是否contained、资源是released、retained还是isolated、结算是否成功，
以及是否仍有有界cleanup debt。异步推进不得把这些正交事实压成一个含糊的成功结果。

资源只有在canonical owner能够证明旧effect不再访问、修改或发布相关状态，且全部必要fence与静默条件成立后才能复用。
Timeout、owner失联、handle关闭、日志缺失或局部软件状态更新都不能替代该证明；无法证明时必须继续隔离或进入fail-closed终态。

#### Owner death与transfer
每个安全敏感effect建立时必须同时建立不依赖userspace owner存活的settlement control。Userspace的prepare、quiesce、ack或reset
可以优化正常关闭，但不能成为containment或资源安全处置的必要条件。

Owner death只触发明确绑定该owner lifetime、authority或revoke domain的关系，不沿创建历史无限追溯。Kernel关闭相应新入口，
推进已绑定effect的安全结算，并保留已合法转移且与死亡owner解绑的独立authority。

Owner transfer必须由旧owner的transfer authority和新owner的accept authority共同授权，在唯一commit点切换责任，不允许出现
无owner、双owner或旧owner仍可提交的窗口。Transfer不得要求死亡或失联的旧owner在commit后继续配合，也不得通过扫描改写
无关authority/effect来完成。

若effect本身需要迁移，迁移是独立的commit-fenced operation；authority lineage、lifetime owner、settlement责任和旧effect处置
必须分别决定，不能由owner字段变化隐式推导。

#### Unknown outcome
不可逆operation的结果无法立即判定时，不得猜测成功或失败，也不得用新identity盲目重试。Kernel必须保留有界、稳定且绑定
原operation、target、authority和effect incarnation的恢复事实，直到canonical owner能够判定未提交、已提交并结算中或已形成terminal。

恢复期间关闭可能重复建立effect的入口，并保持相关资源隔离。Owner death、transfer或普通observability service失效不得使恢复事实
失去canonical owner。架构只要求结果可安全恢复和防止重复commit，不规定结果查询、通知或编码形式。

#### 隔离与扩展性
Authority lookup、derive、COPY、MOVE、close、revoke、effect commit、containment、settlement、owner transfer和resource reclaim，
不得取得由无关process、authority domain、device或resource domain共同争用的全局串行owner。

一个对象或真实共享resource domain内部可以使用局部串行化；禁止的是让无关安全域通过同一全局owner、全局lineage遍历、
全局effect登记或同步清除全部cache才能取得进展。实现可以分区、批处理或缓存，但必须回到相关canonical authority验证，
并保持cutover、owner、terminal和资源复用语义不变。

#### 重评条件

只有新硬件或执行级别无法以capability和稳定effect binding维持不可绕过隔离，真实跨主体authority无法保持单调lineage，
必要effect无法定义唯一owner、commit fence、settlement control或安全terminal，或者真实负载证明普通路径必须跨无关domain串行，
才重评本模型。性能便利、兼容成本、已有handle语义或减少Kernel/userspace往返都不足以增加ambient authority或合并四层职责。

### 4. 权威状态、身份与世代
状态：`CONFIRMED`
上次语义基线：`fffc78db39b4`

#### Canonical ownership

每项影响安全、authority、lifetime、资源处置、用户可见行为或恢复决策的事实，在任一时刻必须只有一个canonical owner。
Canonical owner是唯一能够接受该事实最终变更并裁决其有效值的事实域，不等于全系统singleton、统一数据库或单把锁。

Ownership按事实域分配，而不是按宽泛workflow、manager名称或组合对象分配。同一process、device或service的不同事实可以由
不同owner拥有；每个跨域不变量必须指出最终强制执行者，不能用共享record或“最终一致”代替安全提交点。

Replica、journal、Catalog、Registry、cache、snapshot、event、receipt和diagnostic view可以保存或传播事实，但不得脱离canonical
owner接受冲突mutation、扩大authority，或在owner不可用时自行成为新事实源。

#### Typed identity

任何跨封闭上下文保存、传输或稍后用于安全判定的identity，都必须由类型和来源限定。其语义至少绑定identity kind、issuer、
fact domain、issuer或owner incarnation，以及用途所需的entity generation或fact revision。

这些维度可以由capability、受保护上下文或typed record不可歧义地携带，但不能依赖通信双方未冻结的环境假设。数值相等只在
同一kind、issuer、domain和incarnation内有意义；不同domain的counter不存在隐式大小、先后或新旧关系。

Name、path、address、BDF、firmware handle、process-local handle、slot、locator、cookie和hash只能用于发现、定位、
相关性或内容校验。它们本身既不是当前occupant identity，也不是authority；复用相同名称或地址不得使旧引用命中新实例。

Identity证明确定的实例区分和不复用边界，不证明秘密性。难猜、随机、签名或带hash的值若没有typed issuer、domain、incarnation
和authority binding，仍不能充当bearer authority或no-ABA证明。

#### 正交变化维度

- **Generation/incarnation**区分逻辑位置或实体被创建、替换和复用后的不同occupant。
- **Revision**表示同一owner incarnation内某项事实已经变化，不自动表示实体被替换。
- **Sequence**只表示一个有界事件流中的交付顺序和gap，不证明实体仍是同一实例。
- **Schema identity**决定record如何解释，不证明来源新鲜度、事实有效性或authority。
- **Maturity**表示契约稳定程度，不携带运行时身份、顺序、兼容性或安全授权。

这些维度必须独立验证。Generation不能代替revision，sequence不能代替generation，schema不能代替source identity，maturity也不能
用来解释运行时记录。一个编码可以压缩多个维度，但任一变化都必须使依赖该维度的旧引用确定失效。

#### 事实域owner边界

| 事实域 | Canonical owner | 非权威projection边界 |
|---|---|---|
| Process、Thread与执行owner | Kernel process、thread与scheduler lifecycle domain | supervisor、Registry和diagnostic record只引用typed instance |
| Capability与authority | Kernel capability和revoke domain | userspace handle、audit关联和cache不能签发或恢复authority |
| Memory与mapping | Kernel address-space、VM与mapping effect owner | pager、manager plan和mapping view不能裁决已安装effect |
| Device、resource与effect | Kernel graph/resource/effect owner及受权userspace policy owner各自拥有其事实 | Catalog、firmware evidence、claim receipt和manager cache不拥有分配或硬件结算 |
| Service publication与session | Registry namespace owner拥有publication；provider/session owner拥有session事实 | service record和client cache不拥有process、publication及session的组合状态 |
| Diagnostic evidence | 产生该证据的typed producer/domain | log、trace、dump和聚合视图只用于证据与相关性，永不升级为authority |

表中一行可以包含多个独立事实域，不表示它们共享数据库或生命周期。例如service name publication、provider readiness、process
存续和session业务状态分别由各自owner裁决；device policy、已接纳资源描述和已建立hardware effect也不能由同一mirror统括。

#### Projection与revalidation

Projection、cache、Catalog、Registry view、snapshot、event和receipt都是非权威view。凡是将来可能用于建立、扩大、迁移、撤销或
破坏authority/effect的view，都必须绑定source identity、source incarnation、相关fact revision和自身完整性边界。

安全使用这些view时，consumer必须回到相应canonical owner进行有界revalidation，核对exact entity incarnation和真正依赖的事实。
TTL、签名、owner进程仍存活、cache命中或最近收到event都不能替代canonical validation。只读诊断可以保留过期内容，但必须明确
标记为历史证据，不能用于当前安全提交。

Event overflow、gap、overwrite或source replacement会破坏增量view的完整性。Consumer必须丢弃完整性假设并重新取得可信view；
不得猜测遗漏内容、沿用旧revision，或把旧handle、session和projection静默重定向到replacement instance。

#### Owner replacement与fencing

Canonical owner replacement必须先fence旧owner的执行、storage和全部权威提交通道，再publish新owner incarnation。停止收到响应、
等待超时、目录指向变化或新进程启动都不证明旧owner已被fence。

在旧owner仍可能修改或发布事实时，不得建立连续的新owner，不得让两个owner同时接受mutation，也不得由routing cache静默forward
旧reference继续提交。无法证明唯一胜者时，该fact domain必须保持不可用或隔离，不能以availability为由制造双owner。

Owner locator、directory或name service只帮助找到owner，不因此拥有该事实。最终operation必须以capability、owner-issued typed
reference或等价不可伪造binding到达已fence后的owner incarnation。

#### 跨事实域一致性

单一事实域可以提供该owner范围内的线性化mutation和一致view。跨事实域默认没有全局可比较generation、全局ACID transaction、
全系统原子snapshot或隐式分布式rollback。

必须原子维护的安全事务只能覆盖operation预先声明、数量和工作有界的明确参与者，并由唯一linearization owner决定commit。
无法形成该有界闭包时，各owner分别提交自己的事实，通过typed terminal、补偿或安全结算推进；后一步失败不得改写前一步已经
提交的canonical事实。

跨域workflow不能创建一个拥有所有参与者事实的manager mirror。Policy owner可以决定是否继续、重试或补偿，但不能在Kernel
或其他owner提交后通过改写projection宣称该安全作用从未发生。

#### No-ABA与耗尽

Security-relevant identity、incarnation和generation不得回绕、概率碰撞后继续使用，或仅依靠时间延迟、cache flush和“旧引用应已
消失”的假设复用。删除、replacement和slot复用后的旧引用必须被确定拒绝。

Identity namespace耗尽时，owner必须retire局部位置、切换到不冲突的新issuer incarnation，或使对应有界domain fail closed。
耗尽失败必须发生在新identity可见前；不得先发布重复值，再以错误结果补救。局部耗尽不应无故停止无关domain。

#### Cross-boot continuity

Kernel object、process、thread、capability authority、mapping、effect、operation和session identity默认boot-scoped。名称、BDF、
firmware path、service name或相同内容hash不能自行证明跨boot仍是同一安全实体。

Cross-boot continuity只有在durable issuer能够证明namespace ownership、恢复后的issuer incarnation、rollback/fork防护和旧generation
拒绝边界时才成立。没有该证明时，所有外部保留的prior-boot安全引用必须拒绝revalidation，不得以碰撞概率低或数值恰好相等
恢复旧authority或effect关系。

#### Retained metadata与owner failure

History、tombstone、snapshot、event、receipt、operation result和其他retained metadata必须有明确owner、lifetime、容量上限和耗尽结果。
不能为防ABA或恢复无限保留metadata，也不能在容量不足时静默覆盖仍影响安全判定的记录。

容量不足时必须backpressure或拒绝新的相关operation，必要时隔离受影响domain或进入fail-closed终态。系统级资源约束可以聚合，
但普通路径不得因此取得由无关事实域共同争用的全局串行owner。

Canonical owner死亡或不可达时，mirror、Catalog、Registry、journal、cache和diagnostic evidence都不会晋升为authority。既有Kernel
effect继续按其binding与settlement处理；userspace policy事实只能进入其owner边界规定的不可用、替换或降级流程。

#### 重评条件

只有必要安全事实无法指定唯一canonical owner，真实跨机器或跨boot continuity无法由durable issuer和typed identity表达，普通路径
必须依赖全局generation、全局snapshot或无关domain串行owner，no-ABA无法在有界容量内fail closed，或者安全revalidation无法在
真实规模保持有界时，才重评本模型。性能便利、统一展示、减少服务往返或已有Registry/Catalog数据都不足以建立第二authority。

### 5. 生命周期、等待、取消、死亡与清理
状态：`CONFIRMED`
上次语义基线：`fffc78db39b4`

#### 正交里程碑
Kernel生命周期至少区分以下正交里程碑：
- **入口关闭**：阻止新的业务操作、authority使用、effect commit或生命周期参与关系进入。
- **不可变主结果**：对象、thread、process或operation的唯一语义terminal已经提交并可观察。
- **Effect settlement**：已建立作用完成containment及资源安全处置，或进入明确隔离终态。
- **运行资源回收**：调度、地址空间、capability位置、等待关联及其他主动运行资源完成脱离。
- **存储释放**：全部引用、读者、处理器、回调及对象专用安全屏障静默后释放内存。
这些里程碑只受安全偏序约束，不构成所有对象共享的严格总序。主结果可以在部分effect settlement或运行资源回收前发布，
但任何观察结果只能声明其实际证明的里程碑，不能用“死亡”“完成”或“已关闭”同时代替结算、回收和存储释放。
入口关闭先于关闭后新增关系的拒绝；effect资源复用必须晚于其安全settlement；存储释放必须晚于全部访问者和专用屏障静默。
对象类型可以在同一有界提交中完成多个里程碑，但不得省略这些证明或把较早里程碑解释为较晚里程碑。

#### 唯一terminal与推进责任
每个生命周期关系只有一个canonical主结果和一个terminal winner。并发close、cancel、deadline、owner death、revoke和故障触发
只能竞争同一结果或加入既有settlement，不得覆盖已提交结果、恢复旧状态或建立第二清理根。
Close commit必须原子关闭相应新入口、固定精确对象实例、选出唯一lifecycle progress owner，并建立或合并完成最坏安全路径所需的
持久容量。发起close的thread或process随后死亡，不得使对象停留在入口已关闭但无人推进、无结果容量或无安全失败终态的状态。
Progress owner不自动获得业务authority，只能推进已经建立的生命周期和安全后置条件。无法完成正常终止时，必须保持入口关闭，
形成有类型的隔离、domain failure或系统终态；不能回到active，也不能等待原发起者恢复。

#### Object lifecycle
公共对象的active、closing、terminal、reclaimed和storage released是不同事实。引用存在不表示对象仍接受新操作，主结果已发布
也不表示effect已settled或对象存储已经释放。
Close commit后，已经取得资格的operation按其原contract完成、取消或进入settlement；未取得资格的operation稳定拒绝。任何迟到
触发只能观察或加入既有terminal，不得重新收费、重复释放、重复隔离或发布第二结果。
最后引用消失只能表明可能开始retirement。最终存储释放仍要求对象主结果、effect处置、运行资源脱离及所有访问保护已经满足。
通用时间经过或某一次维护执行不能替代这些条件。

#### Thread与process
Thread退出至少区分停止接受新执行关系、执行已隔离、不可变退出结果、脱离scheduler和存储可释放。远端主体可以请求退出，
但只有实际execution owner或可信fencing证明能够提交“不会再次执行”。Timeout或CPU失联本身不构成该证明。
Thread退出必须结束其调度和formal wait关联，但等待参与者、回调、settlement和存储保护不得依赖旧Kernel stack继续存在。
Thread object引用不自动授予stack访问权；stack只有在执行owner、全部访问者和相关CPU安全边界静默后才能释放。

Process退出与process回收必须分离：

- **Process exited**表示全部用户thread已不能再次执行，唯一死亡结果不可变并可重复观察。
- **Process reclaimed**表示thread调度资源、address space、capability位置及process-owned资源已释放或形成明确隔离处置。

Process exited不等待全部被动资源释放，observer存在也不能阻止死亡结果发布。Process reclaimed不得在用户执行仍可能恢复时成立。

最后存活thread退出、process入口关闭以及新thread创建和首次执行必须共享唯一排序。创建先胜时新thread进入存活集合；关闭先胜时
创建和首次执行不得成功。Process不能在零存活thread并提交退出后重新恢复为可运行实例。

#### Formal wait原则
Formal wait是独立于被等待对象业务语义的Kernel同步关系。Wait participant的typed identity、source binding和lifetime在整个等待期间必须稳定，
不能依赖可能返回或退出的Kernel stack保存规范状态。

注册等待关系与检查condition之间必须形成不会丢失唤醒的排序；thread进入blocking前后都必须重新检查当前condition或terminal。
一次等待最多提交一个terminal，source、cancel、deadline、thread exit及其他参与者只能竞争该结果，不能发布平行终态。
具体状态机、注册顺序和scheduler交互算法归implementation文档所有，不由architecture固定阶段。

Formal wait不得把事务状态留在可能返回或退出的Kernel stack上，不得持有source锁等待，不得让调度器理解设备、IPC或业务对象语义。
普通唤醒只表示应重新检查；它不自动预留消息、资源、authority或业务成功结果。

#### Cancel、deadline与authority事件
Cancel、deadline、close、revoke和settlement是正交事件：

- Cancel wait只结束本次观察，不改变被观察对象或其canonical terminal。
- Cancel未提交operation只有在与commit fence竞争并先胜时，才能证明该operation未提交。
- Cancel已提交operation不回滚历史提交，只能请求已定义的termination或settlement。
- Deadline只表示本地等待的期限参与者获胜，不证明远端operation未commit、effect未建立或资源已安全。
- Close放弃或关闭相应location/入口，revoke切断authority，settlement处理既有effect；三者不能互相隐含。

当本地观察结束而远端commit结果未知时，caller不得根据timeout或cancel重试不可逆operation。相关authority/effect继续服从KARCH-003
的commit recovery与隔离边界，直到canonical owner能够判定结果。

#### Owner death
Owner death只触发显式绑定该owner lifetime、authority domain或process instance的等待、effect和lifecycle关系。Capability曾由该owner
创建、持有或转手，不足以建立递归死亡绑定；已经合法转移且解绑的独立authority不因来源owner死亡而失效。

Death处理关闭明确绑定的新入口、发布不可变死亡事实并把既有关系交给预先建立的progress owner和settlement control。它不得依赖
死亡owner响应callback、执行userspace policy或完成普通IPC，也不得由Kernel接管service restart、replacement或展示策略。

#### Cleanup与资源释放
Cleanup debt必须typed、bounded，并绑定精确source、object/effect instance、lifetime owner、progress owner、资源预算和安全terminal。
它独立于提交者stack和lifetime，不得保存裸callback指针或在重试时触碰已复用实例。

每次推进必须完成有界工作、观察到外部状态变化或消耗有限重试机会。永久无法完成时进入预定义隔离或fail-closed终态，不能无限
重新排队、静默丢弃债务或恢复已关闭入口。

资源只有在canonical owner能够证明执行、引用、读者、callback、CPU访问及对象专用hardware effect均已静默后才能释放复用。
最后引用、期限到达、owner死亡、日志缺失或一般宽限期只能证明其各自覆盖的条件，不能代替完整资源安全证明。

#### Result retention
主结果和单调里程碑必须不可变、可重复观察且不因一次wait成功而被消费。需要唯一消费权时，该权利是独立关系，不能删除或改写
canonical主结果。

Result、observer、wait participant、terminal evidence和防止旧identity误命中的retained metadata都必须有明确owner、lifetime和容量上限。
容量必须在可能产生不可丢结果的关系进入前建立；不足时backpressure或拒绝新关系，不能在terminal发生后丢失结果。

Retention可以有界。详细观察信息退役后，仍必须保持足以拒绝stale identity、重复terminal和不安全重试的边界，或者进入不冲突的
新issuer/object incarnation。Observer close不能提前删除仍用于安全settlement或unknown outcome恢复的canonical事实。

#### 隔离与扩展性
无关process、object、wait source、authority domain或resource domain不得共享一个全局lifecycle串行owner。Close commit、terminal winner
选择和结果发布不得遍历全系统observer、capability、child object或cleanup debt。

实现可以使用局部串行化、分区执行和批量回收，但必须保持每个关系的唯一owner、有界工作、结果不变性及资源释放证明。
优化不能把无关domain绑定到一个全局progress点，也不能让observer数量决定安全commit是否能够完成。

#### 重评条件
只有必要对象无法用入口关闭、唯一主结果、effect settlement、运行资源回收和存储释放的安全偏序表达，formal wait无法在有界参与者
下关闭lost wakeup，真实硬件后置条件无法由独立settlement推进，或普通路径必须随全系统对象与等待者数量增长时，才重评本模型。
兼容语义、一般性能便利、简化错误处理或复用既有reaper都不足以合并里程碑、引入全局lifecycle owner或用timeout证明资源安全。

### 6. 内存、映射与硬件作用
状态：`CONFIRMED`
上次语义基线：`fffc78db39b4`

#### Canonical owner与typed effect
Memory与hardware可达性按事实域分配canonical owner，不能由统一资源目录或driver workflow共同裁决：
| 事实或作用 | Canonical owner |
|---|---|
| 物理页分配实例、类别、费用与复用资格 | Physical memory domain |
| Memory object后备、大小、承诺、封印与object-page绑定 | Memory object owner |
| Address-space范围、mapping identity、权限与后备关系 | Address-space mapping owner |
| CPU页表转换、驻留与转换失效事实 | Architecture memory-management domain |
| Pinned page及其方向、页实例、费用与lifetime binding | Pinned-page effect owner |
| DMA请求者、domain、IOVA与device translation | DMA/IOMMU effect owner |
| MMIO、PIO资源范围及CPU可达关系 | 对应resource与effect owner |
| IRQ source、route、vector、handler与event delivery | 对应interrupt resource/effect owner |
每种mapping、pinned page、DMA、MMIO、PIO和IRQ关系都是独立typed effect。共享底层区间或页分配设施不允许合并其authority、
owner、binding、settlement或复用证明，也不能让manager、Catalog或resource description成为第二authority。
Physical address、virtual address、PFN、IOVA、BDF、port、IRQ number、vector、descriptor和Kernel pointer都不是occupant identity或
bearer authority。所有破坏性操作和迟到事件必须绑定typed resource/effect identity及incarnation，不能只凭地址或编号命中新实例。

#### Authority与effect分离
Capability或其他已建立authority只允许请求创建、扩大、收窄、迁移或终止effect。Authority验证成功不表示effect已经建立，
capability location关闭也不自动消除已提交effect；effect是否随revoke、owner death或target lifetime终止由其binding决定。
已安装effect可以在Kernel强制的range、rights、target、generation和lifetime内执行数据面访问，不要求每次CPU或device访问重新
lookup capability。这种快速路径仍完全受已提交effect约束，不创建地址、BDF、port或vector形式的ambient authority。
普通RAM mapping通常由目标address space持有。只要mapping已合法提交，来源memory capability的location关闭或普通revoke不必
追溯拆除该mapping，除非该mapping明确绑定来源revoke domain或其他lifetime。MMIO、direct PIO、DMA和IRQ等特殊hardware effect
必须保留适用于其硬件风险的显式resource、owner、revoke和settlement binding，不能套用普通RAM mapping的默认关系。

#### Effect admission与commit
建立或改变effect前，Kernel必须固定并验证足以独立强制安全边界的高层事实：
- Effect type及不可与旧实例混淆的identity/incarnation。
- Source authority、revoke dependency及允许的operation。
- Target object、address space、device、requester或resource domain的typed identity。
- Range、rights、direction、cache属性、执行权限及其他隔离相关约束。
- Lifetime owner、accounting owner、generation和终止binding。
- Kernel-owned containment与settlement control，以及最坏失败所需的有界容量。
- Hardware quiesce、resource disposition、typed terminal和允许复用的证明类别。
Effect commit必须与source authority、owner lifetime、target lifetime、resource ownership、mapping generation及相关迁移边界原子排序。
只有全部gate仍开放且完整effect与settlement责任已经登记时才能提交；任一gate已关闭时不得产生部分mapping、pin、route、translation
或hardware reachability。
Commit前失败必须回滚到无新effect、无半公开资源且原authority未被意外消耗的状态。Commit后只能关闭新入口并前滚到containment、
hardware quiesce、resource disposition和typed terminal，不能恢复旧authority或假装effect从未生效。

#### Settlement里程碑
Memory与hardware effect至少区分以下正交里程碑：
1. **入口关闭**：拒绝新的fault install、mapping change、pin、DMA enable、MMIO/PIO access、IRQ arm或其他effect commit。
2. **Containment**：旧owner、旧authority或旧执行主体已不能产生新的目标effect。
3. **Hardware quiesce**：所有相关CPU、device、controller、translation cache、route和在途访问达到该effect要求的静默证明。
4. **Resource disposition**：资源被证明released，或因证明不足而retained in isolation。
5. **Typed terminal**：稳定记录effect safety、资源处置、失败范围和剩余有界cleanup debt。
6. **Reuse**：只有released资源以新identity/incarnation进入新的allocation或effect operation。
这些里程碑只服从安全偏序，不要求所有平台使用同一动作序列。Containment不自动等于hardware quiesce，terminal发布也不自动等于
资源released。多个关闭、revoke、owner death、device loss或fault触发只能加入同一settlement owner并形成一个canonical资源处置结果。

#### RAM mapping与address space
RAM mapping把memory object后备与目标address space中的typed mapping effect关联。Mapping存在、CPU页表转换存在、CPU仍可能持有
旧translation、object page仍被pin以及physical page可复用是不同事实。
Mapping create、fault-time install、permission reduction、backing replacement和unmap必须验证精确address-space、mapping、object-page
及physical allocation incarnation，并与mapping lifetime和effect commit fence排序。裸virtual address不能排除unmap/reuse ABA。
Address-space root、mapping metadata和page-table page只有在新附接与新转换入口关闭、旧CPU translation不可再使用、软件及硬件页表
读者静默、全部相关mapping/pin关系完成处置，且存储访问保护归零后才可复用。普通mapping teardown不必停止整个address space，
但address-space root或context identity复用必须满足覆盖整个旧实例的完整证明。

#### Physical page、page-table page与pinned page
Physical page复用需要完整合取证明：分配incarnation仍匹配，不再属于旧object-page binding，不再被任何mapping或pinned-page effect
保护，CPU与device旧translation已隔离，历史访问已完成，全部页表读者和存储访问者静默，且资源未处于retained isolation。
单一reference归零、process exited、mapping从目录移除、某次TLB acknowledgement或时间经过都不足以证明physical page安全复用。
Page-table page还必须证明全部parent/root引用和体系结构页表读者已经静默；data page与page-table page不能共用一个简化复用判据。
Pinned-page effect绑定精确object page、physical allocation incarnation、range、direction、rights、owner、费用和lifetime。解除CPU mapping
不自动解除pin；无法证明device或Kernel访问停止时，页必须继续pinned并retained in isolation，不能为恢复容量强制复用。
#### DMA与IOMMU边界
DMA authority、pinned-page effect、IOVA/device translation、requester attachment和device execution是不同关系。DMA effect必须绑定精确
requester、device/security domain、target pages、direction、range、rights、owner和generation，且只在最小权限translation与反向
containment control已经建立后提交。
IOTLB或context invalidation完成只证明其声明的translation-cache协议，不证明DMA engine已经停止、device-local translation消失、
peer request静默，或历史上已翻译的write已经到达并完成。DMA/IOTLB settlement必须同时取得适用于该device与platform的requester
containment、translation invalidation、historical write completion和fault/delivery隔离证明。
无法证明device不再访问旧page、IOVA或domain时，相关page、pin、IOVA、requester和domain identity必须保持隔离；局部证明只能释放
其实际覆盖的资源，不能把retained解释为released。

#### MMIO与PIO边界
MMIO effect必须绑定typed physical resource、target address space、range、rights、cache属性、owner和generation。Cache alias、RAM或
firmware冲突以及target lifetime必须由canonical owner验证；普通memory object authority不能隐式授权MMIO。

CPU translation失效只证明旧virtual mapping不能继续命中，不证明先前MMIO write已离开CPU、跨越interconnect并到达device。
TLB完成因此不能充当MMIO handoff或resource reuse证明。需要交给新owner时，必须取得覆盖相关CPU排序域、总线和device的hardware
quiesce证明；无法证明时隔离device或resource range。

PIO受控operation与direct CPU permission是不同effect。关闭resource入口不自动证明旧CPU不能以已安装权限返回userspace；直接PIO
复用必须证明所有可能执行旧权限的CPU已观察新generation或被可信fence。只更新process metadata或等待自然切换不构成containment。

#### IRQ边界
IRQ至少区分source、controller/remapping route、vector、target CPU delivery、handler execution和persistent event state。它们具有不同
canonical owner和静默证明，不能用一个“IRQ disabled”事实覆盖全部关系。

Handler排空只证明已进入handler的执行已经离开，不证明device source不再产生中断、route已关闭、controller或CPU没有old pending
或in-service delivery，也不证明旧event/ack状态已结算。Vector或route复用必须取得source、route、delivery、handler和event instance的
联合quiesce证明。

旧delivery无法与新route/vector incarnation可靠区分，或任何一层无法证明静默时，相关vector、route和source binding必须retained in
isolation。Timeout、没有新日志或短期未观察到handler执行都不能替代该证明。

#### Failure与扩展性
Cannot prove means do not reuse。无法证明完整安全后置条件时，Kernel必须保持新入口关闭，保留effect和resource isolation，拒绝新
分配或升级到owner/domain failure及系统fail-closed终态；不得以availability、容量压力或设备重启次数降低证明标准。

无关address space、memory object、IOMMU domain、device、MMIO/PIO resource和interrupt domain不得共享全局串行owner。真正全局的
硬件资源可以由有界canonical owner仲裁，但不能顺带串行化无关mapping、pin、DMA或IRQ lifecycle。

实现可以局部分区、批处理或合并硬件操作，但优化不得改变typed identity、commit fence、settlement owner、terminal和reuse proof，
也不得要求扫描全系统对象或同步等待全部CPU/device才能关闭一个无关domain。

#### 重评条件
只有真实平台无法为必要memory或hardware effect提供typed owner、commit fence、containment和可判定的reuse proof，普通RAM mapping
的target-owner关系无法表达必要撤销，新的device translation或共享memory机制引入未覆盖的访问主体，或普通路径必须跨无关domain
全局串行时，才重评本模型。一般性能便利、兼容格式、减少失效操作或已有driver行为都不足以用单一ack、reference或timeout替代
完整安全证明。

### 7. 启动信任链与引导闭包
状态：`CONFIRMED`
上次语义基线：`b5ced33bca8e`

#### 信任边界
Secure Boot、firmware measurement、平台密钥、硬件measurement和介质认证只建立外部来源、完整性或平台状态事实。
这些事实不能直接铸造Zero capability、选择Zero policy、授予hardware authority或证明某个userspace component可执行。
Kernel是Zero authority的强制发行者。外部认证事实只能作为建立boot root policy domain和受限启动关系的输入；Kernel仍须独立
验证identity、target、scope、rights、resource、lifetime和委托边界。签名有效、由firmware加载或位于可信介质都不产生ambient authority。

每个boot instance只能建立一个root policy domain。Root policy domain是该boot内所有Zero authority委托的唯一根；首验证器、
loader、supervisor、manager、driver和service只能获得从该根单调衰减的显式authority，不能形成平行root或自行扩权。

Root policy domain默认boot-scoped。不同boot中的同名component、相同path、相同hash或相同外部measurement不自动表示同一Zero
identity，也不能恢复旧capability、session、effect或operation。

#### Kernel启动职责
Kernel只验证建立不可绕过隔离与首个可信userspace execution所必需的small、typed、bounded启动事实。这些事实必须具有明确issuer、
boot incarnation、identity、范围、owner、容量和fail-closed语义，且验证工作不由外部输入驱动为无界解析。

Kernel可以验证启动输入的不可变性、内存所有权、可执行范围、target identity、mode binding、初始authority上限及启动前必须成立的
CPU、memory和hardware isolation。它不得解释完整package policy、依赖图、driver选择、service组合、更新策略或恢复策略。

Rich policy、package format、签名与密钥policy、dependency resolution、image loading、component selection和service orchestration由
受信userspace首验证器及其后继组件解释。把这些职责留在userspace不降低Kernel对最终authority、mapping和effect的独立验证义务。

#### 首验证器
首验证器必须由已经可信的外层不可歧义地固定其typed identity及执行边界。被验证的candidate、candidate内部内容、普通路径、
component name、PID或`init`名称都不能选择验证自己的首验证器。

首验证器可以由可信boot closure直接携带，或由外层认证事实精确绑定后作为独立component交付。无论来源如何，Kernel必须在其
首次执行前验证实际sealed executable与外层固定identity一致，且不存在额外可执行内容或未经授权入口。

若首验证器identity、执行范围、初始上下文或最小authority无法无歧义验证，Kernel不得尝试从同一未可信candidate中寻找替代者，
也不得退回普通component、恢复component或内建rich parser；该boot保持未启动或进入明确fail-closed终态。

#### Sealed candidate
启动candidate只是opaque、sealed、bounded input。它可以被首验证器读取和验证，但本身不是authority、component identity、
执行许可、resource claim或service publication。

Kernel只保证candidate的边界、immutability、ownership和与当前boot source的typed binding，不解释其完整内容。Candidate不能携带
可直接安装的capability、任意rights、裸hardware selector或可由内容自行扩大的启动特权。

验证成功也只允许有权主体请求建立后续execution。Kernel仍须验证target process、executable identity、mapping、least-authority
handoff、resource limits和全部effect commit gate；userspace verdict不能替代Kernel authority validation。

#### Atomic least-authority handoff
首个目标开始执行前，Kernel必须原子完成least-authority handoff：固定boot/root policy instance和target process/thread identity，
验证全部初始mapping与执行范围，安装完整且最小的authority集合，并建立失败结果与安全settlement所需的有界容量。

Handoff只能全成功或完全不提交。提交前失败不得留下可运行thread、部分capability、额外executable mapping、半建立effect或第二root
policy domain。提交后故障按普通process death、authority cutover和effect settlement处理，不能回滚成“从未启动”后再次创建平行root。

首个target只获得完成自身验证职责、构造受限后继component及访问sealed input所必需的authority。缺失必要authority时稳定失败；
不得退回self-root、PID privilege、path privilege、`init` privilege或隐藏Kernel service作为补偿。

启动交接只证明精确target已经在完整least-authority边界内开始执行，不证明driver已绑定、service已发布、system已ready或policy
workflow已完成。这些userspace事实由各自canonical owner后续发布。

#### Mode binding
Production、debug、test、integration和recovery mode必须由可信外层及root policy domain认证并绑定到当前boot与launch authority。
普通component、candidate内容、运行时flag、环境值或名称不能自行改变mode或获得另一mode的authority。

不同mode可以选择不同userspace policy、component集合和有界authority计划，但都不能关闭capability validation、NX/W^X、address-space
isolation、CPU ownership、IOMMU/DMA safety、effect settlement或其他基础Kernel隔离。Debug和test mode也不产生通用安全旁路。

Mode不匹配、来源不可信或authority超出该mode允许范围时必须拒绝launch。Kernel不在失败时自动降级到权限更宽、验证更少或隔离
更弱的mode。

#### Cross-boot rollback protection
跨boot rollback protection必须由位于易失启动component故障域之外的durable canonical owner证明。该owner必须能够区分boot lineage、
拒绝旧state回退，并在并发、掉电和恢复后维持唯一有效的安全下限。

没有durable owner时，Kernel只能建立新的boot-scoped root policy domain，不能声称prior-boot software generation、authority或security
state具有连续性。随机freshness、相同measurement、signed candidate或本地counter都不能替代durable rollback证明。

Durable continuity无法验证时，依赖旧安全下限的launch必须拒绝或进入明确fail-closed状态；不能先启动后补写持久事实，也不能由
userspace mirror宣称rollback protection已经成立。

#### Recovery与继承边界
Recovery、restart、replacement和跨Kernel handoff不得透明继承旧capability、session、publication、mapping、DMA、IRQ或其他effect。
新component和新boot必须建立新的typed identity、authority和effect，并重新验证其source、target、owner、generation及安全前置条件。

旧effect只有在原canonical owner完成containment、settlement和resource disposition后，其资源才能供新实例使用。Measurement log、
crash record、Catalog、Registry或supervisor state只能作为evidence，不能把旧authority重定向到replacement。

Kernel在owner failure时只关闭显式绑定入口、撤销相应authority并推进effect安全结算。选择替代component、旧版本、repair、degraded
service或system stop属于仍有权的userspace root policy或外部平台；Kernel不得启动未经验证的fallback以恢复availability。

#### KARCH-012边界
KARCH-012拥有统一Root Bundle、production/test共同transport、mode-bound verified launch和Kernel closure的精确高层契约。
本节只固定启动信任、Zero authority发行和least-authority handoff不变量，不复制Root Bundle成员、launch内容或closure协议。

共同transport不表示共同authority。Kernel不解析test role，不提供test-only launch入口，也不允许userspace component内容选择或改变
Kernel production closure。所有mode经同一受认证、typed且mode-bound的launch边界进入userspace。

#### Failure与容量
启动输入、首验证器、root policy domain、target identity、mapping、initial authority、result和settlement必须在提交前满足有界容量。
任一identity、范围、ownership、mode、isolation prerequisite或容量无法证明时，不建立root authority，也不执行首个target。

启动失败不得扩大解析范围、信任candidate自述、选择未认证替代component、放宽基础隔离或创建第二root。安全但不可用是允许结果；
无法证明安全时继续启动不是允许的恢复方式。

#### 重评条件
只有新平台无法在不扩大Kernel rich parser的前提下固定首验证器，必要启动前安全事实无法用small typed bounded输入表达，真实跨boot
security continuity无法由durable owner建立，或新的执行环境无法实现atomic least-authority handoff时，才重评本模型。

多个独立root policy domain、跨Kernel authority继承、启动前必须使用复杂userspace不可用服务，或新的外部attestation模型也需要重评。
一般启动速度、包格式便利、减少userspace步骤、兼容旧`init`行为或已有bootloader能力都不足以扩大Kernel启动职责。

### 8. 固件、设备、中断与驱动
状态：`CONFIRMED`
上次语义基线：`fffc78db39b4`

#### 职责边界
完整firmware semantics、原生命名空间、方法执行、动态事件解释、device matching、driver selection、driver policy、初始化流程、
service composition、restart和degraded behavior属于userspace provider、driver和manager。
Kernel不运行完整firmware interpreter，不选择driver，不解释device class policy，也不以Catalog或manager workflow代替安全事实。
Kernel只拥有已经接纳且后续安全验证不可缺少的typed facts、resource arbitration、hardware effect、claim authority及最小安全隔离组。
Userspace可以解释rich firmware evidence并提出device、relationship和resource事实，但Kernel必须独立验证所有影响authority、隔离、
IOMMU/requester、reset、shared resource、interrupt routing及hardware settlement的安全约束。Provider verdict不能替代Kernel验证。
#### Canonical owner
| 事实域 | Canonical owner | 非权威边界 |
|---|---|---|
| Firmware-native semantics与动态解释 | 对应userspace firmware provider instance | Kernel只保留已接纳typed evidence与来源binding |
| Provider evidence | 产生该证据的provider/source incarnation | Evidence不授予resource或hardware authority |
| Reconciled device identity、存在性和关系 | Kernel operational device graph domain | Provider namespace、Catalog和manager cache不是graph authority |
| Catalog与发现view | 对应projection producer | 只读view，安全使用时回canonical owner revalidate |
| Resource allocation与claim authority | Kernel resource/claim arbitration domain | Descriptor、proposal和receipt不是权限 |
| MMIO、PIO、DMA、IRQ与其他hardware effect | KARCH-006 typed effect owner | Claim或driver状态不证明effect已settled |
| Driver policy、选择、组合与恢复 | Userspace manager/driver domain | 不修改Kernel device/resource/effect事实 |
| Service publication | KARCH-009 Registry namespace owner | Driver READY或claim terminal不自动发布service |
同一“device state”不得合并上述事实。Firmware object存在、Kernel接纳device、claim已terminal、hardware effect已settled、resource可复用、
driver READY和service published是不同canonical事实，任何一个都不能由其他里程碑推导。
#### Provider evidence
Firmware provider是证据解释者，不是Zero authority发行者。ACPI object、DT node、firmware handle、BDF、native path、resource template、
provider-local key和firmware event都不能直接铸造capability、resource claim、MMIO/PIO/DMA authority或IRQ routing authority。
Evidence必须绑定typed provider/source identity、provider incarnation、所描述entity或relationship的来源及适用revision。Kernel可以在
验证后复制并接纳必要的不可变安全事实；依赖provider在线解释的方法和动态语义在provider死亡后不可继续假定有效。
Provider replacement创建新的source incarnation。旧attachment、event、cache和evidence不得透明重定向到replacement。无法判断新旧
来源是否描述同一occupant时，保持device未解析并关闭新的claim/effect入口，不能按name、path或BDF猜测连续性。
#### Operational device graph
Operational device graph是Kernel接纳后的device identity、存在性、security relationship及resource description事实域，不是firmware
namespace副本，也不是单一树。它只保存Kernel安全判断和资源仲裁需要的typed、bounded关系，不执行firmware method或driver policy。
Graph中的device、relationship和resource都绑定source、domain、identity、incarnation及相关revision。Graph变化使依赖旧事实的claim
或effect admission失效，但projection更新、Catalog刷新和manager观察可以异步进行，不能成为Kernel安全提交的同步authority。
Catalog、snapshot、event、receipt和manager cache都是非权威projection。它们可以帮助发现与展示，但建立或扩大claim/effect时必须
回到graph、resource owner和其他相关canonical owner验证exact device/resource incarnation及安全依赖。
Event gap、overflow、provider replacement或graph source变化破坏增量view完整性时，consumer必须重新取得可信view；不得猜测device
仍存在、relationship未变或旧resource descriptor仍可用于authority请求。
#### Device、claim、effect与resource lifecycle
Device presence或removal只描述operational graph中的entity lifetime。Claim terminal描述claim authority与owner关系的终态。
Effect settlement描述已建立hardware effect的containment和安全资源处置。Resource reuse还要求KARCH-006的完整复用证明。
这些里程碑相互分离：

- Device marked removed不证明driver已停止、claim已settled、DMA/IRQ/MMIO已quiesced或resource可复用。
- Claim revoked或released不自动证明全部effect已经contained，也不允许提前重新签发共享resource。
- Effect terminal可以保留resource isolation；只有明确released disposition才允许新claim或effect复用该资源。
- 相同physical device重新出现时创建新的source、device、claim、resource和effect incarnation，不恢复旧authority。

Removal可以先关闭依赖该device的新claim和effect入口并发布“removed, settlement pending”事实，但不得在hardware settlement完成前
宣称resource reusable。Surprise removal不依赖driver合作；无法取得quiesce证明时保持resource isolation或扩大fail-closed范围。

#### Resource descriptor与authority
Resource descriptor、firmware resource list、Catalog entry、manager plan、claim proposal和receipt都不是authority。它们描述可能的
resource及约束，不能授权访问physical range、port、configuration space、requester、IOVA、DMA domain、interrupt source或vector。

Resource capability必须由Kernel resource owner发行，并绑定exact device incarnation、resource identity/incarnation、允许range、rights、
cache/direction属性、claim owner、revoke domain及generation。裸address、BDF、port、GSI、IRQ或descriptor hash不能替代该binding。

Resource facts由device graph及对应安全事实owner拥有；allocation、claim和effect状态由各自owner拥有。不得由Catalog、provider或
manager保存第二份可独立接受冲突mutation的resource authority database。

#### 最小安全claim group
Kernel根据已接纳的IOMMU/requester、peer access、shared function、reset domain、shared MMIO/PIO/IRQ/controller、reserved memory、
bridge及其他hardware isolation事实计算最小安全claim group。Group是一次claim所需的安全闭包，不是由caller选择的便利集合。

Userspace可以请求较小目标并审查Kernel返回的扩大范围，也可以因故障域、隐私、availability或policy原因拒绝扩大；它不能删除
Kernel要求的成员、把shared isolation domain拆给不兼容owner，或通过多次claim绕过最小组。

若安全组成员或关键原因无法完整验证、超过已接纳边界、包含caller无权审查而又不能安全隐藏的成员，claim必须整体拒绝。
Kernel不能静默降级为单device claim，也不能把“受信driver”作为自动绕过hardware isolation的fallback。

Topology、requester、reset、route或shared-resource事实变化时，依赖旧安全组的新claim/effect commit必须关闭并重新验证。
已建立effect继续按原binding settlement；重新计算group本身不回滚或重写旧terminal。

#### Close、revoke与release
Capability `close`只放弃一个location，不自动revoke claim、release device或settle hardware effect。`revoke`切断相关authority及新effect
commit，并触发明确绑定的settlement。`release`是有权owner请求claim正常终止和资源结算，不等于任意handle close。

Driver death、manager death、provider replacement、device removal和hardware fault只触发预先声明的owner/lifetime/revoke binding。
多个触发必须合并到同一claim/effect settlement owner，不能重复释放、重新收费、恢复旧authority或发布冲突terminal。

Claim owner死亡后，Kernel不等待旧owner callback或普通IPC；它关闭新入口并推进KARCH-006 containment与resource disposition。
是否重启driver、替换provider、重新claim或停止service由仍有权的userspace policy owner决定。

#### Interrupt边界
IRQ effect的建立、撤销、quiesce、delivery隔离和resource复用由KARCH-006的typed effect owner负责。
Device claim只能绑定已经验证的IRQ effect identity及其当前incarnation，不能从IRQ number、vector或event projection推导authority。
Shared interrupt source的group ownership、claim coherence及能否安全拆分属于device/resource侧责任；不能把不可隔离的共同source伪装成独立claim。
Claim撤销或owner死亡后，IRQ effect仍按KARCH-006的quiesce与reuse规则结算，device侧不得提前重新签发或复用相关resource。

#### Driver与service分层
Launch、claim、hardware effect establishment、driver READY和service publication是五个独立里程碑：

1. Launch只证明精确driver process以KARCH-007授权开始执行。
2. Claim只证明device/resource authority及owner关系已经提交。
3. Effect establishment证明所需MMIO、PIO、DMA或IRQ关系已经由KARCH-006提交。
4. READY是driver/provider对自身初始化结果负责的userspace事实，不证明resource可复用或service可发现。
5. Publication是KARCH-009 Registry拥有的namespace事实，不改变claim、effect或driver lifetime。

后一步失败不得回滚或改写前一步terminal。Driver image、signature、path、profile、READY或publication都不授予hardware authority。
Driver restart创建新的process、claim、effect、READY和publication incarnation；旧session和resource authority不得透明重定向。

#### Failure与重评
任何provider evidence、device identity、relationship、security group、resource authority、effect binding或quiesce条件无法证明时，必须
关闭相应新入口、拒绝claim/effect、保留resource isolation或进入owner/domain fail-closed终态。Availability和driver compatibility
不能降低hardware isolation或resource reuse标准。

只有真实hardware需要跨多个独立故障域共享一个不可拆分claim group，新的firmware/provider模型无法表达typed bounded evidence，
device migration或高级requester功能改变owner/effect边界，shared interrupt无法由现有安全domain表达，或普通路径必须跨无关device
全局串行时，才重评本模型。一般枚举便利、已有driver workflow、减少userspace往返或统一Catalog展示都不足以扩大Kernel policy职责。

### 9. IPC、服务与故障隔离
状态：`CONFIRMED`
上次语义基线：`fffc78db39b4`
#### Kernel IPC边界
Kernel IPC primitive只负责capability-secured transport：验证Endpoint及双方authority，原子转移消息和capability附件，维护bounded
queue与operation，接入KARCH-005 formal wait，并形成typed transport terminal。
Kernel不解释business protocol、service identity、dependency、discovery policy、session state、retry policy、restart、degraded mode或
business recovery。Transport提供隔离与不可歧义提交边界，不决定一个请求对业务事实产生什么作用。
默认IPC operation必须有界且不得依赖Kernel worker执行普通service逻辑。Queue满、receiver不可用或资源不足时使用backpressure、
拒绝或已定义terminal；不得无界分配、忙等、递归callback或把普通业务消费循环放入Kernel。
#### 对象边界
Endpoint满足public kobject准入：它具有稳定typed identity、独立authority、lifetime、queue ownership、shutdown及formal wait语义。
Endpoint是transport对象，不是service、session、publication或business actor。
只有需要跨operation稳定观察唯一transport terminal、独立等待和authority控制时，Completion才可以作为public kobject。内部同步结果、
单次delivery和普通message不因需要临时状态而对象化。
Session、Publication、Watch和Deployment属于userspace protocol或policy状态，不是Kernel对象。它们可以由Endpoint、capability、
immutable result和userspace canonical state组合，不得因可等待、可重试、可发现或存在workflow而进入Kernel object model。
Kernel也不建立通用Registry、Supervisor、Gateway或service-state对象。真实userspace service可以实现这些角色，但只能通过明确
Kernel capability及transport primitive请求安全机制。
#### Canonical owner
| 事实 | Canonical owner | 边界 |
|---|---|---|
| Process存在、退出与执行隔离 | Kernel process lifecycle domain | Supervisor或Registry只保存projection |
| Endpoint、transport queue与transport terminal | Kernel IPC domain | Service policy不能改写已提交transport结果 |
| Capability attachment与lineage | Kernel capability domain | Transport只能按原lineage COPY或MOVE |
| Formal wait与thread调度关联 | Kernel wait/scheduler domain | Endpoint或business source不接管scheduler |
| Provider READY/FAILED | 精确provider/deployment instance | READY不等于Publication或Session |
| Publication与name visibility | Userspace namespace/Registry owner | Name和publication不授予business authority |
| Session business state | Provider/session protocol owner | Kernel只强制底层capability与Endpoint关系 |
| Deployment、supervision和restart policy | Userspace supervisor domain | 不修改Process、READY、Publication或Session事实 |
不存在统一service state或service generation。Process alive、READY、Publication visible、Session active和Deployment desired分别变化，
一个事实的成功、失败或replacement不能自动改写其他owner的canonical结果。
#### Transport commit
Message、capability attachment及必要Completion的提交必须全有或全无。Commit前完成target、rights、queue admission、lifetime和输出
容量验证；commit后完整transport item可见，MOVE source失效，并由transport owner承担后续delivery或settlement。
Commit前失败不得改变source capability、暴露部分message或留下不可观察operation。Commit后receiver death、copy failure、caller
cancel或observer close都不能把已提交transport重新解释为未提交。
Receive同样必须原子完成transport item消费及capability安装。Target slot、quota、type或copy不能满足时，不得丢失message、半安装
capability或制造只有部分附件可见的结果；shutdown/discard必须由明确authority和terminal语义驱动。
#### Capability transfer
IPC capability transfer必须保持KARCH-003的typed identity、rights attenuation、scope、lineage、revoke binding和owner关系。
COPY创建单调衰减且仍受source lineage约束的新authority；MOVE只改变同一authority instance的location，不能洗白来源或改变binding。
Message publication与COPY/MOVE commit必须原子：要么完整message和全部附件共同可见且MOVE source失效，要么什么都不改变。
Transport queue持有稳定escrow与lifetime protection，不依赖sender或receiver Kernel stack继续存在。
Endpoint close、receiver death或discard只按已提交transfer contract结算托管authority。它们不能把MOVE权限返还旧sender、提升rights、
重建已revoke lineage或将附件静默安装给replacement service。
#### Formal wait与transport terminal
IPC阻塞只通过KARCH-005 formal wait，并保持source验证、participant arm、block/recheck和唯一terminal原则。Kernel scheduler只认识thread
与等待关系，不理解message type、service dependency、session semantics或business completion。
Typed transport terminal必须区分transport是否提交、是否delivery、peer/Endpoint是否关闭、是否因本地cancel或deadline结束观察，
以及transport资源是否settled。它是不可变、可重复观察的transport事实，不是business operation result。
Timeout、cancel、peer death、Endpoint shutdown、Completion terminal或reply到达都不能单独证明remote business operation未commit。
Transport成功也只证明bytes与capability按transport contract交付，不证明server接受、执行业务commit或持久化结果。
#### Business operation与retry
有副作用的business operation必须由userspace protocol指定独立typed operation identity、canonical result owner、commit语义、
幂等或补偿边界及result retention。Transport identity、message cookie、Endpoint identity和Completion都不能替代business identity。
Transport结果未知、timeout或peer failure时，caller不得猜测business成功或失败，也不得用新identity盲目重试。Retry只有在business
canonical owner能够证明旧operation未commit，或protocol证明相同operation identity幂等重放安全时才允许。
如果canonical business result暂时不可得，caller必须保持旧operation为unknown，继续隔离可能重复产生作用的路径，或进入protocol
定义的fail-closed结果。Availability压力、client重启和service replacement都不能把unknown改写为未提交。
#### Service discovery、publication与session
Service discovery、name resolution、Publication、Session建立与业务状态都在userspace。Publication只表示某namespace owner允许发现
一个精确provider/service instance；它不证明Process alive、READY持续有效、Session已建立或business operation可安全重试。
Session由provider/session protocol owner维护，并绑定精确client、provider、publication或其他所需authority incarnation。
Publication撤销默认只阻止新发现或新Session；既有Session是否终止必须由其显式binding决定，不能由Kernel名称服务隐式推导。
Service replacement创建新的Process、provider、READY、Publication和Session instance。旧Session、transport operation、business
operation、capability和result不能透明redirect、upgrade或adopt到replacement。Client必须先分类旧operation，再重新发现并建立新关系。
需要稳定前门时，它必须是实际userspace Gateway service，并成为client的真实Session peer和business-state owner；不能把Registry
或Kernel transport伪装成无状态透明重定向层。
#### Supervision与fault isolation
Supervision、restart budget、backoff、dependency policy、degraded mode和business recovery属于userspace supervisor。Kernel只发布
Process terminal、关闭明确lifetime-bound authority/Endpoint入口，并推进Kernel-owned transport与effect settlement。
Service、Registry、manager和supervisor只有位于不同Process、authority domain及恢复owner时才是独立fault domain。同一Process内的
多个逻辑模块共享其execution failure；名称或模块边界不能制造独立隔离声明。
Provider death不得破坏无关Endpoint、Session或service domain。只有显式绑定死亡provider lifetime或authority domain的关系进入
terminal；已经转移且解绑的authority与无关Session继续服从自己的owner和lifetime。
Kernel不在provider death后执行service-specific restart、reply synthesis、session migration或business compensation。安全但不可用是
允许结果；未授权replacement和陈旧Publication不能作为自动fallback。
#### Backpressure与bounded failure
每个Endpoint、queue、message、attachment、Completion、formal-wait participant和transport result必须有明确owner、lifetime及容量上限。
Admission在可能产生不可丢terminal或MOVE escrow前建立所需容量；不足时backpressure或拒绝，不能提交后静默丢失结果。
不可丢death、shutdown和transport terminal必须在原关系边界内有有界承载。容量耗尽不能触发无界Kernel worker、全系统扫描或全局
IPC串行owner；必要时关闭受影响domain的新入口并进入预定义fail-closed terminal。
无关Process、Endpoint、service和authority domain不得共享单一全局transport或lifecycle owner。实现可以分区、批处理和局部公平，
但不能因此改变commit atomicity、capability lineage、terminal不变性或fault isolation。
#### 重评条件
只有真实消费者需要Kernel强制且无法由Endpoint、capability、formal wait和userspace protocol组合表达的跨主体Session语义，必要
Completion对象在真实规模不可接受，capability attachment无法保持原子lineage，新的transport需要不同fault containment，或普通路径
必须跨无关domain全局串行时，才重评本模型。
跨机器或cross-boot service continuity、distributed transaction和durable Registry也需要独立重评。一般RPC便利、兼容旧socket语义、
减少userspace步骤、统一service state或自动重试需求都不足以把discovery、supervision和business recovery移入Kernel。

### 10. 可观测性、调试与终态证据
状态：`CONFIRMED`
上次语义基线：`fffc78db39b4`

#### 事实与证据边界

Business result、security decision、authority、effect、lifecycle、resource disposition和service state仍由各自canonical domain拥有。
Log、trace、dump和audit evidence只记录、关联或披露这些事实，不能成为第二authority、替代canonical query或改变原事实。
Evidence存在不证明业务操作成功，evidence缺失不证明操作未发生，输出失败也不能回滚已经提交的安全作用。
名称、地址、PID/TID、handle数值、时间戳和自由文本只帮助定位，不能重建capability、批准retry或证明当前occupant。

Kernel diagnostics domain只拥有Kernel自身机制所需的有界诊断事实，不取得被观测domain的业务或安全事实所有权。
产生evidence、保存evidence、决定披露、承载transport和消费evidence可以由不同owner负责；这些关系不转移canonical ownership。
Observability组件失效不得阻止Kernel完成authority检查、effect settlement、资源隔离、revoke或terminal收敛。

#### Kernel与userspace职责

Kernel只产生解释自身机制、定位Kernel failure所需的bounded diagnostics，以及不能安全下放的security audit evidence。
不可下放audit必须由执行相应安全机制的Kernel domain产生，并与该domain实际接受或拒绝的安全作用保持明确关系。
Userspace可以保存、索引、聚合和展示Kernel evidence，但不能伪造其source、删除gap含义或把保存成功变成原作用的commit条件。

普通application、service和policy logging属于userspace。日志选择、格式化、过滤、聚合、轮换、持久化和远程导出不是Kernel职责。
Kernel production路径不得等待普通logger、存储、网络、formatter或设备service，也不得为可观测性引入无界allocation或递归failure。
Trace是可丢的高频projection，不承担correctness、business result、不可下放audit完整性或terminal result职责。

#### Evidence identity与完整性

每份可关联evidence必须绑定type、source identity、source incarnation、适用domain或boot identity、局部sequence和completeness。
这些绑定只说明哪个source incarnation产生了哪份evidence，不自动证明被引用对象仍存在，也不建立全局顺序。
Sequence只在同一source incarnation内解释；不同CPU、service、重启或replacement之间不得按数值直接推导先后。

Completeness必须能够表达完整、部分、截断、覆盖、缺失、损坏或未知。Consumer不得把未证明完整的evidence解释为完整视图。
Gap必须被保留为evidence边界，不能用相邻sequence、时间戳、重复记录、当前snapshot或沉默区间猜测遗漏内容。
Evidence引用业务或安全事实时必须绑定被引用事实的typed identity和incarnation；自身sequence、名称或地址不能替代该身份。

#### 披露与最小化

Evidence披露必须受明确authority约束，并限制source、type、target scope、时间范围、敏感级别、数量和lifetime。
知道record identity、sequence、进程名称、地址或debug标识不构成读取authority，也不能取得相邻或同类record。
默认不得披露capability内容、密钥、凭据、任意用户内存、Kernel pointer、无关target state或未过滤硬件唯一标识。

Production只开放完成明确运维职责所需的最小projection；debug或diagnostic mode不能自动升级为全系统读取authority。
未授权与不存在可以返回不可区分结果。Count、排序、gap边界、错误差异和timing不得旁路泄露隐藏对象或事件。
无法证明caller authority、source identity、target scope或evidence完整性时必须拒绝或返回unknown，不能猜测后缩小输出。

停止新的披露不删除canonical business或security result，也不能收回已经交付的字节。
Evidence retention不得延长已撤销authority、保持target存活、阻止原domain cleanup或创建新的安全提交依据。

#### Debug authority与隔离

Debug root只能由KARCH-007定义的boot trust建立，并受启动时认证的最大权限边界约束。
运行中的日志内容、故障状态、进程名称、外部动作或已有debug evidence都不能临时创建debug root。
Userspace debug manager决定caller准入、target选择、debug policy和rights attenuation；这些policy不进入Kernel。

Kernel只执行绑定当前target identity与incarnation、scope、lifetime和衰减rights的debug mechanism。
Target名称、PID/TID、地址或locator只用于发现；实际作用必须重新验证target-bound authority和当前incarnation。
Debug mechanism不得给予target或debugger原本不持有的设备、内存、capability、DMA、IRQ、reset或其他业务authority。

Debug不能绕过production capability validation、地址空间隔离、W^X、SMEP/SMAP、IOMMU或其他不可绕过安全机制。
必要的target控制必须局限于该target及明确共享边界，不得影响无关Process、共享sealed state或Kernel自身控制状态。
无法证明debug作用已经停止并恢复安全不变量时，target必须保持隔离，不得为可用性盲目resume。

Debug authority关闭只阻止新的debug作用，不能把已经提交的修改改写为未发生。
已经建立的debug effect仍由对应Kernel effect owner推进containment、settlement和不可下放audit。
Debug manager死亡不得扩大debug authority，也不得使Kernel依赖其继续运行才能恢复target隔离。

#### Terminal owner与停止边界

Fatal terminal和已授权diagnostic terminal只有一个Kernel canonical owner。CPU、subsystem、debugger和外部环境不得建立平行终态。
Terminal竞争必须收敛到一个不可逆commit；其他参与者只能为同一终态贡献有界secondary evidence。
Terminal commit完成后，normal path必须停止，包括正常调度、userspace执行、普通interrupt进展、driver进展和service恢复。

Commit后只允许有界现场捕获、diagnostic evidence输出和预先允许的halt或reboot收敛，不得返回正常执行。
Terminal路径不得依赖普通allocator、scheduler、userspace service、设备driver、日志锁或无界对象遍历。
所需存储、执行量和transport工作必须预先bounded；optional evidence失败不能恢复normal path或无限延迟停止。

Diagnostic terminal只能消费boot trust已经建立的typed authority，运行中外部请求、timeout或日志内容不能创建或扩大该authority。
Terminal dump只证明唯一Kernel owner捕获到的有界现场及其completeness，不证明business result、外部触发真实性或系统成功。
Nested fault和其他CPU现场不能创建第二terminal owner，也不能把已经commit的终态降级回可运行状态。

#### Result、evidence、transport与observation

Business result、diagnostic evidence、terminal transport和host observation是四类独立事实，分别由各自owner产生和解释。
Business result只回答对应业务操作的语义结果；diagnostic evidence只回答producer实际记录了什么及其完整性。
Terminal transport只回答终态evidence是否被有界发送；host observation只回答外部环境实际观察到什么。

四类事实必须分别绑定identity、source、incarnation和completeness，不能因时间接近、文本相同或共同transport而互相替代。
Log、trace、dump或transport成功不能替代canonical business result，也不能批准retry或证明外部作用未commit。
Transport失败不否定Kernel terminal已经commit；host看到输出也不证明其内容完整、来源匹配或业务结果成功。

Host不能从log marker、dump片段、debug register、timeout、进程退出或“没有看到failure”构造PASS。
PASS只能来自所声称协议的canonical success fact，并且其identity、source incarnation和completeness必须可验证。
Canonical success fact缺失、身份不匹配或完整性无法证明时，只能报告unknown、incomplete或failure。

#### Budget与fail closed

Diagnostics、audit、trace、debug operation、disclosure和terminal evidence必须分别具有明确owner、lifetime、容量和单次工作上限。
一个source耗尽不得无界占用其他Process、CPU或security domain的资源，也不得阻止无关canonical owner推进。
普通diagnostics和trace容量不足时可以按契约drop并形成gap，但不能伪造complete或改变被观测机制的结果。

不可丢security audit无法在预算内建立时，相关敏感operation必须在commit前拒绝，或进入预定义fail-closed domain terminal。
Debug cleanup无法证明时保持target安全隔离；terminal evidence不足时标记partial并继续不可逆停止。
任何资源不足都不得静默扩大披露、扩大authority、猜测gap内容或退回未隔离运行。

Evidence consumer、logger、debug manager或transport owner死亡必须有bounded settlement。
Kernel正确性不能依赖这些组件重启，也不能为等待它们恢复而无界保留对象、authority、suspended target或terminal work。

#### 重评条件

只有新的安全要求无法由现有canonical owner产生必要evidence，或type、source、incarnation、sequence和completeness不足以表达必要关联时，
才重评evidence ownership与identity边界。
只有不可下放audit无法在bounded资源内fail closed，或target-bound、rights-attenuated debug无法支持必要硬件机制时，才重评Kernel机制边界。
只有新CPU或平台模型无法维持唯一terminal owner、不可逆commit和commit后停止normal path时，才重评terminal边界。
普通日志便利、统一展示、更多debug能力、减少userspace步骤、外部自动化或性能收益都不足以扩大Kernel职责或建立第二authority。

### 11. 架构演进与兼容边界
状态：`CONFIRMED`
上次语义基线：`b5ced33bca8e`

#### Identity与状态边界

ABI、API、protocol、wire format、persistent format和external compatibility profile分别拥有自己的contract owner与identity。
每个identity必须typed、完整且不可歧义，并绑定解释其语义所需的source、scope或incarnation。
共同版本字符串、编号、文件名、内容hash或release名称不能合并不同责任域，也不能替代完整identity。

架构确认、implementation complete、public header、test pass、release和hardware support是独立事实。
任何一项都不能自行建立stable obligation，也不能扩大Kernel职责或证明其他责任域已经兼容。

#### Experimental与stable

Experimental与stable表示不同兼容承诺，不是同一identity的实现阶段标签。
Experimental接口可以按其真实契约演进，但不能因公开使用、长期存在或实现完成被默认为stable。
Stable obligation只能绑定明确的stable identity；没有该identity时，不得从名称、部署或consumer数量推导兼容承诺。

同一stable identity的observable semantics不可原地重解释。
Authority边界、输入含义、成功提交点、错误、终止结果和安全后置条件都属于该observable semantics。
Implementation可以替换、重写或共享，只要对应stable identity的完整契约保持不变。

#### Compatibility与安全

Compatibility adapter属于拥有外部行为策略的责任域，不能扩大调用方authority、伪造成功或绕过当前identity与安全验证。
Adapter不得把旧名称、编号、handle或持久引用静默重绑到不同contract、owner或runtime instance。
已经建立的operation、session、authority和effect保持其原binding，不能因新实现或新identity存在而透明迁移。

安全架构优先于兼容便利。未建立兼容承诺的旧实验行为不得迫使Kernel保留wrapper、alias、dual dispatch或不安全fallback。
已经建立的stable obligation若与不可绕过安全不变量冲突，只能由有权owner拒绝、隔离或撤回，不能继续提供unsafe semantics。
撤回关闭新危险作用后仍须按原canonical owner结算既有关系；不能用删除入口、发布新版本或process死亡宣称旧effect已停止。

#### 下层Owner

精确epoch与revision结构、maturity状态、stable fork或promotion、consumer迁移、deprecation、retirement、编号保留及验证工具流程，
全部由`doc/abi/lifecycle.md`和各精确contract owner规定。
Architecture只约束这些机制不得产生identity歧义、原地重解释stable identity、扩大authority或绕过fail-closed边界。

#### 反例与重评

只按数值或名称选择“最近兼容”contract，会把旧consumer静默导向不同语义，必须拒绝。
只因public header存在、测试通过或生产使用便宣称stable，会制造未经owner接受的长期义务，必须拒绝。
用compatibility wrapper恢复已撤销authority、跳过当前validation或掩盖unknown outcome，会破坏安全边界，必须拒绝。

出现Kernel与userspace长期独立升级、第三方SDK、跨机器协议、不可中断持久数据或法律支持义务时，应重评兼容责任边界。
现有typed identity无法阻止歧义、stable identity无法保持语义不变，或安全撤回无法结算既有作用时，应重评本模型。
实现便利、减少迁移工作、统一版本号或release压力都不是放宽这些不变量的理由。

### 12. 资源配额与授权边界
状态：`CONFIRMED`
上次语义基线：`6128587`

#### 问题与边界

Kernel必须能限制单个process或服务可消耗的**全局内核资源**总量。没有这一层，一个用户态服务或driver的重复创建请求就能耗尽共享内核池，
把局部故障放大为系统级故障——在driver与service都位于ring 3的模型里，这个放大面尤其大。

本条适用于**可记账的逻辑量**：实体数量与已承诺容量，即process、thread、capability表项、已提交页、endpoint固定字节、排队消息字节、
waiter、deadline、futex注册与子域。它不适用于物理地址区间（那是`physres`的owner）、CPU时间与调度（那是scheduler的owner），也不决定具体配额数值。

#### Canonical owner

逻辑量的**唯一记账owner**是`resource_account`：它拥有不可变的per-category quota、可变的usage与reservation状态。任何模块要表达
"消耗了一个X"必须经它，不得自建计数器或维护第二份账本。

**授权owner**是`resource_domain`：它把账本绑定到可派生、可衰减、可撤销的capability对象上。配额不足是**拒绝创建的依据**，
不是事后追认的记录。domain的identity与kobject的generation/incarnation绑定并有独立审计标识，配额决策必须可归因到具体domain，
不得只记在进程或全局计数器上。

#### 核心不变量

**层级守恒**：一次charge必须沿parent链逐层结算，任一层不足则整体不生效。因此"子域有余量"必然蕴含"其全部祖先有余量"，
不允许出现子域可继续分配而祖先已满的状态。

**子域只收紧**：child quota不得超过其parent quota，违反即拒绝。任何能构造出比父域更宽子树的路径都必须fail closed。

**净零迁移不被祖先否决**：两棵子树之间的量转移，其结算对称地止于公共祖先的分岔处。公共祖先的总量不变，因此它的配额不得否决该转移；
但它在转移进行中仍须参与预留，防止并发消耗被转移的那部分量。

**用量不回绕**：任何减量超出当前可用量必须fail closed，不得产生回绕值；加法不可表示时同样拒绝。

#### 提交边界与失败语义

charge的提交点是"整条parent链在同一次临界区内全部成功"。提交前失败必须回滚到没有任何一层被计费的状态，不得留下部分计费。

失败原因必须区分，不得用同一错误码掩盖不同语义：配额不足、加法不可表示、减量超出可用量是三种不同的失败，各自影响调用方能否重试。

拒绝资源即拒绝创建。不得先创建对象再补记账，也不得在记账失败后静默返回成功。

#### 下层Owner

精确的类别枚举、数据结构、锁序、预留算法与转移事务状态机由`implementation/`规定。
哪些服务获得哪些配额、配额如何分配属于userspace策略，只能经capability授权，不得写进kernel架构。
配额域capability的syscall编码由`abi/`owner规定，当前数值与偏差由`status/`记录。

#### 反例与重评

自建模块内计数器而不经记账owner、在父域已满时允许子域继续分配、把净零迁移也拿去消耗公共祖先配额、
在记账失败后返回成功、或用同一错误码混淆配额不足与溢出，都必须拒绝。

需要非层级关系（如跨域共享池）、需要CPU时间或其他连续量作为配额、或需要配额在process死亡后延迟回收时，应重评本边界。

### 13. 时间基的Owner与形态边界
状态：`CONFIRMED`
上次语义基线：`1d2026b`

#### 问题与边界

Kernel的调度tick、等待超时、硬件轮询与证据时间戳都建立在一个单调时间基上。本条只约束这个基的**owner**与**形态**，
不约束具体源的选择。

超时作为事件的语义（terminal竞争、cancel/deadline的正交性）由KARCH-005拥有，本条不重复；
单调性、换算与回绕处理的实现形态由`implementation/`规定。

#### Canonical owner

**时间基的唯一owner是`clocksource`**。任何模块需要"现在是什么时刻"必须经它取得，
不得直接读硬件计数器、不得自建计时器、也不得在模块内缓存一份独立时间线。

这条owner声明的实际作用范围是广的：当前x86_64实现下有17个生产编译单元跨8个模块依赖它
（ACPI适配、CPU启动、VT-d、调度、APIC、分页、device claim、call、endpoint、process、wait、debug）。
正因为消费面这么宽，**"时间基只有一份"才必须由架构层声明** —— 否则每个模块各自读一个计数器，
时间的可比性与单调性都无法在跨模块高度上保证。

#### 形态与升级触发条件

**当前x86_64实现的形态**是单源、启动期一次性建立、频率静态、读接口不带CPU参数：
源的原始计数器与每刻度飞秒数在引导期确定后不再改变。

这个形态对当前基线有依据：x86_64的最低能力只要求TSC存在，而invariant TSC是**可选**能力；
ACPI平台的HPET则总是存在。因此"使用引导期即可确定的源"是有依据的选择，不是偷懒。

**当前没有任何消费者驱动升级。** 内核的时间用途是超时、安全轮询与证据时间戳，频率在100 Hz量级；
精度要求是"不提前到期"，最坏滞后由tick周期决定。高频计时能力——高精度按需睡眠、性能测量、
比tick更紧的超时界、用一次性定时器替代periodic中断——当前都没有调用方。

**本条因此不禁止升级，只声明升级的形状。** 各平台的常驻计数器形态不同：有的由全局设备提供，
有的由每CPU寄存器提供且跨核可能不同步。若目标平台的源需要**按CPU读取**（per-CPU计数器，
或需要offset校正才能跨核比较），那么读接口必须带上CPU维度，**这是一次接口换代，而不是新增一个源**；
在现有单例接口上加字段会让单例owner悄悄变成per-CPU owner，制造出本条要防止的第二份时间线。

精度差异不属于形态问题：每刻度飞秒数由源实现显式给出，换算公式与源无关，
因此不同平台的不同分辨率不需要重评本条。

#### 下层Owner

具体源的选择、换算、忙等与回绕处理由`implementation/`规定。是否启用invariant TSC或TSC deadline timer属于`roadmap/`决策。
当前源、频率与最坏滞后由`status/`记录。

#### 反例与重评

不经时间基owner直接读硬件计数器、在模块内缓存独立时间线、允许读数回退到过去，都必须拒绝。

引入per-CPU时间读数、引入可替换或可校准的源、启用TSC deadline timer，或需要比当前更紧的超时界时，应重评本边界。
