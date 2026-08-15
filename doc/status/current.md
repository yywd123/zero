# Zero 当前实现与迁移状态

本文只记录当前事实，不保留逐轮 review 流水。历史改动由 Git 追溯；可复用的失效模式和
发布前检查规则统一维护在 `doc/engineering/review-standard.md`。

## 当前结论

- Phase 6.0 stage 1已建立非kobject、quota-backed、独立分配和引用计数的internal
  `wait_operation` core。terminal result与signed detail共享单个CAS；participant attach/settle、terminal detach队列、
  scheduler association release和最终storage retire均由`kernel_reap_deferred()`服务，IRQ/持锁路径的last put不直接释放。
- `PROCESS_WAIT`是首个迁移adapter：derived heap operation持有target process、frozen authority、wait token、deadline、
  capability dependency和process source waiter；callback、timeout、token、revoke和thread death竞争同一operation terminal。
  dependency errno存入terminal detail，source callback不再指向syscall stack，新路径不执行reader drain或self-wait。
- Scheduler已提供pointer-based install/block/wake/finish/abandon API，并用`thread->wait_operation`执行每thread单active
  operation约束。operation持有thread strong reference；thread death清除association并以`THREAD_DEATH`竞争terminal，
  scheduler不调用Process-specific cleanup，也不在`sched_lock`内put operation/thread。Finish后association不再提前从thread
  丢失：scheduler显式记录仍存活的syscall frame creator reference，adapter完成最后一次operation访问后调用
  `sched_wait_operation_frame_complete()`；若远端terminate先丢弃frame，thread teardown接管并defer该引用。
- Experimental Endpoint blocking send/receive现已迁移到独立`endpoint_wait_operation`；Endpoint ABI、nonblocking路径、
  send retry/COPY/MOVE和receive EMSGSIZE/copyout retry语义不变。operation拥有endpoint、immutable descriptor snapshot、
  token、deadline及全部send attachment frozen authority/dependency；blocked send不保留prepared capability transaction。
- Endpoint source waiter的operation路径使用callback-held operation ref和participant settlement，不执行reader drain；source
  detach在callback拥有settlement时幂等且非阻塞。thread death由scheduler generic abandon处理，没有Endpoint cleanup hook。
- Phase 6.0 stage 3已把active Experimental Device receipt/control state wait和IRQ blocking wait迁移到独立
  `wait_operation`。derived operation拥有transaction、waited kobject/resource、frozen authority/dependency、token、
  deadline、observed sequence和source participant；object/resource继续限制一个waiter。IRQ callback只retain、settle和
  竞争terminal，不分配、释放或同步drain。thread death只走scheduler generic abandon。
- Phase 6.0 stage 4已完成Futex最终active迁移。derived `futex_wait_operation`拥有address-space operation
  reservation、identity/address/expected、bucket/range节点、token link/reference、deadline和全部quota charge；bucket与
  range共同使用一个source participant，wake/unmap batch持operation reference并且只settle一次。Futex不再reader drain，
  不向syscall stack注册callback，thread death只走scheduler generic abandon。
- 历史Device V1 regression wait曾迁移到独立operation，该lane现已物理退役。Scheduler已删除thread legacy
  registration/generation/token/cleanup字段及全部`sched_wait_*` generation API；active source gate拒绝这些surface重新进入
  `include/`、`src/`或`user/`。
- Phase 6.0 adapter迁移与验收已完成。`PROCESS_WAIT`原始frame的target/authority/token references在阻塞前移交给
  operation，普通返回时移交回来，callback/thread-death终止则由operation release；borrowed construction与正式ownership
  由显式状态区分。association-put reaper清除queued flag后重检deferred puts并CAS requeue，确定性handoff host回归覆盖
  producer/consumer交错。
- `wait_operation_pending()`统计queued及已经pop但仍在处理的实际work item；callback-termination目标测试、iteration边界和
  最终PASS均要求strict wait-domain quiescence后再比较page baseline。focused Process Wait termination profile 30轮为
  `60/60`、pages `133/133`；完整active profile 100轮为`5600/5600`、pages `133/133`。这是Phase 6.0进入
  waitset前的历史阶段证据；后续waitset与call/completion纵切现已完成。
- Phase 6已完成当前计划范围和software/QEMU acceptance，并已生成clean milestone snapshot。Storage/Manifest Bootstrap
  第二阶段已实现：integration Make artifact统一为canonical `x86_64-gcc-qemu-integration` variant，EFI从ESP固定路径读取
  有界experimental manifest，boot environment登记opaque payload resource，guest runtime导入seed、iterations、named injection selection和
  focused profile选择；active与五个focused profile复用同一个kernel hash。首个userspace test payload迁移也已完成：
  `ring3_smoke`不再由kernel `.incbin`，EFI用`EFI_FILE_INFO`从独立只读FAT32 image固定路径读取，manifest绑定固定ID、
  byte length和SHA-256，boot environment登记独立runtime payload physical view。Kernel通过验证后的canonical direct-map view
  把payload作为R-only、整页`NO_WRITE` sealed data mapping交给固定integration-only Ring 3 smoke supervisor；supervisor复用
  production-shared `spawn_transaction`、`supervisor_runtime`和process-wait backend，构造固定单段RX image、派生child domain
  capability并启动/观察/清理smoke child。Kernel不再为runtime payload child创建executable mapping、thread或调用
  `thread_start()`。Payload mutation Gate证明外置payload变化不改变kernel ELF/EFI identity；supervisor ELF导出的完整flat bytes
  在integration kernel/EFI中各精确嵌入一次，production artifact不含该manager或payload。
- Runtime manifest injection已完成named normalization：外部及evidence固定使用`inject=[name,...]`；七个registered injection具有唯一typed ID，Guest保留有序bounded set，Host不再将名称压成mask或反向展开。Scheduler interleaving、phase4 coverage hit与fatal faults为独立domain；receipt保留并重新解析active manifest/payload，逐字段核对seed、iterations、profile、terminal policy、named selection及payload identity。旧phase4 alias、无consumer项目、raw fatal-stop bit和`inject_mask` runtime/evidence字段均已删除。
   该阶段仍不是完整硬盘VFS、block service或production文件加载。Storage主线已确认使用隔离次级ICH9 AHCI作为首个backend，
   当前保留内嵌storage bootstrap传递闭包；长期production不包含`builtin_driver`或任何driver image/segment，独立userspace
   `firmware_service`、`device_manager`和全部driver/provider来自EFI可访问ESP上的bootstrap bundle。EFI由boot environment交接
   opaque resource，kernel只验证handoff边界和受bootstrap policy绑定的system-component identity，再包装为sealed memory_object；
   最小bootstrap verifier先认证并启动`firmware_service`，required graph generation后才开放manager claim orchestration。manager公共路径
   负责后续driver/provider的签名、密钥域、generation、依赖和profile验证，kernel仍是硬件authority唯一issuer。VFS同样留在userspace，
   只管理namespace/mount/open，open后数据面直连backend。
   该bundle transport不替代运行期block/VFS路径，且在独立contract冻结前不改变当前embedded baseline。随后实现GPT+FAT32、strict Ed25519 signed manifest、storage-backed production app、
  VFS/native runtime，并在其后用virtio-blk作为第二backend验证抽象；执行契约见
   `doc/implementation/storage-runtime-mainline.md`。production VT-d deny-all activation与fault readiness契约已冻结，
   实现和验证任务登记在`doc/status/current_todo.md`。
  长期运行的用户态COM2 UART service已完成真实Device consumer闭环。Experimental Waitset epoch 1覆盖Endpoint
  READABLE/完整shape WRITABLE与Process EXITED；Experimental Call epoch 1覆盖submit/receive/reply/completion read/cancel、
  finite deadline和server authority/lifetime terminal。Production init已使用waitset驱动provider Endpoint/Process lifecycle，
  generation 3重启后的live handles在ready marker前完成注册。
- Phase 6收口审查进一步关闭三项生命周期/事务缺陷和一项ABI映射缺陷：Waitset finite deadline现在始终在其
  operation/resource-domain account记账；Call finite deadline先reserve quota/global capacity，在Endpoint acceptance前以
  deadline lock原子确认未过期，commit成功并释放Endpoint/capability锁后才激活timer；Waitset descriptor与records按
  覆盖页合并或分别stabilize，不再要求两个合法输出区域之间的页洞可写。
- 后续基础复查修正了该output实现本身的writer递归问题：descriptor与records现在通过一次multi-range
  stabilization取得单一user-return writer，不再对同一address space连续取得两个writer。当前stabilize仍只是
  mapping-mutation gate，不是page pin或跨段用户可见原子事务。
- Integration harness已完成按production module拆分：`src/integration/tests/<module>.c`各自导出suite，catalog只组合
  suite/profile并用显式ordered names保持历史56项seed重放顺序；x86-64 NASM guest位于
  `src/arch/x86_64/bin/integration/<module>/`。runner依赖platform-neutral environment/backend contract，QEMU
  `isa-debug-exit`只存在于当前唯一具体completion backend；`common_arch.c`保留guest/platform/bootstrap/reclaim适配
  和当前QEMU backend选择。真机、simulator与hosted backend仍是扩展点，不是已实现证据lane。
- 历史Phase 6收口证据：GCC/Clang active host当时均`37/37`；默认SMP4 active QEMU单轮`56/56`、pages`133/133`；
  Release waitset 10轮`60/60`、pages`133/133`；Release call/completion 10轮`20/20`、pages`133/133`；
  active Device `3/3`和Device V1 supplementary regression `5/5`；production Release ready smoke、repository static
  gate和`git diff --check`均PASS。waitset token cancel、source revoke/close和blocked thread death，以及call receive
  publication rollback、reply/completion copy fault和server authority/lifetime death均有定向证据。
