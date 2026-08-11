# Zero 当前未完成工作

本文只记录尚未完成的实现、验证和发布工作。阶段顺序、固定数值、停止条件和长期边界以
`doc/implementation/storage-runtime-mainline.md`为准；VT-d阶段1的冻结契约以
`doc/implementation/vtd-deny-all-activation.md`为准。

## 当前进行中

### Foundation cleanup before Storage ABI

状态：审计完成，必须先于Storage ABI分配和大规模实现推进。

- Device V1 regression机制、syscall/rights/object type、旧payload、专属hook和无实际消费者的相关测试已删除；未建立新tombstone，历史追溯依赖Git history。
- 删除`ipcbuf`、`wqueue`及旧scheduler wait相关的无价值archive/专属数据记录；保留当前设计事实，不保留无人阅读的历史副本。
- 将C/NASM/Make/runner使用的syscall、rights、object type、wire/profile和artifact常量统一迁入Scaffold单一登记与生成路径；清除production和integration中的手写raw ABI literal及平行脚本包装。
- 将测试、故障注入和数据处理需求收敛到Scaffold的production-neutral抽象；删除production编译图中的legacy weak hook、兼容wrapper和测试旁路。
- 明确无外部消费者的experimental allocation可删除并重新分配；只有真实外部消费者、持久化数据或明确兼容承诺才保留不可复用编号。
- 分离descriptor version、ABI epoch、serialized wire version和persistence generation的字段与生命周期规则。
- 冻结Storage的userspace session模型：block/partition/filesystem/VFS session默认不新增kernel kobject，使用service session、capability和generation语义。
- 修正memory accounting的backing ownership，避免共享mapping重复计费；为memory object超过512 KiB的payload决定chunked backing或分层metadata方案。
- 收口reaper/account budget、IRQ certified reclaim和manager/driver revoke的基础Gate，避免Storage restart依赖未证明的资源回收。
- 删除kernel console抽象及其register/unregister、snapshot/pinning和lifecycle test；`printk()`
  与受限`SYSCALL_DEBUG_WRITE`只写bounded kernel diagnostic ring，不再同步调用COM1。
- 实现attenuated kernel-log-read capability和sequence/gap语义；由用户态observability service
  读取kernel ring，普通用户日志通过IPC进入该服务，再按配置连接用户态UART/file/network后端。
- 将COM1收缩为所有build共有的x86 terminal dump transport：正常运行期间kernel不访问；
  fatal owner先保存primary context并停止其他CPU，再重新初始化COM1，优先输出build ID、
  image base、exception/register和有界stack trace；随后以fatal-safe方式有界打印kernel ring
  尾部及sequence/drop信息，再best-effort输出其他secondary sections。
  第一批stop-first迁移已完成：唯一owner election、`PREPARING/STOPPING/TERMINAL`状态、per-CPU
  一次性ACK、远端无串口写入、owner COM1重新初始化和stop结果唯一性均有Release QEMU证据。
  第二批已增加独立versioned envelope/panic/exception/IST/stack/stop/ring section、panic与普通
  exception的bounded frame-pointer trace，以及基于odd/even commit generation的4 KiB fatal-safe
  byte-ring尾部；payload以hex编码避免delimiter注入，并使用原子byte access覆盖stop不完整时的
  并发writer。剩余项为exact build ID、IST完整GPR、per-CPU committed record ring及drop/gap、
  其他CPU静态context、UART busy注入和最终用户态kernel-log-read ABI。
- 迁移integration与production oracle，普通PASS、boot dump和ready marker不得继续依赖kernel
  COM1输出；fatal COM1 dump、用户态UART输出、kernel-log reader和target completion必须成为
  可区分的证据通道。

### Scaffold plan与事务编排

状态：Release编排迁移已完成；统一plan graph的进一步泛化、typed日志和长期缓存策略尚未完成。

- 强制长期边界：Make只执行BuildSpec的编译/链接/打包和源码依赖；Python Scaffold独占host侧配置、计划、运行、判断、日志、证据和receipt，guest C/NASM保留target语义oracle。

