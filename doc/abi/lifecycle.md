# Zero ABI、协议与数据格式生命周期规则

KARCH-011同步修订状态：`CONFIRMED; EFFECTIVE`

当前治理Gate：最新修订候选质量复核四视角均为`READY`，维护者已明确完成本轮第二阶段复确认；当前重新执行完整正式四视角独立复审，
处置全部发现后最后单独取得最终落盘确认。候选仍不生效。

本文是Zero原生系统调用、能力、公开描述符、用户态运行时API和服务协议成熟状态的事实源。它回答一个与验证关卡不同的问题：哪些
接口已经建立兼容义务，哪些接口仍允许被更安全的实验设计直接替换。

## 0. KARCH-011最终确认前的当前有效规则快照

状态：`CURRENT EFFECTIVE SUMMARY; NOT A NEW DECISION`

当前树中第1至8节已包含条件同步措辞，因此最终确认前只按以下完整语义解释，不从内联候选反推新规则：

- 项目处于pre-production且没有已批准稳定基线；兼容义务只能由当时有效的生命周期记录和项目负责人显式批准建立。
- 公开头、低编号、`V1`名称、production使用、验证关卡或干净里程碑都不会自行建立兼容义务。
- Phase 3/4/5接口可在完成兼容承诺审计、旧构建拒绝证明、编号处置和完整复审后破坏性重置；旧快照只描述旧提交。
- 当前`experimental/`目录和接口纪元是实现/命名事实；“所有新接口必须先进入统一实验主线”“稳定分叉必须建立新身份”及其完整迁移、
  查询、安全撤回和支持状态模型尚未生效。
- 实验编号是否复用由逐项审计裁决；没有审计证明时使用新编号或保留占位。除既有文档明确冻结的历史编号外，KARCH-011的统一永久占位
  规则尚未生效。

KARCH-011最终确认时，第9节、采用矩阵列出的内联候选及十五份同步文档原子取代本节快照；最终确认前本节是恢复当前有效生命周期规则的
唯一自包含入口。

## 1. 当前项目状态

状态：`CONFIRMED`

条件生效边界：KARCH-011最终确认前，第1至7节及第8节清单中由本次同步改写的实验主线、稳定分叉、状态轴和换代措辞都只作为第9节
内联候选，当前有效语义完整固定在第0节。KARCH-011最终确认时，第9节与全部这些内联候选原子取代第0节，不允许从当前排版提前推导其已生效。

Zero当前处于正式生产前的基础建设阶段，尚未承诺正式生产部署、第三方二进制兼容或长期原生ABI稳定性。当前优先级是：

1. 安全不变量和失败语义正确。
2. 所有权、事务、撤销和清理边界清楚。
3. 用户API能直接表达语义，不把内核实现细节和手工回退转嫁给调用者。
4. 在上述条件满足后，才考虑兼容成本。

因此，Phase 3、Phase 4和尚未归档的Phase 5原生ABI都可以在完成兼容承诺审计、旧构建拒绝证明、编号占位处置和复审后做破坏性换代，
包括系统调用编号、权限位、对象类型、描述符布局、句柄流程和运行时API。已有干净里程碑继续作为对应提交的可复现实现与验证证据，
但不构成对未来提交的兼容承诺。

不得仅因为某个编号进入公开头文件、某个验证关卡通过或某个里程碑快照已归档，就把它描述为正式发布ABI。只有从精确实验修订建立
并登记独立稳定分叉，才形成兼容义务。

项目距离正式生产投入预计仍有较长周期，因此默认决策是**不急于建立稳定ABI基线**。即使某个接口区域
已实现完整、通过全部当前验证关卡、拥有多个真实消费方并形成干净里程碑，也应继续保留在
实验主线，除非同时出现真实的跨版本或第三方兼容需求、维护者愿意承担长期兼容成本，并由项目负责人显式批准建立稳定分叉。技术
完成度只是提出稳定分叉的必要条件，不是触发条件；“暂时看起来稳定”不是建立稳定基线的理由。

## 2. 四个独立边界

以下边界必须分别记录，不得互相代替：

| 边界 | 证明内容 | 不证明内容 |
|---|---|---|
| 实现检查点 | 当前工作树或提交上存在可运行实现 | 已建立稳定基线 |
| 验证关卡 | 指定构建工件、平台和测试矩阵通过 | 未来ABI必须兼容 |
| 里程碑快照 | 干净提交的构建工件、清单和证据可复现 | 正式发布或真机支持 |
| 稳定分叉 | 从指定实验契约修订建立独立稳定身份和带不可变目录版本标签的基线 | 所有硬件平台均已发布 |

正式硬件发布仍是第五个独立边界，由各硬件验证关卡管理。

## 3. 成熟度命名空间

### 3.1 实验主线

尚在迭代的原生 ABI 放在：

```text
include/zero/experimental/
```

当前`include/zero/abi.h`中的low-core是实验命名空间建立前遗留的已实现分配例外；它已在第9节逐项登记为实验主线且禁止复用或重解释，
不会因路径成为稳定基线。下一次相关破坏性换代必须迁入实验目录或从精确修订建立独立稳定分叉，不能继续扩大该例外。

规则：

- 头文件使用职责名，例如`device.h`、`device_runtime.h`，不使用`device_v1.h`、`device_v2.h`。
- 公开宏使用`ZERO_EXPERIMENTAL_<AREA>_*`。
- C符号使用`zero_experimental_<area>_*`。
- 每个原生ABI区域定义`ZERO_EXPERIMENTAL_<AREA>_ABI_EPOCH`；独立服务API和协议分别定义类型化`API_EPOCH`和`PROTOCOL_EPOCH`；线格式
  使用自己的格式身份/版本。它们用于检测对应生产方/消费方不匹配，不能相互替代或由一项变化自动推进另一项。
- 接口纪元改变表示消费方必须一起迁移，不要求旧、新接口纪元共存。
- 实验公开头文件可以依赖稳定公开头文件；稳定公开头文件禁止间接包含实验公开头文件。
- 实验符号、对象类型、权限位和系统调用分配必须能被静态搜索和构建工件验证关卡识别。
- 不为被替换的实验API保留转发包装、类型别名、兼容系统调用或旧名称。
- 实验ABI可以进入专用的类生产验证映像，但发布清单必须标明实验范围。