- 该历史收口候选额外通过GCC/Clang production build、GCC host `37/37`、repository static Gate，以及Release focused
  Waitset `6/6`和Call/Completion `2/2`，两条lane均pages `133/133`。Deadline host回归覆盖reserve在accept前不可过期、
  accept后按原absolute time触发和pre-accept detach；静态Gate禁止production adapter在finish后绕过frame cleanup。
- 基础生命周期复查又关闭了四类确定性缺陷：远端thread terminate在`sched_lock`外使用pointer wait operation前取得
  临时reference；deadline expire callback不再在deadline core完成`EXPIRING -> DETACHED`前释放嵌入node的participant；
  最后address-space active ref可把零strong-ref、allocation-owned process安全交回既有reaper；publication transaction
  导致reservation set进入`ABORTED`时也会在capability锁外恰好一次投递terminal callback。
- Device基础路径迁移过时语义时，production与当时的Device V1 regression MMIO unmap都以`capability_consume()`原子选出
  唯一winner，不再`lookup -> unmap -> close`；非零grant offset只在manifest detail base中应用一次，MMIO/PIO operation
  不再越过physical registry claim。MMIO map成功或partial rollback后均先完成所有曾发布VA的remote TLB shootdown，
  rollback收集的page-table pages在ACK后才归还allocator。
- Device MMIO map现先准备不可lookup的mapping capability slot，再修改PTE和address-space mapping registry；capability
  postcommit以release原子发布幂等handle。已准入map可以在并发revoke进入`REVOKING`后完成，commit后不再反转为错误返回；
  commit前失败先精确unmap并完成TLB/reclaim，再abort capability reservation。Host fault injection、Active Device `3/3`、
  q35 acceptance及active aggregate `864/864`均通过，pages保持`137/137`；旧V1数字仅为checkpoint历史证据。
- 启动基础审计已完成当前计划范围：early direct map只映射firmware实际present页，完整同属性2 MiB范围使用PMD、部分
  范围使用4 KiB PTE、物理洞保持not-present；AP trampoline在第一次普通C调用前建立CR0/CR4、x87/MXCSR和terminal
  early IDT；fatal NMI/#DF/#MC入口在进入受限C闭包前规范化kernel GS。
- AP trampoline权限生命周期现在显式为`RWX during startup -> RX after all AP ready`。临时GDT、early IDT和
  bootstrap code共享的identity/direct-map leaf在INIT/SIPI及逐核ready期间保持可写；最后一个可用AP ready后，
  BSP清除write、保留execute，并向所有`CPU_STARTED` CPU失效低地址及高半alias TLB entry。
- Scaffold Integration Debug现支持`--accel`、`--cpu`、`--smp`和`--qemu-timeout` typed override；
  显式值进入`run_overrides`、resolved RunSpec identity和rerun argv，非integration runner拒绝覆盖。常用KVM
  预实机组合已合并到`topology` matrix，可按accel、CPU feature和SMP因素过滤。
- 普通xAPIC ICR transaction现在以本CPU IRQ-disable边界覆盖旧pending等待、ICR high/low写入和本次完成等待。硬件IRQ
  unregister后的vector与IRQ entry在本次启动中永久quarantine；从未成功安装route的reservation才允许cancel回收，避免
  LAPIC IRR/ISR中的旧delivery跨epoch命中新handler。动态vector容量耗尽明确返回`-ENOSPC`。
- EFI self-relocator使用linker导出的image/dynamic bounds有界扫描`DT_NULL`，验证RELA source和每个destination均位于
  loaded image内，首轮重定位后再与Loaded Image protocol的base/size交叉检查。GCC与Clang的正常启动及ImageBase=0
  relocation runtime均有SMP4 QEMU证据。
- 默认production init profile现为`generic`，artifact不包含Experimental Device Catalog、COM2/VGA marker或child payload；
  `device-acceptance`是独立构建/运行personality，继续验证Catalog、COM2 PIO/IRQ和Bochs VGA MMIO claim lifecycle。profile已
  编入`OBJ_VARIANT`、config stamp、artifact checker和production smoke合同。
- waitset blocked thread death测试发现并关闭了真实lookup-reference泄漏：blocking syscall将lookup owner交给
  wait operation context，正常返回与thread death共用释放路径。后续UART U1、wait token release竞态修复及日志可靠性
  收口已绑定clean commit `e5c06cd83b516e951dc810668a97d4ffa6d87f87`，manifest位于同名
  `milestone-snapshots/`目录。
- 正常`printk`输出现在按逻辑行添加固定宽度的启动后单调时间戳`[    0.000000] `；同一未换行逻辑行的
  多次调用不会重复插入前缀，多行调用则逐行标记。`debug_msg`不再隐式追加换行，与`printk`语义一致，调用方
  必须显式提供`\n`。QEMU runner只在completion和skip行解析前剥离严格时间戳前缀，marker唯一性和字段检查不变。
- 历史early serial console曾在端口完成loopback验证并注册后可靠等待每个字节的THRE，不再因host调度延迟在行中间
  静默截断；该正常运行期路径现属于待删除债务。panic/fatal emergency serial仍按整条记录共享固定预算，保持异常路径
  的总执行时间有界。
- QEMU integration以直接`file` chardev作为唯一权威COM1 sink，退出并确认文件稳定后再回放到host终端；不再依赖
  `stdio` chardev的`logfile`镜像，避免退出边界的尾字节重复或丢失污染completion解析。
- production ready smoke同样使用唯一`file` chardev；独立acceptance-completion artifact只在最后ready
  assertion后正常零状态退出，kernel输出typed terminal envelope，Scaffold从decoded ring执行时间戳无关的
  exact marker校验。generic与device-acceptance profile隔离不变；QEMU machine统一使用q35。
- 上述console注册、同步COM1输出和正常启动期串口初始化已删除；live serial marker oracle也已删除，marker只作为
  retained ring中的断言证据，不再承担completion协议。
  已确认目标见`doc/roadmap/principles.md`和`doc/roadmap/observability.md`：删除kernel console，
  `printk`/受限`DEBUG_WRITE`只写kernel ring；正常串口发布由用户态UART与observability service负责；
  COM1只在不可恢复终态由唯一fatal owner停止其他CPU后，在panic/fatal路径重新初始化并接管，用于所有build的primary/secondary dump。
- 因正常COM1输出已删除，shipping production init会按设计常驻，不能以host观察不到ready marker推断kernel hang；此前候选和
  `1f75000`基线的相同OVMF-only超时不构成kernel hang证明。现有acceptance artifact使用structured sidecar加terminal-only diagnosis：
  PASS只来自host diagnostic intent前的显式guest completion；deadline NMI只产生`kind=diagnostic`证据且guest来源保持
  `origin=unknown`（已启用，见下）。完整契约和最坏环境降级矩阵见`doc/implementation/silent-boot-diagnostics.md`。
- Silent boot diagnostics前两包已落地：256个固定append-only slot在allocator、lock、clocksource、formatter和serial之外
  发布boot/production/VT-d事实事件，满后保留已有record并显式累计drop；fatal dump在旧`ring.v1`之前shadow导出
  strict `sidecar.v1`。VT-d MMIO poll同时受100 ms monotonic deadline和固定read/iteration budget约束，并发布begin/complete
  evidence。Host覆盖commit/integrity、满载drop、active slot和并发writer；Scaffold decoder严格校验字段宽度、sequence、容量、
  drop语义和integrity。每CPU one-shot crash slot现于IST、普通kernel exception和ready后的panic在ACK/election前commit；
  fatal stop只定向`CPU_DIAG_READY`集合，terminal owner被单次NMI打断后返回原dump路径。`capture.v1` bounded summary严格校验
  ready/target/commit计数及local source/status一致性；ready前panic不解引用GS/per-CPU，明确降级为missing capture和unavailable stack。
  第三包进一步增加strict `cpus.v1`：按APIC ID导出missing/active/committed slot、target/ACK/local flags及全部已commit寄存器，
  并与`capture.v1`和`stop.v1`交叉校验。COM1 emergency transport现共享一次dump-wide 384 KiB byte与2,097,152 poll budget，
  CRLF计入wire bytes，耗尽后latch并永久no-op；stack与diagnostic record分别受32/256上限。Debug SMP4 fatal-stop、
  terminal-owner self-NMI以及partial-AP x2APIC/xAPIC QEMU均已通过。Debug/Release `fatal-uart-busy`进一步证明永久TX busy
  会耗尽同一poll budget后经guest latch专用debug-exit status 9有界退出；serial无guest envelope或PASS，typed host receipt绑定manifest injection、
  `poll-budget-exhausted`、watchdog未触发和`diagnostic_verdict=no-pass`。Host现已使用可靠QMP session：bounded connect/reconnect、
  strict greeting/capability negotiation、attempt-scoped unique command ID、matching response、event/mismatch retention及
  `accepted/rejected/unknown/unavailable` outcome；发送后的side-effect command不会自动重放。Canonical JSONL journal逐record fsync并绑定
  socket identity，runner receipt通过SHA-256绑定journal，使用file fsync、atomic rename、directory fsync后才发布`receipt-complete`；
  production timeout也保留terminal receipt、QMP cleanup outcome和serial。Host attempt现由transaction-owned UUID关联build/artifact/RunSpec、
  QEMU host boot ID/PID/start ticks/executable、serial offset/hash和QMP socket；`scaffold.attempt-journal.v1`与
  `scaffold.qmp-journal.v1`使用相同UUID并由receipt hash绑定。当前内部格式仍未冻结，因此保持`v1`名称并只接受当前严格layout；
  遗留journal不做兼容迁移，缺失或旧字段会明确报告format/contract mismatch。Attempt-bound `inject-nmi`现先durable发布one-shot diagnostic token、
  QMP command ID和pre-command serial observation；literal及HMP NMI路径均不能绕过该入口，capture会交叉验证intent、command、
  socket/process identity和terminal serial relation，但不声称无法证明的精确因果ordering。Debug在intent发布后永久禁止PASS。
  Guest boot nonce现于kernel entry一次性生成：每个64-bit word最多尝试16次`RDSEED`，完整128-bit失败后才回退同样bounded的
  `RDRAND`；两者不可用时提交显式`unavailable`，不使用TSC、地址、APIC ID、manifest、host UUID或时钟。Fatal envelope恰好包含一个
  strict `zero.dump.boot.v1`，Scaffold decoder验证source/value组合并通过retained serial identity绑定attempt UUID。默认RDSEED、
  `max,-rdseed` RDRAND fallback、`max,-rdseed,-rdrand` unavailable及两次独立boot nonce不复用均已通过。Production deadline NMI已启用：
  guest在BSP和AP的APIC初始化中把LINT1固定编程为`APIC_LVT_DELIVERY_NMI`（QEMU inject-nmi经LINT1 LVT entry投递，masked时会静默丢弃），
  非fatal-stop、diag-ready的vector 2 NMI分类为diagnostic并输出`kind=diagnostic reason=nmi-snapshot entry=architectural-nmi origin=unknown`
  及strict `zero.dump.diagnostic.v1` section后halt；runner在`completion_deadline`先durable发布diagnostic intent再`inject-nmi`，
  在`diagnostic_dump_deadline`内有界等待snapshot并按降级矩阵分类。隔离Debug/Release `production-deadline-nmi-smoke` profiles已通过，
  receipt固定声明`diagnostic_verdict=no-pass`，Host Gate PASS只证明故障路径有界，intent发布后Debug永久禁止guest PASS。
