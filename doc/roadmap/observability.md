# 日志、Trace、Audit 与 Panic

## Identity

状态：`CONFIRMED`

- 每个 kobject具有稳定 64-bit debug ID，仅用于诊断，不可升级或授权。
- PID/TID只用于用户发现和展示。
- capability generation、device claim generation、service generation必须在记录中明确区分。
- 普通日志默认不输出 raw kernel pointer；panic诊断如需输出必须明确标记。
- 测试boot dump使用独立versioned record，区分backend声明配置和guest实际枚举配置；它是诊断/证据identity，
  不是capability identity或可信attestation。
- SMBIOS UUID、主板/机箱序列号、MAC地址等稳定唯一标识默认不进入公开日志。需要区分同型号实体机时使用本地machine label
  或带项目salt的hash，并保持原值不离开受控测试记录。

## Kernel Log

- 使用 per-CPU bounded ring buffer，写入路径不无界分配。
- record包含 monotonic timestamp、CPU、severity、subsystem/event ID、相关 debug IDs和有界 payload。
- buffer满时丢弃低优先级记录并累计 dropped count，不能阻塞 IRQ/NMI。
- capability值、完整用户指针、内存内容和密钥默认不输出。
- firmware、SMBIOS、ACPI和PCI文本/标识都按不可信输入处理：限长、过滤控制字符、使用有界record，并显式报告截断或解析失败。
- `printk()`只向kernel diagnostic ring提交记录，不同步调用UART、framebuffer或其他普通
  输出后端。内核不维护console registry、动态publisher或日志后端生命周期。
- 受限`SYSCALL_DEBUG_WRITE`只把有界用户诊断记录写入同一ring，必须标记用户来源和
  process/audit identity；它不直接或间接访问COM1，也不是普通应用日志API。
- `SYSCALL_DEBUG_WRITE`仅是用户态 observability/bootstrap 尚未独立前的临时受限 seam，不是长期
  kernel logging primitive。待 observability service 可独立启动、调试并发布自身日志后删除该
  syscall及其bootstrap授权传播；普通用户日志只走用户态IPC，kernel ring只接收kernel-owned
  diagnostic records。
- 内核通过attenuated kernel-log-read capability提供按单调sequence读取的有界接口；
  reader落后时必须报告gap/overwrite count。内核不为每个reader保存订阅状态，也不因
  reader或服务死亡阻塞、回压或改变写入路径。
- ring 3 observability service负责收集、格式化、持久化和按配置发布kernel records。
  普通用户态日志通过IPC进入用户态日志服务，不绕入kernel ring。
- 串口发布必须先由用户态device manager拉起UART driver并发布serial service；日志服务
  再按配置选择serial、file、network或无发布后端。COM1不是普通kernel log backend。

## Trace 与 Audit

- trace默认关闭或按 subsystem采样，不作为正确性依赖。
- debug grant/write/patch、device claim/revoke、root authority delegation等敏感 audit event由内核生成，用户服务不能伪造。
- syscall interception attach、rights grant、rewrite/emulate/deny、timeout、server death和detach属于敏感
  audit event；默认record只保存identity、action和result，不记录完整register参数或用户内存内容。
- syscall、IPC、fault、process exit和service restart通过 debug ID/generation关联。
- process exit还必须记录 lifetime-scope cascade 的 root identity、generation、受影响 descendants
  数量和是否存在未收敛 cleanup debt；普通 child 不得因 parent 退出而静默存活。
- audit记录 grant、renew、expire、revoke、detach和失败结果。

## Terminal Dump

- 所有build都保留x86 COM1 terminal dump能力，但正常运行期间内核不访问或拥有COM1。
- `panic`、未处理CPL0 exception、nested fatal、integration `pass`和integration首个`fail`
  都是typed terminal reason；它们通过同一不可返回的terminal owner路径停止系统并导出证据，
  只有reason和对应primary section不同。
- 每个terminal入口先提交本CPU最小静态现场，再由共同仲裁记录原子冻结唯一owner、披露profile和reason；targeted stop不竞争owner，organic fatal
  在reason冻结前优先于diagnostic candidate。
- owner冻结后停止其他已启动CPU；远端NMI只保存一次性最小现场、发布ACK并停止，不写串口。只有进入不可恢复且绝不返回用户态的terminal
  state后，唯一owner才能mask UART IRQ、直接重新初始化并终态接管COM1。
- primary dump必须最先输出format version、exact build ID、loaded image base、CPU/APIC ID、
  entry reason、exception vector/error、CR2、通用寄存器、RIP/RSP/RBP/RFLAGS和有界stack trace。
  stack unwind只接受canonical、对齐、单调且位于已知kernel/IST stack范围内的frame，并有
  固定深度和跨度上限；任何检查失败立即结束trace。