“实验”表示兼容性尚未承诺，不表示可以降低安全、事务、拆除、配额或测试要求。

### 3.2 稳定分叉

稳定分叉为指定实验契约修订分配新的稳定身份，并在版本化目录保存职责与接口契约、公开声明、符合性测试和发布清单。目录版本是该
独立身份的不可变归档/工具标签，不表示同一身份可原地演进；新增可观察语义建立新的稳定身份。原实验声明和分配不迁移、不删除，继续
在实验主线演进。稳定公开声明不得依赖实验公开声明；具体实现可以共享、复制、独立维护或重写。

稳定基线建立向后兼容义务：编号、字段含义、成功提交点、错误和终止结果不能被静默复用或重解释。同一基线只允许保持可观察行为不变
的澄清、修复、测试加强和实现替换；新增编号、字段、功能或结果必须建立新的稳定基线。

## 4. 稳定分叉准入条件

一个实验区域只有同时满足以下条件，才可以从其精确契约修订建立独立稳定分叉：

- 问题范围、非目标、对象模型、权限、状态机和所有权已标为`CONFIRMED`。
- 成功线性化点、准备/提交/中止、结果交付和未知提交防护已明确。
- 关闭、撤销、超时、取消、进程死亡、硬件失败和清理债务均有终止语义。
- 线格式封装、长度、偏移、对齐、保留位、溢出和非法输入矩阵有宿主ABI测试。
- 配额、容量和延后工作有硬上限或明确预算。
- 至少有两个行为不同的真实仓库内消费方，避免从单一测试夹具反推通用ABI。
- 故障注入、回退、过期句柄、世代/ABA和拆除竞态有自动证据。
- API复审证明没有把内核索引、对象布局、清理顺序或裸硬件标识泄漏给用户。
- 文档、公开头文件、运行时包装、实现和验证关卡使用同一契约。
- 维护者在ABI文档中显式记录稳定分叉决策、来源实验提交和兼容范围。

以上清单只定义“允许被考虑”的最低门槛，不形成倒计时或默认下一步。没有明确外部兼容需求时，即使全部满足也维持实验状态；不得为了
完成阶段、减少实验接口数量、获得整洁命名或展示项目成熟度而建立稳定分叉。稳定分叉必须作为独立提案审查并获得明确人工批准。

里程碑快照可以保存实验进展，但必须明确其ABI仍属于实验主线；它不能自动触发稳定分叉。

## 5. 持久化与长期线格式

实验数据禁止写入需要跨版本读取的磁盘、固件变量或其他持久介质。测试产生的临时数据必须与构建工件一起销毁，或由接口纪元严格
拒绝不匹配输入。

只有确实需要长期共存、跨升级读取或独立生产方/消费方演进的线格式或持久数据格式，才使用`V1/V2`格式版本。格式版本用于兼容多个
已发布数据格式，不用于掩盖尚未成熟的内部API迭代。

当前Registry Wire V1和Native Image Wire V1只标识序列化字节格式。两者当前使用的原生API均为实验纪元1，没有稳定分叉提案、兼容
承诺或负责人批准。Native Image解析API与Registry参与者/运行时API不使用`V1`表示成熟度。不得从线格式版本名、生产环境使用或测试
通过推导稳定状态。

## 6. 当前重置范围

状态：`CONFIRMED`

本轮允许统一审查并换代Phase 3、Phase 4和Phase 5原生ABI，而不是只修补Device API。实施时仍应
按依赖分批推进，避免一次无边界重写：

1. 先建立实验命名空间、分配规则和静态验证关卡。
2. 以 Device ABI 作为第一项完整重设计，验证新生命周期流程。
3. 再审查Phase 3 IPC/等待和Phase 4 Construction/Spawn/Registry的系统调用、描述符与运行时API。
4. 对每一项明确选择在实验主线保留、破坏性换代，或从指定实验修订建立独立稳定分叉；不能因历史里程碑默认保留。

该决策不要求删除历史快照，也不否定其中的正确性证据。旧快照描述旧提交；新提交
可以使用不兼容但更稳固的接口。

## 7. Device ABI 教训

Phase 5检查点暴露出以下可复用教训：

- 固定容量的嵌套快照、提案和资源描述符把内核发现、策略复审和权限安装混成一个用户态复制协议。
- 让管理器按快照索引、裸句柄和逐资源派生驱动流程，会把过期重验、安装顺序和回退责任转嫁给每个消费方。
- `size/version/reserved/flags`只能解决封装，不能替代清晰的对象和事务模型。
- 提案、责任主体、世代、权限衰减、撤销和物理资源登记是必要安全语义；设备索引、资源索引、引导偏移和清理顺序是实现细节，不应成为
  公开ABI。
- 一组不可分割的权限应由内核原子提交和安装；调用者不应靠接纳后逐项派生、修补启动参数和反向关闭猜测补偿顺序。
- 撤销是内核负责的不可逆事务。停止新操作、等待在途操作、硬件中和、解除映射、TLB确认、释放租约和提交新世代必须由内核持有清理
  债务并最终推进。
- IRQ就绪应通过绑定责任主体的IRQ能力和类型化投递状态表达，不应把裸序列计数器当作授权凭据或独立生命周期协议；是否为每次投递创建
  事件对象由精确ABI复审决定。
- 描述符构造器不能修复错误流程；当调用顺序本身泄漏实现事务时，应替换对象模型。

Device重设计的目标方向是扫描句柄、只读检查设备句柄、不可变提案句柄、原子声明提交、资源包、类型化PIO/MMIO/IRQ能力和内核负责的
撤销。第一轮具体草案位于`experimental/device.md`；接口纪元1的精确系统调用、记录封装、权限和终止状态已完成当前
实验复审和实现，但仍未建立稳定分叉。

