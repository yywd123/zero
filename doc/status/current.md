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
- Scaffold只接受`zero.dump.envelope.v1`的typed terminal分类：completion、fatal和diagnostic必须分别满足固定kind/reason及
  `trigger`或`entry/origin`组合；section validator要求唯一匹配primary section，`zero.dump.test.v1`严格绑定`test_result`与reason。
  Host condition source/parser/capture kind已统一为`terminal.dump`、`terminal-dump.v1`和`terminal_dump`，不保留旧名称入口。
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
- 全部tracked OVMF binary、receipt和license bundle已从当前Git闭包移除；旧`check-third-party-receipts`不再是required Gate，202608 forward profile已删除。
- Manual Debug通过typed manual slot声明ignored workspace输入`output/scaffold-inputs/ovmf/OVMF_CODE_4M.fd`；仓库不提供或回退该输入，缺失时明确失败。
  显式Prepare、两个固定Auto Debug profile和Release不消费该pathname，而是使用`output/scaffold-workspace/prepare-v1/`中的exact CAS及sealed双fd输入。
- `scaffold.production-artifact-set.v1`把OVMF记录为无pathname、无membership/provenance的typed `execution_inputs` observation，不把它列为Zero software
  artifact或预期发行成员。当前首包只支持`ovmf`的固定4194304-byte ResourceIdentity和已确认SHA-256。
- 下列202502/202608构建和静态审计只保留为删除决策的历史证据，不建立当前artifact、receipt或consumer authority：
- 2026-08-26至27使用官方`edk2-stable202502` commit archive和构建所需submodule源码执行两处独立RELEASE X64/4 MiB构建；仓库artifact hash为
  `14a5ce424e365ff0601a4e8fdfedc3a571ca553fafd58f874b283ee4fe35f458`，两处本地输出分别为
  `5ab91cd276ab093c67d90c73eb21a66d1b1f399ed8a0ef4258b788a40a6ef556`和
  `6853ad4dd6e27cec4157c0ddad847761cad6da109e286ceb2e06b9b64574d355`。未持久化本地观测显示同一路径`cleanall`后重建保持后者不变；两处workspace输出不同，
  且都不能重建当时的仓库artifact。当时receipt未固定Binutils、完整GCC package/LTO、BaseTools executable及workspace identity，这些tool closure缺口未通过
  受控矩阵逐项归因。因此历史202502 artifact不能获得reproducibility或`source-derived` claim；该结论支持删除决定，不再构成当前repository blocker。
- 对202502和202608声明配方的DSC/FDF、实际模块/库、bundled input及prebuilt条件执行了静态审计；两者的配方级firmware license集合均为edk2
  `BSD-2-Clause-Patent`、OpenSSL/`OpensslGen` `Apache-2.0`、实际消费的Xen header `MIT`及LZMA SDK public-domain。Brotli、MbedTLS、E1000、libfdt及其余
  initialized direct submodule未进入这两个配方的firmware artifact；当时receipt仅把它们作为initialized source inventory保留。202608按声明命令产生的本地
  `OVMF_CODE.fd` hash为`006a0604cf48d1df4c02a0f8c7796229e875a1e1327f8eeed74a578c5d877bba`，同样不匹配仓库artifact
  `35a24ce341334fd3cb16749a0fb97d97b273507105379fed2590fb84ecbcae12`。因此上述集合当时不能证明两个binary的component bound，最终选择是删除artifact及receipt。
- 旧`zero.ovmf-receipt.v1`候选已随仓内artifact删除而退役；未来真实consumer若要求重新分发firmware，必须重新提案，不能恢复旧role或schema authority。
- Required `check-public-headers`已验证MIT exact allowlist、root notice投影、普通文件/祖先symlink和规范化realpath闭包；它仍从compiler basename选择ambient
  C++ driver，且subprocess未共享单一checker budget，当前PASS不能证明配对tool identity或timeout终态。
- `scaffold.build-result.v1`当前只发布`PASS/FAIL`并使用`validations`字段，validation timeout折叠为`FAIL`；统一transaction result schema及
  typed `ERROR/TIMEOUT`仍是`build-test-framework.md`中的待确认候选。