- 符号解析不进入fatal path。dump输出原始地址和image-relative offset，使用exact build ID
  对应的未剥离ELF离线符号化。
- primary dump及terminal ownership/CPU capture/ACK证明完成后，owner尽可能导出当前bounded kernel ring中全部可用字节，包括record
  sequence和overwrite/drop摘要；ring读取必须lock-free或使用fatal-safe snapshot，遇到未commit、
  越界或损坏record立即截断该section。容量不足时不为保留某个marker而继续运行；后续日志不
  具有已证明的因果价值。随后才可best-effort尝试其他CPU现场、scheduler、页表、
  allocator或模块摘要。每个secondary section独立、有界、可跳过，不能阻止最终halt。
- panic路径不依赖普通allocator、scheduler、用户服务、设备栈、日志锁或对象遍历。COM1
  永久busy或不存在时有界放弃输出并继续terminal halt。
- integration mode只有在terminal dump尝试完成后才写typed debug-exit code；普通boot进入
  明确halt/reboot policy。terminal seizure不可撤销，不恢复调度或用户态。测试失败必须在
  首个失败点进入`test-fail` terminal reason，不继续执行可能被前置故障污染的后续测试。
- Fatal dump使用versioned envelope，但envelope版本不替代模块版本。panic/exception/IST、
  stack、CPU stop、kernel ring、test result和后续module summary都必须在自身record中携带独立schema
  identity与version；新增或升级一个section不能迫使其他section同步升级。Host parser按模块
  分别检查唯一begin/end、版本和有界字段，未知可选section可以保留原始证据但不能冒充已解析。

### ABI结果与内部诊断边界

- Userspace Kernel ABI测试的规范结果由public ABI和独立typed completion contract拥有。Fatal/terminal dump、kernel ring、panic stack、private
  symbol/source line和private layout只提供内部诊断，不属于userspace ABI，也不能单独形成ABI PASS/FAIL。
- Typed completion与internal dump可以共用有界terminal transport和基础记录词法，但必须拥有独立schema owner、semantic-result owner、identity、
  parser condition及verdict owner。停止CPU、冻结reason/profile和写入terminal sink仍由唯一terminal owner负责；Host同时收集两者时
  先按各自contract验证，不得从dump marker、缺失section或离线符号化结果推导completion。
- 同一Kernel ABI identity的可观察语义不因Debug/Release或其他构建类型变化。只有启动时来源明确、权限有界的diagnostic profile控制字段allowlist和披露
  authority；构建差异只能影响该profile已允许的optional诊断是否可用、完整或可符号化，不能改变ABI结果、补造PASS或把缺少dump解释为ABI失败。
- Kernel/architecture integration仍可使用隔离的内部semantic result和诊断section验证Kernel私有危险窗口，但这些schema、runner和parser不得进入
  userspace Kernel ABI contract或production closure。

## Exit/Fault Records

- process/thread final record使用 size/version前缀。
- primary reason由首次 DYING transition确定，secondary events作为flags/audit。
- record随 kobject strong lifetime可读；observability service可保留有界摘要，但摘要不授予authority。

## Termination Report

状态：`PROPOSED; MAINTAINER CONFIRMATION REQUIRED BEFORE IMPLEMENTATION`

KARCH-012已确认root main thread终止后的全局terminal与有界事实报告义务；本节只保留待实验验证的报告机制候选。
唯一root身份来自Kernel实际创建的初始process/thread，不要求root-policy签发或launch authorization。
以下buffer、前缀、writer与冻结方案不是已确认ABI；首个真实退出实验前不promote、不实现。
下一片只准备Kernel最小终止事实，不创建本节object：精确候选由`../implementation/silent-boot-diagnostics.md`的
`## Root终态最小事实schema候选`拥有，并发候选由`../implementation/concurrency.md`拥有。Main事实与stop事实必须独立；
既有有界stop不足不证明全机冻结，也不能用来读取尚未证明冻结的用户报告。Required报告缺失或stop证明不足时，
消费者只能ERROR/INCOMPLETE；本片不把尚未交付的自述报告义务写成完成。

本节一句话：让root在退出转换时把自己的结论写进Kernel给的一块有界缓冲；Kernel只装信封并原样带出，不解释内容，
也不据它做任何authority决定。今天这一格是Kernel源码内的静态字面量，root没有任何提交typed结果的手段，
异常退出的证据反而比正常退出更少。

当前production terminal completion携带的记录内容由Kernel源码内的静态字面量决定：acceptance completion固定提交
`assertion=ready authority=committed status=pass`，internal integration completion同样由Kernel侧写死
`test_result=pass|fail`。因此root process无法提交任何typed结果——干净退出只产生固定断言，异常退出只有panic errno，
失败路径反而比成功路径携带更少证据。本节提出由实际bootstrap root在终止转换上提交的有界报告记录，
使typed completion取得userspace侧semantic-result owner，而不引入新的logging通道、syscall或authority。