2026-08后续审计确认接口纪元1仍把扁平`Catalog`、固定属性允许表、PCI专用私有绑定和每IRQ专用等待/读取/确认接口固化为公开形状。
该ABI立即进入破坏性换代范围：替代设计以`doc/roadmap/device-graph.md`的提供者中立设备图投影和通用`INTERRUPT_EVENT`为准。实现迁移时
推进Device实验接口纪元并同步更新全部仓库内消费方，不保留旧系统调用、记录、类型别名、数值别名或转换适配层。接口纪元1文档在
替代实现落地前继续描述当前代码事实，不构成兼容义务。

首个稳定分叉候选至少使用两个行为不同的真实消费方：COM2 PIO+IRQ和QEMU VGA MMIO。单一合成夹具
不足以证明通用性。

## 8. Review Checklist

- [ ] 文档明确接口属于实验主线还是独立稳定基线。
- [ ] 验证关卡、快照、稳定分叉和硬件发布没有混写。
- [ ] 实验变更没有增加旧接口纪元兼容层。
- [ ] 稳定公开头文件没有包含实验公开头文件。
- [ ] 实验数据没有形成持久化兼容义务。
- [ ] `V1/V2`只用于确需共存的线格式或持久数据格式。
- [ ] 公共 ABI 保存安全语义，没有暴露 kernel 索引、布局和 cleanup 编排。
- [ ] 提交前已保证结果可交付，或使用内核负责的事务消除未知提交。
- [ ] 里程碑文档记录ABI状态，不从干净提交自动推导稳定性。
- [ ] 稳定分叉有真实外部兼容需求和项目负责人显式批准，不是由技术验证关卡或阶段完成自动触发。

## 9. KARCH-011演进与兼容同步候选

状态：`CONFIRMED; EFFECTIVE`

- KARCH-011最终确认时，本节取代第1至7节及第8节清单中由本次同步改写的实验主线、稳定分叉、状态轴和换代规则。后续所有新接口和实现始终
  在实验主线开发；稳定分叉只从指定实验契约修订建立新的稳定身份，不改变或删除原实验身份。
- 稳定基线的版本化目录最低保存职责与接口契约、公开声明、符合性测试和发布清单。实现可以共享、复制、独立维护或重写，不属于最低
  冻结集合。同一稳定基线只允许保持可观察行为不变的澄清、修复、测试加强和实现替换；任何新增可观察语义都建立新基线。
- 本文维护全局兼容承诺索引和编号分配清单；接口、数据格式和兼容配置档责任主体维护精确契约。初始根显式列出`NONE`，后续修订按类型化
  责任域只提交有界变更集、父根摘要和新根摘要，不重写或扫描全部历史。在线活动集只列受支持、已公告后继、停止新分发或安全撤回但尚未
  结算的基线，并按责任主体冻结同时存在上限和费用预算；已结算/退役记录进入不可变历史段，在线保留段根和有界目录，精确审计按身份和
  证明读取版本化记录。不可变目录和历史段消耗项目级硬归档额度；每次稳定分叉预留最大记录/证明空间，额度不足时拒绝建立，扩容必须作为
  独立治理操作。责任主体/签发者同样受有界活动集约束，退役项合并进签名历史段根。
- KARCH-007根策略授权的项目治理root只串行化责任域登记/退役、项目配额修订/子额度和稳定分叉批准，不进入普通业务路径。每个责任域另有唯一
  domain ledger owner、不回绕generation和chain head；身份/纪元、签发者、query序列、迁移/退役、支持/fence及撤回状态绑定本域链和创建该域/
  分配额度的不可变项目准入证明。项目root和各domain ledger分别由普通恢复不能回滚/分叉的硬件单调锚或故障域外仲裁账本原子保存generation
  下限和对应链头摘要。项目root不可用只封锁新项目治理准入；已准入domain凭不可变证明和本域anchor继续，不能因无关domain变化而失效。本域
  低于下限、分叉、链断裂、签名/锚定摘要错误或anchor不可用时，仅本域治理写入和受影响业务fail closed。业务gate只重验本域链头、锚定摘要、
  世代下限和项目准入证明，不能恢复旧配额、撤销冻结或复用身份。
- 项目root退役domain或减少/撤销子额度时以不可变transition identity绑定root proposal、目标generation、quota revision、domain acknowledgement
  和final commit；目标domain必须在本域子链锚定`DOMAIN_RETIRING`或新有效上限、关闭后续普通准入并保留既有清理收费，root才能提交完成。
  root提案在domain确认前可前向进入`ABORT_FENCING`；domain锚定后不得回到旧状态，只能由同一identity重试完成或提交
  `TRANSITION_FROZEN`终态并继续拒绝普通准入。root的一次性ack token必须在domain提交前由治理gate原子消费并进入`ACK_IN_FLIGHT`；abort撤销
  未消费token并等待在途gate排空，迟到ack不能越过。状态格为`PROPOSED -> ACK_IN_FLIGHT -> DOMAIN_ACKED -> ROOT_COMMITTED -> SETTLING -> ARCHIVED`、
  `DOMAIN_ACKED -> TRANSITION_FROZEN -> SETTLING -> ARCHIVED`、`PROPOSED -> ABORT_FENCING -> ABORTED -> ARCHIVED`，或
  `ACK_IN_FLIGHT --[独占排空domain ack gate且证明无锚定ack]--> ABORT_FENCING -> ABORTED -> ARCHIVED`；冻结终态也必须有界结算并把活动槽转为归档收费。两阶段各自预留entry/commit/use、恢复、abort/cleanup索引、证明、字节和工作费用，不能另起
  identity重复收费。目标domain不可用或未确认时root操作保持未完成，不能以root最新状态旁路普通gate；紧急安全停止使用安全撤回fence。
  `ACK_IN_FLIGHT`绑定非零期限和恢复工作上限；期限后恢复owner独占并排空domain ack gate，读取锚定子链，有ack则前向完成，无ack且无在途提交
  才进入`ABORT_FENCING -> ABORTED`。无法取得排他证明时fail closed并消耗预留恢复预算，超预算进入冻结的系统级安全停止而非无限占用普通槽。
  增加额度或创建domain则在root证明提交后由domain子链接受才可使用。
