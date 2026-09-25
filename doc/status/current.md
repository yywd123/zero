# Zero 当前实现与迁移状态

本文只记录当前工作树的实现事实、已知限制、架构偏差和验证边界。历史Phase、review、commit、测试总数及旧里程碑由Git、
`doc/abi/checkpoints/`和必要的`doc/archive/`记录，不在本文复制。下一步只由`current_todo.md`维护。

## 项目与ABI状态

- Zero处于pre-production实验阶段，面向x86_64；当前没有稳定分叉、兼容承诺、独立稳定身份或真实硬件发布记录。
- KARCH-001至KARCH-012均已确认，全部当前接口和实现仍属于实验主线。
- Production与test目标是统一消费opaque Root Bundle candidate，由userspace first verifier验证后按mode-bound launch authorization启动成员；当前
  envelope、首验证器、verified launch和Kernel closure identity链路尚未完成，不能写成Gate PASS或clean milestone。
- Construction、Wait、Memory Slice、Endpoint、Call/Completion、Device、Native Image、Spawn和Registry使用各自实验身份或纪元。
  Registry Wire V1、Native Image Wire V1和Serial TX V1只是当前实验字节格式，不构成稳定承诺。
- 低端系统调用编号不再分配给任何入口，调用未分配编号由dispatcher返回`-ENOSYS`；`include/zero/abi.h`不再拥有系统调用编号，编号owner是`include/zero/experimental/`下按职责划分的区域头文件。Device V1对象保持生命周期清单规定的状态。
- 精确成熟度、编号分配、破坏性换代和稳定分叉规则只由`doc/abi/lifecycle.md`维护。

## 当前实现

### 执行、等待与IPC

- Internal `wait_operation`是当前正式等待的统一机制：operation独立分配、引用计数并由quota记账；terminal result与detail共享唯一提交，
  participant settlement、scheduler association和最终释放使用deferred reaper，IRQ或持锁路径不执行last-reference free。
- Process Wait、Endpoint blocking send/receive、Device receipt/control/IRQ wait和private Futex均已迁入该机制；旧scheduler formal-wait
  generation/cleanup surface已删除。Waitset和Call/Completion建立在相同生命周期与终态规则上。
- Endpoint attachment使用capability-owned opaque escrow；MOVE/COPY、target reservation、receive retry和cleanup不保存caller或transport
  私有指针。Waitset输出使用单次multi-range stabilization，当前只是mapping mutation gate，不是page pin或跨段原子事务。
- Address space使用`ACTIVE -> DRAINING -> QUIESCENT -> DEAD`生命周期；CPU residency和页表操作共同持有active reference，最后引用由
  process reaper接管。远端页表更新在释放page-table page前等待TLB shootdown完成。

### Spawn、Registry与用户态服务

- Spawn到Supervisor runtime的包内契约身份绑定已实现，identity携带API/Registry epochs、issuer、软件包摘要、目标process identity和
  supervisor incarnation；迟到或失配结果进入orphan reconcile并fail closed。
- Registry actor enrollment、provider publication和publish transaction绑定同一有效契约身份；publish commit重新核对当前enrollment，
  过期或不匹配时撤销准备状态。Provider死亡和unenroll继续关闭publication、watch和endpoint关系。
- Production init使用Waitset驱动provider Endpoint和Process lifecycle；COM2 UART service已经形成真实Experimental Device consumer闭环。
- Registry watch/overflow/rescan core已存在，但production ready smoke尚未实际发送`WATCH_CREATE`/`RESCAN`；Supervisor仍以nonblocking
  `PROCESS_WAIT` poll推进部分lifecycle并管理有界cleanup debt。
- 当前bootstrap仍使用embedded closure；storage bundle、userspace firmware/device manager和VFS链路尚未替代该基线。
- 当前production/test没有统一Root Bundle envelope和首验证器后launch链路；integration仍使用独立manifest/runtime payload及embedded test
  closure。当前Kernel artifact identity也尚未由独立Kernel Closure Manifest证明不受外部component内容变化影响。

### Device、PCI与VT-d

- Experimental Device epoch 1实现Catalog/Scan/View、Proposal/Receipt、atomic claim commit及typed PIO/MMIO/IRQ authority；Device V1实现、
  synthetic payload和专属回归lane已退役。
- PCI当前只执行一次boot枚举。Topology使用`location + generation + incarnation` occupant identity、owned snapshot和值身份关系；并发rescan、
  hotplug、generation发布锁和runtime resource generation尚未实现。
