# Zero 当前未完成工作

本文只记录尚未完成的实现、验证和发布工作。阶段执行顺序、固定数值和停止条件以
`doc/implementation/storage-runtime-mainline.md`及对应Gate为准；长期架构边界以`doc/roadmap/`专题和
`doc/roadmap/microkernel-boundary-audit.md`为准；VT-d阶段1的冻结契约以
`doc/implementation/vtd-deny-all-activation.md`为准。
Silent boot、structured ring、diagnostic NMI与production completion的冻结契约见
`doc/implementation/silent-boot-diagnostics.md`。

全局微内核边界审计见`doc/roadmap/microkernel-boundary-audit.md`。该审计不是实现进度，但其BLOCKER
必须在相关ABI扩展或promotion前完成contract reset；不得以当前代码方便、减少userspace round trip或已有
实验性consumer为理由绕过。当前跨专题前置项包括：

- 重置Device workflow、syscall interception和native hostcall中的kernel policy surface。
- 统一所有formal wait为`wait_operation + participant`，并在rich supervision前分离`PROCESS_EXITED`/`PROCESS_REAPED`。
- 建立唯一boot trust chain、canonical state hierarchy和kernel safety constraint词汇，拆开manager/registry/service authority。
- 明确mapping creation authority与ongoing mapping effect/lifetime，尤其是MMIO、DMA、IRQ、debug overlay和owner-bound shared mapping。
- 收窄boot policy、manifest、loader、compatibility和rich profile parser到userspace；kernel只消费bounded enforcement metadata和typed launch/claim plan。
- 将worker、cleanup debt、registry transaction、firmware worker和test seam的上限与production artifact隔离写入Gate。

## 当前进行中

### Foundation cleanup before Storage ABI

状态：审计完成，必须先于Storage ABI分配和大规模实现推进。

- Device V1 regression机制、syscall/rights/object type、旧payload、专属hook和无实际消费者的相关测试已删除；未建立新tombstone，历史追溯依赖Git history。
- 删除`ipcbuf`、`wqueue`及旧scheduler wait相关的无价值archive/专属数据记录；保留当前设计事实，不保留无人阅读的历史副本。
- 将C/NASM/Make/runner使用的syscall、rights、object type、wire/profile和artifact常量统一迁入Scaffold单一登记与生成路径；清除production和integration中的手写raw ABI literal及平行脚本包装。
- 将测试、故障注入和数据处理需求收敛到Scaffold的production-neutral抽象；删除production编译图中的legacy weak hook、兼容wrapper和测试旁路。
- Page-granular Ownership Handoff Stream已明确延期为未来扩展，不属于当前基础实现、ABI分配或稳定性Gate；保留其
  fault reservation、双向per-page ownership、alias gate、TLB/cache/DMA ordering、terminal ownership matrix、
  quarantine/reclaim authority、hard resource bounds和backpressure作为未来重开时的前置contract，普通memory_object/slice不变。
- 明确无外部消费者的experimental allocation可删除并重新分配；只有真实外部消费者、持久化数据或明确兼容承诺才保留不可复用编号。
- 冻结并实现process lifetime scope：普通child默认随parent退出进入异步subtree termination；只有
  显式detach/adopt到明确supervisor/service scope后才能存活。scope ownership、创建/转移原子性、
  cascade预算、wait/reconcile、cleanup debt和watchdog必须先于process ABI实现冻结。production init
  退出继续直接panic，不提供scope外逃逸路径。
- 分离descriptor version、ABI epoch、serialized wire version和persistence generation的字段与生命周期规则。
- 将receipt、integration oracle、fatal dump和runtime manifest的基础`key=value`词法收敛为统一契约：裸值默认是字符串，
  禁止`key=`隐式空值，空字符串/空数组/无值分别使用`""`、`[]`/`(null)`显式表达；通用parser不推断数值进制，
  由schema validator解释字段类型。迁移完成前不得新增依赖旧空值或裸逗号数组的格式。
- 冻结Storage的userspace session模型：block/partition/filesystem/VFS session默认不新增kernel kobject，使用service session、capability和generation语义。
- 修正memory accounting的backing ownership，避免共享mapping重复计费；为memory object超过512 KiB的payload决定chunked backing或分层metadata方案。
- 收口reaper/account budget、IRQ certified reclaim和manager/driver revoke的基础Gate，避免Storage restart依赖未证明的资源回收。
- kernel console抽象及其register/unregister、snapshot/pinning和lifecycle test已删除；`printk()`
  与仅向显式debug/test authority开放的受限`SYSCALL_DEBUG_WRITE`只写bounded kernel diagnostic ring，
  不再同步调用COM1；普通用户日志必须通过observability IPC。正常启动期串口初始化也已删除，
  COM1仅由panic/fatal路径的唯一owner停止其他CPU后初始化并用于终态转储。