- 每个责任域清单必须实例化以下最小gate清单；不适用项显式记为`NONE`并给出责任边界，不能省略：身份/实验ABI纪元在分配、稳定分叉、对象/
  会话/数据创建、目录/编号/纪元提交以及分派/解析/发布/连接/恢复时重验；配额修订在预留、激活/状态转换、消耗和释放时重验；签发者与
  query domain纪元/序列在登记、连续序列及`PENDING`槽分配、凭据签发、结果/过期摘要提交、验证/披露/委托/撤销和退役时重验；迁移、编号
  退役与历史段根在审计/排空/复用判定/封存、切换/中止/退役提交、新纪元接受和旧身份审计时重验；支持/fence epoch及配置档/应用前缀在
  发布/启动请求、前缀commit、支持集/fence激活、启动/加载/系统调用/服务连接/恢复时重验；`WITHDRAWAL_PREPARED`、`WITHDRAWAL_FROZEN`及撤回终态在撤回事务、
  危险作用准入、冻结/containment/终态提交、既有MMIO/PIO/DMA/IRQ作用commit/dispatch和重新签发时重验。责任域可增加更窄gate，不能删除
  适用gate；任一绑定缺失时对应entry、commit和use均确定拒绝。
- 唯一项目配额清单以不可变修订身份拥有全局活动集、历史分段和硬归档池；责任域清单只能在分配子额度内收紧。两级清单必须以十进制`uint64`
  字段落盘每个适用维度的实际正整数上限，`0`只与显式`NONE`责任边界同时出现，并为适用维度给出
  非零数值：单次delta条目/字节/证明/触及域数，全局及逐责任主体活动责任域/基线/签发者/查询域数，未封历史段数及逐段记录/字节/证明/
  规范工作单位上限和确定封存阈值，全局/逐query domain活动query、可用slot、`PENDING`和最大在途数，transition proposal/ack/final记录与并行
  数，已封段/段根/归档目录条目数，证明字节/节点/单次查询证明数及验证工作，单次封存/压实输入/输出/工作，
  项目硬归档字节数及每类记录非零最小编码收费；还包括活动额度事务总数和`RESERVED`/`COMMITTED_ACTIVE`/`COMMITTED_CLEANUP`/`ABORTING`
  逐状态数、恢复记录/活动索引/证明/字节/恢复工作及最大并行恢复数。工作单位至少计费记录解码/验证、摘要节点和证明生成，昂贵操作冻结更高固定费用，
  不能记为零成本。所有创建/修订绑定同一配额修订并向其权威owner原子预留，缺失、修订不符或超限确定拒绝。治理事务、
  实验纪元/编号退役、签发者/查询域历史、审计/撤回和稳定目录全部扣减同一硬归档额度；其中保留普通记录不可占用的治理余量，扩容只能在
  物理容量落实后用该余量提交新修订，不能按未生效上限自举。
- 配额修订是同一账本的单调配置链，不是平行额度池；激活新修订原子承接全部活动、预留、清理债务和治理余量，不能覆盖现有使用和最坏恢复
  时拒绝。活动operation保留创建revision identity，但当前revision以carried-charge索引按operation identity接管全部收费；后续gate仅在创建revision
  是当前revision已验证祖先且承接索引存在时接受旧绑定，计数只修改当前账本。预留状态为`RESERVED -> COMMITTED_ACTIVE -> COMMITTED_CLEANUP -> RELEASED`或`RESERVED -> ABORTING -> ABORTED_RELEASED`。
  abort/commit后的目标、暂存、锁、快照和双版本费用只在逐项幂等回收证明后释放；结果不明或owner死亡保持收费并恢复，不提前释放、双花、
  重复收费或永久泄漏。事务创建前同时收费活动事务、目标状态、恢复记录/索引、证明、字节和最坏恢复工作；状态转换先收费目标再释放来源，
  `ABORTING`和`COMMITTED_CLEANUP`不能形成旁路债务池。修订提交前必须验证并持久保存
  `project_peak = active + reserved + pending_query + query_result + cleanup + recovery + transition + fork_overlap + withdrawal <= project_limit`、
  `domain_peak = active_domain + reserved + pending_query + query_result + transition + cleanup + recovery + fork_overlap + withdrawal <= domain_limit`和
  `archive_peak = unsealed + sealing_overlap + sealed + compaction_overlap + failed_retention <= archive_limit`；每个加数同时按记录、
  字节、证明、索引节点和工作单位求和。`active/reserved/pending_query/query_result/transition/cleanup/sealed`按持久状态互斥归类，只有
  `recovery/sealing_overlap/fork_overlap/withdrawal`声明的峰值阶段可保守重叠；状态转换先收费目标再释放来源。缺字段、溢出或容量耗尽时保持
  不可用并进入前向终态，不能开放新作用或释放未完成收费。
- 架构决策、实现检查点、验证关卡、里程碑快照、原生ABI/服务协议稳定基线、线格式/持久数据格式基线、外部兼容配置档基线和硬件发布是
  八个独立状态轴；任何一轴都不能推导另一轴。
- 当前兼容承诺登记：

| 类别 | 当前记录 | 结论 |
|---|---|---|
| 原生ABI/服务协议稳定基线 | `NONE` | 当前没有任何已建立稳定分叉的原生ABI或服务协议 |
| 线格式/持久数据格式稳定基线 | `NONE` | Registry Wire V1、Native Image Wire V1和Serial TX V1只是当前实验字节格式 |
| 外部兼容配置档稳定基线 | `NONE` | `linux-*`/`windows-*`名称均为长期规划，不是已发布支持契约 |
| 已公告后继、停止新分发或安全撤回的稳定基线 | `NONE` | 当前没有历史稳定契约 |