- VT-d Stage 1A deny-all production happy path已闭合：DMAR proof、requester归属、blocked tables、fault MSI基础路径、root install、global
  context/IOTLB invalidation和translation enable/readback已接入独立production artifact。
- VT-d Stage 1B尚未完成完整`FSTS/FRI/PPF/PFO`稳定drain、`FECTL.IP`/APIC quiet、final drain和双epoch真实fault delivery。
  Stage 1B闭合前不得开放AHCI requester attach、DMA/pin/IOVA、allowing domain或userspace DMA claim。
- Hardware IRQ unregister后的vector和entry在本次启动内永久quarantine；只有从未安装route的reservation可取消。当前有界压力轮数受该
  安全预算约束，尚无certified reclaim。

### 启动、内存与分页

- Early direct map只映射firmware实际present页；完整同属性2 MiB范围使用PMD，部分范围使用4 KiB PTE，物理洞保持not-present。
- Early page-table projection累积ancestor/leaf NX，从firmware 4 KiB/2 MiB/1 GiB source leaf收集PAT selector，并在重建4 KiB/2 MiB
  leaf时转换；运行期大页拆分尚未保持selector。当前entry helper只按`MAXPHYADDR`验证地址部分，不是level-aware
  reserved/software-bit validator；精确允许/拒绝策略仍未裁决。
- EFI在projection前要求`IA32_PAT == X86_PAT_STANDARD`，切换CR3后kernel只复核、不重写；不满足时fail-stop。Region容量溢出被拒绝。
- AP trampoline在第一次普通C调用前建立CR0/CR4、x87/MXCSR和terminal early IDT；共享低页在全部AP ready前保持RWX，之后收紧为RX并
  对所有started CPU失效identity/direct-map alias。
- EFI relocator有界扫描dynamic/RELA表，验证source和destination均位于loaded image，并与Loaded Image protocol的base/size交叉检查。

### 诊断与production完成

- 正常kernel console和运行期COM1输出已删除；`printk`及受限`DEBUG_WRITE`只写bounded kernel ring。普通用户日志最终由userspace
  observability service负责。
- Fatal/terminal入口先提交本CPU最小capture，再由共同仲裁冻结唯一owner/reason/profile并停止目标CPU，随后按认证profile重新初始化COM1输出
  typed、versioned dump。Per-CPU capture、bounded UART、ring generation、QMP收尾、attempt identity、boot nonce、deadline NMI和strict
  receipt均已接入。
- Scaffold只接受`zero.dump.envelope.v1`的typed terminal分类：completion、fatal和diagnostic必须分别满足固定kind/reason及
  `trigger`或`entry/origin`组合；section validator要求唯一匹配primary section，`zero.dump.test.v1`严格绑定`test_result`与reason。
  Host condition source/parser/capture kind已统一为`terminal.dump`、`terminal-dump.v1`和`terminal_dump`，不保留旧名称入口。
- 当前integration completion/test result仍由terminal dump模块和对应host parser共同承载；按KARCH-010/012，userspace ABI semantic result与
  Kernel internal dump所需的schema owner、semantic-result owner、parser condition和verdict尚未分离。
- Production PASS只来自diagnostic intent之前的显式guest completion；deadline NMI只产生`architectural-nmi/origin=unknown`诊断证据，
  不能提升为guest PASS。
- Generic production和`device-acceptance`使用独立artifact personality；普通production artifact不携带Device acceptance marker或测试payload。

### 构建、Scaffold与供应链

- Make负责日常构建和手动调试；Scaffold负责自动测试、QEMU生命周期、oracle、矩阵、release事务和证据。Repository checks、host tests、
  integration及production profiles均由Scaffold配置和catalog发现，不由文档固定数量。
- 当前工作树的`repository` profile声明18项；累计共11个窄checker已删除，其中包括`check-abi-namespace`及其影子ABI数据库。
  本轮删除的是capability escrow与active wait operation两个source-shape checker，没有replacement。Profile/registry exact-set单测仍在；
  owner header、`static_assert`、显式Codec、行为测试和review分别承担局部证据，不能视为对已删除checker全部claim的等价覆盖。
- QEMU lifecycle、typed channel、retention和atomic result publication尚未完全由`DebugSession`唯一拥有，仍有旧runner/helper过渡owner。
- Integration harness按production module拆分suite，runner使用backend-neutral contract；QEMU `isa-debug-exit`只是当前completion backend，
  不代表simulator、hosted或真实硬件支持。
