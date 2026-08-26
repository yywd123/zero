# 日志、Trace、Audit 与 Panic

KARCH-010同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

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

### KARCH-012 ABI结果与内部诊断同步规则

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-26 KARCH-012 FINAL CONFIRMATION`

- Userspace Kernel ABI测试的规范结果由public ABI和独立typed completion contract拥有。Fatal/terminal dump、kernel ring、panic stack、private
  symbol/source line和private layout只提供内部诊断，不属于userspace ABI，也不能单独形成ABI PASS/FAIL。
- Typed completion与internal dump可以共用有界terminal transport和基础记录词法，但必须拥有独立schema owner、semantic-result owner、identity、
  parser condition及verdict owner。停止CPU、冻结reason/profile和写入terminal sink仍由KARCH-010唯一terminal owner负责；Host同时收集两者时
  先按各自contract验证，不得从dump marker、缺失section或离线符号化结果推导completion。
- 同一Kernel ABI identity的可观察语义不因Debug/Release或其他构建类型变化。只有启动时认证的diagnostic profile控制字段allowlist和披露
  authority；构建差异只能影响该profile已允许的optional诊断是否可用、完整或可符号化，不能改变ABI结果、补造PASS或把缺少dump解释为ABI失败。
- Kernel/architecture integration仍可使用隔离的内部semantic result和诊断section验证Kernel私有危险窗口，但这些schema、runner和parser不得进入
  userspace Kernel ABI contract或production closure。

## Exit/Fault Records

- process/thread final record使用 size/version前缀。
- primary reason由首次 DYING transition确定，secondary events作为flags/audit。
- record随 kobject strong lifetime可读；observability service可保留有界摘要，但摘要不授予authority。

## KARCH-010证据平面同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- KARCH-010最终确认时，以带issuer/type的逻辑服务、Deployment、Process/Provider、READY、Publication、Session和Registry namespace
  incarnation取代统一`service generation`。旧字段只作为`legacy composite projection`按原schema读取，不能参与新鲜度、授权或跨重启join。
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
- KARCH-010最终确认后的执行顺序是Terminal入口先capture本CPU最小现场，再由共同仲裁记录冻结owner/profile/reason/diagnostic授权；
  organic fatal在reason冻结前优先于
  diagnostic，targeted stop NMI不竞争owner。顺序为envelope/primary、ownership与CPU capture/ACK、正确性phase、outstanding
  mandatory-audit sequence/range/chain与collector ACK摘要、ring、optional sections。
  Guest end marker是best-effort，transport耗尽由host receipt表达。只有认证
  profile允许raw地址/寄存器；默认production优先image-relative位置且不输出密钥、capability、任意用户内存或稳定硬件唯一标识。
- Diagnostic NMI必须消费认证模式预装的一次性terminal授权，只能产生诊断/不完整/失败。Host intent后出现的completion不得成为guest
  PASS；QMP接受、GDB、partial dump和自由文本marker都不是guest completion或attestation。
- Terminal correctness摘要至少声明未持久化mandatory-audit sequence/range/chain和collector ACK边界；预算不足可截断具体record，不能
  冒充全部audit已持久化。
