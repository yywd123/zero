# Zero 当前实现与迁移状态

本文只记录当前工作树的实现事实、已知限制、架构偏差和验证边界。历史Phase、review、commit、测试总数及旧里程碑由Git、
`doc/abi/checkpoints/`和必要的`doc/archive/`记录，不在本文复制。下一步只由`current_todo.md`维护。

## 项目与ABI状态

- Zero处于pre-production实验阶段，面向x86_64；当前没有稳定分叉、兼容承诺、独立稳定身份或真实硬件发布记录。
- KARCH-001至KARCH-012均已确认。KARCH-011及十五份同步规则已于2026-08-19生效；KARCH-012及直接同步规则已于2026-08-26最终落盘。全部当前接口和
  实现仍属于实验主线。
- KARCH-012 Root Bundle/Kernel closure确认契约要求：atomic commit绑定sealed INERT construction state；launch committed后默认
  不可重试，仅预声明并收费的封闭retry effect set例外；attempt/completion/Process terminal分离；Platform Launch Challenge与Observer Authority/
  Revocation分别拥有canonical owner；artifact provenance按role选择唯一typed edge。最终契约还冻结authorization-attempt/retry reservation、sealed
  pre/plan/post、Action Request/Result、顶层release attestation、Challenge KARCH-003/snapshot及完整Root Bundle反例矩阵。全部正式finding已关闭。
  当前实现仍未迁移完成，不能把架构确认写成Gate PASS或clean milestone。KARCH-013仍只记录维护者方向并保持`PROPOSED`。
- Construction、Wait、Memory Slice、Endpoint、Call/Completion、Device、Native Image、Spawn和Registry使用各自实验身份或纪元。
  Registry Wire V1、Native Image Wire V1和Serial TX V1只是当前实验字节格式，不构成稳定承诺。
- 已退役的低编号系统调用和Device V1对象保持生命周期清单规定的墓碑状态；当前分派器不实现或复用这些编号。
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
- 当前integration completion/test result仍由terminal dump模块和对应host parser共同承载；KARCH-012要求的userspace ABI typed completion与
  Kernel internal dump严格schema/owner/verdict分离尚未实现，不能把现状描述为该候选已落地。
- Production PASS只来自diagnostic intent之前的显式guest completion；deadline NMI只产生`architectural-nmi/origin=unknown`诊断证据，
  不能提升为guest PASS。
- Generic production和`device-acceptance`使用独立artifact personality；普通production artifact不携带Device acceptance marker或测试payload。

### 构建、Scaffold与供应链

- Make负责日常构建和手动调试；Scaffold负责自动测试、QEMU生命周期、oracle、矩阵、release事务和证据。Repository checks、host tests、
  integration及production profiles均由Scaffold配置和catalog发现，不由文档固定数量。
- QEMU lifecycle、typed channel、retention和atomic result publication尚未完全由`DebugSession`唯一拥有，仍有旧runner/helper过渡owner。
- Integration harness按production module拆分suite，runner使用backend-neutral contract；QEMU `isa-debug-exit`只是当前completion backend，
  不代表simulator、hosted或真实硬件支持。
- Guest关键等待的absolute deadline尚未完成全量审计；global guest watchdog保持deferred，不能用于掩盖缺失的局部deadline。
- `third-party/ovmf/`中的两个平行artifact、receipt及license bundle已经进入当前Git闭包；现有receipt仍携带baseline/forward旧role，
  `scaffold.toml` default选择202502并另有202608验证profile。既有本地QEMU观测只属于未绑定支持性证据，不是release证据。
- OVMF peer-version contract已确认，但实现仍是旧`check-third-party-receipts`通用schema和baseline/forward role。当前PASS不能解释为新contract
  已实施。删除role authority解释、runtime-to-release fallback和host dead selection属于独立的最小peer-selection清理：不阻塞许可证L1-L4，但阻塞后续public release
  和新增firmware profile promotion。只有更强provenance恢复触发条件成立并重新确认后，才进一步原子换代为OVMF-specific Receipt V1 checker/schema。
- 两个现有OVMF receipt已用OVMF-only `distribution`table固定`binary-origin-unverified`、`source_derived = false`、`reproducible = false`及artifact-license/NOTICE
  coverage incomplete；现有checker拒绝相反claim，并要求`licenses/`下每个file恰由一个component或notice record拥有。该闭合只消除来源和license file ownership歧义，
  不证明bounded artifact-license coverage或NOTICE completeness。
- 2026-08-26至27使用官方`edk2-stable202502` commit archive和构建所需submodule源码执行两处独立RELEASE X64/4 MiB构建；仓库artifact hash为
  `14a5ce424e365ff0601a4e8fdfedc3a571ca553fafd58f874b283ee4fe35f458`，两处本地输出分别为
  `5ab91cd276ab093c67d90c73eb21a66d1b1f399ed8a0ef4258b788a40a6ef556`和
  `6853ad4dd6e27cec4157c0ddad847761cad6da109e286ceb2e06b9b64574d355`。未持久化本地观测显示同一路径`cleanall`后重建保持后者不变；两处workspace输出不同，
  且都不能重建仓库artifact。当前receipt未固定Binutils、完整GCC package/LTO、BaseTools executable及workspace identity，这些tool closure缺口尚未通过
  受控矩阵逐项归因。因此202502只能保持reproducibility及`source-derived` claim incomplete；不得选择任一本地输出替换blob后提升该claim。该事实继续作为
  来源限制记录，但不再单独阻塞repository许可证切换，只阻塞bit-for-bit复现和更强正式发行声明。