- Fatal COM1迁移第一批已经实现：APIC stop不再写串口，fatal state使用`PREPARING -> STOPPING ->
  TERMINAL`发布；远端NMI通过per-CPU CAS至多ACK一次并直接halt。panic、普通CPL0 exception和
  IST fatal入口都在任何串口输出前选owner并停止远端，owner随后重新初始化COM1。普通exception
  record已修正CPL0 RSP并增加CR3、RBP和完整GPR；fatal oracle要求trigger、panic owner及complete
  marker各恰好一次。并发落选fatal CPU会等待owner发布target后先ACK再halt，避免在`PREPARING`窗口提前停机。
  Release四核、partial-AP x2APIC/xAPIC及普通xAPIC路径均已通过。
- Fatal dump现按模块独立版本化：`envelope.v1`包裹`panic/exception/ist.v1`、`stack.v1`、
  `stop.v1`、`capture.v1`、`cpus.v1`、`sidecar.v1`和`ring.v1`，Scaffold fatal oracle要求各关键section恰好一个begin/end。panic与普通
   kernel exception在current thread、BSP bootstrap或IST已知stack bounds内执行最多32帧、单帧
   跨度不超过4 KiB的frame-pointer回溯；BSP guarded stack已发布到per-CPU状态。当前byte ring
   使用odd/even commit generation及原子byte access，terminal reader不取`log_lock`，稳定时将当前
   bounded ring容量按hex编码并附带commit、total bytes、rotation metadata；遇到active writer或generation
   变化只标记section不可用。Fatal stop为每个目标发布per-CPU target bit，只有定向目标能计入ACK。

- QEMU integration的正常`pass/fail`终点现复用terminal owner机制：停止其他CPU、接管COM1、输出
  `zero.dump.envelope.v1 reason=test-pass|test-fail`、`zero.dump.test.v1`、stop及32 KiB ring，
  然后写debug-exit。Scaffold只把COM1作为物理dump输入，并从解码后的ring验证completion和required
  marker；production EFI ready smoke现使用独立`production-acceptance-completion` personality：shipping
  init保持常驻，隔离变体在最后ready assertion后正常零状态退出，kernel在首次退出线性化中消费一次性
  authority，停止其他CPU并输出`reason=production-acceptance`、strict `zero.dump.production.v1`、stop及ring。
  Scaffold只接受完整decoded envelope，并从ring验证required assertions；generic、device-acceptance和VT-d deny-all
  focused QEMU均已通过，QMP quit仅是dump后的host cleanup。failure路径仍为：受保护的bootstrap init通过现有
  `DEBUG_WRITE`写ring后退出，kernel识别其首次死亡并触发统一panic terminal dump，runner发现
  typed envelope后QMP收尾并保留dump。隔离的init fail、kernel fatal、COM2 payload mismatch、QMP quit
  unknown/no-replay及shipping timeout Debug/Release focused profiles均已通过；production receipt要求
  `expected_outcome`并与成功terminal reason严格交叉验证。deadline NMI已启用：focused Debug/Release
  `production-deadline-nmi-smoke` profiles证明shipping init超过`completion_deadline`时host先durable发布
  diagnostic intent、经QMP `inject-nmi`得到`kind=diagnostic reason=nmi-snapshot entry=architectural-nmi origin=unknown`
  有界snapshot，attempt按`diagnostic_verdict=no-pass`分类，Host Gate PASS不提升为guest PASS。完整判据见
  `doc/roadmap/testing.md`第8.1节。

- 项目仍处于 pre-production 打地基阶段，尚未承诺正式原生 ABI 兼容。已确认允许跨 Phase 3、Phase 4
  和 Phase 5 激进重置 syscall、rights、object type、descriptor、handle workflow 和 runtime API，以安全、
  ownership 和事务完整性优先。规则见 `doc/abi/lifecycle.md`。
- 既有 clean milestone 和 snapshot 继续证明对应 commit 的实现与验证结果，但不自动构成 ABI promotion。
  后续接口先进入 `include/zero/experimental/`；只有显式 promotion 才进入 stable namespace。
- 项目距离正式生产投入仍有较长周期，当前默认不主动开启stable promotion。即使实现和Gate完整，也保持
  experimental，直到出现真实跨版本/第三方兼容需求、长期维护承诺和项目负责人显式批准。
- Active native process/thread/endpoint ABI已停止累积`V1/V2`责任名：process create/inspect使用当前职责名，
  thread create只接受96-byte epoch layout，endpoint create只接受80-byte显式resource-domain/lifetime-owner
  layout。旧编号和双layout语义只在历史checkpoint中保留事实记录。
- Active native ABI现已按职责迁入Construction、Wait、Memory Slice、Endpoint、Device和Native Image
  experimental epoch area；原Phase 3/4低编号当前未分配，由unknown-syscall路径返回`-ENOSYS`。Registry Wire V1与Native Image
  Wire V1仍在production使用，但没有promotion提案、兼容承诺或负责人批准。Native Image的parsed API与
  spawn service已破坏性迁入experimental namespace，`V1`只保留在serialized wire名称中。
- Construction、Wait、Memory Slice、Endpoint、Device、Native Image和Registry native API均为epoch 1
  experimental。Registry Wire V1与Native Image Wire V1只定义byte format；当前没有任何native area promotion。
- Phase 5 Device V1 已标为 `SUPERSEDED` 的实验检查点。Experimental Device epoch 1现已实现
  Catalog/Scan/View、Proposal/Receipt、atomic claim commit、typed PIO/MMIO/IRQ authority和production Catalog
  bootstrap；旧实现、synthetic payload和独立回归lane均已物理退役，历史基线只保留在ABI checkpoint。
- VT-d Stage 1当前为**Stage 1A部分闭合、Stage 1整体尚未验收**。既有DMAR topology proof、逐unit capability snapshot、
  legacy AGAW解释、RMRR拒绝、全部枚举PCI requester唯一DRHD归属和全RID blocked table plan仍已实现；production DMA32
  table allocator、blocked image/writeback、register whitelist、requester/engine preflight、fault MSI基础路径及
  `RTADDR/SRTP`、WBF、global context/IOTLB invalidation、`TE/TES`轮询继续保留。
- 当前已新增独立`PLAN_READY/PREPARING/FAULT_COMMITTED/ROOT_COMMITTED/ACTIVE/FAILED_PRE_ROOT/FATAL_STOP`
  activation authority、seqcount receipt、exactly-once fatal claim和fault/root/TE attempted/commit masks。可能执行fault unmask或
  `RTADDR`写入的callback前先发布commit；commit后失败进入`FATAL_STOP`并保留production tables、fault runtime、handler和vector。
  Host事务测试覆盖从独立fault readiness receipt续接同一authority到`ACTIVE`，以及precommit rollback和commit后fatal矩阵。
- capability-only与deny-all现由`VTD_DENY_ALL_ACTIVATION=0|1`及独立object variant隔离；普通production artifact不调用
  activation，`production-vtd-deny-all` artifact才在设备发布、scheduler和userspace启动前执行。Boot dump按runtime receipt
  发布实际`deny-all/active/translation=enabled`或`capability-only/translation=disabled`，Scaffold已增加独立build/debug
  profile和strict oracle，禁止两条证据lane混用。
- 上述状态仍不构成Stage 1 acceptance或DMA containment证据。fault-event reset tuple、完整`FSTS/FRI/PPF/PFO`稳定drain、
  `FECTL.IP`与APIC quiet/final-drain、第三次requester复核及其generation receipt、invalidation actual-granularity证明仍未闭合。
  当前production QEMU Gate还受既有baseline阻塞：dirty候选和隔离的`1f75000`基线均只到OVMF启动行、无内核串口并在60秒超时；
  因此不得宣称deny-all QEMU happy path通过，也不得开放AHCI、DMA/pin/IOVA、requester attach或userspace DMA claim。