### Owner与identity

- 报告记录的唯一writer候选是Kernel实际创建的bootstrap root process。这个边界由缺少capability entry在
  机制上强制，不依赖约定：只有root能写入，且只有root能在终止转换上触发读取。
- 本候选只为初始root提供报告入口，生命周期触发是其main thread终止，不是任意线程退出。service或child的
  死亡不产生terminal evidence，其结果必须经endpoint交给root并由root合成。
- 记录的唯一reader是Kernel terminal owner，读取发生在root终止转换的线性化点上，且仅一次。
- 记录是evidence，不是authority：Kernel不据其授予、扩大、衰减或撤销任何capability、rights、effect或resource
  disposition，也不改变terminal reason、envelope分类或停止语义。
- Kernel只拥有transport与envelope。记录内容的schema、semantic result和verdict分别属于记录producer、所声称协议的
  semantic-result owner和host parser，见`## Terminal Dump`的`### ABI结果与内部诊断边界`。

### 机制

- Kernel在bootstrap时为root创建并持有唯一一个bounded report object，并把它映射进root的地址空间。
- Kernel不为该object安装capability entry：root可写，但不能命名、转交、复制或把它映射进其他process。
- object容量在bootstrap时确定并属于固定启动描述；记录长度不得超过该容量。
- 记录前缀只有`size`，在内容之后以release语义最后写入，Kernel以acquire语义读取。本契约不复制process/thread final
  record的`size/version`约定：那个version属于Kernel拥有的record，而本记录的格式身份已由envelope的section名承载，
  内容自身的版本（如有）留在payload内由host解释。
- Kernel只校验一个事实：`size`非零且不超过object容量。Kernel不解析其后的内容，也不判断其well-formedness；
  格式合法性、字段集合和语义解释由host parser负责。
- root侧report writer保持无状态；其可写缓冲只能来自Kernel提供的object或root自己的stack。
- 报告不能用`## Kernel Log`的byte ring或受限write seam替代：ring是有界可覆盖结构，record可能被drop或overwrite，
  无法保证root的最终断言被送达；而受限write seam按`## Kernel Log`的既定条件将要删除。报告需要一个不会被drop的
  专属槽位，这是它独立成section的唯一理由。
- 报告内容保持自由文本，以与byte ring相同的原始字节方式导出。前缀之外的字节只做原样搬运：Kernel不解析、不格式化、
  不校验其词法。其结构与语义由写入方与reader之间的约定承担，不属于本契约；本契约只冻结前缀、容量和提交点。

### 提交边界与失败语义

- 读取候选绑定初始main thread终止事实冻结之后、唯一system terminal提交之前；具体跨CPU冻结协议仍待实验与复审。
  正常退出与异常终止均提交事实，不把root异常固定解释为Kernel panic，也不由Kernel判业务失败。
- 提交点不等待descendant终止或cleanup收敛：terminal completion在root自身的首次退出线性化中提交，不由子树终止或
  reap完成度决定。报告因此是root退出前的断言，不是事后勘验：它只能陈述root在退出时已经确认的事实，不能声称
  terminate、revoke、cascade或reap的最终结果。
- 报告在初始main thread终止所触发的全局terminal路径中被冻结为不可写，此后不再变化；读取只能发生在冻结之后。
  必须证明其他CPU与root其他线程不能继续写入后才读取；无法证明冻结时报告按“不存在”处理，不阻止最终停止。
- 因此撕裂只能来自冻结之前已经完成的写入。Kernel不与root的其他thread同步，冻结保证的是“冻结后不再变化”，
  不保证“冻结时内容自洽”；内容不自洽时由host parser拒绝。这是有界失败，不改变completion分类，也不构成安全边界。
- `size`必须以object容量为界校验。Kernel按`object->pages[]`取页，越界的`size`会变成静默的内核数组越界读，
  并可能把非PFN值送进direct map——在终态路径上触发二次fault或在dump中带出无关物理页。这条界不是为了限制writer，
  而是Kernel自身取页的唯一安全前提。
- root未写入`size`，或该object不存在时，Kernel视为“无报告”并继续terminal处理；报告缺失不改变completion分类或PASS/FAIL。
- Kernel不对报告内容做完整性判断。内容损坏、截断或不合语法时由host parser拒绝该section，Kernel仍按既有分类提交
  terminal信封。
- 报告读取不得调用allocator、scheduler、userspace service、设备driver或日志锁，也不得阻止terminal halt。

### 披露边界

- 本节不是新的披露通道。Kernel从不读取root以外的用户内存，也不在报告上披露自身机制以外的Kernel状态；报告只承载
  root自己选择声明的断言。