- 实现attenuated kernel-log-read capability和sequence/gap语义；由用户态observability service
  读取kernel ring，普通用户日志通过IPC进入该服务，再按配置连接用户态UART/file/network后端。
  当前不预留stable low-core syscall number：未分配编号由dispatcher统一返回`-ENOSYS`，而该接口
  仍属于experimental observability area。冻结authority/capability、reader cursor、sequence与
  overwrite gap、blocking/nonblocking、record framing、buffer contract、错误和reader/service
  生命周期后，再登记独立的`0x7f...` area并分配编号；不为追求读写相邻而提前占用公共编号。
  `SYSCALL_DEBUG_WRITE`当前仅作为受限bootstrap/integration marker seam保留，不是普通用户日志API；
  observability service具备独立调试和日志发布能力后，应删除该syscall、授权字段、dispatcher分支、
  integration override及全部调用方，不保留兼容wrapper或numeric alias。
 - 将COM1收缩为所有build共有的x86 terminal dump transport：正常运行期间kernel不初始化、不访问；
  terminal owner先保存primary context并停止其他CPU，仅在terminal路径中重新初始化COM1，优先输出
  typed reason、build ID、image base、exception/register和有界stack trace；随后以fatal-safe方式尽可能
  导出全部可用kernel ring及sequence/drop信息，再best-effort输出其他secondary sections。
  第一批stop-first迁移已完成：唯一owner election、`PREPARING/STOPPING/TERMINAL`状态、per-CPU
  一次性ACK、远端无串口写入、owner COM1重新初始化和stop结果唯一性均有Release QEMU证据。
  第二批已增加独立versioned envelope/panic/exception/IST/stack/stop/ring section、panic与普通
  exception的bounded frame-pointer trace，以及基于odd/even commit generation的32 KiB bounded
  byte-ring可用内容；payload以hex编码避免delimiter注入，并使用原子byte access覆盖stop不完整时的
  并发writer。后续包已补齐per-CPU完整context、dump-wide UART budget、永久busy注入和typed不完整stream receipt；
  该主线剩余项为最终用户态kernel-log-read ABI及旧`ring.v1` shadow删除条件。
- 迁移integration与production oracle，普通PASS、boot dump和ready marker不得继续依赖kernel
  COM1输出；fatal COM1 dump、用户态UART输出、kernel-log reader和target completion必须成为
  可区分的证据通道。
  QEMU integration已改为typed terminal finish：测试到达pass/fail终点后由唯一owner停止其他CPU、
  接管COM1并输出`test-pass`/`test-fail` envelope及有界完整ring，Scaffold oracle从terminal dump
  解码ring后验证completion和required marker。production EFI ready smoke的独立acceptance-completion
  artifact也已接入：shipping init保持常驻；只有隔离变体在最后ready assertion后`process_exit(0)`，kernel
  在首次退出线性化中消费一次性authority并输出`reason=production-acceptance`、strict
  `zero.dump.production.v1`、stop及ring。runner不再轮询live marker，只接受完整decoded completion，随后
  使用普通QMP quit收尾；generic、device-acceptance及VT-d deny-all focused QEMU均已通过。非零退出仍进入
  production-root panic terminal dump。首个init fail、kernel fatal、COM2 payload mismatch、QMP quit unknown/no-replay
  和shipping timeout证据矩阵已由隔离Debug/Release focused profiles验证；`expected_outcome`现为strict production receipt
  contract并与terminal reason交叉验证。Production deadline NMI也已启用：guest把LINT1固定编程为NMI delivery，
  非fatal-stop、diag-ready的vector 2 NMI输出`kind=diagnostic reason=nmi-snapshot entry=architectural-nmi origin=unknown`
  有界snapshot；runner在observation deadline先durable发布diagnostic intent再`inject-nmi`并按降级矩阵分类，
  隔离Debug/Release `production-deadline-nmi-smoke` profiles通过，receipt固定`diagnostic_verdict=no-pass`。