- 冻结`scaffold.toml`/profile TOML schema；TOML是唯一人工配置源，禁止JSON和TOML并列维护同一配置。
- 建立`BuildSpec`、`RunSpec`、`ArtifactSet`、`TaskNode`、`ExecutionPlan`和`BuildResult`模型，并为派生JSON固定schema identity。
- 实现`dependency_resolver`：显式解析`debug -> build -> artifact -> manifest/staging -> runner -> evidence`，不复制Make源码依赖。
- 让Debug profile支持`ensure/reuse/never` build策略、精确BuildResult匹配和stale artifact拒绝。
- 将当前硬编码debug profile迁移到TOML，支持runtime manifest和多seed/iterations/focused-profile矩阵，而不扩大Build Variant。
- 当前integration RunSpec已由TOML提供profile、iterations、seed、inject mask、expected test count和QEMU/oracle配置；active、active-device、endpoint、wait-operation、phase6 waitset/call-completion及3个fatal-stop Debug profiles均已登记。Python helper已接管测试boot media、QEMU进程组、timeout/QMP、serial settle、completion/fatal协议和业务oracle；runner只保留source ESP snapshot和最终readback。
- ReleaseSpec已禁止raw command并完成Host Debug、GCC/Clang Debug/Release Build、integration artifact、全部QEMU profile、generic/q35 ProductionArtifactSet、exact-hash smoke和strict runner receipt迁移。旧Make release composites、shell matrix、archive脚本与`milestone-snapshot`已删除。
- 2026-08-09 dirty-tree全图acceptance：Host/Build/integration/generic-q35 production及全部QEMU profile除SMP8外均PASS。`active-release`首次在Phase4第7轮timeout，精确重放PASS。
- SMP8确定性失败已定性为**存量缺陷**，非迁移引入：在HEAD commit用独立worktree构建同一integration release内核，SMP8同样以QEMU status 0 + 318字节serial退出；SMP 5/6/7用同一artifact均正常。QEMU `-d int`显示early boot在RIP 0x608dc60向OVMF栈(CR2=RSP=0x7dff478)写时#PF(error 3，present+write) → #DF → 三错误复位；`-cpu qemu64`、TCG `thread=single/multi`、移除isa-debug-exit均不影响。该8-vCPU早期启动缺陷必须在内核/firmware层修复并重跑，才能生成clean milestone receipt。
- Repository CheckSpec已迁入`scaffold.toml`并覆盖25个Gate；`./scaffold check repository`和对应plan是唯一聚合入口，`make check-repository-static`已删除。单项`make check-*`继续作为底层检查器。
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
- 为driver、block/filesystem provider、VFS和普通service统一Service Record、状态、generation、dependency session和cleanup debt。
- 统一启动期bundle加载与运行期手动加载的manager验证、claim、READY、publish和restart路径。
- 以`module_manager`统一system component验证、依赖、版本和启用策略；其内部先实现`ver_controller`，负责staging、generation、激活和回滚。普通应用包不自动进入该namespace。
- 以低权限observability service收集日志、事件、receipt和crash evidence；只授予attenuated
  kernel-log-read capability，普通用户日志走IPC，串口发布依赖用户态UART service；它不决定
  restart、不持有driver authority，也不阻塞kernel fault path。
- 只有出现独立权限、生命周期或故障隔离需求后，才将`module_manager`内部模块拆分为独立process。

### Bootstrap transport与userspace driver manager

状态：方向已确认，contract和实现尚未开始；当前继续使用embedded bootstrap closure。

- 冻结EFI locator、ESP可访问介质、bundle/member wire、最大长度、对齐和candidate resource格式。
- 冻结不含driver image/profile的embedded verifier/keyring/bootstrap config/handoff最小信任根，以及bundle signature、system identity、epoch和generation policy。
- 将EFI读取的opaque物理页接入boot environment，由kernel验证handoff边界和manager root identity并转换为immutable sealed `memory_object`/R-only payload view；由manager公共路径完成driver/provider包验证。
- 从首个bundle启动受root policy认证的userspace `device_manager`；它验证/选择成员并按Catalog、INERT、claim、READY、Registry顺序拉起driver。
- 明确bundle成员、manager和driver都不能携带或自行铸造raw handle、BDF、IOVA或额外rights；kernel只向精确认证的manager接受受profile约束的claim，再通过正式Device claim和DMA/VT-d事务取得硬件权限。
- 增加缺失、重复、超限、hash/signature失败和generation拒绝的fail-closed证据；contract完成前不得把普通ESP文件当作driver执行。

### Phase 7 / Stage 1：VT-d deny-all activation

状态：契约已冻结，代码尚未实现。

- 接入`acpi_discover_devices()`之后、`driver_init_all()`之前的production activation gate。
- 实现trusted PCI requester BME=0 preflight；在table allocation前、table publication后和`GCMD.TE`前分别readback。
- 实现VT-d production register backend、DMA32 table backing、root/context/blocked-root image和writeback。
- 实现`PREPARING`、`FAULT_COMMITTED`、`ROOT_COMMITTED`、`ACTIVE`、`FATAL_STOP`状态及不可逆ownership receipt。
- 实现fault register/vector/handler setup、initial drain、unmask、FRCD persist-before-ack和bounded final drain。
- 实现`RTADDR`、`SRTP`、WBF、global context invalidation、global IOTLB invalidation、`TE`及所有readback/completion gate。
- 删除或禁用deny-all production artifact中的legacy builtin AHCI diagnostic，保持AHCI `-ENOTSUP`且不发布Catalog。
- 为fatal path加入独立`fatal_claim` CAS，保证receipt exactly-once并永久保留硬件引用资源。
- 增加Host transaction矩阵和QEMU production deny-all/fault-delivery Gate；记录machine evidence。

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