- 当前编号分配索引如下；每行“唯一owner符号”给出规范符号或符号族，契约来源保存逐符号显式值，发布/构建清单对其精确内容计算摘要。
  本索引中的连续范围只是紧凑展示，不能代替owner来源中的逐符号清单，也不允许通过开放式头文件搜索补项。表中未明确标为可复用的分配
  一律不可复用：

  当前窄静态Gate还对`spawn.h`、`native_image.h`、Registry API/protocol/runtime/actor/native头、Registry Wire头和Serial头绑定精确契约文件
  SHA-256；因此新增/删除/重排公开类型、字段、函数或入口即使不改变已列数值也会失败，必须与对应身份/纪元审计和本索引修订同一提交更新。
  这是一组当前闭集摘要和跨语言消费检查，不是通用ABI DSL。

| 类型化区域/数据格式身份 | 接口纪元/版本 | 唯一owner符号 | 当前分配 | 永久占位与复用规则 | 契约来源 |
|---|---|---|---|---|---|
| `native.device` | 实验纪元1 | `ZERO_EXPERIMENTAL_DEVICE_*`、`ZERO_ABI_OBJECT_DEVICE_*` | 系统调用`0x7f000100..117`；对象`15..26`；记录`1..18`；属性命名空间`1/2`及属性键`1..5`；平台实例`2`；类身份`LEGACY_UART_16550`/`QEMU_BOCHS_VGA`；Catalog权限`0..3`、Scan权限`0`、View权限`0/1`、Proposal权限`0/1`、Receipt权限`0..2`、Control权限`0..2`、Bundle权限`0`、PIO权限`0/1`、MMIO及其Mapping权限`0`、IRQ权限`0..4` | 当前树不复用对象`8..14`；KARCH-011最终确认时永久占位。其余换代前不可复用 | `experimental/device.md`、`device-schema.md`、`include/zero/experimental/device.h`、`include/zero/abi.h` |
| `native.construction` | 实验纪元1；原生ABI身份`1` | `ZERO_EXPERIMENTAL_CONSTRUCTION_*`、`ZERO_ABI_OBJECT_PROCESS/THREAD/RESOURCE_DOMAIN` | 系统调用`0x7f000200..20a`；既有对象`2/3/7`；启动块魔数`0x5a425354`；`Process`权限`16/17/19..21/38/42`、`Thread`权限`24..27`、资源域权限`18/39..41` | `Process`权限位18及历史启动操作永久占位 | `experimental/construction.md`、`include/zero/experimental/construction.h`、`include/zero/abi.h` |
| `native.wait`/`native.waitset` | 实验纪元1 | `ZERO_EXPERIMENTAL_WAIT_*`、`ZERO_ABI_OBJECT_WAIT_TOKEN/WAITSET` | 系统调用`0x7f000300..308`；对象`6/27`；等待令牌权限`36/37`；等待集权限`7/8`；`Process`等待权限`38`；资源域创建等待集权限`18` | 换代前不可复用 | `experimental/wait.md`、`waitset-design.md`、`include/zero/abi.h` |
| `native.memory-slice` | 实验纪元1 | `ZERO_EXPERIMENTAL_MEMORY_SLICE_*`、`ZERO_ABI_OBJECT_MEMORY_SLICE` | 系统调用`0x7f000400`；对象`4`；内存对象创建切片权限`7`；切片使用权限`0/1/3..6` | 换代前不可复用 | `experimental/ipc.md`、`include/zero/abi.h` |
| `native.endpoint` | 实验纪元1 | `ZERO_EXPERIMENTAL_ENDPOINT_*`、`ZERO_ABI_OBJECT_ENDPOINT` | 系统调用`0x7f000500..504`；对象`5`；权限`9/10`及`32..35` | 换代前不可复用 | `experimental/ipc.md`、`include/zero/abi.h` |
| `native.call-completion` | 实验纪元1 | `ZERO_EXPERIMENTAL_CALL_*`、`ZERO_ABI_OBJECT_CALL_COMPLETION` | 系统调用`0x7f000600..604`；对象`28`；`Completion`权限`7/8`；`Reply`权限`9` | 换代前不可复用 | `experimental/call-design.md`、`include/zero/abi.h` |
| `native.native-image` | 实验API纪元1 | `ZERO_EXPERIMENTAL_NATIVE_IMAGE_ABI_EPOCH` | 状态`0..7`；保护值`1/3/5`；解析策略、映像、段、结果类型及C入口 | 换代前不可复用 | `experimental/native-image.md`、`include/zero/experimental/native_image.h` |
| `service.spawn` | 实验API纪元1 | `ZERO_EXPERIMENTAL_SPAWN_API_EPOCH`、`SPAWN_*`；对象类型仅引用`ZERO_ABI_OBJECT_*` | 状态`0..8`、操作结果`0/1`、阶段`0..7`、资源类型`1..6`、能力操作`1/2`、能力来源`0..2`、对象类型别名`1..7`、内部事务状态`0..20` | 换代前不可复用 | `experimental/spawn.md`、`include/service/experimental/spawn.h`、`include/zero/abi.h` |
| `package.spawn-runtime-internal` | 无独立接口身份；绑定精确运行时/服务软件包摘要 | `supervisor*.h`、`device_claim_spawn.h`中的包内C辅助面 | Supervisor状态/退出记录和Device Claim-Spawn编排状态只供同一精确软件包内组件组合，不是独立进程协议、线格式或可单独升级API | 不能独立分发、协商或建立稳定分叉；若出现独立生产方/消费方，先分配新类型化身份并登记 | `experimental/spawn.md`、`include/service/experimental/supervisor*.h`、`device_claim_spawn.h` |
| `service.registry-api` | 实验API纪元1 | `ZERO_EXPERIMENTAL_REGISTRY_API_EPOCH` | 原生参与者和运行时入口 | 换代前不可复用 | `experimental/registry.md`、`include/service/experimental/registry_api.h`、`registry_runtime.h` |
| `package.registry-child-bootstrap` | 实验包格式1 | `ZERO_EXPERIMENTAL_REGISTRY_CHILD_*` | 子进程启动块魔数`0x5a524342`、版本`1`和角色`1..8` | 换代前不可复用；与精确软件包摘要共同绑定 | `include/service/experimental/registry_actor.h` |
| `protocol.registry` | 实验协议纪元1 | `ZERO_EXPERIMENTAL_REGISTRY_PROTOCOL_EPOCH`、`REGISTRY_OK..INTERNAL_ERROR`、`REGISTRY_PUBLICATION_*`、`REGISTRY_EVENT_*` | 结果`0..10`、发布状态`0..3`、事件`1..3`及发布/连接/观察/重新扫描/会话/监督语义；`REGISTRY_DISPATCH_*`是内部事务状态，不属于协议 | 换代前不可复用 | `experimental/registry.md`、`include/service/experimental/registry_protocol.h`、`registry.h` |
| `service.serial-tx-wire` | 实验Wire V1 | `ZERO_EXPERIMENTAL_SERIAL_TX_V1_*` | 魔数`0x5854535a`、版本`1`、操作码`1`、最大载荷`16`字节 | 无稳定基线；修改前仍须审计 | `include/service/experimental/serial.h` |
| `schema.native-image-wire` | 实验Wire V1 | `ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_*` | 魔数`0x56494e5a`、版本`1`、头/段记录大小`40/40`、最大段数`8`、保护值`1/3/5`及字段布局；解析器显式映射到API值 | 无稳定基线；修改前仍须审计 | `experimental/native-image.md`、`include/zero/experimental/native_image.h` |
| `schema.registry-wire` | 实验Wire V1 | `ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_*` | 魔数`0x5a524547`；协议/描述符版本`1`；操作码`1..11`；状态`0..10`；事件类型`1..3`；监视标志`1`；名称/属性/内联/描述符/结果上限`96/8/24/32/256/4096/5632`；快照记录步长`192`及公开布局 | 无稳定基线；修改前仍须审计 | `experimental/registry.md`、`include/zero/experimental/registry_wire.h` |
| `native.low-core-current` | 当前实验分配 | `SYSCALL_ABI_VERSION`、`SYSCALL_DESCRIPTOR_MAX_SIZE`、`SYSCALL_*`、`SYSCALL_E*`、`ZERO_ABI_OBJECT_MEMORY_OBJECT`、`CAP_RIGHT_*` | ABI版本`1`、descriptor上限`4096`；系统调用`0 DEBUG_WRITE`、`1 THREAD_YIELD`、`2 THREAD_EXIT`、`3 PROCESS_EXIT`、`4 CAP_CLOSE`、`5 CAP_DUPLICATE`、`6 CAP_REVOKE`、`7 MEMORY_CREATE`、`8 MEMORY_MAP`、`15 MEMORY_UNMAP`、`16 MEMORY_PROTECT`、`17 MEMORY_SEAL`、`18 CAP_DERIVE`、`19 CAP_MOVE`、`38 CLOCK_MONOTONIC`；errno `EPERM=1`、`ENOENT=2`、`ESRCH=3`、`EIO=5`、`E2BIG=7`、`EBADF=9`、`EAGAIN=11`、`ENOMEM=12`、`EFAULT=14`、`EBUSY=16`、`EEXIST=17`、`ENODEV=19`、`EINVAL=22`、`ENOSPC=28`、`EPIPE=32`、`ERANGE=34`、`EDEADLK=35`、`ENOSYS=38`、`ELOOP=40`、`EOVERFLOW=75`、`EMSGSIZE=90`、`EPROTONOSUPPORT=93`、`ENOTSUP=95`、`ETIMEDOUT=110`、`EALREADY=114`、`EINPROGRESS=115`、`ESTALE=116`、`EDQUOT=122`、`ECANCELED=125`、`EKEYREVOKED=128`；对象`1 MEMORY_OBJECT`；对象局部权限位`0..6` | 当前有效但没有稳定分叉；改变、复用或重解释前必须按当前生命周期审计 | `include/zero/abi.h`、分派器 |
| `native.low-core-history` | 历史实验分配 | 历史`SYSCALL_*` | 系统调用`9..14`、`20..37`、`39` | 永久占位；当前分派器不得实现或复用 | `checkpoints/phase3-v1.md`、`phase4-v1.md` |