- 已物理退役无production consumer的`ipcbuf`和`wqueue`原型、专属integration suite及旧scheduler condition-list
  wait/cancel字段和API。Blocking thread现在只允许通过引用计数的`wait_operation`关联；memory sharing只使用
   capability-backed memory object/slice路径。现有原型整改archive不作为active机制，待foundation cleanup确认无证据保留需求后删除。
- Production integration观测点已收敛到`integration_test.h`语义宏和integration-only event/query dispatcher；非integration
  event/query分别编译为空/零且不求值参数。syscall、panic、scheduler、address-space、formal wait、IRQ、thread-create和
  AHCI production调用点不再直接认识`qemu_test_*`/`integration_test_*`hook。Mode switch、test-control API和本地fault cleanup
  继续保持显式边界。
- Early stage hook已从link-order `void`数组收敛为named、explicit-order、status-returning的early-BSP单次registry，拒绝
  duplicate name/order、递归和重复执行。当前VBT capture保持optional best-effort；该机制没有通用rollback，也不替代未来
  boot fact/dependency graph。
- Device V1的`V1`名称标识被取代合同本身，不代表当前ABI版本。其public exposure、private regression source、
  syscall dispatch、init/reaper、weak hook、条件构建接缝和artifact symbols均已删除；active Device epoch 1编号与rights未重排。

## 基础迁移阻塞项

- Capability/output：统一迁移已完成。Device `SCAN_NEXT`、Endpoint fitting receive和Call fitting receive均在
  capability final validation后、state mutation前通过有界RAM output transaction发布；future handle此时仍为
  RESERVED，publish后只执行不可失败commit/postcommit。Device按discovery rank 28 -> capability 60/70持锁并使用
  already-locked cursor helper；Endpoint MOVE使用target-exclusive accounting transfer ticket；Call使用
  `UNBOUND/PREPARED/COMMITTING/COMMITTED` server binding，lifetime subscription可在precommit前回滚，一次性wait
  participant只在COMMITTING入口附加。错误返回保持fitting descriptor不变，RAM eligibility统一为`-EFAULT`。
  Host `43/43`、GCC/Clang build、Endpoint/Call focused `2/2`、q35 production smoke、active `864/864`且pages
  `137/137`和repository static Gate均PASS。Call ring3覆盖只读retry和跨页descriptor；Endpoint ring3覆盖
  MOVE attachment只读retry、future handle成功发布与立即close。精确契约见
  `doc/implementation/user-output-transaction.md`。
- Process ownership：Construction API创建的INERT process现绑定外置owner token；owner death自动以construction reason
  abort并显式进入process reaper，首个`thread_start`与owner death在token subscription上原子竞争commit/abort。token在
  commit或abort后释放，不依赖`strong_refs == 0`推导，也不把临时subscription永久内嵌到`process_t`。kmalloc现已增加
  2048-byte档并为`process_t`设置独立2048-byte硬Gate；memory object和ACPI resource metadata仍保持原1024-byte容量边界。
- Memory accounting：`RESOURCE_COMMITTED_PAGES`当前按mapping计费而非backing-page commit计费；应把account ownership
  固定在memory object backing上，共享mapping不能重复计算同一物理页。
- IRQ/CPU：当前通过永久vector quarantine阻断旧delivery ABA，尚未实现可证明安全的LAPIC IRR/ISR与IOAPIC remote-IRR
  certified reclaim。动态范围提供64个vector，active profile每轮完成4个COM2 IRQ route生命周期，因此权威active长压测
  上限为16轮；源码Gate从vector范围和claim调用点验证该预算，并锁定Make与target默认值不能越界。此前默认100轮在seed `1`、
  TCG、SMP4、inject `0`越过预算后panic `test: active device commit failed`并以debug-exit status `7`退出；单轮aggregate
  当时54项表的`54/54`和active Device focused `3/3`均通过，说明这是跨轮vector预算缺陷而非随机flake。Bochs VGA
  lane退役后当前表为51项、focused profile为2项。默认值现已降为16；在实现
  certified reclaim前不得恢复100轮或通过时间延迟、测试后门复用vector。修正后的无参数默认Gate已以seed `1`、TCG、
  SMP4、inject `0`完成`864/864`，pages `136/136`。
- Reaper/account：process finalizer内部work尚未按mapping/capability quantum真正受budget限制；resource account最后release
  也应断言全部usage归零。上述项目需要结构化迁移和确定性Gate，不应通过增大timeout、忽略cleanup错误或保留legacy
  fallback来规避。

- Phase 0 并发基础、Phase 1 最小 Ring 3 和 Phase 2 capability/多线程代码候选已经完成。
- Phase 3 clean commit `f58ca021186dadab535547077a1c2e1b4e395d56` 的软件与 QEMU Gate 为 **PASS**。
- 对应 milestone snapshot 已归档到
  `milestone-snapshots/f58ca021186dadab535547077a1c2e1b4e395d56/`。
- 非 OVMF 和真机硬件发布矩阵为 **PENDING**。
- Phase 3 V1 的 syscall `25..34`、descriptor、rights 和 object type 在该历史里程碑内固定并完整
  开放，但尚未完成 stable promotion：memory slice `25`、bounded endpoint create/send/receive/shutdown/inspect `26..30`、wait-token
  create/cancel `31/32`、process-private futex wait/wake `33/34`。
- Historical Phase 3 V1的Endpoint WAIT支持absolute monotonic deadline、一次性cancel token和attachment source incarnation
  dependency；deadline、endpoint/futex source、unmap/process death和thread teardown竞争同一formal wait
  terminal CAS。用户waitset、notification、call和completion仍保留到Phase 6。
- 最新外部复审未发现核心数据结构背离当前设计；主要差距均已标记为 Phase 3 或长期性能目标。
- roadmap 已明确映射长期 `DYING` 到实现 `THREAD_EXITED`，并把内部 `PROCESS_FINALIZING` 归入
  不可逆 teardown；kobject 概念 identity 与完整 deferred-reaper 布局也已区分。
- kobject reaper 已有调用方预算，live lookup 的 lifecycle 线性化成立；suspend 同步域和当前
  process/thread rights已写入公共/roadmap契约。
- Phase 4.0 clean commit `88d9a93d346bc8ddbdd04d3658ddbad586214a96` 已完成kernel mechanism和
  userspace core candidate：resource domain、当前`PROCESS_CREATE`、thread initial
  arguments/FS base、当时的`PROCESS_WAIT`、显式domain/owner-bound endpoint create、production init bootstrap、
  registry状态机/codec/worker core和restart-backoff policy。通用spawn service、native loader、registry
  endpoint loop和真实supervisor lifecycle属于Phase 4.1，不计入该snapshot。milestone snapshot已归档到
  `milestone-snapshots/88d9a93d346bc8ddbdd04d3658ddbad586214a96/`。
- Phase 4.1 active实现包含共享freestanding runtime、受限native image、production spawn transaction、
  registry actor和supervisor lifecycle闭环。`CLOCK_MONOTONIC=38`保留在stable low core；
  `PROCESS_INSPECT`当前属于Construction epoch 1的`0x7f000202` experimental allocation。
- production registry enrollment使用request/reply两个单向endpoint；descriptor以token引用预安装只读
  slice，actor一次映射并复制snapshot后dispatch。publish/connect、provider death撤销、generation 2
  restart和old session no redirect已接入production init。
- Phase 4.1 checkpoint中的supervisor以nonblocking process-wait poll推进；当前production init在maintenance/poll
  无进展时进入blocking waitset。失败补偿和handle关闭仍形成有界可重试cleanup debt。
  watch/rescan core、wire和host事务已完成，但当前production ready smoke没有执行真实watch/rescan。
- integration userspace复用production runtime/service组件，并有kernel service isolation静态检查；当前production
  waitset event loop已接入。公平多enrollment和真实watch/lease并发扩展仍需后续service work。

## 已完成能力

- IRQ-safe lock token、ranked lock order 和 debug lockdep。
- per-CPU scheduler、remote reschedule、thread ownership 和 prepare/commit/finish transaction。
- process/thread/address-space 生命周期、operation reference、typed deferred reaper。
- Ring 3、用户异常隔离、user-copy fixup、固定 syscall ABI 和 return-to-user validation。
- memory object whole-object commit、map/protect/unmap、W^X、seal 和页表回收。
- capability table、derive/duplicate/move/close/revoke、quota 和 stale-handle 防护。
- immutable memory slice及现有map/protect/unmap适配；独立resource account、creator-owned endpoint
  registry、bounded endpoint queue、blocking/nonblocking send/receive、COPY/MOVE attachment escrow、
  source close/move/revoke dependency和owner-death shutdown。
- Absolute monotonic deadline queue、一次性wait-token cancel、single-owner formal-wait cleanup以及
  process-private aligned 32-bit futex；futex key使用不可复用address-space identity+VA，unmap range
  index在mapping mutation中清除旧waiter。
- 每 address-space 用户页表锁、共享 kernel paging lock 和 generation-based TLB shootdown。
- address-space数值范围、mapping registry和lifecycle API由`address_space.[ch]`/
  `address_space_mapping.[ch]`拥有；memory object不再导出通用address-space forwarding入口。