- Guest关键等待的absolute deadline尚未完成全量审计；global guest watchdog保持deferred，不能用于掩盖缺失的局部deadline。
- OVMF binary、receipt和license bundle均不在tracked Git闭包中。Manual Debug只消费显式提供的ignored workspace pathname；Prepare、固定Auto Debug
  profile和Release消费Prepare workspace中的exact CAS与sealed firmware/record fd，不从仓库回退输入。
- `scaffold.production-artifact-set.v1`当前只把OVMF记为typed execution input observation，不把它声明为Zero software artifact、发行成员或provenance
  证明。Release事务、完整System ArtifactSet及distribution manifest仍未闭合。
- Required `check-public-headers`已验证MIT exact allowlist、root notice投影、普通文件/祖先symlink和规范化realpath闭包；它仍从compiler basename选择ambient
  C++ driver，且subprocess未共享单一checker budget，当前PASS不能证明配对tool identity或timeout终态。
- Required `check-license-inventory`绑定当前index与精确path/license事实；现有license inventory、public header Gate和验证fixture不等于实际package/image的
  NOTICE、SBOM、Complete Corresponding Source、source bundle或release provenance。
- `scaffold.build-result.v1`当前只发布`PASS/FAIL`并使用`validations`字段，validation timeout折叠为`FAIL`；统一transaction result schema及
  typed `ERROR/TIMEOUT`仍是`build-test-framework.md`中的待确认候选。
- Zero已停止拥有仓内静态语义Analyzer、manual LLVM provisioning和相关测试；探索结果、真实提取`INCOMPLETE`及历史提交见
  `archive/semantic-analysis-exploration.md`。当前Repository source checker仍只证明各自声明的受限token、字符串或结构事实，不能外推为完整语义证明。外部Analyzer未来形成
  release后，Zero只可作为普通consumer另行提案；在确认artifact/input/result identity、失败终态和Gate owner前，不接入Scaffold、Prepare、BuildResult或required evidence。
- Prepare当前保留ordered local/HTTPS sources、per-resource OFD lock、atomic CAS、sealed firmware/record fd及consumer-private readonly snapshot；
  Archive transform、Python/toolenv、Clang toolchain和Git materialization仍未授权。

## 当前架构偏差

本节是当前实现相对已确认架构的唯一偏差登记。Architecture只定义目标和裁决；关闭动作由`current_todo.md`跟踪。

| ID | 当前偏差 | 目标与关闭条件 |
|---|---|---|
| `DEV-001` | 完整uACPI/AML仍在kernel-resident静态namespace中，当前只证明窄COM2 IRQ及冻结的GPE/Notify | 按`roadmap/device-graph.md`迁入独立userspace `firmware_service`；设备IRQ与SCI使用支持Waitset、overflow和exact ACK/rearm的`INTERRUPT_EVENT` |
| `DEV-002` | `src/kernel/device_graph/`已有core/pci/firmware/catalog/validate；core与provider已在编译期分离（`device_graph.h`不include任何provider头、`core.c`的依赖文件零provider头、core API只接收通用entity+facet）；未完成的是relation侧的provider-neutral化与owned typed fact storage的完整形态 | 建立模块目录、graph-side adapter和typed fact storage，按已冻结owner拆开依赖；文件分开本身不算关闭 |
| `DEV-003` | Kernel没有默认parent/child process lifetime scope；当前orphan reconcile只恢复显式Spawn transaction ownership | 实现父死子死及显式supervisor/service scope转移；普通应用child不得因parent退出而失去规范owner |
| `DEV-004` | Experimental Device仍公开Catalog/Scan/View、Proposal/Receipt等旧workflow object，替代graph projection/claim ABI尚未冻结和迁移 | 按KARCH-004/006/008及`roadmap/device-graph.md`建立provider-neutral projection和bounded claim；同步迁移全部consumer并删除旧对象/入口，不保留shim |
| `DEV-005` | `SYSCALL_DEBUG_WRITE`仍作为受限bootstrap/integration marker seam存在，userspace observability尚不能读取kernel ring | 冻结attenuated kernel-log-read ABI并启动observability service后，删除该syscall、authority、dispatcher和全部调用方 |
| `DEV-006` | Scaffold的QEMU生命周期、typed channel和result retention仍有旧runner/helper owner，尚未完全收拢到`DebugSession` | 迁移进程组、QMP、serial、stdout/stderr、cleanup和atomic publication；删除重复shell owner，不增加兼容入口 |
| `DEV-007` | 当前embedded bootstrap execution closure仍包含KARCH-007排除的manager、driver或storage/provider职责 | 收窄为首验证器精确代码、固定launch description、root policy、sealed candidate views和枚举能力计划；后继组件只凭已验证启动授权加载。旧closure不得作为fallback或继续扩张 |
| `DEV-008` | Guest integration profile集合同时镜像在C manifest/catalog与Python catalog/manifest parser中，尚无单一typed owner或生成闭包 | 冻结唯一target catalog owner，生成或严格派生C/Python consumer view并由repository check验证闭集、顺序和identity；`scaffold.toml`只拥有Scaffold transaction profile |