- 按`doc/implementation/silent-boot-diagnostics.md`分阶段实现silent boot诊断。第一包的256-slot append-only structured
  sidecar、boot/production/VT-d progress、fatal shadow export、strict decoder和独立poll iteration budget已实现；第二包的per-CPU
  one-shot crash slot、capture-before-ACK/election、`CPU_DIAG_READY` targeting、bounded `capture.v1`及terminal-owner NMI返回也已实现，
  并有SMP4、owner self-NMI和partial-AP x2APIC/xAPIC QEMU证据。第三包的dump-wide UART byte/poll/record/frame budget与strict
  `cpus.v1`完整per-CPU capture serialization也已实现；第四包已完成永久UART busy fault injection、Debug/Release bounded-exit Gate
  和`diagnostic_verdict=no-pass` typed host receipt。可靠QMP package 5a也已完成：bounded connect/reconnect、strict greeting与
  capability negotiation、attempt-scoped command ID、matching response、event/mismatch retention、`accepted/rejected/unknown/unavailable`
  outcome、side-effect command no-replay、durable `scaffold.qmp-journal.v1`及hash-bound atomic receipt publication均已接入现有
  integration/production QMP owner。Package 5b的attempt identity基础也已接入：transaction-owned UUID、build/artifact/RunSpec identity、
  QEMU host boot ID/PID/start ticks/executable identity、serial final offset/hash及QMP socket identity统一写入durable
  `scaffold.attempt-journal.v1`并由receipt绑定。NMI前diagnostic intent也已实现：connected attempt-bound QMP session先原子发布
  one-shot token、QMP command ID和pre-command serial observation，再发送`inject-nmi`；capture严格交叉验证attempt、QMP和serial relation，
  不把该observation夸大为精确因果ordering；intent一经发布
  Debug verdict永久禁止PASS。Guest boot nonce也已实现：kernel entry一次性尝试bounded `RDSEED`，失败后完整回退bounded `RDRAND`，
  两者不可用时明确提交`unavailable`；fatal envelope中的strict `zero.dump.boot.v1`由Scaffold绑定到attempt UUID。默认、禁用RDSEED及
  同时禁用RDSEED/RDRAND的QEMU路径均已验证，独立boot不会复用nonce。独立production acceptance completion
  及其失败证据矩阵已完成，Production deadline NMI已启用：guest LINT1固定NMI delivery，diag-ready非fatal-stop NMI输出
  `kind=diagnostic reason=nmi-snapshot entry=architectural-nmi origin=unknown`；runner在observation deadline先发布durable
  diagnostic intent再经QMP `inject-nmi`，有界等待snapshot并按降级矩阵分类，focused Debug/Release profiles通过。
  后续必须保持PASS只来自diagnostic intent前的guest
  completion；guest NMI evidence只声明`architectural-nmi/origin=unknown`，QMP来源只由host receipt记录。

### Device graph、firmware provider与builtin driver清理

状态：核心边界与不变量已由`doc/roadmap/device-graph.md`冻结；精确ABI编号、record layout和分阶段
implementation contract仍待后续冻结。不得继续扩展现有`device_t`、`driver_t`、`bus_t`或增加新的kernel builtin driver。

- 冻结微内核长期边界：kernel只保留设备发现所需的基础事实整合、资源仲裁、隔离、claim、revoke和
  capability约束；所有普通设备driver均为独立userspace service。删除遗留`driver_t`/`bus_t`、
  linker builtin-driver registry、generic probe/bind流程及只服务该模型的测试和兼容字段。
- 盘点当前HPET、Bochs VGA、AHCI、Gen9和PCI/platform probe路径：将仍属kernel基础设施的时钟、
  interrupt、IOMMU或early framebuffer事实转成显式typed boot步骤或resource provider；将诊断性
  hardware操作迁入host/integration fixture或userspace driver，不以新wrapper保留builtin driver模型。
- 设计跨架构firmware provider contract。Provider只发布provider identity、稳定provider-local key、
  immutable/versioned evidence、原生关系和受限query/event operation；ACPI namespace pointer、DT node
  offset/phandle、UEFI handle及未来其他固件对象只能存在于provider-owned attachment，不能进入通用
  `device_entity`字段或演化为按架构扩张的union。
- 定义kernel-owned operational device graph：稳定entity identity、incarnation/resource/topology
  generation、lifecycle、零个或多个firmware attachment、bus facet、claim group及typed relation。
  Parent/child只可作为展示投影；`BUS_PARENT`、`FIRMWARE_CONTAINS`、`DESCRIBES`、`INTERRUPT_PARENT`、
  `IOMMU_GROUP_MEMBER`、power/clock/reset/DMA dependency等关系必须独立表达。