- `kernel_reap_deferred()`协调thread/wait-operation/process/device authority/kobject cleanup domain，scheduler只回收thread。
- 通用device authority类型/实现位于`device_authority.[ch]`；generic device tree通过provider detail hook扩展，
  不包含PCI/uACPI downcast逻辑。
- buddy、SLUB、kmalloc、EFI memory map、ACPI、APIC/IOAPIC、PCI 和 boot-time AHCI 诊断 Gate。
- fatal IST lane、remote CPU stop ACK、有界 emergency serial 和机器化 release artifact Gate。

已确认但尚未实现的设备/firmware重置方向：遗留`device_t`/`driver_t`/`bus_t`和builtin probe全部删除；
当前扁平Device Catalog ABI允许立即不兼容重置；替代模型为跨架构firmware provider attachment、kernel-owned
operational device graph和受权Catalog projection。完整uACPI/AML迁入独立userspace `firmware_service`；
设备IRQ与SCI统一使用支持waitset、overflow和exact ACK/rearm的通用`INTERRUPT_EVENT`。当前代码与验证仍只
证明kernel-resident静态namespace、窄COM2 IRQ及冻结的GPE/Notify，不得按新目标描述为已经完成。

## 当前关键协议

### Address Space

```text
ACTIVE -> DRAINING -> QUIESCENT -> DEAD
```

- `active_refs` 同时覆盖 CPU residency 和有界页表操作。
- 最后一个 reference 在发布零值前向 process reaper 交接 ownership。
- return-to-user reader 持续到 CR3/residency 提交完成；exit、protect 和 unmap 使用 writer。
- finalizer 只在 thread、active reference 和 CPU residency 全部静默后释放 PGD。

### Paging/TLB

- 用户低半由每个 `address_space_t::page_table_lock` 保护。
- 共享 kernel 高半和 standalone PGD wrapper 使用全局 `paging_lock`。
- managed user PGD 不得通过自动取得全局锁的 wrapper 修改。
- shootdown 在释放页表 mutation lock 后逐 target 使用 per-CPU mailbox 和 generation ACK。
- odd、switching 或前后变化的 residency snapshot 一律保守选择/刷新，TLB 路径不等待 stable
  snapshot，避免等待被本 IPI 中断的 CR3 commit。
- mailbox/ACK 使用 1 秒 monotonic deadline，并保留 early clocksource 不可用时的固定自旋兜底。
- 空中间页表只在所需 shootdown ACK 后归还 buddy。

### Ownership

- creator、capability、mapping 和 operation 分别持有明确 strong reference。
- `LIVE -> CLOSING -> DEAD` 禁止 closing 后开始新普通操作或发布新 authority。
- last-put 只进入 typed retire queue；物理析构在无 ranked lock 的安全点执行。
- inert process 的 last-put 若 lifetime callback 留下异步 cleanup debt，会把零引用 allocation ownership 交给
  process reaper；`cleanup_complete` 可重新触发 finalize，禁止在 `strong_refs == 0` 后形成不可重试 debt。
- synthetic active claim 同时绑定 driver owner lifetime 与 issuing manager capability lineage；manager close、
  revoke 或 process death 会进入与 owner death 相同的两阶段 cleanup，live driver 不再造成 orphan claim。
- synthetic syscall proposal 使用一次性 proposal kobject handle；无 boot RNG handoff 时不再把 clock/address
  fallback 描述为安全 entropy，也不向用户暴露可伪造的 token lookup key。
- remote mapping 是 target address-space-owned 的已提交效果，source capability close/revoke
  不追溯撤销已提交 mapping。

## 当前限制

- 通用 process lifetime scope 尚未实现：当前 kernel 没有默认 parent/child scope、异步
  descendant termination cascade 或 detach/adopt ABI。当前 userspace supervisor 的 orphan
  reconcile 只恢复显式 spawn transaction ownership，不能防止普通应用退出后其 child 继续运行。
  目标契约是父死子死，只有显式转移到新的 supervisor/service scope 后 child 才能存活；
  production init 退出则直接 panic。
- memory object metadata 当前最多 128 页，即 512 KiB；超限返回 `-E2BIG`。
- TLB shootdown 仍逐页、逐 target 同步，性能约为 `O(pages * CPUs)`。
- `paging_lock` 是 raw IRQ-safe lock，尚未进入 ranked lockdep。
- `address_space_t` 仍暴露 PGD；resident CPU mask、per-AS generation、range batching、PCID、CPU
  hotplug 和动态 kernel 顶层传播尚未实现。
- 当前只支持四级分页并在boot早期拒绝`CR4.LA57`；已删除会误导为部分支持的五级页表分支。未来
  LA57必须重新设计PML5 user/kernel root边界，不能复用四级PML4 `[256,511]`复制逻辑。
- capability derivation 使用全局锁；当前 quota/depth 上限保证有界，但不承诺大规模 SMP 或
  hard real-time。
- AHCI 只做 boot-time IDENTIFY 与 teardown，不绑定设备、不提供块服务。
- weak reference、SLUB adaptive order、通用 object revoke callback 均为后续架构工作。
- Process Wait、Experimental Endpoint、active Experimental Device和private Futex blocking waits均已迁移到独立、
  引用计数的wait operation；active legacy formal-wait scheduler path已删除。Waitset已基于该机制实现，scheduler
  不得重新增加对source/deadline/dependency析构的认识。
- Endpoint attachment已迁移到capability-owned opaque `cap_escrow`：message只持强引用，derivation node和
  target reservation不再指向transport或caller storage；receive cookie、reservation pin、MOVE provenance及
  锁外cleanup token已闭合。旧batch transaction/record/receive类型和兼容API已删除，Endpoint epoch 1 ABI不变。
- Escrow Host并发证据使用test-only首轮lock排序器驱动真实pthread API调用，确定性覆盖install、abort、discard、
  target table destroy与ancestor revoke winner顺序；destroy/discard pending cleanup合并由独立condition-variable
  线程交错验证，不依赖sleep、概率重跑或production test hook。
- 通用lifetime anchor/death subscription已实现并由Endpoint和Device claim使用；后续owner-bound object必须
  复用该机制，不得恢复object-type-specific process owner list。
- Phase 3只实现private futex；shared/PI/robust/requeue/wake-op仍未开放。Waitset和Call/Completion是独立
  Experimental epoch 1机制，不改变Endpoint epoch 1的普通message/attachment契约。
- Deadline由当前100 Hz APIC timer驱动，首次实现保证不提前到期但可能在下一个timer tick完成；若以后
  需要更细粒度，再评估one-shot/TSC deadline优化，不改变absolute deadline语义。
- Phase 6同步层已纳入显式锁分类：Waitset core使用rank 4并只向rank 5 source lock嵌套；Wait cleanup、
  operation participant和Call completion使用IRQ-safe leaf lock。静态Gate禁止这些字段恢复为整数CAS锁，
  Device authority reaper初始化也必须发生在IRQ-safe queue lock内，禁止恢复hard IRQ可重入的无锁自旋。

## Historical Phase 3 V1 验证

- Host tests：`21/21`，含resource account、formal wait cleanup ownership、deadline、wait-token、memory
  slice、endpoint waiter、capability dependency/table teardown、adapter和private futex key。
- 永久QEMU表为`42 tests`。Release 100轮：`executed=4200 skipped=0 failures=0 pages=131/131`；Release
  named interleaving selection `boundary/sched-prepare/sched-commit` 10轮Gate连续通过，并另有30轮`executed=1260`压力通过。
- 1/2/8 CPU Release注入各5轮：单核`executed=170 skipped=40 failures=0 pages=67/67`，remote-only项目
  按设计skip；2核和8核均`executed=210 skipped=0 failures=0`，pages分别`88/88`、`216/216`。
- xAPIC Release 2轮与EFI relocation 2轮均`executed=84 skipped=0 failures=0`；四组合GCC/Clang x
  Debug/Release build、LTO、artifact test-isolation和EFI reproducibility通过。
- Ring3 Phase 3覆盖nonblocking基础、blocking endpoint实际send/receive wake、expired/future timeout、
  cancel、shutdown/owner death、EMSGSIZE/copyout retry，以及futex mismatch/token ordering、FIFO/count、
  unmap/remap ABA、同VA跨address-space隔离和thread/process death cleanup。
- Gate中关闭了formal-wait双cleanup ownership、process exit/user-return barrier、futex invalidation reader
  cycle，以及关中断syscall等待user-return writer时无法响应TLB mailbox的进展环；后者现在协作服务
  本CPU pending TLB request，仍保留完整target/PGD校验和ACK。

## Historical Phase 4 V1 验证

- Host tests：`24/24`，新增resource domain、registry/spawn/supervisor V1、capability MOVE层级
  accounting和Phase 4 fault transaction model。
- `88d9a93` snapshot的永久QEMU表为`50 tests`；当前新增thread/address-space独立回收回归后为
  `51 tests`。该snapshot的Release 4 CPU、mask `7` 20轮：
  `executed=1000 skipped=0 failures=0 pages=131/131`。
- Release topology：1 CPU `executed=40 skipped=10 failures=0 pages=67/67`，skip集合严格限定为
  10个`min_cpus=2`项目；2/4/8 CPU均`executed=50 skipped=0 failures=0`，pages分别为
  `88/88`、`131/131`、`216/216`。
- Phase 4 fault Gate：host `hook_hits=fff`、QEMU `hook_hits=3ff`，production artifact isolation通过。
- GCC/Clang x Debug/Release build matrix、LTO、production init静态契约、ELF/PE artifact检查与EFI
  双转换可复现性通过。