- 静态语义分析路线仍为`PROPOSED`：standalone工具可消费`compile_commands.json`作为TU命令接口，但正式Gate只消费BuildResult绑定的
  immutable source snapshot、ExpectedSemanticView、canonical semantic manifest及其派生CDB；候选使用Python driver加rule-neutral Clang CFG helper、
  普通编译空展开macro carrier、shareable fact/linear custody、tagged lifecycle access mode、`LOCAL|CHAINED`结构传播和outer-before-inner偏序。
  Python/LLVM环境首包改为operator手动取得并只服务SHADOW observation，不接入Prepare或现有Scaffold profile；精确边界见
  `engineering/scaffold-tool-environment.md`。Exact experimental schema和manual/check-zero-impact契约已完成定向fresh-context复审且未留`BLOCKER/HIGH/MEDIUM`；Required
  Semantic仍等待统一transaction result、其余tool evidence、workflow/KARCH-013阻塞关闭及维护者确认。`tools/semantic/contract.py`及独立manual CLI/test已实现ordinary-record
  canonical JSON、contract marker、record hash和ordered set hash基础；`tools/semantic/archive_inventory.py`以同一no-follow fd先验fixed size/hash，再使用自有bounded
  USTAR/XZ reader只读审计archive。2026-08-30固定LLVM输入在最终实现上PASS：10570个member、11585544520 expanded file bytes、单一top-level，补全1个顶层directory后的
  10571项candidate tree identity为`f6ead99455558f75214c000920e37ac6d69bfc81088615c1b4b11f04f6eb86d6`；独立安全复审未留`BLOCKER/HIGH/MEDIUM`。
  该diagnostic不授权extraction、不验证具体Semantic schema、不发布SHADOW observation，也不进入Scaffold/Prepare；safe extraction、runtime及最终license/NOTICE admission仍OPEN。
  `tools/semantic/archive_extract.py`已实现private-parent、anonymous archive snapshot、anchored/no-follow/no-overwrite staging、content hash、canonical symlink target、`syncfs`及
  `RENAME_NOREPLACE`发布；Semantic suite共52项合成测试，其中20项定向覆盖extractor mutation、binding/lock、race、signal commit和writeback失败。但固定archive真实提取在
  1800秒和3600秒预算均timeout且未发布tree，残留staging已
  anchored清除，故safe extraction evidence仍为`INCOMPLETE`并阻塞runtime验证。维护者已暂停Zero仓内Semantic后续实现；该manual工具只保留已完成的安全机制与反例证据，
  不建立主线Gate、tool authority或后继排期。Linux Sparse只保留为外部研究输入，Zero不移植该工具或沿用其命名表面。
- `SCAFFOLD-PREP-001`工作区准备事务契约已最终确认，以独立`PrepareTransaction`及顶层resolver可见编排取得direct-file OVMF；契约以可扩展但closed/versioned
  ResourceIdentity、配置ordered sources、repeatable CLI `--add-source` prepended local candidate和visible/persistent source election分离content identity与取得方式，并禁止
  Prepare在项目目录外主动拥有持久filesystem state；调用者预先建立的fd `0..2`输出delegation和read-side `atime`已明确限定。本次实质修订后的fresh-context
  pre-confirmation finding closure已完成且未留BLOCKER/HIGH/MEDIUM；Archive
  transform、Python/toolenv和git resource/materialization仍未授权；
  维护者已于2026-08-27分别完成第一、第二阶段确认；四视角formal fresh-context review及受影响视角定向复审已完成，全部findings均`CLOSED`且未留
  BLOCKER/HIGH/MEDIUM；最终原子package确认已于2026-08-27完成。其被PREP-003取代的phase-zero、host attestation、16-slot和旧consumer条款不再描述当前实现。
- `SCAFFOLD-PREP-002`已于2026-08-28由维护者确认，记录于`engineering/workspace-preparation-revision.md`：修订移除资源的
  `materialization_role`、建立per-resource Prepare目录、将Auto Debug资源选择收敛到profile `allowed_resources/default_resource`、以最小HTTPS
  闭包替代复杂network broker，并新增BuildOutputNamespace OFD lock与consumer-private artifact snapshot。该修订按正文精确范围取代
  `SCAFFOLD-PREP-001`的对应资源、网络和consumer binding规则。三种fresh-context review及原审查上下文定向复审已完成；network authority、resource dirfd、Build
   namespace/lock/snapshot及Debug typed binding/fd handoff findings均已`CLOSED`，未发现新的BLOCKER/HIGH/MEDIUM。首个OVMF direct
   locator、4194304-byte size和SHA-256 `2a5cb47b67e043b2aa6df07a04ecf0c5a7bd849b9260fab8b0152d41a1f87c87`已由维护者提供；
   BuildOutputNamespace及consumer snapshot已实现并通过定向Build/Image验证，Prepare实现已进入当前`HEAD`祖先提交`125e55f`；该提交事实本身不建立
   clean milestone、provenance或release evidence。