- 以bus facet隔离PCI、platform MMIO及未来架构总线语义。Firmware provider发布host bridge及native
  evidence，PCI等enumerator发布function facet；通过显式reconciliation transaction关联ACPI `_ADR`、
  DT PCI `reg`或其他provider证据。未匹配的PCI evidence保持unresolved，不得静默降级成platform device。
- 设计不丢失provider语义的resource descriptor：保留resource identity/generation、producer/consumer、
  source address domain、translated address、window/range、cache、sharing/exclusivity、operation rights、
  provenance及native extension。Interrupt以domain entity、native specifier和normalized attributes表示，
  不把ACPI GSI、DT interrupt cells、IOAPIC或MSI提前压成单一`irq`整数。
- 将现有Device Discovery Catalog改为device graph的受权投影，而非独立手写扁平数据库。投影按rights暴露
  entity summary、relation、bus facet、normalized resource和可选provider detail；property/record namespace
  必须可版本化扩展，不能每增加一种firmware provider就修改core固定key allowlist。
- 立即重置当前Experimental Device Catalog ABI：推进epoch并同步迁移全部consumer，不保留旧syscall、
  record、typedef、numeric alias或translation shim。替代ABI同时移除PCI-specific private binding和每IRQ
  专用wait/read/ack形状。
- 统一built-in kernel基础设施与userspace claim使用的MMIO、PIO、IRQ、PCI config、DMA/IOMMU及可变
  clock/reset资源仲裁。Exclusivity绑定到entity、claim group或具体resource，不依赖PCI singleton特例；
  provider/resource变化按generation阻止新claim并触发有界revoke。
- 分阶段迁移：先删除空`stage_hook`和不可用AHCI D2 backend等负资产；再移除builtin driver framework；
  随后引入provider attachment、operational device graph和trusted requester reconciliation，以现有ACPI/PCI tree
  仅作为临时只读诊断投影；再由graph生成Catalog projection并接入最小`INTERRUPT_EVENT`。在这些authority facts
  和generation闭合前，不开放任何userspace device claim、DMA authority或driver bootstrap；最后实现DT及其他架构
  provider并删除临时tree。
- 修复当前uACPI过渡实现的独立正确性问题：mapping失败返回`UACPI_MAP_FAILED`、区分immutable table与
  SystemMemory OpRegion mapping、停止永久UC/no-op unmap、澄清SCI已unmask但GPE/Notify worker缺失、避免
  `cli`后执行S5准备AML，并为逐SSDT/`_INI`失败建立结构化Gate。
- 完整uACPI最终迁入独立userspace `firmware_service`。Kernel保留boot-critical ACPI typed facts、SCI/PM
  mechanism和scoped OpRegion broker；EC/GPIO/SMBus/I2C/SPI/UART OpRegion委托对应controller service。
- 建立通用`INTERRUPT_EVENT`作为设备IRQ、SCI及未来MSI的共同机制：non-wrapping sequence、persistent
  delivery、coalesced/overflow、waitset source、exactly-once ACK、verified mask/rearm和owner-death revoke。
  SCI只增加provider-specific source snapshot，不建立第二套事件生命周期。

### Scaffold plan与事务编排

- **配置权威约束**：Scaffold不得在Python backend中写死OVMF、QEMU或其他宿主工具路径；统一由`scaffold.toml`的
  `[runtime]`默认值及profile override解析，执行、identity查询和receipt必须使用同一resolved值。后续发现新的宿主环境
  常量时先进入typed config，不增加Python fallback literal。

状态：Release编排迁移已完成；统一plan graph的进一步泛化、typed日志和长期缓存策略尚未完成。

- 强制长期边界：日常开发仅使用Make完成基本编译/链接/打包、简单构建变体、简单运行和手动调试；Make不承担自动测试矩阵、复杂故障注入、自动PASS/FAIL判定、测试证据归档或release验收。Python Scaffold明确定位为自动测试框架，独占自动测试的host侧配置、计划、运行、判断、日志、证据和receipt；只有BuildTransaction内部的BuildBackend可以受控调用Make，Check/Debug/Release/Image不得直接或间接调用Make或项目脚本。Debug需要artifact时只能声明并解析BuildTransaction依赖，不能在Debug backend内自行触发Make。guest C/NASM保留target语义oracle。