- Production init由tracked NASM+C源码构建，实际链接registry core和restart-backoff policy；exact-hash production
  EFI在TCG下启动，普通child不能使用bootstrap-only `DEBUG_WRITE`，init输出唯一ready marker后通过
  futex阻塞。该Gate只证明bootstrap和core smoke，不证明registry/spawn/supervisor service loop。

Phase 4.1 clean milestone：

- Host tests：`28/28`；QEMU integration表：`52 tests`。
- production ready路径链接共享runtime/native-image/spawn/registry actor/supervisor runtime，创建provider和
  client，通过双单向control endpoint和descriptor token/snapshot完成publish/connect；provider death后
  nonblocking wait/cleanup/restart产生generation 2，旧listener/session不指向新provider。
- integration Phase 4 userspace复用上述production组件；kernel service isolation检查用于防止kernel harness
  成为另一套registry/supervisor实现。
- registry watch/overflow/rescan core、wire codec、immutable snapshot/result-slice和host worker事务已覆盖；
  production ready smoke当前没有发送真实`WATCH_CREATE`/`RESCAN`，因此没有production watch/rescan端到端
  smoke声明。
- clean commit `3fd9aca32dc7d19fbc4c8654fce2c9d959df52f2`已通过authoritative software/QEMU Gate；
  snapshot归档于`milestone-snapshots/3fd9aca32dc7d19fbc4c8654fce2c9d959df52f2/`。该证据不宣称真机
  硬件验证。

## Phase 2 历史验证

- `make build-matrix`：GCC/Clang × Debug/Release PASS；每组 host tests `12/12`，LTO、artifact、
  production test-isolation 和 EFI reproducibility PASS。
- `make release-guest-gate`：30 tests × 100，
  `executed=3000 skipped=0 failures=0 pages=131/131`。
- `make release-interleaving-gate`：30 tests × 10，
  `executed=300 skipped=0 failures=0 pages=131/131`。
- `make release-xapic-gate`：`executed=60 skipped=0 failures=0 pages=132/132`。
- `make run-qemu-relocation-gate`：`executed=60 skipped=0 failures=0 pages=131/131`。
- `make release-error-injection-gate`：AHCI masks `8/16/32` 各执行 30 tests；mask `256` 命中预期
  DMA quiesce fatal-stop。
- 普通 fatal-stop 和 x2APIC/xAPIC partial-AP fatal-stop PASS。
- 所有 `scripts/*.sh` 通过 `sh -n`；`git diff --check` PASS。

## 发布边界

阶段性 milestone release 只能在已提交且 clean 的工作树运行：

```sh
./scaffold release milestone
```

Phase 3 milestone snapshot已绑定clean commit `f58ca021186dadab535547077a1c2e1b4e395d56`；后续代码
修改只有重新提交并完整运行该Release事务，才能生成新的里程碑receipt。
当前最新snapshot已绑定clean commit `e5c06cd83b516e951dc810668a97d4ffa6d87f87`；归档artifact为默认
`generic` production personality，q35 acceptance作为独立运行Gate记录，`formal_hardware_release=false`。

QEMU/q35/OVMF Gate 不替代以下外部证据：

- 非 OVMF UEFI 平台。
- 真机 xAPIC/x2APIC、非零 BSP APIC ID、复杂 MADT/IOAPIC/ISO/SCI 拓扑。
- 真实 AHCI HBA timeout、reset、CR/FR stuck 和掉电/重启。
- DMA/IOMMU containment。

## Current Acceptance

- Active host aggregate当前GCC/Clang均为`39/39`；Device claim spawn状态机suite覆盖COM2 pre-start
  prepare/abort故障矩阵、持久化`spawn_transaction`逐步推进、pending receipt/process wait、双slot公平性和
  stop-during-spawn，并继续覆盖DMAR topology proof、wait-operation、waitset core/private/public ABI layout与
  call-completion terminal core suites。
- 当前默认SMP4 active QEMU表为51项；Bochs VGA publisher和profile backend退役后，对应不可满足case已从catalog移除。
  此前56项表的`5600/5600`、54项表的`5400/5400`及16轮`864/864`只保留为历史证据；当前51项表的16轮Gate为
  `816/816`，本批尚未重跑该长压测。
- 日志时间戳与显式`debug_msg`换行语义候选已通过GCC host `37/37`、默认SMP4 active单轮`56/56`及
  Release权威16轮`896/896`；completion runner可解析带左侧padding的时间戳，`git diff --check`和脚本语法检查PASS。
- Active Device targeted：2项，覆盖COM2 IRQ revoke和owner death cleanup。
- Generic production ready smoke验证无device marker的通用init；独立device-acceptance smoke覆盖Experimental Catalog、
  COM2 PIO/IRQ和VGA MMIO claim lifecycle。COM2已改为首个持久化production driver service record：image/bootstrap、
  spawn request/transaction/result、claim、Registry enrollment、Supervisor token和waitset registrations跨poll保留；
  claim receipt与rollback process wait均为nonblocking probe，不再占住另一个Supervisor slot。
- UART U1、Phase 6与启动基础最新clean milestone已归档到
  `milestone-snapshots/e5c06cd83b516e951dc810668a97d4ffa6d87f87/`；该证据仍不构成hardware promotion。

## 下一阶段

- 当前Device实现应定义为“由COM2 UART与QEMU Bochs VGA两个窄consumer验证的通用claim/authority基础设施”，
  不定义为成熟的通用driver framework。Catalog/View、immutable proposal、atomic claim commit、owner-bound
  PIO/MMIO/IRQ capability、revoke和cleanup debt属于通用机制；COM2/VGA publication validator、prepare/quiesce、
  用户态精确matcher、bootstrap和acceptance adapter属于具体profile。
- D1异步事务基础已完成：`spawn_transaction_begin()`/`spawn_transaction_step()`每次最多推进一个外部操作，旧
  `spawn_transaction_run()`保留同步兼容；Device claim prepare/abort/owner-death cleanup同样提供step接口；Supervisor
  区分可重入`OP_IDLE`事务和外部`OP_PENDING` completion，并在stop期间保留部分构造状态直到terminal结果。
- COM2 production adapter已完成可恢复pre-start/post-start收口：pre-start在返回slot error前完成spawn/claim rollback和
  adapter-owned Registry资源清理；post-start交付live process给Supervisor，按terminate/wait、provider-dead、claim
  reconcile、Registry unenroll、handle close顺序清理。Registry publication generation与Supervisor incarnation已解耦。
  独立`run-production-device-adapter-regression`在隔离artifact中各注入一次pre-start和post-start故障，验证清理后继续完成
  三代COM2、VGA及production ready；默认generic/q35 artifact不含注入marker。
- VGA保持one-shot而未增加Supervisor slot；其process/thread/memory构造改由`spawn_transaction`记账，MMIO claim复用
  `device_claim_spawn`。任一操作错误先按claim是否已transfer选择abort或owner-death cleanup，再终止/等待process并清理
  spawn ledger、status mapping和device view；补偿成功后production继续，补偿债务无法清零则fail-stop。隔离adapter
  regression在VGA thread已启动且claim已transfer后注入失败，要求VGA cleanup marker、COM2精确字节和最终production ready。
- D1已完成。首个DMA block consumer冻结为独立次级QEMU ICH9 AHCI `0000:00:04.0`、port 0、polling、slot 0、单PRDT、
  固定512-byte只读service；只授予BAR5和受控PCI config，使用低4 GiB direction-bounded IOVA，要求singleton safe group和
  active IOMMU。无IOMMU拒绝claim；revoke在unpin前必须证明driver BAR access停止、bus master关闭、requester deny-all及
  IOTLB completion。完整约束和Gate见`doc/gates/d2-ahci-dma-isolation.md`，D2可以开始但不得扩大到通用AHCI/NVMe。
- 当前简单单资源或`1 PIO + 1 GSI IRQ`的非DMA设备可以沿同一workflow扩展；一般PCI/DMA设备仍受每类最多一个
  resource object、profile必须覆盖全部view resource、单成员safe group、ISA/GSI-only IRQ、UC-only MMIO、无受控PCI config、
  无MSI/MSI-X及无DMA/IOMMU object限制。Bochs VGA只证明已审计单页MMIO profile，不外推为任意PCI BAR支持。
- Epoch 1的D0-D2事实与首个DMA consumer Gate继续由`doc/roadmap/device.md`记录；D3-D5的旧Catalog、kernel profile backend
  和driver framework推广目标已被`doc/roadmap/device-graph.md`取代。Phase 7入口仍是D1完成并选定首个最小DMA隔离块设备；
  首个consumer只允许增加安全闭环必需的surface，后续泛化必须由第二个异构consumer和替代graph/interrupt contract证明。

- 用户态COM2 UART U1 bootstrap已完成：q35 acceptance personality执行Device Catalog精确匹配、INERT process、
  PIO/IRQ claim commit、commit-before-start和身份绑定`READY`。READY record绑定process identity、audit cookie、nonce和
  generation，并只在真实IRQ delivery及UART neutralize成功后以state-last发布；manager验证receipt仍为COMMITTED后才接受。
- COM2构造现已接入通用`spawn_transaction`的`prepare_start/abort/commit` hook：通用层拥有process、RX image、stack、
  bootstrap、thread start和construction rollback，COM2 hook拥有共享status页、Device proposal、future handle patch及
  claim commit-before-start。Device claim hook的syscall无关状态机现以fake backend确定性覆盖status create/map/child map、
  claim propose、future parse、claim commit及COMMITTED wait失败；prepared abort等待失败不会提前forget，committed cleanup
  terminal等待失败不会重复revoke。GCC host `38/38`、repository static、GCC/Clang q35 production artifact以及Release
  generic/q35 smoke均PASS，U2.1构造与rollback证据已收口。