- 上述最小gate按以下代码实例化：`I`=身份/纪元entry-commit-use，`P`=配额预留/状态转换/消耗释放，`Q`=签发者/query连续序列及披露撤销，
  `M`=迁移/退役/历史段，`F`=支持/fence及启动/加载/连接，`W`=`WITHDRAWAL_FROZEN`及危险直接作用。每个代码精确引用本节前述同名最小
  gate行；`NONE`不是省略，而是当前无该类持久状态且对应entry gate拒绝凭空创建。当前责任域闭集如下，新增索引行必须在同一提交增加本表行：

| 责任域 | `I` | `P` | `Q` | `M` | `F` | `W` |
|---|---|---|---|---|---|---|
| 原生ABI/服务协议稳定基线登记 | `I` | `P` | `NONE`（无稳定query domain） | `M` | `F` | `NONE`（无撤回事务） |
| 线格式/持久数据格式稳定基线登记 | `I` | `P` | `NONE`（无稳定query domain） | `M` | `F` | `NONE`（无直接作用） |
| 外部兼容配置档稳定基线登记 | `I` | `P` | `NONE`（无稳定query domain） | `M` | `F` | `NONE`（无直接作用） |
| 历史稳定基线登记 | `I` | `P` | `NONE`（无活动query domain） | `M` | `F` | `W` |
| `native.device` | `I` | `P` | `Q` | `M` | `F` | `W` |
| `native.construction` | `I` | `P` | `Q` | `M` | `F` | `NONE`（无MMIO/PIO/DMA/IRQ直接作用） |
| `native.wait`/`native.waitset` | `I` | `P` | `Q` | `M` | `NONE`（无发布配置档） | `NONE`（无危险直接作用） |
| `native.memory-slice` | `I` | `P` | `Q` | `M` | `NONE`（无发布配置档） | `NONE`（无危险直接作用） |
| `native.endpoint` | `I` | `P` | `Q` | `M` | `F` | `NONE`（无危险直接作用） |
| `native.call-completion` | `I` | `P` | `Q` | `M` | `F` | `NONE`（无危险直接作用） |
| `native.native-image` | `I` | `P` | `NONE`（解析结果随操作提交） | `M` | `F` | `NONE`（无危险直接作用） |
| `service.spawn` | `I` | `P` | `Q` | `M` | `F` | `NONE`（无危险直接作用） |
| `package.spawn-runtime-internal` | `NONE`（无独立接口身份） | `P` | `Q` | `M` | `F` | `NONE`（无危险直接作用） |
| `service.registry-api` | `I` | `P` | `Q` | `M` | `F` | `NONE`（无危险直接作用） |
| `package.registry-child-bootstrap` | `I` | `P` | `Q` | `M` | `F` | `NONE`（无危险直接作用） |
| `protocol.registry` | `I` | `P` | `Q` | `M` | `F` | `NONE`（无危险直接作用） |
| `service.serial-tx-wire` | `I` | `P` | `NONE`（无持久query domain） | `M` | `NONE`（同包格式） | `NONE`（无危险直接作用） |
| `schema.native-image-wire` | `I` | `P` | `NONE`（无持久query domain） | `M` | `F` | `NONE`（无危险直接作用） |
| `schema.registry-wire` | `I` | `P` | `NONE`（查询绑定API/协议域） | `M` | `F` | `NONE`（无危险直接作用） |
| `native.low-core-current` | `I` | `P` | `Q` | `M` | `F` | `NONE`（危险作用由Device域控制） |
| `native.low-core-history` | `I`（只允许墓碑验证） | `P` | `NONE`（无活动query domain） | `M` | `NONE`（分派拒绝） | `NONE`（无活动作用） |