- 冻结`scaffold.toml`/profile TOML schema；TOML是唯一人工配置源，禁止JSON和TOML并列维护同一配置。
- 建立`BuildSpec`、`RunSpec`、`ArtifactSet`、`TaskNode`、`ExecutionPlan`和`BuildResult`模型，并为派生JSON固定schema identity。
- 实现`dependency_resolver`：显式解析`debug -> build -> artifact -> manifest/staging -> runner -> evidence`，不复制Make源码依赖。
- 让Debug profile支持`ensure/reuse/never` build策略、精确BuildResult匹配和stale artifact拒绝。
- 将当前硬编码debug profile迁移到TOML，支持runtime manifest和多seed/iterations/focused-profile矩阵，而不扩大Build Variant。
- 当前integration RunSpec已由TOML提供profile、iterations、seed、named `inject` array、expected test count和QEMU/oracle配置；active、active-device、endpoint、wait-operation、phase6 waitset/call-completion及3个fatal-stop Debug profiles均已登记。Python helper已接管测试boot media、QEMU进程组、timeout/QMP、serial settle、completion/fatal协议和业务oracle；runner只保留source ESP snapshot和最终readback。
- **Named manifest injection normalization任务包**：实现迁移已完成，仍需随当前dirty主线完成clean full milestone publication后从本文件移除；在该publication完成前不得新增injection、重建AHCI fault Gate或冻结runtime manifest schema。当前七个manifest injection均有唯一typed ID；Host保留原始有序selection，Guest一次解析为bounded typed set，completion/boot dump/oracle/receipt统一使用`inject=[name,...]`。
  - 已删除phase4 coverage alias、无consumer注册项、raw fatal-stop bit、mask反向展开和runtime/evidence `inject_mask`；scheduler interleaving、phase4 coverage hit和fatal fault injection现为独立domain。
  - Host/Guest均拒绝duplicate、unknown、removed phase4 alias、quoted/whitespace/trailing-comma非canonical数组；active manifest与payload副本由receipt重新解析并逐字段核对。
  - `fatal-owner-nmi`已有Release profile和milestone step；Debug/Release interleaving、fatal、partial-AP、UART-busy与typed receipt回归已通过。
  - 剩余完成判据仅为clean tree上的full milestone receipt及对应commit publication；AHCI在具备真实ATA target后只以新named injection和DebugSpec重建，不恢复旧数字Gate。
- ReleaseSpec已禁止raw command并完成Host Debug、GCC/Clang Debug/Release Build、integration artifact、全部QEMU profile、generic/q35 ProductionArtifactSet、exact-hash smoke和strict runner receipt迁移。旧Make release composites、shell matrix、archive脚本与`milestone-snapshot`已删除。
- 2026-08-09 dirty-tree全图acceptance当时除SMP8外均PASS；后续已确认SMP8根因为
  `boot_env_begin()`在EFI栈上的约164 KiB自动对象并完成修复，TCG SMP1/2/4/8、KVM SMP8及
  KVM `max,-vmx` SMP8均已通过。`active-release`首次在Phase4第7轮timeout，精确重放PASS。