- UART U2 serial service纵切已完成：manager在验证READY及receipt/control仍为COMMITTED后才允许driver发布
  `serial/com2` generation 1；Registry只向独立client安装listener SEND authority，不暴露bundle、PIO、IRQ、receipt或
  control。client发送固定version、无attachment的TX request，driver验证framing后以自身PIO capability有界等待THRE、
  写入13-byte `uart-u2-pass\n`并等待TEMT。q35 production Gate使用独立COM2 `file` chardev验证该payload恰好一次，
  COM1 manager marker不能替代硬件输出证据；generic personality要求两者均不存在。
- UART U3 crash/restart纵切已完成：generation 1 client完成`uart-u2-pass\n`后保留旧listener SEND authority；manager
  terminate driver模拟crash，Device owner-death以reason 6完成claim terminal release，Registry provider-dead撤销publication，
  旧client只在原listener返回closed/revoked错误后退出。随后同一COM2构造路径重新claim并以expected previous generation 1
  发布generation 2，新client要求minimum generation 2并输出`uart-u3-pass\n`；同代第二个独立client以不同transaction tag和
  8-byte frame输出`uart-u4\n`。q35 Gate验证service-owned尾流逐字节精确等于U2/U3/U4，且此前固件前缀不得包含`uart-`；generic
  personality要求整个COM2固件输出中不存在`uart-`。
- COM2两代现已纳入统一`supervisor_runtime` slot 1：runtime listener plan权威生成generation 1/2及enrollment identity；
  generation 1经`supervisor_runtime_fault()`触发process terminate、Registry provider-dead、slot-aware `service_reconcile`、
  Registry unenroll及自动重启。`service_reconcile`等待既有owner-death terminal reason 6，再按receipt forget/close、control close、
  status unmap/close顺序可重试回收，绝不发送control revoke；runtime单独拥有process及spawn cleanup debts，避免双重关闭。
- generation 2完成U3/U4后再次经过真实runtime fault和owner-death cleanup，generation 3由resident activation状态机非阻塞完成
  READY验证、Registry publish和`mark_published`，最终COM2 process、Device claim及`serial/com2` generation 3 publication保持resident，
  并与ping provider共同受双slot runtime监视。production waitset按slot/kind
  编码registration，q35 personality同时绑定两slot的Registry endpoint和process；COM2未来死亡时先可重试delete旧registration，
  再进入claim cleanup和runtime restart。VGA manager status已迁到独立地址，Registry publication验证也改为按provider identity定位，
  不依赖publication数组顺序。GCC/Clang host `38/38`、repository static、Release generic/q35 smoke及Clang q35 artifact均PASS。
- serial TX数据面不再依赖manager逐请求ack：driver按声明的`payload_length <= 16`验证`inline_length`并发送0..16-byte payload，
  completion sequence只作telemetry，TX后直接回到阻塞Endpoint receive。malformed magic等请求级错误只丢弃当前frame，不再杀死driver；
  acceptance还以zero-byte合法frame探测旧listener关闭，并验证bad-magic frame不增加completion sequence或产生UART字节。后续fault/stop
  使用process terminate打断阻塞receive并进入同一owner-death cleanup。
- `supervisor_runtime`现支持per-slot restart policy；不同service cookie复用slot时listener generation归零，reconcile明确采用nonblocking
  `IDLE/COMPLETE/error` probe，重复cleanup错误不再伪报progress。COM2使用独立有限backoff、stable窗口和restart budget；Registry
  provider-dead/unenroll等待capability cleanup debts实际清空后才允许restart，Device claim helper也校验owner process identity。
- 尚未收口的主要性能债务是COM2 spawn/claim callback仍同步等待；将其异步化需要让`spawn_transaction`持久保存prepare/commit/
  rollback状态，不能在当前同步事务中局部切开。UART THRE/TEMT现使用monotonic绝对deadline，Device Catalog扫描也以ABI明确的
  scan/record end终止，不再依赖当前QEMU设备和record数量。
- UART纵切用于检验Device、Waitset、Registry和Supervisor的真实组合；期间冻结Device epoch 1、Call、Waitset和
  通用pre-EBS机制的非必要扩张，只接受真实consumer要求的最小修正。
- UART闭环稳定后，再以一个最小DMA隔离块设备driver为consumer进入Phase 7。先实现该纵切必需的DMA object、
  pin、IOVA、IOMMU domain和fault处理，不预先建设面向未来AHCI/NVMe的完整通用框架。
- 当前Phase 6/COM2结果不外推为DMA containment或真机硬件证据；Phase 7现已进入D2 production VT-d activation，
  仍必须按consumer-first Gate推进。
- Production watch/rescan端到端smoke、公平多enrollment和更广CPU/mapping性能优化仍是独立后续工作，
  不重新打开已经通过的Phase 6 software/QEMU acceptance。

旧 Device V1 的完整机制、问题关闭记录和 Gate 数字已移入
`doc/abi/checkpoints/phase5-device-v1-superseded.md`。当前仍需保留的事实只有：

- COM2 mediated PIO/IRQ3、VGA MMIO、owner/manager death cleanup、physical registry、mapping revoke 和
  kernel-owned cleanup debt 已有机制与 QEMU 回归基线。
- Active Device 内部已明确机制/profile/bootstrap 边界：claim core不再按资源shape猜测COM2/VGA，manifest保存
  经完整publication验证选出的内部backend；COM2寄存器/IRQ/quiesce与Bochs VGA policy集中在具体profile模块，
  catalog bootstrap仅接收通用publication并在root交付后封闭。原先误置于`src/service/device/`的内核实现已归回
  `src/kernel/device/`。边界由`check-device-boundaries`静态Gate约束。
- 当前GCC/Clang active host均为`39/39`。默认active integration profile保留全部51项当前测试，其中包含2项
  Experimental Device epoch 1测试；`qemu-active-device`只运行这2项active Device测试。Bochs VGA
  publisher和profile backend退役后，对应不可满足的VGA case已从catalog移除。
- 被取代的Device V1 regression build/profile、5项suite、synthetic payload和host tests均已删除。旧`58/58`、
  `580/580`和`5800/5800`aggregate数字只保留为历史机制基线，不得作为当前active phase证据。
- 默认profile移除V1 workload以保持active与obsolete机制证据隔离。host watchdog只限制whole VM，默认以历史30项
  profile为基线，按iterations、expected tests per iteration与SMP缩放；guest单项deadline不变。本工作树SMP4 active profile
  退役前56项表的100轮为
  `executed=5600 skipped=0 failures=0 pages=133/133`；退役后的54项表单轮为
  `executed=54 skipped=0 failures=0 pages=136/136`。该数字是VGA lane退役前证据，不代表当前51项表。
- Active interleaving mask `7` 10轮为`executed=560 skipped=0 failures=0 pages=133/133`；EFI relocation
  active profile 2轮为`executed=112 skipped=0 failures=0 pages=133/133`。
- Active topology单轮结果：SMP1 `executed=44 skipped=12 pages=69/69`，严格skip集合只包含当前12项
  `min_cpus=2`测试；SMP2/4/8均`executed=56 skipped=0 failures=0`，pages分别为`91/91`、`133/133`、
  `218/218`。Production EFI ready smoke继续作为独立production路径证据。
- 这些证据不提升旧 Device V1 ABI，也不外推到DMA/IOMMU、任意PCI BAR或真机IRQ delivery。
- 当前production acceptance smoke已直接验证Experimental Catalog open、COM2 PIO/IRQ claim lifecycle和VGA MMIO
  claim lifecycle，并要求strict production completion、retained ring中的exact device/lifecycle/ready assertions、
  exact COM2 payload、EFI hash与dump后QMP cleanup。该QEMU q35+OVMF smoke不构成stable promotion，也不替代
  真机IRQ/MMIO证据。
- mapping registry retain race已有host和aggregate QEMU覆盖；新 ABI 实现时仍需保留确定性 targeted 并发覆盖，
  不能只依赖aggregate长跑。
- watch/rescan production smoke和更广CPU/mapping性能优化仍按各自roadmap推进；Phase 6 waitset/call/completion
  software/QEMU acceptance已经关闭。
- Integration userspace复用production runtime/service组件及integration translation unit按模块拆分均已完成。
  当前51项active表由module suites和catalog组合，后续可按authoring contract增长，不得恢复单体registry或
  为已退役原型重建专属suite。
- x86-64 integration入口、runner、guest loader、test syscall transport和QEMU backend统一位于
  `src/arch/x86_64/integration/`；`src/arch/x86_64/kernel/`只保留生产架构机制。该边界由
  `check-integration-layout`静态Gate约束。

## Phase 6实现记录（已完成）

以下内容记录Phase 6早期internal-core工作包，现已被完整public纵切取代：

1. Integration harness继续拆分。
   - 抽离x86-64 test syscall transport，保留`integration_test_syscall_override()`现有production seam和dispatch顺序。
   - 抽离flat guest code image create/commit/copy/seal/RX-map helper；resource-domain、artifact policy、stack和thread fixture
     继续留在主测试文件。
   - 新source必须加入`INTEGRATION_TEST_SRCS`，production build和release artifact中不得出现integration symbols。
2. 建立独立waitset QEMU profile基础设施。
   - profile拥有独立build variant、expected count和runner receipt，不增加当时的56项active表。
   - 在真实waitset QEMU case落地前允许profile只承载明确的harness readiness probe，但不得把空profile计为Phase 6 acceptance。