- `linux-*`/`windows-*`只是未分配的规划名称，不是兼容配置档身份。首次建立稳定配置档必须分配新的类型化身份和签发者并增加本表记录。
- 实验`Process`在首线程前消费KARCH-007验证器请求、内核签发的一次性已验证启动授权。软件包责任主体声明可执行映像、运行时、静态模块
  和允许动态装入模块的有界直接依赖；项目配额修订和软件包责任域清单冻结闭包节点/边/深度/编码字节及解析/验证工作单位的非零上限。
  “使用”覆盖封印配置下静态链接、启动或任一允许动态模块/功能分支可能到达的契约。构建/发布事务解析
  原生ABI、运行时API和服务协议的传递闭包并封印到ABI清单。只有选定配置证明不可达且不属于允许动态模块的区域才不登记；不同功能选择形成
  不同清单和启动授权。闭包外模块装入或首次使用未声明契约确定拒绝且不产生作用。每项按类别精确选择实验身份/接口纪元/契约摘要，或稳定身份/签发者/不可变
  目录版本标签/契约摘要；循环或任一维度超限时在签发启动授权前中止并释放预留。入口、会话、对象和操作固定该绑定，不允许缺省、“最近版本”协商、跨基线复用或从稳定基线回退到实验纪元。
  线格式/持久格式绑定由对应操作、会话或数据记录承担，兼容配置档完整发布闭包由应用前缀清单承担。
- 破坏性换代审计绑定本索引和分配清单修订、旧/新契约摘要、发布/持久数据责任主体证明及换代操作；审计提交到切换或中止期间封锁新
  承诺。KARCH-003对应业务authority的唯一canonical owner在业务准入线性化点验证source authority identity/incarnation、目标操作、允许披露
  字段和恢复委托，并把query issuance authorization、连续序列、查询槽、query capability安装槽和`PENDING`写入同一准入事务。类型化query issuer只能按该不可变授权
  在业务不可逆commit前把签名凭据写入caller-owned事务槽；业务authority owner只提交授权，capability/authority domain唯一owner按授权建立
  有界prepared install branch并安装衰减后的query capability；业务operation canonical owner是唯一最终协调/恢复记录owner，原子消费两者并记录
  提交或中止，capability owner只恢复/提交/回滚同一branch。签名凭据/locator只是定位证明，不是KARCH-003业务
  authority或query capability；任一owner、能力安装或写槽失败时事务中止并结算branch。最终commit原子发布业务准入、稳定query locator/凭据和已安装能力，之后不依赖issuer或可失败交付。旧关系达到终止结果或隔离后，独立、冻结期限/费用的
  query revoke domain中的查询凭据、结果和
  有界防重放摘要转交故障域外纪元中立责任主体后，才发布新纪元并删除旧执行面。执行authority/签发者撤销不删除已承诺查询路径；期限到达、
  调用方持有的独立query revoke控制或结果过期可以终止它；查询存储只拥有持久提交、保管、恢复和按凭据披露的权限，不自动取得业务结果
  读取权；后继只能在同一query domain中通过预授权委托或查询能力move/derive取得。`PENDING`占用预留有限槽并须在换代完成前转为终止或`ISOLATED`，不能到期或永久悬挂；
  终止详细载荷到期后返回粗粒度终态`RESULT_EXPIRED`，调用方不得按原操作重试，必须重新发现契约和资源。每个有界活动查询域由登记责任
  主体分配不回绕纪元和严格连续的单调操作序列；准入原子提交下一序列、查询槽和`PENDING`，禁止稀疏或脱离槽位预分配。退役高水位和
  有界在途例外集因此能证明身份曾签发并已过期。查询域退役后并入责任域不可变历史段根，在线只保留有界活动域目录、当前段根和最近未封段摘要，不永久保存逐操作墓碑
  或逐退役签发者状态。
- 每个实验ABI/服务/数据换代清单冻结旧纪元操作、会话、句柄、映射、已建立作用、查询记录、保留工件/读取器和签发者的逐类计数、字节、
  保留窗口、并行数及活动索引枚举/验证/排空/转交/清理工作单位；所有关系准入时登记到有界活动索引。缺失上限、索引不完整或最坏扫描/
  恢复预算不足时不进入排空。