## 当前限制

- Memory object metadata当前最多覆盖128页，即512 KiB；超限返回`-E2BIG`。
- TLB shootdown仍逐页、逐target同步；`paging_lock`使用保存并关闭本地中断的`irq_spinlock_t`，尚未进入ranked lockdep。
- `address_space_t`仍暴露PGD；resident mask、per-AS generation、range batching、PCID、CPU hotplug和动态kernel顶层传播尚未实现。
- 只支持四级分页并在boot早期拒绝`CR4.LA57`；未来LA57需要重新设计user/kernel root边界。
- Capability derivation仍使用全局锁；当前quota/depth保证有界，但不承诺大规模SMP或hard real-time。
- AHCI只执行boot-time IDENTIFY和teardown，不绑定设备、不提供块服务。
- Futex只支持private基础操作；shared、PI、robust、requeue和wake-op未开放。
- Deadline由100 Hz APIC timer驱动，保证不提前到期，但可能在下一tick才完成。
- 当前QEMU证据主要绑定q35、OVMF和对应TCG/KVM配置，不能外推为其他VMM、firmware或真实硬件结果。

## 验证边界

- 当前常用验证入口是`make`、`./scaffold debug-matrix host-unittest`、`./scaffold check repository`、
  `./scaffold debug-matrix topology`及focused production profiles。精确测试集合由当前Scaffold catalog解析。
- Typed terminal代码对应的提交前工作树执行Scaffold Python host suite取得508项PASS、24项条件性SKIP；
  `./scaffold debug-matrix host-unittest --output on-failure`覆盖GCC/Clang与Debug/Release并取得4/4 PASS。
- `make`、Clang Debug/Release integration Build和Python compileall在最近对应工作树上均PASS。本轮18项一致staged index已通过
  `git diff --cached --check`和`./scaffold check repository` 18/18；该结果不能证明幸存Checker等价覆盖已删除claim。
- Typed terminal端到端QEMU验证覆盖`qemu-integration-auto-prepare-offline`、`qemu-fatal-stop`、
  `production-efi-ready-smoke`、`production-init-fail-smoke`和`production-deadline-nmi-smoke`并取得PASS。
  这些结果只证明q35、OVMF和对应QEMU环境，不能外推为其他VMM、firmware或真实硬件结果。
- 针对primary错配及`test-pass`、`test-fail`、diagnostic超时窗口的回归测试已纳入host suite；production artifact隔离和typed decoder约束仍需
  由artifact检查及行为测试持续验证。
- Interactive Auto Debug离线Prepare路径已取得focused QEMU PASS。Release `--only production-ready-smoke`正确展开
  `production-acceptance-artifacts`并取得2/2 PASS，但按partial运行规则仍只能记为`PARTIAL_PASS`。
- Generic production EFI ready和VT-d deny-all Stage 1A已有本地QEMU证据；Stage 1B、DMA/AHCI数据面、非OVMF firmware和真实硬件均未由这些结果证明。
- Auto Prepare offline `qemu-integration`已在上述typed terminal代码对应工作树重跑并PASS；focused `qemu-active-device`仍只是一轮定向profile，
  certified vector reclaim尚未实现。
- OVMF tracked删除、许可证cutover、Prepare v1和typed terminal分类修复已进入当前`HEAD`。上述验证绑定当前`HEAD`对应的最近clean checkpoint；本轮未提交
  文档修改未重新执行这些验证，且任何checkpoint都不等同于ReleaseTransaction生成的release证据。
- Release必须由clean、已提交tree上的Scaffold ReleaseTransaction生成content-addressed result和receipt；旧`milestone-snapshots/`目录及
  `make milestone-snapshot`入口已经删除。
- 当前Release实现只比较起止`content_identity`，尚未在子结果接收点、结束和receipt前验证同一`commit + content identity + dirty=false`；
  修复前不能生成可信Pre-Pivot milestone receipt。