3. 实现ABI-neutral synthetic `waitset_core`。
   - caller提供registration/slot storage；core不创建kobject、capability、syscall、rights或public descriptor。
   - 每次wait只创建一个`wait_operation`，多source participant竞争同一terminal；ready set必须重新level scan，不能暴露winner index。
   - ADD/DELETE与active wait互斥；duplicate/full/rollback、ready-before-arm、lost-wake、two-source winner、external terminal、
     quota/allocation failure、`MORE`与cursor commit/abort必须有确定性host覆盖。
4. 验收与停止条件。
   - GCC/Clang active host、repository static、production build/artifact isolation、active/focused QEMU profile必须保持通过。
   - 所有created operations最终`wait_operation_pending()==0`，waiter quota和allocation/free计数回到基线。
   - 若需要新增public ABI编号、改变Endpoint/Process用户语义、转换Device one-waiter或扩大guest deadline，则停止在internal core，
     不以兼容shim、timeout增长或弱化Gate继续推进。

本工作包明确不包含waitset kobject、source capability dependency、deadline/token/scheduler syscall wrapper、用户copyout、
Endpoint/Process production adapter、notification或call/completion；这些是下一工作包。

### 本工作包结果

状态：`COMPLETED`

- Integration harness已进一步拆分：generic runner、flat guest image loader和x86-64 test syscall transport均为独立
  integration-only module；production build不编译这些source，原syscall override seam与dispatch顺序未改变。
- 新增`waitset-infrastructure-only`独立build/profile/receipt，单项`1/1`、pages`133/133`。该项只证明profile与runner
  基础设施，不计作waitset功能acceptance，也未增加当时的active 56项表。
- 新增internal caller-storage-backed`waitset_core`，未分配kobject type、syscall、rights或public descriptor。Core支持固定slot
  ADD/DELETE、single active wait、temporary multi-source participants、fresh level scan、`MORE`和copyout-style cursor commit/abort。
- 并发复审发现并修复attach-before-arm终止竞态：source adapter现在必须在同一source lock内attach participant、检查ready并
  publish waiter，避免reaper先settle后setup重新发布已失效storage。`active_wait` identity、one-shot end和internal scan generation
  阻止stale/double end清除后续active ownership或伪造cursor commit。
- Deterministic host覆盖包含duplicate/full/remove、ready-before-arm、active exclusion、source signal、external terminal、arm failure、
  waiter quota/allocation failure、`MORE` cursor abort/commit、双source并发signal和stale-end。每项要求deferred work、waiter usage与
  allocation/free回到基线。
- 该早期工作包当时的验证：GCC/Clang host均`35/35`；active QEMU 10轮`560/560`、pages`133/133`；production exact-marker/hash smoke PASS；
  repository static、diff check及GCC/Clang release integration artifact Gates PASS。

### 后续完成项

1. 设计并实现waitset kobject/private registration owner，明确core、registration、source strong ref和capability dependency的
   生命周期；关闭last capability close、source callback和active wait之间的循环/UAF风险。
2. 增加Endpoint READABLE与shape-WRITABLE source adapter，复用Endpoint source lock下check-and-arm，不复制blocking syscall
   adapter；先做host race/fault矩阵。
3. 增加Process EXITED adapter，只在`PROCESS_DEAD`发布，exit record仍由现有NONBLOCK Process Wait读取。
4. 接入scheduler association、deadline、one-shot token和waitset-handle dependency后，再冻结experimental descriptor/syscall/right
   allocation；在此前继续禁止public ABI exposure。
5. 将`waitset-infrastructure-only`替换为真实waitset targeted QEMU profile；只有Endpoint/Process heterogeneous wake、timeout、
   cancel、revoke、thread death和page/quota baseline全部通过后，才计作Phase 6.1 acceptance。

### Phase 6冲刺结果

状态：`COMPLETED; CLEAN MILESTONE AND UART VERTICAL NEXT`

本包按依赖顺序推进，避免在one-shot waiter仍不可复用时提前接scheduler或public ABI：

1. `waitset_core`增加owned active epoch。Operation持有owner reference；正常`wait_end()`或thread-death/abandon导致的最终release
   都能幂等清除`active_wait`，不推进未commit cursor。提供锁内retain active operation的callback入口，禁止外层直接读取raw
   `active_wait`。
2. Endpoint operation-aware waiter改为source lock内participant attach + readiness check + publication；waiter在callback quiescent且
   participant settlement前清除operation binding，允许同一private registration跨多次wait复用。WRITABLE shape包含inline、
   attachment count和slice bytes，只承诺queue admission，不承诺后续allocation/quota成功。
3. Process waiter增加显式operation participant和callback-owned状态；只有`PROCESS_DEAD`为EXITED-ready。Collection callback必须在
   participant settlement前清除waiter binding，DELETE/owner destruction不得抢先释放registration storage。
4. Private waitset owner持有registration allocation、source strong reference和existing `RESOURCE_WAITERS` registration charge；
   active operation临时持有owner reference。此包不复用伪kobject type，不分配public object/syscall/right。
5. Host验收覆盖active epoch release fallback、reusable Endpoint/Process waiter、source callback vs detach/delete、heterogeneous
   Endpoint+Process wait、last owner/source ref和allocation/quota/deferred baseline。

Phase 6.1 waitset当前已完成：

- `waitset_private`已转为单一kobject-backed owner；registration持有真实Endpoint/Process strong ref、
  `RESOURCE_WAITERS` charge、frozen source authority和REVOKE_ONLY dependency。
- 修复Endpoint/Process callback-owned waiter在`operation == NULL`窗口误报quiescent的UAF/reuse风险。
- `waitset_core` allocation已移出core spinlock，并拆为prepare/arm两阶段，使scheduler、deadline、token和
  waitset-handle dependency可在source arm前安装。
- Endpoint WRITABLE capacity增加时唤醒全部当前admissible waiter；ADD在publication前验证完整send shape。
- Public Experimental Waitset epoch 1已分配`0x7f000305..308`、`KOBJECT_TYPE_WAITSET=27`、CONTROL/WAIT
  rights、CREATE_WAITSET authority和fixed descriptors；public waitset禁止transfer/delegate。
- Blocking execution wrapper接入scheduler association、absolute deadline、one-shot wait token和active waitset
  authority dependency；copyout只在records与descriptor全部成功后提交round-robin cursor。
- GCC/Clang host均`37/37`。独立`phase6-waitset` QEMU profile现为`6/6`；Release 10轮`60/60`、
  pages`133/133`。覆盖internal Endpoint+Process heterogeneous source、ring3 CREATE/ADD/NONBLOCK
  WAIT/DELETE、blocking timeout、token cancel、source revoke/close和blocked thread death。

Phase 6 call/completion已完成：

- 新增internal `call_completion` terminal core，以`wait_operation`作为唯一terminal和storage ref domain。
- Reply、cancel、timeout、server-dead和server-dropped为immutable exactly-once terminal；completion read可重复。
- GCC/Clang call host suite执行64轮reply-vs-cancel竞态并要求恰有一个winner，operation/quota/allocation回基线。
- 独立`phase6-call-completion` QEMU profile为`2/2`；Release 10轮`20/20`、pages`133/133`。覆盖terminal
  matrix与public submit/receive/reply/read/cancel、finite deadline和copy fault；该profile不计入当时的active 56项或waitset profile。
- `KOBJECT_TYPE_CALL_COMPLETION=28`已成为单一capability-safe call identity；caller completion与server reply
  以不相交rights引用同一object和terminal storage。
- Endpoint已加入tagged call entry。Accepted线性化点将completion capability publication与enqueue合并；server
  receive将one-shot reply capability publication与dequeue合并。Reserved handles在commit前不可lookup，abort不dequeue。
- Experimental Call epoch 1已分配`0x7f000600..604`，实现submit、receive、reply、completion read、cancel
  descriptors、runtime wrappers和production dispatch；reply使用consume-only publication，确保REPLIED先于detach callback。
- Finite absolute deadline participant和public ring3 profile均已完成。历史receive capability rollback、reply authority
  revoke、server lifetime death、reply copyin fault和completion copyout fault均有定向证据；这些证据不覆盖当前
  pending的output precommit publication与可回滚server-binding迁移。首版边界见
  `doc/abi/experimental/call-design.md`。

Notification不作为独立首版object ABI加入本轮；counted/edge notification、persistent subscriptions、overflow/ACK
继续按waitset deferred scope保留。Call/completion public vertical、独立QEMU profile、integration growth Gate和
历史Phase 6功能software/QEMU Gates均已关闭；新的output transaction迁移作为基础正确性Gate单独pending，不回写
历史checkpoint。其后继续用户态COM2 UART纵切。完整Phase 7
implementation不因机制准备完成而自动开放。

## 相关文档

- 文档导航：`doc/README.md`
- 工程 Review 规范：`doc/engineering/review-standard.md`
- 历史 Phase 2 core Gate：`doc/archive/gates/phase2-core-2026-07-24.md`
- 构建与产物 Gate：`doc/gates/build-and-artifact.md`
- 当前并发实现：`doc/implementation/concurrency.md`
- Runtime payload supervisor纵切：`doc/implementation/integration-supervisor-manifest-spawn.md`
- 当前能力与阅读入口：`README.md`
- 长期设计：`doc/roadmap/`
- Phase 3 checkpoint ABI：`doc/abi/checkpoints/phase3-v1.md`
- Phase 4 checkpoint ABI：`doc/abi/checkpoints/phase4-v1.md`
- 被取代的 Device V1 checkpoint：`doc/abi/checkpoints/phase5-device-v1-superseded.md`
- ABI 生命周期与重置规则：`doc/abi/lifecycle.md`
- Phase 推进流程：`doc/engineering/phase-workflow.md`