- `zero.ovmf-receipt.v1`的canonical owner、candidate/release snapshot、evidence依赖和identity形状已在`doc/roadmap/distribution.md`形成
  长期候选；维护者已于2026-08-27确认第一阶段五项职责和失败边界，随后明确将第二阶段typed evidence、tool/action closure、双workspace复现和release witness
  整体延后。恢复条件是实际更强claim或真实consumer证明需要，许可证lane不得实现该schema identity或把它作为L2-L4 blocker。
- Required `check-public-headers`当前仍按原始include字符串判断domain、从compiler basename选择ambient C++ driver，且subprocess未共享
  单一checker budget；当前PASS不能证明规范化路径隔离、配对tool identity或timeout终态。
- `scaffold.build-result.v1`当前只发布`PASS/FAIL`并使用`validations`字段，validation timeout折叠为`FAIL`；统一transaction result schema及
  typed `ERROR/TIMEOUT`仍是`build-test-framework.md`中的待确认候选。
- 静态语义分析路线仍为`PROPOSED`：LSP只用于交互xref，正式Gate候选消费BuildResult绑定的canonical semantic manifest并使用受控Clang
  semantic checker；`compile_commands.json`只作为同一sealed snapshot的派生开发视图，Sparse和Coccinelle只在真实规则证明需要时接入。
- 根`LICENSE`仍为MIT，尚未批量修改SPDX。维护者已完成许可证L0确认；dirty-tree L1 inventory candidate由
  `compliance/license-inventory.toml`和required `check-license-inventory`拥有，当前封闭639个parent-repository index/non-ignored-untracked路径，包含30个
  tracked deletion；删除无仓库消费者的`.vscode/c_cpp_properties.json`后，分类为557个`ZERO_GPL_OWNED`、8个`ZERO_MIT_PUBLIC`、
  35个`THIRD_PARTY_UPSTREAM`、19个`GENERATED_OR_DERIVED`、4个`BINARY_OR_DATA_PROVENANCE_REQUIRED`、7个`COMPLIANCE_METADATA`及
  9个`RETIRED_NOT_DISTRIBUTED`，排序路径集合digest为
  `9c5cdf8c49f4491867babbf121d9b2bce82a58af0c9d54808d712a798c18a846`。第三方、derived和binary规则另绑定当前内容或Git object identity。
  当前policy已选择`index-anchor`，以显式`deletion_base_commit`保留30个删除历史object，并按index object重冻结当前identity；checker拒绝
  base非当前HEAD祖先、untracked、unstaged divergence、隐藏index flags、replace refs及起止HEAD/base/index变化，当前639路径已形成持久Git审计锚点。
  该inventory当前主要证明path/class/identity封闭，尚未为每个分发path机械投影exact license expression、选择branch、NOTICE owner、authority evidence和历史
  version range；`record-specific`及fallback evidence仍是L2需要消除或展开的缺口。
  该事实不等于L1 provenance closure完成；OVMF逐版本bounded artifact-license coverage justification、NOTICE completeness和其他剩余来源证据
  闭合前仍不得进入L2/L3，
  但bit-for-bit复现、hermetic action trace、预生成source archive和完整Distribution Release Manifest不在该停止条件内；
  L2-L4也尚未完成，当前文件不得按目标分类猜测重标。

## 当前架构偏差

本节是当前实现相对已确认架构的唯一偏差登记。Architecture只定义目标和裁决；关闭动作由`current_todo.md`跟踪。

| ID | 当前偏差 | 目标与关闭条件 |
|---|---|---|
| `DEV-001` | 完整uACPI/AML仍在kernel-resident静态namespace中，当前只证明窄COM2 IRQ及冻结的GPE/Notify | 按`roadmap/device-graph.md`迁入独立userspace `firmware_service`；设备IRQ与SCI使用支持Waitset、overflow和exact ACK/rearm的`INTERRUPT_EVENT` |
| `DEV-002` | `src/kernel/device_graph.c`仍同时承担通用entity/relation、PCI reconciliation和firmware attachment | 建立模块目录、graph-side adapter和typed fact storage，按已冻结owner拆开依赖；文件分开本身不算关闭 |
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
- Generic production EFI ready和VT-d deny-all Stage 1A已有本地QEMU证据；Stage 1B、DMA/AHCI数据面、非OVMF firmware和真实硬件均未由这些结果证明。
- 较早dirty snapshot的16轮active `qemu-integration`支持性PASS位于
  `output/scaffold-results/debug/20260825T160311.251325Z-debug-269775`，绑定content identity
  `4b127ab3cf909ebe7347d9ff60c984c2322f6167e587bad66f42d403ad0b1a1f`；本轮新增差异尚未重跑该Gate。
  Focused `qemu-active-device`只是一轮定向profile；certified vector reclaim仍未实现。
- 工作树当前包含未提交的源码、文档、第三方artifact及删除项；任何本地PASS只能描述该dirty tree，不能称为clean milestone或release。
- Release必须由clean、已提交tree上的Scaffold ReleaseTransaction生成content-addressed result和receipt；旧`milestone-snapshots/`目录及
  `make milestone-snapshot`入口已经删除。
- 当前Release实现只比较起止`content_identity`，尚未在子结果接收点、结束和receipt前验证同一`commit + content identity + dirty=false`；
  修复前不能生成可信Pre-Pivot milestone receipt。