- Repository CheckSpec已迁入`scaffold.toml`并覆盖25个Gate；`./scaffold check repository`和对应plan是自动测试框架的聚合入口，`make check-repository-static`已删除。单项Make检查不再作为自动测试聚合入口；日常开发只保留基本构建、简单运行和手动调试所需的Make内容。
- AHCI mask 8/16/32 marker在当前QEMU拓扑不可达：runner只提供virtio ESP，ICH9 AHCI仅发现port 2 ATAPI并跳过，没有ATA command path。旧Make Gate和shell编排已删除；需在AHCI/storage测试介质提供真实ATA target后以新DebugSpec重建。
- 旧relocation Gate只生成`EFI/BOOT/BOOTX64.EFI`，缺少当前runner强制要求的integration manifest和runtime payload。旧入口已删除；重建时必须让Relocation BuildResult进入正常ImageSpec。
- `scaffold image qemu-integration`已提供持久化test boot media；Debug可通过`--image-result`复用并双重校验已有介质。当前FAT32构造明确不可复现且非release，相同输入默认复用，显式`-f`才重建。
- 生成受限`build.mk`/Make include fragment供静态Makefile消费；不生成完整Makefile，不生成任意shell规则，生成输入纳入plan identity。
- 将C/NASM/Make/runner常量和artifact metadata接入Scaffold单一生成路径，清除平行profile解析脚本。
- 增加`scaffold plan`或等价dry-run输出，展示节点、依赖、输入identity、将复用的BuildResult和实际命令。
- 设计BuildResult索引、并发build/debug锁、取消/超时传播、结果保留和失败证据清理策略。
- 将BuildResult索引继续收口为仅以完整Build identity为权威，移除或明确标记profile latest convenience文件，支持同一profile的多compiler/mode并存而不产生错误复用。
- 为config、generator、plan、generated fragment、BuildResult和DebugResult增加schema validation、确定性排序和最小单元测试。
- 冻结Scaffold registry TOML作为跨语言常量唯一登记源；实现C header、NASM include、Make fragment和canonical JSON mirror生成及exact-value交叉检查。
- 将Scaffold内部命令执行统一为结构化argv；消除当前Build通过`sh -c`拼接Make命令的路径，shell只允许显式、受审查的runner边界。
- 将compiler identity、Make变量、受控环境、generator版本、config hash、generated fragment hash和artifact identity完整写入BuildResult，拒绝隐式环境改变造成的错误复用。
- 为plan resolver增加循环依赖检测、确定性拓扑排序、明确失败节点和可解释的`plan`/dry-run输出。
- 规定同一artifact/profile的并发Build、Debug和staging锁；取消时有界终止子进程组并保留最小失败证据。
- 设计artifact/BuildResult缓存与保留策略：缓存只按完整identity命中，成功结果可清理，失败和超时结果按证据策略保留。
- 将production QEMU/Make子进程以及integration剩余ESP/serial/oracle迁入Scaffold统一DebugSession；integration QEMU process-group、timeout QMP quit和TERM/wait/KILL/drain已由Python supervisor接管，terminal reason仍需从shell迁入。
- 删除自动测试事务中的Make和项目脚本包装边界：Debug的`ensure`不得从Debug backend调用Make，必须通过显式BuildTransaction依赖取得BuildResult；Release production smoke不得直接启动`tools/scaffold/production_runner.py`，必须迁入Scaffold内部backend。外部基础工具（编译器、QEMU、镜像工具、Git读取命令）只能通过受控middleware调用，不能成为项目脚本生命周期owner。
- 实现`live/on-failure/quiet`统一输出策略和`host/qemu stdout/qemu stderr/serial/qmp/events/result`分离日志通道，禁止runner内部延迟或隐藏输出。
- `-P`/`--build-policy`和`--output live|on-failure|quiet`已接入，Build/Check/Debug共用Python输出层；下一步拆分qemu stdout/stderr、serial和QMP typed channels。
- 将所有运行默认值收回TOML ProfileCatalog；Make、shell和ambient environment不得为RunSpec字段补默认值或静默覆盖。
- 为debug profile声明runner requirements和oracle全集，修复EFI relocation等调用通用runner却缺少manifest/payload的隐式输入冲突。
- 构造带角色的immutable ArtifactSet并在运行前后复核EFI、payload、manifest、OVMF、symbol和disk/ESP；删除文件后缀猜角色逻辑。
- 将receipt parser改为strict schema：unknown/duplicate/missing/illegal identity全部fail closed，并绑定完整RunSpec、ArtifactSet和oracle identity。
- strict receipt key/schema校验已实现；继续把RunSpec identity、ArtifactSet identity、oracle identity和值域写入receipt并强制匹配。
- 统一transaction private root、cleanup和atomic result publication；删除可预测`/tmp/foo.$$`、late trap和cleanup错误中断证据保存的路径。
- 迁移后删除无watchdog的`Makefile run-only`自动化入口；需要交互运行时提供明确的interactive-only Scaffold profile。
- 合并三个重复host-test脚本、三份EFI转换命令和两套QEMU evidence/cleanup逻辑；保留业务oracle，不保留重复shell生命周期实现。

### Userspace service topology contract

状态：职责边界已确认，具体Service Record和状态wire contract尚未冻结。

- 明确`system_manager`只是Ring 3 service lifecycle/policy orchestrator，不复制systemd的PID 1、cgroup、namespace、socket activation或journald实现。
- 冻结`system_manager`、`device_manager`、Registry、provider、VFS和ordinary application的职责表与authority lineage。
- 固定命名约定：只缩写领域词（如`mod_manager`、`sys_manager`、`dev_manager`、`ver_controller`、`svc_registry`、`blk_provider`），保留职责后缀完整。
- 为driver、block/filesystem provider、VFS和普通service共享最小lifecycle envelope（identity、process/domain、generation、
  dependency references、state）；claim/session handles、restart policy、cleanup debt和service-specific payload使用
  typed extension或owner-local record，不建立大而全Service Record framework。