- 稳定分叉包冻结独立稳定身份、来源实验修订、外部职责与可观察语义、公开声明、符合性测试、发布清单、支持规则和安全撤回路径；不冻结
  具体实现。同一基线不得新增编号、字段、功能或结果；此类变化建立新基线。准入必须绑定项目配额修订并同时预留不可变目录、索引delta、
  历史证明、停止支持后永久最小记录，以及全部活动关系进入安全撤回时最坏结算/隔离/结果查询/审计/通知/清理所需的槽、字节和工作预算，
  并预留责任主体的同时支持/测试预算；还必须预留来源实验执行面/软件包/测试与活动关系、全部既有受支持或已公告后继稳定基线、新基线实现/
  独立包/工件/声明/符合性及支持撤回矩阵，以及允许同时进行的独立消费方迁移最大数和双版本/验证/恢复/查询/清理的峰值计数、字节、证明和
  工作。建立分叉不排空来源，不能借普通迁移额度降低峰值；任一额度不足时确定拒绝。
- 稳定基线冻结会话、操作、句柄、映射、MMIO/PIO/DMA/IRQ/设备授权、持久作用、`PENDING`/查询记录及其他受撤回影响关系的逐类活动上限。
  每次关系准入登记到可直接枚举的有界索引，并证明剩余撤回额度仍覆盖达到上限时的结算/containment/查询/审计/清理，否则拒绝。
- 建立稳定分叉只并行登记新身份、独立编号、契约和支持责任，不关闭来源实验纪元或受支持稳定基线。消费方迁移是独立显式事务；只有实验
  接口纪元破坏性换代才在审计、封锁、排空和结果转交后替换旧实验执行面。
- 稳定基线的发布支持状态可按预先冻结的规则从`STABLE_SUPPORTED`进入`STABLE_DEPRECATED`和`STABLE_RETIRED`，或经安全复审进入
  `WITHDRAWN_UNSAFE`。状态变化不修改原基线语义，所有旧编码和身份永久占位。安全判定获批后先持久进入`WITHDRAWAL_PREPARED`，占用全部
  已预留撤回容量并关闭新分发/签发者/准入；随后关闭逐次gate并完成MMIO/PIO/DMA/IRQ的硬件containment，无法contain时先进入能证明不再执行
  或发出危险事务的平台安全停止。只有hazard-stop证明进入恢复锚后，第一不可逆线性化点才原子提交`WITHDRAWAL_FROZEN`、推进epoch并撤销旧
  lease；不能先冻结后contain。崩溃只能停在`WITHDRAWAL_PREPARED`并在任何受影响代码/设备重启前继续containment；早期启动必须先读取该锚，
  建立bus-master禁止、IOMMU/IRQ隔离和旧物理页保留，无法建立时平台安全停止，自治DMA也必须列入逐项hazard-stop证明。若平台没有跨warm reset
  硬件fence、固件前可信锚消费级或复位物理停止全部相关DMA的证明，则依赖自治DMA撤回的稳定基线不得在该平台建立。冻结后业务保持不可用但尚不
  发布`WITHDRAWN_UNSAFE`；非危险结算/隔离/结果转交完成后第二线性化点才发布撤回。不能在安全判定后临时申请容量；随后结算
  或隔离既有关系，原因和结果写入故障域外
  纪元中立查询锚后才删除不安全执行面。容量不足时旧基线保持封锁和不可用，并按冻结的域级或系统级失败策略升级，不能重新开放或按
  普通迁移规则“保持旧版本”；责任主体死亡不改变该决定。
- 每个稳定基线建立时指定故障域外规范撤回fence owner、不回绕fence epoch，并枚举withdrawal-affected commit和持续使用/分派类别及其
  事实域权威gate。各事实域保留自己的唯一业务sink，但全部受影响sink、既有操作及已授予MMIO/PIO/DMA/IRQ/设备执行权服从同一epoch；逐次
  入口在线性化点重验lease，直接数据面必须在提交`WITHDRAWAL_FROZEN`前完成页表/TLB、I/O权限、IOMMU/总线主控/中断containment或平台安全
  停止。纯只读且撤回后仍安全的查询和不相关事实域不经过该fence。冻结提交后旧epoch不能重建作用；准备期间保持安全停止。准备/冻结状态、epoch和containment
  进度进入故障域外恢复锚，owner死亡或重启只能幂等前滚到撤回，不能回滚/开放/重复收费；失联时受影响sink/use gate只能fail closed。类别
  遗漏或无法证明统一fence使稳定分叉准入失败。
- 实验持久数据仍禁止；一旦需要跨升级或独立生产方读取，从指定实验格式建立独立稳定基线。迁移由唯一可封锁迁移域持有持久决策/
  查询记录和命名空间/路由唯一提交点；提交前可回退，提交后只前滚，责任主体死亡由故障域外恢复主体继续同一结果。
- `EXPERIMENTAL_PROFILE`不会原地变成受支持配置档。稳定配置档从精确实验修订建立新身份，其发布支持状态可按预先冻结规则进入
  `SUPPORTED_PROFILE`、`DEPRECATED_PROFILE`、`RETIRED_PROFILE`或`WITHDRAWN_UNSAFE`；具体实现可以替换，但必须保持基线行为。
- 项目配额修订和配置档/应用前缀责任域清单必须冻结配置档职责/接口条目和字节、依赖节点/边/深度/字节、前缀条目/总字节、特例规则/参数/
  目标/逐规则字节、暂存参与者、可变数据集、源/目标/同时暂存/事务总复制验证字节、源/目标工件、保留旧运行时/读取器/Provider、路由/权限
  元数据、查询记录和排空峰值活动字节、旧Process/Session关系、并行迁移数，以及解析、摘要验证、排序比较、复制/验证、写入者排空、
  回退/恢复/清理工作单位的非零上限。完整事务在任何暂存/封锁/复制前按最坏输入和恢复路径原子预留；缺失、超限或失败不产生准备状态。
- 配置档构建工件查询的每种状态都由责任主体签发并绑定查询授权、稳定身份、单调支持/fence epoch、状态、签发/到期时间和nonce；旧epoch、
  过期或签名不符拒绝。`AVAILABLE`还绑定精确目录/发布实例/依赖和取得条件，应用前缀commit时向fence owner重验，撤回冻结使缓存结果失效。