- 记录必须经与其余section相同的evidence builder发布，并在envelope中显式标记其userspace来源，使reader不能把它当作
  Kernel产生的证据。先例是byte ring：自由文本本来就留在该ring，其中已经包含受限write seam写入的用户字节，并随dump
  以原始字节导出。因此userspace撰写的自由文本进入terminal evidence不是新机制；本节只改变它的形态——从可覆盖的共享
  ring变为root专属、不可drop的一个槽位。
- 报告不扩展authority，也不改变任何披露profile的既有规则。实际初始root是本报告producer，child和service的
  结果必须经endpoint交给root并由root合成；把root当作他人内容的转发管道，会使该section变成其writer并未撰写的披露通道。
- 记录内容不得携带需要解析的引用。handle数值、用户或内核vaddr、PID/TID，以及没有绑定source、owner和适用identity的
  generation都不得进入记录：它们只帮助定位，不能重建capability或证明当前occupant。
- 容量、写入和读取次数由机制限定为一次。任何“运行中持续写入”的用法不属于本节，属于`## Kernel Log`与observability service。

### 非目标

- 本节不是userspace observability service、attenuated kernel-log-read或`SYSCALL_DEBUG_WRITE`的替代或前置，也不改变
  `## Kernel Log`中删除该seam的条件。
- 本节不建立通用logging bus，不改变`printk()`和kernel ring的owner，不新增syscall。
- 本节不改变process exit、cleanup、reap或Supervisor语义，也不为root之外的process建立报告入口。

### 下层Owner与重评条件

- 精确前缀编码、object容量、固定启动描述中的字段位置和envelope section名在实现前分别由`../abi/`和
  `../implementation/silent-boot-diagnostics.md`冻结。
- 报告内容的词法不由本契约冻结：它保持自由文本，由写入方与reader的约定解释；本契约只冻结前缀、容量和提交点。
- 只有出现无法由实际初始root提交、又必须进入terminal evidence的结果时，才重评writer边界。
- 只有一次读取与固定容量无法表达必要证据时，才重评记录的形态。“运行中也要能带出文本”“减少userspace步骤”或
  “替代observability”都不构成理由。

## Evidence Authority与披露边界

- Evidence identity使用带issuer/type的逻辑服务、Deployment、Process/Provider、READY、Publication、Session和Registry namespace
  incarnation，不使用统一`service generation`跨层拼接。旧字段只作为`legacy composite projection`按原schema读取，不能参与新鲜度、授权或跨重启join。
- 内核普通诊断使用有界分片/ring并允许显式drop/gap；普通用户日志走用户态IPC。敏感授权、debug写/控、claim/revoke等强制audit
  在操作准入时预留本地真实性record，无法预留则操作不提交或进入预定安全域终态；远端持久化失败不回滚操作。
- 强制audit使用不可覆盖sequence journal，保留到授权collector持久化ACK或boot终态；ACK后保留有界chain/range摘要。Grant预留最终
  revoke/expire及descendant invalidation audit，collector缺失时停止新敏感准入但不能阻止已授权关系关闭。
- Reader capability绑定来源、类别、字段投影、期限和target scope；撤销与下一字段/page披露共同线性化。正确性主记录/墓碑仍由原事实
  所有者保留，observability副本不能替代查询锚。
- Root policy授权分域evidence disclosure manager，manager负责caller policy/字段衰减，内核lease commit sink验证manager、来源/类别、
  target和期限。不存在按服务名称取得的全局reader root；manager replacement不接管旧reader lease。
- Reader grant/delegate/renew/revoke在提交前建立operation identity、查询授权和不可变结果，grant/delegate预留新lease的最终revoke、
  descendant invalidation、结果和强制audit。上述授权
  变更本身进入mandatory audit，但audit不是其查询锚。
- 持久/远端披露以record全有或全无进入reader授权控制的有界sink queue为提交点；已提交item可继续传输，revoke胜出后不得enqueue
  新item，部分网络发送或formatter进度不能冒充提交。
- Terminal evidence只能按启动时来源明确、权限有界的披露profile公开字段；不要求外部认证，bundle自述不能扩大披露authority。默认production优先image-relative位置，不输出密钥、capability、任意用户内存或
  稳定硬件唯一标识；fatal路径不能扩大披露authority。
- Diagnostic snapshot必须消费预装的一次性terminal授权，只能产生诊断、不完整或失败证据。Host intent后出现的completion不得成为guest
  PASS；QMP接受、GDB、partial dump和自由文本marker都不是guest completion或attestation。具体仲裁、输出顺序和transport耗尽条件由
  `doc/implementation/silent-boot-diagnostics.md`定义。
- Terminal correctness摘要至少声明未持久化mandatory-audit sequence/range/chain和collector ACK边界；预算不足可截断具体record，不能
  冒充全部audit已持久化。