- 统一启动期bundle加载与运行期手动加载的manager验证、claim、READY、publish和restart路径。
- 以`module_manager`统一system component验证、依赖、版本和启用策略；其内部先实现`ver_controller`，负责staging、generation、激活和回滚。普通应用包不自动进入该namespace。
- 以低权限observability service收集日志、事件、receipt和crash evidence；只授予attenuated
  kernel-log-read capability，普通用户日志走IPC，串口发布依赖用户态UART service；它不决定
  restart、不持有driver authority，也不阻塞kernel fault path。
- 只有出现独立权限、生命周期或故障隔离需求后，才将`module_manager`内部模块拆分为独立process。

### Bootstrap transport与userspace driver manager

状态：方向已确认，contract和实现尚未开始；当前继续使用embedded bootstrap closure。

- 冻结EFI locator、ESP可访问介质、bundle-set/bundle/member wire、各层最大长度、对齐和candidate resource格式；bundle是可承载
  多个独立component member的容器，EFI可交接`base-system`和一个或多个storage-unlock driver/provider bundle。
- 冻结不含driver image/profile的embedded verifier/keyring/bootstrap config/handoff最小信任根，以及bundle signature、system identity、epoch和generation policy。
- 将EFI读取的opaque物理页接入boot environment，由kernel验证handoff边界和bootstrap system-component root identity并转换为immutable sealed `memory_object`/R-only payload view；最小bootstrap verifier与manager共用验证core。
- 从首个bundle set按dependency启动受boot root policy认证的`base-system` members：先启动独立`firmware_service`并等待required graph generation，再启动受权管理域
  中的`device_manager` claim orchestration；manager读取带source generation的Catalog projection并提交bounded claim request，
  不把Catalog当作第二份authority database。
- 明确bundle成员、manager和driver都不能携带或自行铸造raw handle、BDF、IOVA或额外rights；kernel只验证graph facts、
  generation、ownership/isolation、range和revoke safety constraints，再通过正式Device claim和DMA/VT-d事务取得硬件权限。
- 增加缺失、重复、超限、hash/signature失败和generation拒绝的fail-closed证据；contract完成前不得把普通ESP文件当作driver执行。

### Phase 7 / Stage 1：VT-d deny-all activation

状态：**Stage 1A authority/evidence主干已接入并通过Host/artifact验证；production QEMU acceptance受既有启动超时阻塞，Stage 1仍未验收。**

已接入但尚未验收：

- boot调用点、production DMA32 table backing、全RID blocked image/writeback和受白名单约束的register backend；
- requester/command-engine preflight、fault vector/handler/MSI基础接线和raw FRCD persist-before-ack路径；
- `RTADDR/SRTP`、WBF、global context/IOTLB invalidation、`TE/TES`命令与轮询；
- 现有Host测试覆盖上述若干纯逻辑事务和失败注入，但不是冻结Stage 1状态机、ownership或production Gate的完整矩阵。

Stage 1A已完成的部分：

- capability-only与deny-all由`VTD_DENY_ALL_ACTIVATION=0|1`、独立object variant和独立Scaffold build/debug profile隔离；
  capability-only artifact不调用activation。
- 已实现独立runtime authority、seqcount receipt、fault/root/TE attempted/commit masks和exactly-once fatal claim；callback内
  Host断言证明fault unmask与`RTADDR`前commit已发布，commit后失败进入`FATAL_STOP`并保留硬件引用资源。
- root `RTPS`后再次readback `RTADDR`，`TES`执行双次readback；boot dump按authority/receipt输出真实runtime state，strict
  production oracle要求active receipt并拒绝`capability-only`或`translation=disabled`跨lane证据。
- GCC generic与deny-all BuildTransaction均PASS；Host为`45/45`，Scaffold unit tests为`133/133`。

Stage 1A剩余有界工作：

- 在首次fault寄存器写入前验证冻结的fault-event reset tuple；补齐三次requester readback的receipt/generation记录，并验证
  context/IOTLB invalidation actual granularity。
- 修复或重新基线化production EFI QEMU启动阻塞。当前候选与隔离commit `1f75000`的generic smoke均只出现OVMF启动行、
  无内核串口并在60秒超时；在既有generic smoke恢复前，不得将deny-all smoke失败归因于VT-d或宣称其通过。
- production QEMU恢复后运行`production-vtd-deny-all-smoke`，要求`ACTIVE`、全部commit/readback mask完整、无fatal/quarantine，
  同时复验generic capability-only lane保持translation disabled。
- Stage 1A只接受无fault的deny-all activation happy path及其失败矩阵；完整`FSTS/FRI/PPF/PFO`稳定drain、
  `FECTL.IP`/APIC quiet、final drain和双epoch真实fault delivery作为后续Stage 1B，Stage 1B闭合前Stage 1整体仍为未验收。