- `SCAFFOLD-PREP-003`已于2026-08-29由维护者确认，记录于`engineering/workspace-preparation-simplification.md`。实现探索证明原首包把
  phase-zero、HostRuntimeManifest、DNS/TLS authority、16-slot crash recovery和完整QEMU fd attestation叠加到单文件取得后，机制复杂度与
  Zero当前威胁模型不匹配；候选建议信任host开发工具链，只保留exact ResourceIdentity、ordered sources、per-resource OFD lock、atomic CAS、
  sealed memfd和Release `reuse+deny`。首轮定向审查后又执行了不以已有finding为边界的四视角全局复审；其架构replacement、最小
  identity、Release/KARCH-012、旧prototype处置和可用性finding已进入候选并完成多轮fresh-context定向复审，最终全局closure review为
  `NO FINDINGS`。实现已按精确矩阵完成迁移并进入当前`HEAD`祖先提交`125e55f`：BuildOutput exact namespace和readonly consumer、anchored OFD/CAS、ordered local/HTTPS source、
  canonical result、sealed firmware/record双fd、显式`prepare`、interactive/offline两个Auto profile及Release逐consumer readonly edge均已实现；多轮独立
  implementation review finding关闭后最终closure review为`NO FINDINGS`。Release live-worktree ABA仍属于独立Release候选。
- 根`LICENSE`现为多许可证边界notice：项目自有内容使用`GPL-3.0-only`，精确八个public header保持MIT，第三方保留上游条款；
  `LICENSES/GPL-3.0-only.txt`和`LICENSES/MIT.txt`保存标准文本。历史MIT授权保留到切换parent commit `0d81eb6`，不建立后续双许可证或ABI稳定承诺。
- `compliance/license-inventory.toml`使用`index-post-cutover`封闭当前staged index，不再把删除历史对象作为当前分发tombstone；它同时绑定历史MIT
  parent `0d81eb6`、原子切换commit `528011d`及两者的直接parent关系，并要求切换commit是当前`HEAD`的祖先。Required `check-license-inventory`拒绝
  untracked、unstaged divergence、隐藏index flags、replace refs、snapshot竞态及MIT exact allowlist漂移；第三方规则继续绑定exact index identity。
- L4实现了仅供验证的、`not-release`有界NOTICE/SPDX SBOM/source-bundle fixture，以及`build-input-license-diagnostic`。fixture覆盖license text、
  local patch、build instruction、GPL route/source offer与反例；diagnostic绑定实际object/source/depfile、generated input、third-party gitlink blob和
  supporting material，但明确`artifact_provenance_claim=false`。两者均不成为artifact或distribution的canonical provenance owner。
- 许可证迁移L0-L4及Prepare实现已进入当前`HEAD`并解除后续开发阻塞；后续dirty工作树验证仍不能作为clean milestone、公开发行或稳定基线证据。
- 实际package/image的NOTICE、SBOM、Complete Corresponding Source、source bundle和KARCH-012 `Distribution Release Manifest`仍只由未来真实public
  release事务闭合；L4 fixture不生成或声称这些release artifact已完成。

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
- Typed terminal代码对应的提交前工作树执行Scaffold Python host suite取得508项PASS、24项条件性SKIP；
  `./scaffold debug-matrix host-unittest --output on-failure`覆盖GCC/Clang与Debug/Release并取得4/4 PASS。
- `make`、Clang Debug/Release integration Build、Python compileall和`git diff --check`均PASS；使用
  `intercept-build-20 ./scaffold build integration --mode debug --cc clang`捕获当前TU后，提交前staged及提交后clean
  `./scaffold check repository`均取得29/29 PASS。
- Typed terminal端到端QEMU验证覆盖`qemu-integration-auto-prepare-offline`、`qemu-fatal-stop`、
  `production-efi-ready-smoke`、`production-init-fail-smoke`和`production-deadline-nmi-smoke`并取得PASS。
  这些结果只证明q35、OVMF和对应QEMU环境，不能外推为其他VMM、firmware或真实硬件结果。
- Fresh-context复审确认integration-only completion字符串未进入production artifact，GDB attach依赖完整typed decoder，且absolute deadline
  先于PASS、diagnostic和attach策略；针对primary错配及`test-pass`、`test-fail`、diagnostic超时窗口的回归测试均已纳入host suite。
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