- Stage 1期间继续不发布AHCI，不开放DMA/pin/IOVA、allowing domain、requester attach或userspace DMA claim。

### Phase 7 / Stage 2：DMA/IOVA primitives与AHCI claim

状态：未开始。

- 实现4 KiB、低4 GiB、direction-bounded IOVA allocator和typed DMA role/page pin accounting。
- 实现单trusted singleton requester的blocked domain、attach/block、IOTLB completion和generation ownership。
- 实现受控PCI config、固定AHCI identity/BAR5/Command范围和独立controller reset。
- 冻结并实现AHCI claim commit/rollback/revoke、BAR authority和Bus Master最后开启顺序。
- 覆盖stale、越界、错误direction、faulted generation、unmap/unpin前quiescent barrier及baseline Gate。

### Phase 7 / Stage 3：Ring 3 AHCI只读Block Service

状态：未开始。

- 固定port 0、slot 0、polling、单PRDT、单sector `READ DMA EXT`。
- 实现形式独立的backend-neutral `block_provider`及generation-bound service handle；首版可透明转发AHCI，ABI允许有界byte range但首个profile只开放单sector READ。
- 加入request bounds、timeout、controller fault、revoke和restart语义及Host/QEMU证据。

### Phase 7 / Stage 4：GPT partition view

状态：未开始。

- 实现GPT primary/secondary header与entry CRC、范围、唯一性、重叠和一致性检查。
- 固定单只读FAT32分区拓扑，拒绝越界、异常sector size和不支持布局。

### Phase 7 / Stage 5：FAT32 fixed-file view

状态：未开始。

- 实现ASCII uppercase 8.3 fixed-file lookup、有限目录遍历和有界cluster chain。
- 明确EOF、短读、坏链、循环链、文件大小与分区边界检查。
- 保持只读；不实现write、LFN、symlink、repair、pager或file-backed mmap。

### Phase 7 / Stage 6A：Strict Ed25519 signed manifest

状态：未开始。

- 实现binary envelope、canonical exact bytes、strict Ed25519 verification和embedded keyring。
- 校验`ZERO-ID-ED25519-KEY-V1`、system identity、keyring epoch、minimum generation、payload length/hash和policy。
- 保持authenticated bootstrap前置；未满足时只能发布`signed-storage-development`证据。

### Phase 7 / Stage 6B：Storage-backed spawn

状态：未开始。

- 将manifest验证后的storage file view接入sealed R-only payload mapping和`spawn_transaction`。
- 保证payload identity、mapping权限、quota、child domain/capability和generation绑定。
- 增加坏签名、过期generation、hash mismatch、越界文件和重复spawn失败矩阵。

### Phase 7 / Stage 7：Production service与多Payload

状态：未开始。

- 迁移首个production userspace service到storage-backed payload。
- 冻结production init/bootstrap closure、service restart、dependency和generation语义。
- 扩展多个受manifest授权的payload，保持supervisor与kernel ownership边界。

### Phase 8：VFS Namespace、Mount、Open与Runtime FD

状态：未开始。

- 实现只读VFS namespace、mount、root identity和path/open session语义。
- 保持VFS在userspace；它只管理namespace/mount/open，成功open后由client直连filesystem/backend session，不把VFS变成数据面代理或硬件authority持有者。
- 实现runtime fd、read/close/seek同步包装、quota、capability和错误传播。
- 保持backend、filesystem、manifest和userspace service之间的generation/revoke契约。

### Phase 8.1：Native Runtime与基础工具MVP

状态：未开始。

- 冻结首个Native Image Wire V1 payload格式和loader contract。
- 实现native runtime启动、最小stdio/console、文件读取和基础验证工具。
- 证明native payload由storage/VFS/manifest链路加载，不回退到kernel embedded payload。

### Phase 8.2：Virtio-blk第二Backend

状态：未开始。

- 在Storage/VFS稳定、native runtime MVP通过后实现virtio-blk backend。
- 复用typed block service与上层契约，不引入backend-specific VFS或manifest ABI。
- 增加AHCI与virtio-blk等价读路径、故障、generation和性能基线对比证据。

## 跨阶段收口

- 每个阶段完成独立契约审查、Host矩阵、QEMU/硬件适用性说明和artifact静态Gate。
- 生产路径不得借用integration injector、test marker、legacy builtin payload或未冻结的fallback。
- 继续维护`doc/status/current.md`中的实现事实；本文件只在工作包完成或边界变化时更新。
