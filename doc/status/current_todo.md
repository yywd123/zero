# Zero 当前未完成工作

本文的工作入口是下方“本轮设计任务”和“当前工作索引”。只有明确激活的任务才构成执行队列；登记、长期契约与历史证据不自动授权实现。
长期设计、阶段细节和Gate契约分别由`doc/roadmap/`、`doc/implementation/`和`doc/gates/`维护；架构偏差由`current.md`编号登记。
本次整理保留既有证据全文作为追溯区，不将历史“下一步”、工作树状态、路径或测试数字当作当前事实。

## 本轮设计任务（仅讨论，不激活实现）

维护者本轮只登记并推敲设计，不要求在本次短暂工作窗口内完成大机制实现。以下ID固定，可重排、不可重编号；
当前收紧`DSN-001`与`DSN-004`；`DSN-002/003`暂放，不因讨论顺序自动恢复，不替代下方工程顺序。共同进入条件是核真实源码/消费者；
涉及公共契约、ownership、并发或硬件安全的候选仍须适用独立复审及维护者确认，登记不构成实现授权。

- `DSN-001`：区分执行许可、W^X与永久不可变性。
  状态：讨论已收窄，待消费者审计与正式契约确认。矛盾：当前普通memory object的可执行映射要求EXEC_FINAL，后者隐含不可撤销NO_WRITE；
  需要持续原地更新的代码无法选择“不承诺永久不可变，但仍可执行”。
  本轮设计方向：保留不可撤销seal作为可选的对象内容不可变承诺，不再把执行许可与该承诺天然等同；持续修改的应用可以不seal。
  这尚未修改CONFIRMED契约或实现。不引入unseal、修改sealed对象的debug后门，也不预设新的动态代码object类别。
  分别审查单mapping W^X与同一object重叠页范围的跨mapping/跨process RW、RX alias；后者是否允许仍未裁定。
  backing指实际承载字节的底层存储，不是全系统页表的总和；seal须覆盖其范围的已有可写alias与未来写权限，
  但软件seal不单独证明DMA隔离，也不能掩盖未登记物理alias或TLB完成缺口。
  两个具体场景分别收紧：未sealed代码的RW生成/RX执行/再转RW修改；sealed A复制修改为B后，获授权替换目标指定映射。
  后者不改变A内容、不全局替换A的所有用途，说明可控执行本身不是否定seal的理由；完整暂停/重映射事务留给`DSN-002`，不在本项展开。
  依据入口：`src/mm/memory/memory_object.c`、`doc/roadmap/memory.md`、`doc/roadmap/defaults.md`及全部map/protect/seal消费者。
  依赖与风险：无新机制前置；公共memory契约、alias竞态、TLB完成与已seal消费者假设均为高风险，先设计不改检查。
  门禁：以真实调用链和具体RW生成/RX执行/再修改场景讲清每种候选的authority、跨alias不变量、失败语义与迁移范围，
  给出最小可落地切片及尚未证明项；测试或实现通过不能替代策略确认。
  必须先红的证人：后续实现前，构造当前seal规则明确拒绝的同backing执行后重新写入；若保留全局W^X，
  另构造一处RW、另一处RX及权限转换并发反例，证明不能只靠单mapping拒绝RWX。设计完成本身不冒称取得执行证人。

- `DSN-004`：收拢Kernel侧ACPI/uACPI职责，移除ACPI电源管理与AML初始化。
  状态：本轮激活，先做真实消费者审计再实施；与ones的`ONS-007-A1`snapshot交付保持依赖关系，不在本项提前接入userspace handoff。
  矛盾：Kernel当前仍编译并初始化完整uACPI路径，而长期边界只需要少量boot-critical静态硬件事实；同时历史调试/关机路径可能通过
  uACPI执行ACPI power management。保留AML初始化会让Kernel继续拥有完整解释器及其IO/PCI/IRQ/runtime callback表面，直接删除又可能断掉
  当前PCI discovery、DMAR或启动路径，因此必须按真实消费者逐项切断，不能按文件名整块删除。
  本轮明确方向：Kernel不再调用ACPI执行poweroff、reboot或sleep等电源管理；删除或迁出所有`uacpi_prepare_for_sleep_state()`、
  `uacpi_enter_sleep_state()`及同类调试/生产调用，不以“当前没人调用”作为保留理由。Kernel也不再初始化AML interpreter/namespace：不再把
  `uacpi_initialize()`、`uacpi_namespace_load()`、`uacpi_namespace_initialize()`或`uacpi_set_interrupt_model()`作为Kernel启动前置。
  MADT、DMAR及其他仍属Kernel安全机制所需的静态事实改由有界、typed的表输入/解析路径承担；这不等于保留完整uACPI，也不允许通过
  `uacpi_kernel_map()`把SystemMemory、OpRegion、PCI config或FACS authority留在Kernel里。
  先分类三类消费者：不可替代的boot-critical静态事实；暂时仍被启动链消费、但必须冻结不扩张的过渡代码；应移出Kernel的AML/runtime
  event、GPE/Notify、OpRegion、ACPI driver policy和power policy。过渡代码只有在替代事实路径和负证完成后才能删除。
  依据入口：`src/arch/x86_64/main.c`、`src/arch/x86_64/acpi/acpi.c`、`src/arch/x86_64/acpi/uacpi_binding.c`、
  `src/arch/x86_64/kernel/ioapic.c`、`src/arch/x86_64/acpi/dmar.c`、`src/third-party/uacpi/`以及`doc/roadmap/device-graph.md`。
  依赖与风险：需要先列全uACPI API消费者和启动顺序；静态表输入、PCI firmware fact及VT-d安全事实不能因删除AML而静默丢失；
  `DSN-001`只约束memory/execute authority，不替代本项的ACPI职责裁定。
  门禁：源码中不存在Kernel对ACPI power management的调用；正常启动不初始化AML namespace；保留的静态事实各有唯一owner、长度/checksum/
  范围校验和失败语义；uACPI production source closure按真实剩余消费者收窄；旧调用被破坏时必须有明确编译或target负证，而不是靠未执行分支。
  必须先红的证人：对无调用者的电源管理入口，以删除前的源码调用检查明确失败、删除后通过及真实构建验证退役，不人为接线执行关机。
  AML替换先记录当前启动对namespace和静态表的真实依赖；替换后重新引入AML初始化须使闭包/调用边界检查红，破坏静态事实输入须命中
  对应拒绝而非外层timeout。正常guest启动另证MADT/HPET/MCFG/DMAR及PCI安全事实，不以host解析成功冒充guest证明。
  当前审计底盘：`system_shutdown`全仓只有定义，未发现Kernel调用者；静态表消费者包括`kernel/apic.c`和`kernel/ioapic.c`的MADT、
  `drv/hpet.c`的HPET、`drv/bus/pci.c`的MCFG、`acpi/dmar.c`的DMAR及`kernel/boot_dump.c`的表存在性诊断（均为x86_64路径）。
  MCFG allocation指针被PCI运行期长期借用，不得先unref或退table manager。AML discovery还驱动PCI root扫描与firmware attachment；
  不能简单删除`acpi_load_namespace`后继续声称原发现语义完整。以上为源码核查，尚无新的guest验证。
  已完成首个独立切片：删除无调用者的`main.c:system_shutdown()`及sleep头依赖。Zero-owned `src/`的sleep/reboot调用检查在HEAD
  命中两个旧调用，在当前工作树为零；第三方库自身API与测试保留，不把它们计作Kernel调用。`env -u CONDA_PREFIX make -j2`和
  `env -u CONDA_PREFIX make all QEMU_INTEGRATION_TEST=1 -j2`均退出0，日志分别为`/tmp/zero-dsn004-power-build.log`和
  `/tmp/zero-dsn004-power-integration-build.log`。仅GCC默认构建及integration构建，无QEMU执行；不代表AML或uACPI link closure已退役。
  下一切片：审计table-only路径及PCI root扫描如何脱离AML，先说明MCFG存活、segment/root来源和firmware attachment缺席语义，
  再确认最小替代契约；不先删除namespace后用默认segment/bus猜测补洞。每个切片独立构建/归档，不跨未完成事务继续扩大改动。
  table-only隔离编译探针已通过：本地`UACPI_BAREBONES_MODE`只依赖get_rsdp/log/map/unmap及memcpy/memcmp；无AML/IO/PCI/IRQ
  callback依赖，不证明Kernel启动。候选及剩余PCI root/source、目录容量、无锁阶段问题归`doc/roadmap/device-graph.md`的
  “Kernel table-only中间切片”；本轮建议复用纯表模式，避免同时重写parser。该中间切片不创建memory object，故不以`DSN-001`完成为硬前置。
  PCI入口审计已完成：现有boot handoff没有typed PCI root来源，production唯一扫描调用仍由ACPI root识别触发；
  MCFG范围起点不能作为root证明，逐bus调用旧递归scanner会重复登记。下一确认点是root来源路线：建议先调查UEFI root bridge
  handoff，备选为有界两阶段hardware扫描；具体矛盾、反例和代价见上述候选。尚未批准新增boot领域或改变scanner算法，AML启动链保持不动。
  本地UEFI 2.11 §14.2.1/18/19已核：root bridge协议提供segment、root关联的bus range及device path；Configuration允许UNSUPPORTED，
  返回provider-owned只读buffer且不带长度。标准来源可用，但range minimum作为扫描入口的适用条件及OVMF输出尚待验证，不冒称handoff已可运行。
  deny-all输入边界（本轮裁定，作为①③的前提）：**需要**平台描述给出每个unit的寄存器基址与scope（今日=DMAR静态表）、
  PCI配置空间访问（今日=MCFG静态表）与一份完整requester枚举、以及Kernel自有资源（UC直接映射、DMA32页分配、fault vector/handler、
  BSP APIC/IDT、noncoherent writeback）；**不需要**AML namespace解释、device graph、firmware attachment、任何驱动或firmware_service。
  AML当前只贡献一处——“扫哪些root bus”。因此“deny-all不依赖ACPI”为假，“deny-all不依赖AML”为真且可分离。
  去不掉的只有“IOMMU在哪些地址、覆盖哪些requester”这条平台描述：缺失时正确行为是fail closed不发布root
  （`src/kernel/production_init.c:41–46`已是该形状），不猜segment/bus。
  ② 状态：table-only仅隔离编译验证，未接生产。③ 状态：fail-closed已是代码形状，未写成契约；另注意`acpi.c:314–321`对`_SEG/_BBN`
  的任意非OK结果都退零值，属独立失败语义欠账，须区分“方法不存在”与“求值失败”。
  路线①首个实测（只读探针，非契约）：在`src/arch/x86_64/boot/efi/environment.c`加探针（`locate_handle_buffer`+`open_protocol`+
  `Configuration()`），默认debug构建在QEMU q35+`OVMF_CODE_4M.fd`实测`handles=1`、`segment=0`、3条descriptor
  （IO `0x6000-0x6fff`、MMIO32 `0x80000000-0x810fffff`、BUS `min=0 max=0 range_len=1`），`len=43`与ACPI QWORD布局一致且
  min/max/len自洽。两点被实测修正：`Mem/Io/Pci`各是`{Read,Write}`两个函数指针，`Configuration`在offset 136、`SegmentNumber`在144
  （首版按单指针读到`segment=113762454`指针碎片，现以`static_assert`作布局证人）；bus descriptor是固件**已分配**范围
  （edk2 `PciHostBridge.SetBusNumbers`写回）而非能力上界，不等于MCFG的`bus 0-255`口径，不可当“总线数量”使用，scanner仍须递归bridge。
  裁定（维护者，2026-10-17）：①走UEFI handoff。绑定范围=x86_64 + UEFI + Intel VT-d（legacy模式；不含interrupt remapping、
  scalable/PASID/ATS与queued invalidation）；其他架构、非UEFI固件、AMD-Vi(IVRS)与其他IOMMU实现不在绑定内。
  平台中立性与provider对称性推迟，不阻塞本切片，也不据此声称跨平台成立。有界两阶段hardware扫描保留登记、不作主路径。
  探针已删除（见下方删除记录）；接线时按本段重写capture，产出bounded boot fact（segment + bus范围 + bridge入口），
  保持只读前提；无协议或`EFI_UNSUPPORTED`时fail closed，不回退猜segment/bus。
  deny-all的时间语义（本轮明确，防止误读其作用范围）：它是**向前生效**的闸门，不是撤回机制。
  能拦：`GCMD.TE`已写且逐unit readback `GSTS.TES=1`之后，被DRHD覆盖的requester的**后续**翻译；
  表为总覆盖（全部65536个context entries指向blocked域），故连从未被枚举过的设备也一并被拦。
  不能拦/不能证明：已完成的DMA、已取得翻译而在途的请求、以及`TE`之前是否已经发生过写入。
  契约明确不以BME清零充当producer quiescence、也不接管已active的Bus Master，见
  `doc/implementation/vtd-deny-all-activation.md:25,146,154`；因此deny-all保证的是“此后的完整性”，不是“之前没被碰过”。
  该结论取自项目自身契约与源码，未逐条复核Intel VT-d规范。
  deny-all的声明范围缺口（本轮识别，待裁；不扩大任务）：deny-all只拦TE之后的翻译，所以“已证明隔离”的覆盖范围只包含隔离之后交付或建立的东西。
  TE之前建立、之后继续被依赖的内核状态——映像代码与数据、页表（EFI阶段`pagetable_prepare`、`main.c:151`）、内核堆（`main.c:107–108`）、
  per-CPU/IDT、DMAR拓扑、PCI快照、activation plan——没有任何一步在TE之后重建或校验，而activation本身就消费这些pre-TE输入。
  也就是说：同一威胁模型下我们保护了“交给root的那份输入”，没有保护“解读并执行它的那个内核”。
  `doc/implementation/vtd-deny-all-activation.md`只声明“不证明TE之前没发生过写入”，缺的是更宽的这一句。
  三个方向：(a)压缩窗口（窗口内东西越少越不用重建，但不解决进入时固件已留下的状态）；(b)TE后重建关键结构（需要可信基线，
  基线只能来自ROM/常量，可能构成循环）；(c)显式声明该窗口不可验证、把这段信任归给固件交接契约（要动“已证明隔离”的措辞与
  KARCH-012 `:138` 的解释边界）。未实测任何pre-TE设备写入；也没有机制能撤销已经发生的DMA。
  deny-all的目标与成本再评估（维护者质疑，2026-10-17）：当前系统里没有设备由我们启动、没有driver持有设备，
  因此开启前后可观测行为差别为零——在这个时间尺度上“没解决实际问题”是可验证为真的，不是抱怨。
  它实际换到的只是“此后不可写”这一个事实，现实价值集中在两处：root bundle的copy→verify→seal→launch只有在“之后不能变”时才有意义；
  以及“ring 3 driver不能伤害无关路径”这句话的前提（设备DMA不走CPU页表，ring 3放driver本身约束不了设备）。
  裁剪候选：把Stage 1拆成(i)最小核＝总覆盖表＋`RTADDR`/`SRTP`/`WBF`/context+IOTLB失效/`TE`＋`TES` readback，产生“此后不可写”；
  (ii)观测层＝fault event使能、MSI vector、handler、FRCD drain、receipt、fatal-stop，产生“发生了什么”的证据。(ii)不产生保护、只产生可观测性，
  却占据契约与失败路径的大头，可能可以整体推迟。裁剪前必须核规范确认blocking是否独立于fault reporting——
  项目契约把两者绑在同一阶段，但项目自身的写法不能当作硬件的必然。
  本轮验证范围：默认debug构建+一次真实QEMU/TCG启动（panic ring解码）；`./scaffold check repository`为17/18，
  唯一FAIL是dirty tree的`check-license-inventory`（已知形状），未跑其他profile，未在带bridge的拓扑上复验bus范围扩展。
  声明收口（2026-10-17，只改措辞、不动实现语义）：`vtd-deny-all-activation.md`新增“覆盖范围”小节——default-deny、
  从`TE`起、只对DRHD覆盖的requester；并明确列出不在范围的项（`TE`前的DMA、此前的Kernel状态、CPU侧访问、中断重映射），
  以及“source不可写”不表示此前未被写过。`production_init.c`两处注释由“已证明隔离”改为“隔离前提”；
  `current.md`、`root-bundle-index.md`、`scaffold.toml`的“已证明隔离”改为“不建立VT-d deny-all”；
  `AGENTS.md`新增两条判据：写“已证明X”须指出起点与覆盖对象；窗口一次性关闭的机制不按“无消费者即删除”处理。
  仍未改：KARCH-012 `:138` 的解释边界（见下方PROPOSED，未确认前不动CONFIRMED文本）。
  Stage 1分层已登记（2026-10-17，A1方案，只拆契约与gate、不动代码）：`vtd-deny-all-activation.md`新增“1A/1B分层”小节，
  逐项写明1A产生“从TE起设备不可写”、1B只产生“哪个requester在什么地址被拦”；线性化第4/5步、`FAULT_COMMITTED`、
  Register Backend的fault白名单均标注【1B】；`scaffold.toml`的`structured_vtd_fault_ready`标为1B并注明随第一个allowing domain重新激活。
  1B的触发条件=第一个真实设备经claim获得DMA授权；在那之前实现与host测试保持不动，不把1B失败路径当作1A证据。
  UEFI root bridge探针已删除（2026-10-17）：`include/efi/base.h`、`include/efi/protocols.h`、
  `src/arch/x86_64/boot/efi/environment.c`回到HEAD；结论与布局陷阱保留在`device-graph.md`，原始文件备份于
  `/tmp/zero-probe-backup/`（非仓库内容）。删除理由：无消费者、每次启动都打印；将来做handoff时按文档重写capture。
  KARCH-012 `:138` 解释边界（PROPOSED v2；已过一轮fresh review，未确认前不改CONFIRMED文本）：
  现文“无法证明启动source不可变……不得启动root”中的“不可变”有两种读法，当前实现满足甲、不满足乙——
  甲（有界不可变）：从某个机制提交点起不存在可写路径；乙（从未被写过）：包含提交点之前的窗口，当前无机制可证明。
  复审`deleg_779c99b5`判定v1不可提交，两条BLOCKER已采纳：
    F1 原句“信任来源由对应交接契约显式声明”把“证明”降级为“自述”，违反`kernel-architecture.md:778`
       “不得把输入自述当安全证明”与`boot-environment.md:315`；且按字面执行会让已验收的VT-d lane不合规。
    F2 提交点可被声明成任意晚的时刻（例如root首次执行），规则空转；句2只罚“未声明”，不罚“声明一个无约束的时刻”。
    另采纳F3（未限定写入者类别）、F4（仓库不存在该“交接契约”，缺的是CONFIRMED owner而不是一份声明）、
    F5（“不得按本条通过”有歧义）、F6（与KARCH-007 `:734` 的`immutability`同义漂移）。
  已落地（2026-10-17，v2.3）：`doc/architecture/root-bundle-and-kernel-closure.md` 的Fail Closed节在原句后追加了分解条款，
  维护者已接受方向。v2.3相对v2.2的改动：按第二轮窄复审意见，设备DMA的提交点不再写成“TE+`GSTS.TES=1`”，
  改为引用`root-bundle-index.md:112-118`已核对的Intel VT-d Rev.5.0 §6.5.4 disabled→enabled转换与AT=00b排空前提，
  并明确TES readback、单独WBF、无DR/DW的IOTLB命令均不得替代该转换。
  复审记录：第一轮`deleg_779c99b5`判v1不可提交（F1/F2）；第二轮`deleg_c7280ae0`中断无产出，窄范围重跑`deleg_4b0be272`
  指出DMA判据过弱（已修正）；v2.3最终措辞未再做第三轮复审。
  提交后待办：`decision-register.md`的KARCH-012“上次语义基线”需指向本次提交（不能自引用，须提交后补一行）。
  可满足性已核：`root-bundle-index.md:100`（清零→复制→seal→一次发布，seal早于任何Kernel读取）。
  跨文档口径不一致（复审列出；本次只落`:138`附近，其余仍待各自按CONFIRMED流程处理）：
    `kernel-architecture.md:734`把`immutability`列为独立验证项但无边界定义；
    `root-bundle-and-kernel-closure.md:55`“Seal只证明适用边界内的不可变性”（两个“边界”未互引）；
    `storage-runtime-mainline.md:16`“EFI交接指定bundle的不可变source”（仓库无此机制，最易被读成已闭合）；
    `boot-environment.md:127,136`“索引位于不可变bundle中”为绝对表述，与同文`:177`“不可变性仍必须独立验证”并列；
    `doc/gates/d2-ahci-dma-isolation.md:76`“deny-all已证明”未给起点。
  与Linux对照已落（2026-10-17，`vtd-deny-all-activation.md`“与Linux对照”小节，按v6.14源码）：Linux以`rootfs_initcall`
  在所有驱动probe前调用`intel_iommu_init`；固件已开`GSTS.TES`时非kdump情形会关掉、重建root table、再开；TE开启后未attach
  设备因context entry不存在而被拒，故其“deny-all”是“TE已开但还没有domain”的自然中间态而非独立阶段；Linux不审计requester
  唯一DRHD归属，也不声称启动source不可变。结论：TE前的窗口是平台交接性质，Linux同样不覆盖、只是不声明。
  遗留候选（未定）：固件已开TE时是否从“拒绝激活”改为“接管（关→重建→重开）”；采用会引入一段目前不存在的未翻译窗口。
  平台基线已集中（2026-10-17）：`doc/implementation/platforms/<arch>/baseline.md`为平台主干，
  能力生态用子目录（`x86_64/iommu/{vtd,amdvi}.md`）；目录名只与架构有关，特性组合不进路径。
  `baseline.md`只对能力提要求（如“存在受支持的IOMMU实现”），实现条目对具体特性提要求，机制归`implementation/`；
  依赖链单向：baseline → iommu/vtd|amdvi → vtd-deny-all-activation。
  CPU要求清单迁入`x86_64/baseline.md`，`x86-64-cpu-baseline.md`只保留PAT layout、xstate、AVX检测与构建参数；
  `doc/gates/cpu-interrupt.md`引用该CPU节；`doc/README.md`与`doc/implementation/README.md`已加入口。
  已裁定（2026-10-17）：AMD-Vi作为受支持实现保留登记，暂缓实现（无AMD设备），先做VT-d；不划到界外。
  `PROPOSED`仅指要求清单本身尚待确认。

- `DSN-004` uACPI 移除（2026-10-18，未提交）：
  已删除`src/third-party/uacpi`子模块、`acpi/uacpi_binding.c`、`mk/kernel.mk`的uACPI收集、`.gitmodules`与许可证清单中的
  uACPI条目；`acpi.c`只剩`acpi_tables_init()`+`dmar_runtime_capture()`。
  新增`acpi/table.c`（RSDP校验、RSDT/XSDT遍历、按签名查找）与`acpi/madt.c`（MADT遍历与中断拓扑）；
  HPET/MCFG/DMAR/MADT/boot_dump全部改为`acpi_table_find()`。
  验证：`make -j4`通过；q35+OVMF真实启动到达`stage=source-isolation`；`check repository`18/18；checker单测42项通过。
  缺口（已登记，非静默降级）：Kernel不再有PCI root发现，也不发布device graph；通用lane无VT-d，仍在隔离检查处fail closed；
  VT-d lane由`dmar_runtime_prepare()`建立plan，并在无PCI拓扑下完成activation。
  已裁定（2026-10-18）：A2——requester审计移到设备认领时刻；activation只证明结构全量覆盖，
  plan以`requester_audit_deferred`标记；B保持——Kernel自行初始化IOMMU，root发布仍要求deny-all ACTIVE。
  验证（q35+OVMF，`-device intel-iommu`，`VTD_DENY_ALL_ACTIVATION=1 ROOT_FIXTURE_EXIT_AFTER_READY=1`）：
  deny-all在无PCI拓扑下激活成功，root启动并以`reason=root-main-thread-exit`终止。
  待做：claim时刻的requester审计接口已落地（`vtd_requester_audit_resolve`纯解析 + `vtd_requester_audit`认领期入口，
  后者首次调用做一次有界MCFG枚举）；尚未接入claim路径——当前claim只持有catalog域身份，没有BDF，
  需要device identity携带`segment/bus/device/function`后才能调用。
  TE时刻bus-master证据登记为未覆盖。

- `DSN-004` 设备 authority 规范（2026-10-18，PROPOSED，已过一轮独立复审）：
  新增`doc/roadmap/device-authority.md`。复审结论：三条 BLOCKER（move 前置不存在、与 CONFIRMED
  `device-graph.md` 的 trusted scanner 冲突、去重键不是 locator）已核实并改写为"不变量 + 落地前置"。
  现在文档区分四个角色：firmware provider（可多）、discovery authority（唯一）、device_manager、driver；
  D2/D3/D7/D9 各自挂了 P1-P6 前置，未实现的不当现状引用。
  已选定拓扑 A（2026-10-18）：production process 即最终 holder，authority 在 bootstrap 时安装一次，
  不可复制/委派/转交，P1（move 前置）随之消解。代价是单点与同失败域，与 D10 的 fail closed 一致。
  D11：配置空间为独立只读窗口，生命周期绑 authority。
  四份分项复审加一份全局复审后，又经四轮窄复审：D9 改为 locator 槽位键 + 内核派生 identity +
  generation(记录 revision)/incarnation(住户 epoch) 双计数器；claim 排他键为 (locator, incarnation)。
  退役/换代的并发协议四轮未闭合，本 epoch 一律 -ENOTSUP，协议登记为 R1（原 P7）。
  取值表共 10 项，待确认。

- `DSN-002`：可控执行环境的职责与首个消费者。
  状态：暂放，不激活完整控制协议设计。矛盾：兼容层、分析/逆向、隔离都需要接管部分执行行为，但“控制一切且不可检测”不能由硬件虚拟化自动保证。
  本轮保留候选：确认目标所有可调度实体暂停后，按显式授权重绑定目标地址空间中指定映射；不重解释旧object身份或替换其全局用途。
  尚未验证完整实现；恢复时检查新线程/恢复竞态、失败提交边界、TLB完成，以及其他process仍可写时复制内容的一致性。
  思路：将控制者与被运行实体的显式authority关系作为中心；普通执行、获授权暂停/内存与寄存器修改、深层指令/入口/事件接管
  分开定义，调查能否复用机制而不合并用户态策略。Kernel拥有隔离/调度/权限验证，兼容语义与分析策略留在userspace。
  依据入口：`doc/roadmap/debugging.md`、`doc/roadmap/syscall-interception.md`、`doc/roadmap/compatibility.md`及现有process/thread控制接口；
  VMX/SVM能力必须核权威手册，不假设int/syscall/sysenter均可直接VM-exit，也不以“无人做过”为差异化依据。
  依赖与风险：先引用`DSN-001`的边界判断，不要求先实现它；新authority/执行实体、硬件上下文与共享状态均需独立设计。
  门禁：选一个具体程序/实验，说明所需控制事件、直接执行部分、外部输入与共享内存/调度缺口；
  比较普通控制、指令插桩与硬件虚拟化的适用成本，定出一个能独立证明用途的最小切片，而非万能框架。
  必须先红的证人：按所选消费者指定一个当前无法接管的实际行为，后续先证目标行为未被控制，再证能替换且无authority扩张；
  未授权控制目标必须拒绝。不以普通断点PASS冒充所有系统入口拦截。

- `DSN-003`：慢/坏设备的IO影响边界与启动依赖。
  状态：暂放。矛盾：每次请求都有timeout，整条重试/发现/恢复链仍可能让无关启动与运行路径陪等；driver在ring 3本身不证明时间隔离。
  思路：只等待具体必要依赖、发现渐进发布；pending不占住其他slot/event-loop推进位置；分别约束CPU、队列/页/请求与清理债务。
  调用者放弃等待与硬件停止分开，timeout不授予buffer复用权；停止未证实则保留必要pins并隔离，耗尽额度时拒绝新作用。
  共享controller/reset/IRQ/DMA关系决定影响范围，不承诺同控制器各端口完全独立，不能用全局fail-stop伪装局部隔离。
  依据入口：`doc/roadmap/device.md` D1/D2、`doc/roadmap/services.md`、`doc/roadmap/storage-runtime-mainline.md`、
  `user/service/core/spawn.c`及scheduler/resource_domain；本轮Linux日志仅作动机，不作为Zero已复现或Linux等待链根因证明。
  依赖与风险：与`DSN-001/002`无实现依赖，仅按本轮讨论顺序在后；沿既有AHCI consumer，不提前扩USB或通用IO框架。
  门禁：画出一个永久pending服务与一个正常服务的真实推进/退出路径，明确请求结果、清理owner、保留资源及共享故障域；
  提出AHCI不完成请求的最小验证切片。延迟X须绑定topology、负载、不可抢占区与硬件前提，当前不承诺任意设备任意负载下的全机上界。
  必须先红的证人：A长期pending而B应持续处理请求/退出，串行等待实现必须使B的具体进展断言红；
  后续硬件切片另证请求超时不提前释放DMA backing，恢复失败不把未证明的release报成功。

本轮不做：万能插件/拦截registry、完整兼容层或USB栈、不可检测承诺、全机一致快照、任意负载硬实时保证。
`RT-003`私有观察启动时序候选按维护者意见暂放，不继续接线、不作为这三项的前置；保留当前外置执行证据与旧私有case/transport。
Root自述fallback及bounded memory-object提案仍不激活；恢复讨论须由维护者明确提出，不由standing推进自动恢复。

## 当前工作索引

### 当前激活：仅设计

当前收紧`DSN-001`与`DSN-004`，门禁与边界见上文；`DSN-002/003`暂放。当前没有新激活的工程实现任务；`DSN-004`的第一步是源码/消费者审计，
不等于已批准直接删除uACPI或修改启动顺序。

官方用户态项目：已预选并建立平级`../ones`仓库，拥有init、runtime/SDK、用户态服务与driver，应用通过明确Kernel ABI运行；
Doom是拟议应用目标，不是项目全部职责。首个`ONS-001`窄切片已在ones的`PLAN.md`登记并完成；现有`user/`不自动整树迁移。

ones迁移欠账扫描与确认顺序由`../ones/PLAN.md`拥有；第一候选`ONS-007-A-MCFG`仅进入设计讨论，拟切断PCI运行期对uACPI MCFG表内存的借用，候选说明见ones `doc/firmware-service-audit.md`。
尚未确认存储、预算、发布与失败语义，不激活Kernel实现，不改变本仓当前`DSN-001`及暂停项处置。`DEV-001/004/007`不因扫描而关闭，`RT-003`不自动恢复。

维护者曾授权ones `ONS-007-A1`的真实ACPI snapshot交付设计；该设计现暂停，等待本仓`DSN-001`及`DSN-004`收拢执行许可、snapshot/memory rights和
Kernel ACPI职责边界。候选仍见ones `doc/firmware-service-audit.md`对应PROPOSED段；不分配ABI、不激活本仓实现，具体顺序仍归ones `PLAN.md`，不恢复上述暂停项。

### 暂停，不自动恢复

- `RT-003`：外部supervisor执行切片已完成，旧交付链退役与私有回收迁移未完成；私有观察启动时序候选按维护者意见暂放。
  保留旧私有case、共享supervisor与transport，不将public WAIT视为最后引用/净页回收证明。
  恢复条件：维护者明确恢复，并先确认观察引用、真实root启动时序及活init页基线；危险窗口与反向证人由
  `doc/implementation/integration-runtime-payload-audit.md`维护。
- Root自述fallback、Termination Report memory object：仍是未激活候选，不作为测试迁移或当前三个设计任务的前置。
- 设备验收COM2旧lane及旧VT-d诊断Gate：保持既有挂起处置，不因清单整理重启修复或弱化原Gate命题。

### 已完成，不排队重做

- `RT-001`交付链审计、`RT-002`公开跨process thread-control切片已完成；证据入口见下方追溯记录。
- low-core syscall编号迁移、两批errno迁移、resource/time架构归属和root main-thread最小终态切片已完成。
  这些完成结论不覆盖常量归位、整体DEV-007、完整终态覆盖或未实现的报告对象。
- production embedded root移除及generic/device source-isolation fail-closed裁定已实施；不再将此选择列为待裁。

### 未激活候选：选目标时再进入

以下不是并行执行队列；只有选定真实消费者与切片后，才登记依赖、门禁、必须先红的证人及适用确认。

- `DEV-007`剩余：integration统一root/transport迁移及工具provenance的`PARTIAL`缺口；不重建已删除的production embedded链。
- `DEV-001/002/004`：firmware用户态迁移、graph/provider剩余职责、claim/Catalog与IRQ事件边界；详见下方候选登记及专题owner。
- VT-d Stage 1B：fault delivery/drain/handoff；未闭合前不开放userspace DMA/requester attach。
- `DEV-003`：process lifetime scope/subtree cascade仍有长期契约依据，但未激活。若要调整职责，先审契约，不借本次清单整理删除或实现。
- `DEV-005/006/008`及局部工程收尾：日志读取、Scaffold生命周期、guest catalog、ABI常量归位、未接线机制分类与构建identity。
  下方旧审计中的零引用计数、路径和候选状态须在选中时重核；不能依旧数字批量删除。

### 长期方向不进入当前队列

Storage、partition/filesystem、VFS、storage-backed Spawn及完整Native Runtime等尚未选为近期工作；
它们的阶段顺序由`doc/roadmap/storage-runtime-mainline.md`维护，本TODO不复制远期任务。
这不是因为userspace工作不配进入TODO：一旦选定具体用户态用途，同样在这里登记可验证切片；目前只是尚未激活。
IO设计`DSN-003`可以引用AHCI作为后续证人，不因此激活整条storage路线。

## 历史追溯：runtime与公共ABI迁移

本节是已完成切片及阶段证据的追溯区，不是当前执行顺序。`RT-003`尚未完成且已暂停，当前状态以上方索引为准。

- `RT-001`：runtime payload交付链审计已完成。当前依赖与不可连带删除的production transport见
  `doc/implementation/integration-runtime-payload-audit.md`；证据为`output/runtime-payload-transport-audit/evidence.json`。
  门禁：绑定真实restored payload摘要，核全部profile的source catalog与host manifest消费；已对七个profile运行host parser，
  六个不选择thread-control但仍要求payload，缺失和同长度内容改变均明确拒绝。未作新的EFI/QEMU负例。
- `RT-002`：既有外置`thread_lifecycle.c`已通过public ABI接住跨process双token、child共享页进展及唯一线程终止后的
  `LAST_THREAD`/cookie/identity公开记录，不新增Kernel测试入口或恢复bounded memory-object提案。依赖`RT-001`。
  门禁：GCC Debug/TCG下SMP1/SMP2正常与还原退出0；SMP1反转进展、已消费token、终止接受、WAIT reason断言，
  分别退出283/282/284/285；SMP2另核进展283，均仅`main_status`失败、无外层超时。同Kernel/closure、真实bundle/ELF和
  raw精确条件复核见`output/root-cross-process-thread-control/evidence.json`；精确复核不是额外profile重执行。
  Python588项（24跳过），私有两拓扑仍49/39+10跳过、页92/92和71/71；public WAIT不替代私有回收consumer。
  fresh源码复审未发现可确认的新增缺陷，范围见同目录`fresh-review.md`；未独立重跑或验收raw/hash。该切片已完成，旧交付链保留。
- `RT-003`：旧runtime smoke交付链退役依赖`RT-002`及全部私有/shared supervisor消费者的承接。
  门禁：producer、manifest、ESP、EFI、Kernel boot消费成对迁移，缺失旧文件仍从真实Root Bundle路径执行；
  必须先核旧路径缺文件失败与各私有回收断言的具体红证人。当前不能删除`boot_env_runtime_payload_view`/
  `BOOT_RESOURCE_RUNTIME_PAYLOAD`，production bundle仍消费它们；也不能删共享supervisor掩盖ownership/debug覆盖。
  私有观察对象见审计文档：supervisor非root process的teardown与净页基线，不是每个child的terminal证明。
  `output/runtime-supervisor-private-dead-witness/evidence.json`已核runtime-only DEAD→DYING负证：GCC Debug/TCG/SMP2，
  明确`thread_control_reclaim/-22`、executed31/failures1、页92/92；fail-fast未到ownership，不能称该坏例覆盖它。
  首轮源码还原后Kernel摘要差异已定位为未排序source枚举：DWARF仅common/common_arch两个CU互换，用同一组object
  只交换两link成员即可逐字重现首跑ELF。`mk/kernel.mk`已固定各正向source group内的枚举顺序，成员集合不变。
  `output/runtime-source-order-fix/evidence.json`核151个integration link成员、真实单TU强制CC/link及object/ELF/EFI复现；
  修复后的DEAD负例仍31项/-22/页92/92，源码还原后49项通过且Kernel/payload摘要与正常相同。
  两拓扑49/39+10跳过、外置SMP2 thread-lifecycle退出0，Python589项（24跳过）；GCC Debug/TCG，不扩大至Clang/Release。
  构建身份差异已收口。arch launcher现只交付原creator引用，`common.c:run_supervisor_reclaim`接住等待/私有判断/最后put，
  各case在put后有界drain；三个guest/domain/factory输入不变。`output/supervisor-reclaim-consumer/evidence.json`核源码区间保持，
  thread-control/debug/ownership各自DEAD -22及页目标-12负证，无外层超时，页92/92；两拓扑正常/还原及外置SMP2通过，
  Python590项（24跳过），外置Kernel/bundle摘要不变。fresh源码复审未发现新增引用缺陷，LOW文档finding已解决，报告见
  `output/supervisor-reclaim-consumer/fresh-review.md`；未独立运行/产物验收，亦不覆盖后续remote_stop。后续接替代输入，再退旧交付链。
  既有`thread.remote_stop`已补双token及完整process DEAD/teardown/最后put后页drain，使用原spin guest和production scheduler方法。
  `output/remote-stop-private-reclaim/evidence.json`核SMP2正常/还原49项、DEAD -22/页目标-12两负证、页92/92，无外层超时；
  SMP1总体39+10跳过、页71/71，但remote_stop自身跳过。Python591项（24跳过），外置SMP2 Kernel/bundle摘要不变。
  该输入不替代public caller namespace/用户指令进展，不等同旧三层domain/factory组合；未独立fresh复审，旧runtime case保留。
  另增`common.supervisor_child_fault_reclaim`：复用UD2 guest经原Ring 3 supervisor启动，child异常由其WAIT/runtime收尾，
  supervisor正常退出121后核完整DEAD/teardown、最后put与页drain。`output/supervisor-child-fault-reclaim/evidence.json`
  核异常类别/DEAD/页目标三负证（-22/-22/-12，各2项后fail-fast、页92/92，无外层超时）；正常/还原SMP2现在50项，
  SMP1现在40+10跳过，该新case实际执行、页71/71。Python592项（24跳过），还原Kernel字节及外置Kernel/bundle身份一致。
  未独立fresh；这不覆盖pre/post-start故障回滚或第三层nested-child，旧runtime输入仍保留。
  外部packer已支持`--opaque-tail`，不增加Kernel索引字段/成员解释。`output/root-bundle-opaque-tail/evidence.json`核真实994B
  ring3 payload附于3120B root后，完整bundle4114B跨页；production索引validator接受，截断尾部拒绝且不发布plan，无尾部输出逐字不变。
  tail计入512KiB预算和完整映射范围，两项检查各自移除后host断言明确红；Python594项（24跳过）。这只是host打包/validator证据，
  未执行target EFI/import/map/init或QEMU，init尚未读/执行该尾部，旧文件链不变。
  已接init侧读取：`root-bundle-tail`复用外置layout member，从public bootstrap bundle mapping定位并逐字节读取真实994B尾部；
  host单独生成NASM include与payload，生成物不进入Kernel闭包。`output/root-bundle-tail-reader/evidence.json`核GCC Debug/TCG/SMP1，
  10338B bundle中尾部偏移9344，正常0/单字节坏输入287/精确坏例287/还原0，同Kernel/closure和同root ELF，仅最后一字节不同。
  四次runner均正常完成，坏输入仅main_status条件失败；Python595项（24跳过）。旧root-bundle-layout另跑FAIL，status0但
  started_cpu_coverage unknown，仍被其全机停止要求拒绝，不称该Gate通过。未独立fresh/SMP2/Clang/Release。
  随后已接真实启动：`root-bundle-tail-launch`由init复制尾部到memory object、封印RX，public CREATE/DERIVE/THREAD_CREATE/START/WAIT启动
  runtime payload。Payload不再硬编码domain handle；入口读取bootstrap offset 8的child本地handle，旧supervisor同步通过spawn patch填写。
  Payload现988B，除domain输入前缀外后续事务源码保持；外置与旧integration交付的payload逐字相同。
  `output/root-bundle-tail-launch/evidence.json`核GCC Debug/TCG，11868B bundle；SMP1正常0/坏status比较293/精确坏例293/恢复0，
  SMP2正常0，同production Kernel/closure。另将交付domain改0时293、还原0，证明真实消费传入字段；坏例runner正常、仅main_status失败。
  原integration SMP2为50项/页92/92，SMP1为40+10跳过/页71/71，Python596项（24跳过）。Fresh源码复审已收口，报告见同目录
  `fresh-review.md`，当时受审canonical及全部启动切片source摘要一致，核对见`review-closure.json`；后续supervisor切片已修改共享source，旧复审不覆盖这些修改。
  未独立运行/产物验收，未Clang/Release。
  此外置WAIT只证payload公开normal退出0，不证nested-child最终回收、三层domain/factory等价或spawn失败回滚。旧私有消费者继续保留。
  B1为MEDIUM/DEFERRED：清理只对直接payload作有限尝试，不保证nested子树终止；属于既有DEV-003限制，不扩建lifetime机制。
  剩余输入已对齐：`common.c:run_supervisor_reclaim`仍拥有非root supervisor的私有终态/最后put；`common_arch.c`仍提供三domain/32-slot/factory输入，
  DEBUG_WRITE、ownership及child-fault仍共用它。Spawn故障覆盖在`unittests/spawn_test.c`使用fake backend，不能冒充target故障回滚。
  下一步为旧runtime私有consumer接不依赖boot payload文件的真实替代输入，保留非root观察对象及domain/factory组合，再成对迁manifest/ESP/EFI。
  不以增加nested WAIT或host fake测试称组合回收完成；旧链仍保留，RT-003未完成。
  原“放弃组合覆盖后删case”候选已REJECTED：维护者要求迁移有用测试。保留真实nested停止/跨process关闭/上层退出/净页回收的同实例观察，
  不新嵌入runtime payload，不以分项测试或root终态代替。下一切片接外部非root supervisor及原domain/spawn组合，旧私有case继续保覆盖。
  独立构建探针已完成：`output/external-supervisor-build-probe/evidence.json`记录直接编译原supervisor/plan/runtime/backend/supervisor core/spawn，
  未调用Kernel构建；flat镜像16936B，入口0x400000，单RX LOAD，无data/bss/relocation及未解析符号。去掉spawn object时链接明确因
  `spawn_transaction_run`缺失失败，恢复构建摘要一致。仅为GCC host构建证据，不是target运行或回收证明；旧固定domain handle仍待参数化。
  已接外置supervisor执行：`output/external-supervisor-launch/evidence.json`核init启动普通supervisor，再经原runtime/spawn启动原988B payload。
  外部编译分支读取payload地址/长度/domain三个word，不改旧entry输入；同一spawn路径改读context中的真实domain，保原domain额度。
  Supervisor namespace先安装不同用途的domain占slot1，实际source再带DUPLICATE/REVOKE安装：runtime临时branch确实需要这两项权利。
  GCC Debug/TCG SMP1/SMP2正常0；status比较及domain字段0各293，坏例仅main_status条件红，精确293证人PASS，正常恢复0。
  八次运行（含旧外置direct回归）同Kernel/closure，七次新链同supervisor/payload tail；旧SMP2 integration50执行/页92/92，Python598项（24跳过）。
  该切片尚未接私有creator引用/最后put/净页drain，原case继续保覆盖；root bootstrap domain作为在用ancestor且init仍活着，不声称与旧独立root-domain输入完全等价。
  新增slot1占位handle是动态输入证人，会由supervisor退出teardown关闭；不增加nested WAIT，原payload停止/关闭/退出窗口保持。
  本轮fresh源码复审已收口，10份受审身份匹配，无确认新增阻断缺陷；父侧另核七份归档supervisor/payload tail逐字一致。
  同目录`review-closure.json`保留处置与证据等级，未独立重跑或证明最终回收，RT-003仍未完成。
  生命周期fresh已返回：LOW披露粒度finding已ACCEPTED并补具体“真实运行后停止/关闭跨process引用/上层退出与回收并行”窗口，
  MEDIUM为既有B1的DUPLICATE；10份受审身份核匹配。交付链fresh因provider超时失败、无报告，不计复审完成。
  报告及处置见`output/runtime-retirement-candidate/`；报告保留历史删除候选评估，不作为现行删除授权。私有observer接线、交付链审查和cutover门禁仍未完成。

- Thread-control与DEBUG_WRITE EFAULT已由独立case消费，原`common.smoke`不再登记。
  `output/thread-control-debug-split/evidence.json`核两case各自断言/页目标负证及还原；SMP2为49项，
  SMP1为39项加10拓扑跳过，Python586项（24跳过）。thread-control仍读取原runtime payload，
  DEBUG_WRITE沿既有授权factory；supervisor DEAD/净页数不证明每个child终态。
  交付链审计与后续唯一顺序见`RT-001`至`RT-003`；不能仅因case改名删除仍被消费的payload，
  也不重新嵌入thread-control冒充外置迁移。随后处理旧dispatcher/统一外置入口。
  未另作fresh复审，不关闭整体cutover。

- Smoke的READY/RUNNING重复公共检查及THREAD_INSPECT请求权利已退，由既有外置thread-lifecycle消费。
  `output/smoke-runnable-state-pruning/evidence.json`核正常0、反比较153、还原0及同Kernel/closure，
  缺失child进展仍phase35/`smoke/-22`，两拓扑通过；Python585项（24跳过）。负例使用普通profile的
  main_status失败及raw精确值，不新增exact-witness profile；153须结合mutation输入定位。
  独立thread-control消费者已按上项接住；runtime smoke交付链仍待处理，双token与跨process回收保留。
  未另作fresh复审，不关闭整体cutover。

- INERT ownership已由独立`common.ownership_reclaim`消费，原DERIVE/MOVE/alias/终止输入从smoke移出，
  单独运行既有supervisor与case-local回收。`output/ownership-reclaim-internal/evidence.json`核
  phase25/`ownership_reclaim/-22`、`ownership_reclaim/-12`、还原与两拓扑；Python584项（24跳过）。
  thread-control已按上项独立消费；runtime smoke交付链和旧dispatcher/统一外置入口残留仍待处理；
  两个独立guest不再提供原同guest/domain组合覆盖，ownership consumer仍沿既有factory，不据此关闭cutover。

- Smoke跨process child的实际执行进展已由已有栈页标记接住；父进程只读观察、单次load、1秒内部预算，
  正常终止前撤观察mapping，失败出口先请求终止child。`output/smoke-child-execution-progress/evidence.json`
  核错误值/缺失标记的phase35/`smoke/-22`、页92/92、还原与两拓扑、外置回归及Python583项（24跳过）。
  下一步仍须接住child ownership/终态的独立消费者后才能退smoke与旧dispatcher；执行标记不提供这些终态证明。
  初版负例因遗留yield线程及预算冲突失效，归档标为superseded；未另作fresh复审，不关闭整体cutover。

- 剩余smoke的supervisor DEAD/teardown与case-local页基线已接住，原ownership/thread-control输入不变。
  `output/smoke-case-local-reclaim/evidence.json`核`smoke/-22`、`smoke/-12`两负证、还原和两拓扑；
  Python582项（24跳过）。下一步仍须逐项接住child ownership与thread-control进展后再退smoke/旧dispatcher，
  不将supervisor DEAD或净页数恢复当成全部子process终态证明；未另作fresh复审，不关闭整体cutover。

- DEBUG_WRITE override已退，integration调用现在遵循production授权；普通worker检查EPERM，
  smoke的既有授权、EFAULT与marker保留。`output/debug-write-production-dispatch/evidence.json`
  核两次`endpoint_owner_exit/-22`负证、还原、两拓扑、production回归及Python581项（24跳过）。
  下一步继续接住剩余ownership/thread-control的私有进展与回收，再退smoke、旧dispatcher及统一入口；
  两个私有probe仍有消费者，native.debug与factory偏差仍在，不把override删除等同于DEV-005关闭。
  本片未改变production授权契约，未另作fresh复审，不关闭整体cutover。

- Smoke双token的公共SUSPENDED检查已由既有外置fixture接住；内部双token消费、
  跨process终止和私有回收保留。`output/smoke-thread-state-pruning/evidence.json`核0／151／151、
  两拓扑、phase35／`smoke/-22`负证及还原重跑；Python580项中24跳过、其余通过。
  后续继续审计剩余ownership、thread-control进展和DEBUG_WRITE，不再把两次SUSPENDED检查列为待退项。
  外置worker同process，不能替代内部child ownership或最终回收；未另作fresh复审，整体cutover未完成。

- Smoke满额quota循环已退，由既有外置8-slot fixture接住MOVE净零与close恢复；
  内部保留一个alias跨MOVE再关闭，继续由INERT target终止及supervisor验证回收。
  `output/smoke-quota-loop-pruning/evidence.json`核0／167／167／181／181、同Kernel/closure、
  两拓扑及反转alias CLOSE比较的phase25／`smoke/-22`负证和还原重跑；
  Python579项中24跳过、其余通过。本片不改production机制，未另作fresh复审。
  后续审计剩余DERIVE/ownership、thread-control与DEBUG_WRITE；不再把满额循环列为待退项，
  不能删除尚在承接私有alias、INERT teardown和页基线的输入，不关闭整体cutover。

- Smoke RAM前缀已收拢为只读封印源对象准备，RW→R及封印后恢复RW拒绝由既有外置fixture接住。
  `output/smoke-memory-prefix-pruning/evidence.json`核0／137／137／211、两拓扑和错误RW setup的
  seal阶段13／`smoke/-22`负证及还原重跑；该证据绑定RAM切片输入，Python578项中24跳过、其余通过。
  quota满额循环已按上项收拢；后续审计DERIVE/ownership与thread-control的公共/私有职责，保留必要准备对象。
  DEBUG_WRITE override已按上项退；native.debug与既有授权seam仍保留，不关闭整体cutover。

- THREAD_CREATE的四类输入拒绝已由既有外置`thread_lifecycle.c`接住，smoke重复检查已退，
  正常创建、双token和回收路径保留；`output/thread-create-rejections-external/bundle-pair.json`
  核0／197／197／213／213及内部两拓扑，Python577项中24跳过、其余通过，未另作fresh复审。
  下一步继续审计smoke剩余ownership；DEBUG_WRITE已走production授权分派，
  native.debug与既有factory仍有消费者，不能把分派收拢当成接口退役。
  未改变production ABI/authority，不关闭统一外置入口和整体cutover。

- Smoke的未分配分派断言已由外置`common_abi.c`接住，删除local legacy编号与重复ENOSYS检查；
  编号9、10、22、`0x7fffffff`只代表当前未分配集合，后续重新分配时同步迁移测试。
  `output/common-unallocated-external/bundle-pair.json`核同Kernel/closure的0／279／279、旧263／98回归和两拓扑；
  279只负证循环首次编号9的比较，Python576项中24跳过、其余通过，未另作fresh复审。
  下一步沿smoke剩余construction/ownership和DEBUG_WRITE消费者继续区分公共断言与私有进展/回收，
  接住后再退对应旧路径；不把这些ENOSYS检查误记为尚待删除的旧实现，不关闭整体cutover。

- wait注入与architecture syscall transport的调用依赖已拆分：统一hook直接选择两者，
  删除wait fixture的全部syscall转发wrapper和transport callback类型/参数。
  `output/syscall-transport-decoupling-internal/evidence.json`核两拓扑、wait返回值与frame转发的两个具体负证、
  还原重跑及两个formal callback回归；Python575项中24跳过、其余通过。
  下一步继续处置旧dispatcher和统一外置入口的剩余消费者；两个私有probe及DEBUG_WRITE仍有消费者，
  本片不删除它们、不改变等待协议或production ABI，未另作fresh复审或外置production回归，不关闭整体cutover。

- 六参数frame/sentinel的私有进展与回收已接`common.syscall_frame_reclaim`，smoke前缀已拆至专用guest，
  原六个64位参数和callee-saved sentinel保持。`output/syscall-frame-reclaim-internal/evidence.json`核两拓扑、
  分别改变R9上32位比较/R15 sentinel比较/DEAD判据的三个具体负证及还原重跑；Python574项中24跳过、其余通过。
  私有probe仍有真实消费者，不删除transport或把它提升为公共ABI。下一步继续审计直接probe和旧dispatcher的依赖拆分，
  再处理统一外置入口；不得丢弃已接住的私有frame/回收命题。本片未另作fresh复审或外置production回归，不关闭整体cutover。

- early-wake私有进展/回收已接既有`wait_operation.wait_early_wake`，核NORMAL/CONDITION、
  DEAD/拆除和最终页基线、wait延迟队列pending0；原complete/double-wake/block/finish hook保持。
  已删除无剩余消费者的通用`run_guest`、`do_test_ring3`及专用create wrapper，未删除guest/create/wait/drain基础设施。
  `output/early-wake-reclaim-internal/evidence.json`核两拓扑、具体DYING负证、还原重跑，
  并核wait-operation-only的两个formal callback回归（该集合不含early-wake）。Python573项中24跳过、其余通过。
  六参数frame现由上条接住；继续审计直接probe的真实消费者，再逐项处置旧dispatcher；
  未改production协议/ABI，未另跑外置production或fresh复审，不把本片视为整体cutover完成。

- UD/GP私有异常回收已接`common.ud_fault_reclaim`/`common.gp_fault_reclaim`，原wrapper/注册已替换。
  同一UD2/CLI输入核真实异常和入口RIP、DEAD/拆除及最终页基线；guest仍供专用私有消费者使用。
  `output/instruction-fault-reclaim-internal/evidence.json`核两拓扑、两个独立DYING负证、还原重跑
  和外置0/exact203回归；Python572项中24跳过、其余通过。未改production机制/ABI，未另作fresh复审。
  最后一个early-wake消费者已由上条接住，通用`run_guest`及专用wrapper已退；
  registration hook与guest仍由专用私有消费者使用；
  六参数frame已有专用私有消费者；直接probe、旧dispatcher及整体cutover仍待，不以公共WAIT代替私有回收。

- copyout私有恢复/回收已接`memory.copyout_reclaim`，原wrapper/注册已替换，直接probe和guest
  仍为此消费者保留。核RW成功、未映射/RX的EFAULT后NORMAL/status0，以及DEAD/地址空间拆除和页基线。
  `output/copyout-reclaim-internal/evidence.json`绑定两拓扑、具体DYING负证、还原重跑及外置0/exact271；
  Python571项中24跳过、其余通过，未改production机制/ABI，未另作fresh复审。
  UD/GP、early-wake和六参数frame的私有消费已由上条接住，继续处置直接probe与旧dispatcher；
  本片不以公开WAIT代替私有回收，不关闭整体cutover。

- 两种self-cap返回检查私有回收已接`memory.self_unmap_reclaim`/`memory.self_stack_reclaim`，
  旧wrapper/注册已退，guest仍供专用私有消费者使用。核vector/address为零及实际INT后saved RIP，
  DEAD/地址空间拆除及最终put后的页基线，不以公开WAIT作回收oracle。
  `output/self-return-reclaim-internal/evidence.json`核SMP2/SMP1及两个独立DYING负证，
  分别明确`self_unmap_reclaim/-22`与`self_stack_reclaim/-22`；源码还原重跑通过，外置0/exact247/exact251回归通过。
  Python570项中24跳过、其余通过；未改production机制/ABI，未另作fresh复审。
  copy_to_user、通用helper和六参数frame的私有消费已由上条接住，继续处置旧dispatcher依赖；
  本组内部消费者已接，不自动关闭进展P2、memory suite或整体cutover。

- NX私有进展/回收已接`memory.nx_fault_reclaim`，旧nx_stack_exec wrapper及注册已退，
  guest仍供专用私有消费者使用。复用原CALL RSP输入，不额外持code/stack引用；
  核栈目标真实fault、DEAD/地址空间拆除及释放process creator后的页基线，不以公开WAIT作回收oracle。
  `output/nx-fault-reclaim-internal/evidence.json`核SMP2/SMP1、错误要求DYING的具体`nx_fault_reclaim/-22`负证及还原重跑，
  外置0/exact243回归通过；Python569项中24跳过、其余通过。未改production机制/ABI，未另作fresh复审。
  self-unmap-code/self-protect-stack私有teardown已由上条接住，通用helper其它消费者与旧dispatcher仍待；
  全部特殊映射进展P2、memory suite和整体cutover仍未关闭。

- sealed写fault私有回收已接`memory.sealed_fault_reclaim`；旧`memory.sealed_write`注册及wrapper函数已退，
  同一guest由专用内部消费者继续使用。保留无额外code引用的一轮，另持loader creator引用核2→1、
  映射detach、seal及目标首字节保持，最后put后drain到页基线；不以公开WAIT代替私有命题。
  `output/sealed-fault-reclaim-internal/evidence.json`核SMP2/SMP1、错误要求2的`sealed_fault_reclaim/-22`负证及源码还原重跑，
  外置0/exact235/exact239回归通过；Python568项中24跳过、其余通过。未改production机制/ABI，未另作fresh复审。
  NX与返回检查私有teardown已接，再逐项处置通用helper其它消费者和旧dispatcher；
  本片不关闭全部特殊映射进展P2、memory suite或整体cutover。

- 既有`memory.mapped_cap_exit`私有消费者已补强，未外置：保留无检查引用的last-reference路径，
  另核capability/mapping/probe的强引用3→1、映射detach及最终页基线。证据
  `output/mapped-cap-exit-internal/evidence.json`包含SMP2/SMP1及错误要求2的具体`mapped_cap_exit/-22`负证，
  源码还原后重新通过；Python567项中24跳过、其余通过，外置RAM正常0/exact137回归通过。
  其内部构建/启动入口仍随整体cutover处理；sealed写fault、NX与返回检查的私有teardown已有独立消费者，
  不用这轮INERT普通RAM回收替代，也不直接删除旧guest/helper。

- 内部#PF首片已接`process.fault_dead_reclaim`，旧`common.kernel_half_fault`函数/注册已退；
  `output/fault-dead-reclaim-internal/evidence.json`核真实fault、私有DEAD/地址空间拆除及释放creator后的页基线，
  错误要求DYING的证人明确`fault_dead_reclaim/-22`失败，源码还原后SMP2通过，SMP1也通过。
  各memory guest特殊映射/封印的teardown、通用helper及旧dispatcher仍待逐项接住后退役；
  当前P2不判闭合，不用公开WAIT或root终态替代这些私有命题。Python566项中24跳过、其余通过。

- FUTEX_WAIT第五参数WAIT_BIND权限子片已由父侧验证：只持CANCEL/CLOSE的合法token用于WAIT须返回EPERM，
  随后CANCEL/CLOSE成功；expected=8、word=7、deadline=0保证忽略参数后返回EAGAIN而非阻塞。
  `output/futex-token-rights-external/bundle-pair.json`绑定同Kernel/closure的0／275／275／267／5；
  raw serial及实际bundle/build摘要已核，ELF唯一`0x12d4`处`setne`→`sete`只负证EPERM比较。
  Python565项中24跳过、其余通过，GCC Debug／TCG／SMP1、dirty/PARTIAL；未另作fresh复审。
  未关闭旧frame probe、DEAD/drain/页回收或整体integration cutover。

- 未映射copyout子片已由父侧验证：`user_copy.c`只消费只读VIEW_DESCRIBE输出，先MAP/UNMAP建立
  未映射前提，要求EFAULT，再映回同地址RW并逐字节核成功写回；无输入descriptor读取或WRITE预检。
  `output/user-copy-unmapped-external/bundle-pair.json`绑定同Kernel/closure的0／271／271／259；
  raw serial和实际bundle/build摘要已核，ELF唯一`0x11e9`的`setne`→`sete`仅负证首次EFAULT比较，
  不负证后续恢复写回/close。Python564项中24跳过、其余通过，GCC Debug／TCG／SMP1、dirty/PARTIAL；未另作fresh复审。
  公共未映射写入已接住；旧copy_to_user/wrapper/helper暂留内部DEAD推进、额外drain及页基线，
  后续须给这些私有命题独立消费者再退役，不以root进入终态替代普通进程回收。

- FUTEX_WAIT第三/六参数高位拒绝子片已由父侧验证：flags或reserved=`0x100000000`应返回EINVAL；
  expected=8、word=7使高位截断后返回EAGAIN而非阻塞，反汇编确认完整RDX/R9输入。
  `output/futex-argument-width-external/bundle-pair.json`绑定同Kernel/closure的0／267／267／5；
  raw serial及bundle/build摘要已核，ELF唯一`0x1191`处`setne`→`sete`只负证第六reserved比较。
  Python562项中24跳过、其余通过，GCC Debug／TCG／SMP1、dirty/PARTIAL；未另作fresh复审。
  这是现有六参数生产消费者的可观察检查，不等价替代旧任意sentinel frame probe，旧transport/whole wrapper仍留。

- callee-saved寄存器子片已由父侧验证：`common_abi.c`独立汇编helper经未分配编号22的ENOSYS与
  THREAD_YIELD两条真实返回路径检查RBX/RBP/R12–R15；不新增公共稳定承诺，不证明yield实际切换线程。
  `output/common-register-external/bundle-pair.json`绑定同Kernel/closure的0／263／263／98；
  raw serial及bundle/build摘要已核，ELF唯一`0x104f`处`jne`→`je`只负证首次RBX比较，正常路径执行两轮检查。
  Python561项中24跳过、其余通过，GCC Debug／TCG／SMP1、dirty/PARTIAL；未另作fresh复审。
  原smoke/probe的六参数frame与内部回收已由上述专用私有消费者接住，仍不能关闭whole wrapper或整体cutover。

- RX页copyout公共子片已由父侧验证，`deleg_28a2e17f`fresh源码/既有反汇编复审无修复项。
  复审未独立重核raw serial/hash或重跑构建/QEMU；真实写fault-fixup由当前源码链支持，259不单证此归因。
  `process_inspect.c`独立页完整descriptor
  经PROTECT(R)/SEAL(NO_WRITE|EXEC_FINAL)/PROTECT(RX)后真实PROCESS_INSPECT返回EFAULT，核最终内容未改，
  随后普通可写descriptor成功inspect并继续原退出检查。`output/process-inspect-rx-copyout-external/bundle-pair.json`
  绑定该片源码快照及同Kernel/closure的0／259／259／231／134；raw serial及bundle/build摘要已核。
  259仅反转RX EFAULT比较，ELF唯一`0x13fb`处`setne`→`sete`；Python560项中24跳过、其余通过，GCC Debug／TCG／SMP1、dirty/PARTIAL。
  不声称copyout通用原子性；未映射写入已接后续user_copy子片，旧probe/wrapper仍保留内部进展/回收覆盖。

- self-protect-stack公共子片已由父侧验证，`deleg_0e0c572d`fresh源码复审无阻断finding。
  独立确认RSP WRITE返回检查、目标namespace最小权限及保存RIP；核该片源码/raw serial摘要与归档identity、
  既有反汇编，未构建或重跑QEMU，不扩大251负证范围。第七child将自己的stack
  降为READ、code保持RX，公开WAIT核USER_FAULT/-EFAULT、vector/address为0、int后RIP`0x3100010`及重复记录。
  `output/user-self-protect-stack-external/bundle-pair.json`绑定该片源码快照及同Kernel/closure的0／251／251／247／243，
  raw serial与bundle/build摘要已核。251仅反转第七case vector比较，ELF唯一`0x162c`处`setne`→`sete`；
  Python559项中24跳过、其余通过，GCC Debug／TCG／SMP1、dirty/PARTIAL。
  私有进展/回收已接上方`memory.self_stack_reclaim`，旧wrapper/注册已退，guest仍有私有消费者，不关闭memory整体cutover。

- self-unmap返回检查公共子片已接线，由父侧验证；`deleg_47639e0b`fresh无新增阻断finding。
  核该片源码/既有ELF、五份serial/bundle摘要及归档identity，未独立重算Kernel artifact摘要或重跑，
  不外推self-protect-stack增量。当前WAIT实现等到DEAD才读记录，不建立join或最终回收承诺。`user_fault.c`第六child
  使用目标namespace内DERIVE的code handle真实MEMORY_UNMAP自身代码；公开WAIT要求USER_FAULT、-EFAULT、
  vector/address为0、RIP为int后返回位置、cookie/identity及重复记录一致，不把返回检查拒绝当成硬件#PF。
  `output/user-self-unmap-external/bundle-pair.json`绑定该片源码快照及同Kernel/closure的0／247／247／243／239；
  raw serial与实际bundle/build-input摘要已核。247只负证第六case的vector比较，ELF唯一`0x15bf`处`setne`→`sete`，
  后续status/RIP/重复WAIT/cleanup未独立负证。Python558项中24跳过、其余通过，GCC Debug／TCG／SMP1、dirty/PARTIAL。
  私有进展/回收已接上方`memory.self_unmap_reclaim`，旧wrapper/注册已退，guest仍有私有消费者；self-protect-stack公共子片见上条。

- NX栈公共子片已接线并由父侧验证，`deleg_744d9df3`fresh源码复审无新增阻断finding，未独立重验运行归档。
  该复审不外推后续self-unmap增量。`user_fault.c`第五child
  在新RW栈上写RET并call；公开WAIT核USER_FAULT/vector14/status、fault address与RIP均`0x3201fe0`、
  cookie及重复记录一致。错误允许执行将RET返回到UD2，不会产生同一预期vector/address/RIP。
  `output/user-nx-stack-external/bundle-pair.json`绑定该片源码快照、同Kernel/closure的0／243／243／239／235／203，
  raw serial及实际bundle/build-input摘要已核；ELF唯一file offset`0x14c4`的`setne`→`sete`。
  243仅负证NX vector比较，后续字段/重复WAIT/清理未独立负证，public record没有#PF error code。
  Python557项中24跳过、其余通过，GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL。
  私有fault→PROCESS_DEAD/回收已由上方`memory.nx_fault_reclaim`专用消费；旧nx_stack_exec wrapper/注册已退，
  guest仍有该私有消费者，未关闭memory suite或整体cutover。

- 封印后PROTECT(RW)拒绝的P2已`ACCEPTED`，补证闭合；`deleg_2c155bd1`定向修复复审无新增finding。
  独立核对当前源码、实际bundle/build hashes、raw serial重解、manifest条件及现有ELF唯一差异，未重新执行。
  该片`user_fault.c`四个code对象均在PROTECT(R)/SEAL(NO_WRITE|EXEC_FINAL)成功后，以同handle请求RW并核EPERM，
  然后继续原RX child异常路径。`output/user-seal-protect-external/bundle-pair.json`绑定该片源码快照、同Kernel/closure
  的0／239／239／235／203；raw serial和实际bundle/build-input摘要已核。239仅首对象返回值比较的`setne`→`sete`，
  ELF唯一差异file offset`0x1225`；早退在child映射/启动前，不独立负证后续对象、异常或清理。
  Python556项中24跳过、其余通过，GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL。
  fault→PROCESS_DEAD的P2仍`DEFERRED`：私有#PF首片已接，特殊映射的旧case/helper仍保留。

- sealed_write公共子片已接`user_fault.c`并由父侧验证：真实child执行对已seal RX代码页的写入，
  public WAIT核USER_FAULT/vector14/status/故障地址/指令地址/cookie及重复记录；不拿WAIT当join或最终回收。
  `output/user-sealed-write-external/bundle-pair.json`绑定同Kernel/closure的0／235／235／203及该片源码快照，
  raw serial与实际bundle/build-input摘要已核。坏例唯一ELF差异file offset`0x1466`的`setne`→`sete`；
  235只负证vector比较，后续字段/重复WAIT/清理不由该坏例独立负证，public record未提供#PF error code。
  Python555项中24跳过、其余通过，GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL。
  `deleg_7e51077e`fresh复审无阻断，核对当前源码hash、既有serial/hash与ELF唯一差异，未重新执行。
  该次复审PROTECT(RW)==-EPERM的P2已按上条补同NO_WRITE|EXEC_FINAL对象证人，
  fault→PROCESS_DEAD的P2仍`DEFERRED`；sealed写fault、NX与返回检查回收已有专用私有消费者，尚未汇总fresh复审。
  公共WAIT不能替代内部进展；旧sealed_write注册及wrapper已退，guest仍供专用私有消费者使用，
  私有mapped_cap_exit已补强独立内部断言，见本文件开头；它不替代特殊映射/封印回收，
  自卸载返回与NX公共增量见上条；本片不关闭整体memory suite或integration cutover。

- 只读页copyout公共子片已接线并由父侧验证；`deleg_f8823fd6`fresh源码/现有ELF复审无必须修复项。
  独立raw serial与全部hash重校命令被拒绝，未执行或重试；引用父侧既有证据，不升级为完整独立核验或独立fault trace。
  字节保持只指失败后最终可观察内容，不建立通用copyout原子性；成功后核INERT/identity/cookie，不声称全输出字段复核。
  `process_inspect.c`将有效descriptor置于只读memory object映射：PROCESS_INSPECT成功读取输入后直接copy_to_user，
  写入fault-fixup返回EFAULT；逐字节检查原输入未改，恢复RW后同descriptor成功并核INERT/identity/cookie，再继续旧退出检查。
  `output/process-inspect-copyout-external/bundle-pair.json`绑定0／231／231／134、同Kernel/closure identity及该片源码快照，
  raw serial与实际bundle/build-input摘要已核。好坏ELF仅file offset`0x1204`比较立即数`-14`改`-22`，输入不变；
  231只负证首个EFAULT比较，不独立负证字节保持、RW恢复或后续清理。Python554项中24跳过、其余通过，GCC Debug／TCG／SMP1。
  旧直接probe的未映射写入不能用该syscall替代：未映射descriptor先败在copy_from_user；该片只覆盖R，
  RX权限组合另有上条公共补证，跨页输出未覆盖，wrapper保留。

- Quota8 MOVE target消费已接线并由父侧验证；`deleg_a379681b`fresh源码复审无阻断，独立产物复核未完成。
  Fresh的hash/raw serial及ELF组合命令被拒绝，未执行或换途径重试；引用父侧既有产物核验，不升级为完整独立验收。
  `cap_quota_move.c`保留两seed/六filler、同domain满额MOVE、源ESTALE、仍EDQUOT及两轮六项close/refill；
  client发布MOVE返回的target本地handle，Root acquire读取，在client公开WAIT成功后START target真实MAP并读nonce，
  再经target公开WAIT核NORMAL/cookie及转发status。独立8KiB栈、thread额度2；cap-entry仍8，不把消费时刻称为满额。
  `output/cap-quota-target-external/bundle-pair.json`绑定0／225／225／167／181及同Kernel/closure identity，
  raw serial及实际bundle/build-input摘要已核。225仅target内容比较`jne`→`je`，后续cleanup未独立负证；
  Python552项中24跳过、其余通过，GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL。旧whole smoke/最终回收保留。
  同输入SMP2三证人已补验：`root-cap-quota-move-smp2`、`root-cap-quota-target-bad-smp2`、
  `root-cap-quota-target-bad-witness-smp2`为0／225／225；
  `output/cap-quota-target-smp2-external/bundle-pair.json`核同Kernel/closure identity及逐项SMP1 bundle相同，
  raw serial与产物摘要已重核，Python553项中24跳过、其余通过；不宣称实际跨CPU执行或全部竞态覆盖。

- Capability target消费已补入`cap_transfer.c`：target接收的是DERIVE/MOVE返回的本地handle，不比较父namespace的数值。
  先读父预装`0x3100000`页，再以DERIVE handle unmap并重映射`0x3400000`核对原内容；MOVE handle映射`0x3500000`
  核对另一内容，随后两项分别unmap/close。独立RX payload与8KiB栈由公开constructor建立，target自行PROCESS_EXIT，
  Root只用公开WAIT验证NORMAL/cookie并转发结果；移除原INERT target的TERMINATE清理与对应right，不改Kernel/ABI。
  `output/cap-transfer-use-external/bundle-pair.json`绑定同Kernel正常0／坏218／exact218的PASS/FAIL/PASS及原147精确证人回归，
  raw serial重解及实际bundle/build-input摘要已核验；好坏ELF仅file offset`0x107a`的`jz`改为`jnz`，输入不变。
  218只负证target MOVE MAP零返回的接受分支，随后MOVE内容检查及unmap/close未独立红过；正常路径全部执行。
  GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL；Python549项中24跳过、其余通过。
  `deleg_e4c5d58d`定向fresh复核无阻断，父侧已重核当前源码/产物，公共增量收口；复审未独立重跑，payload未实际消费用户栈。
  独立的quota8满额MOVE target消费、
  直接copyout fault-fixup、寄存器与最终回收仍未由本增量替代，旧整体smoke不退役。
  MOVE内容检查已补独立219证人：好坏ELF仅`0x1000090`的`jne`改为`je`，输入与nonce不变；
  `output/cap-transfer-content-external/bundle-pair.json`绑定当前源码及0／219／219／218／147、同Kernel/closure identity，
  raw serial与实际bundle/build-input摘要已核验。Python551项中24跳过、其余通过；本小增量未另作fresh复审，
  cleanup仍未独立负证，前述218及147的早退边界不变。

- `test_endpoint_owner_last_thread_exit`的公共唤醒/owner-death子片已接外置`endpoint_owner.c`：
  receiver的公开waiter count为1后才START owner唯一线程，真实执行THREAD_EXIT；保留owner cap且不授予TERMINATE。
  PROCESS_WAIT检查LAST_THREAD原因、flag、identity和cookie，receiver返回`EOBJCLOSED`；正常路径检查DEAD、
  owner-death cause及两类waiter最终清空，不以登记推断已经sleep，不以EXITED/WAIT或close证明join/物理回收。
  `output/endpoint-owner-exit-external/bundle-pair.json`保存同Kernel正常0／坏214／exact214的PASS/FAIL/PASS，
  以及原INERT owner终止0、原127精确证人的回归；raw serial重解和全部build-input/实际bundle摘要已核验。
  好坏ELF仅file offset`0x16e7`一个比较立即数字节不同，输入和owner payload不变；214在receiver返回比较退出，
  不独立负证随后owner-death flags、waiter清空或close。GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL；
  Python548项中24跳过、其余通过。`deleg_69e5a3a1`定向fresh复审无阻断，父context重核配对Kernel与输入/serial摘要，
  限定公共子片已闭；identities仅检查非零，不证明精确身份匹配，也未独立负证全部WAIT字段或终态断言。
  旧内部owner退出状态0的检查不外推为LAST_THREAD业务成功；私有回收/page基线仍未替代，旧wrapper暂留。
  已补同输入TCG SMP2三证人：`root-endpoint-owner-exit-smp2`、`root-endpoint-owner-exit-bad-smp2`、
  `root-endpoint-owner-exit-bad-witness-smp2`分别0／214／214，
  PASS/FAIL/PASS；继承配置单测已先红后绿，build与conditions完全相同，仅environment的SMP从1改为2。
  `output/endpoint-owner-exit-smp2-external/bundle-pair.json`保存实际命令、receipt、重解serial、全部build/bundle摘要，
  并逐项核对原SMP1三份bundle、Kernel与closure identity相同；源码未改，Python550项中24跳过、其余通过。
  未观测线程实际迁移或所有跨CPU竞态，不把双CPU配置运行提升为那些声明；最终回收和整体wrapper退役仍未闭。

- 旧smoke的THREAD_CREATE不可读descriptor公共增量已补入`thread_lifecycle.c`：`0x500000`返回`EFAULT`，
  随后执行有效descriptor及原framing/lifecycle；Kernel与公共契约未改。
  `output/thread-pointer-external/bundle-pair.json`保存同Kernel正常0／坏返回预期213／exact213的PASS/FAIL/PASS，
  原197和151精确证人回归通过；raw serial重解及实际bundle、全部build-input摘要已核验。
  好坏ELF仅`0x10000b6`处比较的一个立即数字节不同：`EFAULT`改为`EINVAL`；syscall输入不变。
  213在首次descriptor拒绝比较退出，不独立负证后续framing或worker；正常路径执行完整检查。
  GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL；Python547项中24跳过、其余通过。
  直接copy_to_user未映射写入fault-fixup、跨进程/远端安全点及内部回收覆盖仍保留，整体smoke不退役。

- 旧加载器基础保护输入公共增量已补入`memory_object.c`：零保护MAP、仅WRITE的PROTECT返回`EINVAL`，
  合法R→RW恢复后实际写入/读取成功，之后继续原seal、unmap/remap数据保持检查；Kernel与公共契约未改。
  `output/memory-validation-external/bundle-pair.json`保存同Kernel正常0／坏零保护MAP预期211／exact211的PASS/FAIL/PASS，
  以及原137精确证人的PASS回归；原始serial重解及实际bundle、全部build-input摘要已核验。
  坏ELF仅`0x10000b7`的返回比较由`cmp -22`改为`add 1`，输入不变，211在首次MAP拒绝比较后退出，
  不独立负证后续WRITE-only、R→RW或seal/remap；正常路径执行全部检查。
  GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL；Python546项中24跳过、其余通过。
  私有地址翻译、构造期间mapping、DEAD及deferred reclaim/page基线仍待按机制处置，旧wrapper不整组退役。

- common的kernel half读取、UD2和CLI异常公共检查已接外置`user_fault.c`，未改Kernel或ABI：
  public CREATE/MEMORY/THREAD_CREATE/START分别启动三个独立child，PROCESS_WAIT检查USER_FAULT、
  status/vector、fault address、指定child指令地址、cookie/identity以及完整重复WAIT记录。
  `output/user-fault-external/bundle-pair.json`绑定同Kernel正常0／坏首项PF vector预期203／exact203的PASS/FAIL/PASS；
  原始serial重解及实际bundle、Kernel ELF/EFI摘要已核验，三个child payload和case table字节相同。
  坏203只将第一项vector预期改为15，不独立负证UD/GP或后续字段；正常路径执行全部三项。
  GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL，Python545项中24跳过、其余通过。
  `deleg_ee3ac621`定向复审无阻断，限定异常公共子片已闭；旧加载器附带的seal/protect、unmap/remap，
  私有DEAD等待及deferred reclaim/page基线覆盖仍须按机制逐项处置，之后才成对退役common wrapper/catalog/嵌入。
  复审独立核对源码/ELF与归档记录，raw serial重解及全部产物摘要使用父context已有核验，不扩大独立复核范围。
  每个child使用独立新stack object，不把WAIT、公开EXITED或close当作join或最终回收证明。

- 旧smoke逐个close quota filler的公共增量已补入`cap_quota_move.c`：
  两轮各六个handle按有界LIFO保存/逐个close；第一轮全部关闭后，从有效process seed重填六项，
  下一duplicate再次返回`EDQUOT`，随后关闭新六项。Root明确授予该seed DUPLICATE，仍为两个seed，未改Kernel。
  `output/cap-quota-close-external/bundle-pair.json`绑定同Kernel正常0／坏首次重填接受分支181／exact181的PASS/FAIL/PASS，
  原始serial重解、实际bundle及全部build-input摘要已核对，并保留原167精确证人的同Kernel回归。
  唯一指令差异为`0x10000e6`的`jns`改成`js`，181在首次refill成功后退出，
  不独立负证随后五次refill、再次EDQUOT或第二轮close；正常输入执行完整两轮。
  验证tree identity为`0e6089c11e056ab255ba57f722d16a459134617f9c1e8bfb4edb8660a8d0a823`；
  GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL，Python544项中24跳过、其余通过。
  `deleg_7dfbd28e`定向复审无阻断，父context重核source/bundle/serial摘要及配对Kernel，限定公共增量已闭；
  只验证六项批量cap-entry额度恢复，不证明每次close后立即重填或第二轮close后再次恢复，不作为object/页/线程最终回收证明，
  该历史快照未在target使用MOVE返回handle，当前补验见本节Quota8 target消费条目；旧整体smoke仍不退役。

- 旧smoke的THREAD_CREATE framing公共断言已补入`thread_lifecycle.c`：
  size为`sizeof(request)-1`返回`EINVAL`、epoch为`UINT16_MAX`返回`EABIEPOCH`、flags为1返回`EINVAL`；
  每次恢复字段后再执行有效THREAD_CREATE及原双token/worker/terminate路径。未改Kernel或ABI契约。
  `output/thread-request-external/bundle-pair.json`绑定同Kernel正常0／坏短size预期197／exact197的PASS/FAIL/PASS，
  以及原lifecycle坏151精确证人的PASS回归；原始serial重解及实际bundle/build-input摘要已核对。
  唯一比较差异为`EINVAL`改成`EFAULT`，坏197在第一项退出，不独立负证后续epoch/flags或lifecycle。
  验证tree identity为`afd1fa993929051f32c2fb9653bed409560575f4740eaad62c65b7341e77775b`；
  GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL；Python543项中24跳过、其余通过。
  原`deleg_6ab5a786`lifecycle复审仅绑定历史bundle，本次framing增量单列证据；
  旧smoke寄存器、其它跨进程与内部回收命题仍保留，整体case及integration cutover尚未退役。

- 满额shared quota net-zero MOVE公共子片已跑通：`user/integration/root_bundle/cap_quota_move.c`。
  public RESOURCE_DOMAIN_CREATE将cap-entry quota限定为8，client与target在同一domain；
  root映射并seal独立client RX payload和8KiB栈，派生两个client命名空间seed handle。
  client实际执行六个duplicate填满额度，下一duplicate返回`EDQUOT`，同domain MOVE成功且源handle返回`ESTALE`，
  MOVE后从有效filler再duplicate仍返回`EDQUOT`，不混用其它resource kind的预算拒绝证明计账。
  root经公开PROCESS_WAIT核对child正常退出record size/version/audit_cookie并转发结果，再执行close/terminate/unmap；
  不以这些成功返回证明最终页、quota或线程回收。生产root额度未被填满，使用显式子domain而非Kernel测试hook。
  `output/cap-quota-move-external/bundle-pair.json`绑定同Kernel正常0／坏MOVE接受分支167／exact167的PASS/FAIL/PASS，
  原始serial重解、实际bundle及全部build-input artifact摘要已核对；唯一指令差异为`jns`改成`js`，
  坏child退出167，不独立负证后续ESTALE、再次EDQUOT或cleanup。
  验证tree identity为`cd5d77cfaadd4b07fe8cd84c1db69eb13e83d4886b656689b9e7ba6d7986ed27`；
  GCC Debug／TCG／SMP1，dirty tree，工具closure PARTIAL；Python542项中24跳过、其余通过。
  `deleg_896b6ea6`定向复审核实同domain满额计账、child执行链及167证人，无阻断；
  父context重核source/bundle/serial摘要与配对Kernel后关闭限定公共子片。
  该历史快照未逐个close filler，也未在target实际使用MOVE返回handle；旧smoke寄存器、其它跨进程及回收命题仍保留，整体case尚不退役。

- 旧smoke的双token suspend/resume与安全点terminate公共子片已跑通：
  `user/integration/root_bundle/thread_lifecycle.c`在当前root进程创建独立栈worker；
  两token下START后、第一次RESUME后仍SUSPENDED且worker未写运行标记，重复消费第一token返回`ESTALE`，
  最后RESUME后经release/acquire实际观测worker运行并验证初始参数，再TERMINATE并有界inspect/yield等待EXITED，最后close。
  `output/thread-lifecycle-external/bundle-pair.json`绑定同Kernel正常0／坏首次RESUME后状态预期151／exact151的PASS/FAIL/PASS，
  原始serial重解及实际bundle/build快照/closure identity已核对；唯一比较由SUSPENDED变为INERT，坏例退出151，
  不独立负证后续stale拒绝、worker运行或terminate。验证tree identity为
  `b279912833f50f71ef4fe2f0a7cead378cc2badb398bdfb258e23639626ddda3`；
  GCC Debug／TCG／SMP1，dirty tree，工具closure PARTIAL；Python541项中24跳过、其余通过。
  `deleg_6ab5a786`定向复审核实栈/entry、双token状态及151证人，无阻断；
  父context重核正常/坏bundle摘要与配对Kernel identity后关闭限定公共接线子片。
  SMP1未验证远端运行线程的安全点/IPI协议；保留旧smoke跨进程映射、满额quota、寄存器及回收断言，
  不关闭整体case或integration cutover；EXITED不是join，worker栈不复用。
  私有copy_to_user probe暂保留未映射写入故障恢复的直接覆盖；不能用普通参数拒绝替代该机制测试。

- Capability公共接线已跑通：`user/integration/root_bundle/cap_transfer.c`
  经公开duplicate验证PROTECT权限拒绝、再duplicate不得扩大rights，跨进程map/derive后源操作仍成功，
  MOVE后原handle返回`ESTALE`，最后终止INERT target并关闭本地cap/mapping。
  `output/cap-transfer-external/bundle-pair.json`绑定同Kernel正常0／坏源handle预期147／exact147的PASS/FAIL/PASS，
  原始serial重解及实际bundle/EFI/symbol/closure identity已核对；坏例仅改变MOVE后返回比较，
  不独立负证其它衰减或cleanup，也未执行target以独立验证远端handle使用。
  验证tree identity为`bacaa544f521c46522586ad5e4f38af801b8c7dfe913a6e9e071c5fc2aaa7b9d`；
  GCC Debug／TCG／SMP1，dirty tree，工具closure PARTIAL；Python540项中24跳过、其余通过。
  `deleg_efecfe93`定向复审核实权限衰减、五参数接线及147独立证人，无阻断；
  父context重核正常/坏bundle摘要与配对Kernel identity后关闭限定公共接线子片。
  旧整体smoke的满额shared quota MOVE、寄存器及回收检查保留，
  不关闭完整case退役或整体integration cutover。

- 旧smoke的RAM memory公共接线已跑通：`user/integration/root_bundle/memory_object.c`
  经公开create/map/protect/seal检查NO_WRITE后PROTECT恢复WRITE被拒绝，再验证unmap后的RW拒绝、
  R重映射及首尾数据保持，最后unmap/close；不以退出或close成功证明最终页回收。
  `output/memory-object-external/bundle-pair.json`绑定同Kernel正常0／坏拒绝预期137／exact137的PASS/FAIL/PASS，
  原始serial已重解，实际bundle、EFI/symbol及closure identity已核对；坏例只改变PROTECT返回比较，
  不独立负证后续重映射与close。GCC Debug／TCG／SMP1，dirty tree，工具closure PARTIAL；
  验证tree identity为`adac0baaa6e42a674c4fd631405213c73df26ad7288c902586cb5f12b8e5e282`，不外推到后续capability切片。
  Python539项中24跳过、其余通过；`deleg_aa6975c8`定向复审核实四参数SEAL及137独立证人，
  无新阻断，父context重核正常/坏bundle摘要与配对Kernel identity后关闭公共接线子片。
  旧整体smoke及跨进程、寄存器、回收检查保留，尚不关闭完整case退役或整体integration cutover。

- Endpoint owner-death公共接线已跑通：`user/integration/root_bundle/endpoint_owner.c`
  公开创建INERT owner并持有BIND_LIFETIME/TERMINATE，Endpoint CREATE显式绑定owner；
  root中的receiver经公开waiter snapshot确认登记后，终止owner并检查`EOBJCLOSED`、DEAD、
  OWNER_DEATH_TRIGGERED及send/receive关闭标志，预算内独立观测waiter清空。
  `output/endpoint-owner-external/bundle-pair.json`绑定同Kernel正常0／坏关闭预期127／exact127的PASS/FAIL/PASS，
  原始serial与实际bundle摘要已重核；bad仅改变返回码比较，未独立证伪后续owner flags。
  验证tree identity为`683dc3dd97e09660a2d9f5cabb5fb95f3f5d29b8e550ffce2884528ca97fcae7`，此后仅状态文档更新。
  外置GCC Debug／TCG／SMP1，工具closure PARTIAL；Python534项中24跳过、其余通过；
  内部focused SMP2为2执行、0跳过、页92/92。`deleg_1d685cee`定向复审无阻断，INERT owner终止唤醒公共子片已闭合。
  INERT owner显式终止不替代旧owner最后一个线程退出原因；旧wrapper/guest及页回收检查保留，
  尚不关闭完整case退役或整体integration cutover。

- Endpoint四条外置wake/cancel/shutdown路径已补GCC Debug／TCG／SMP2证据：
  `root-endpoint-wake-smp2`正常0通过，payload坏例121/exact121及cancel坏例125/exact125分别FAIL/PASS。
  `output/endpoint-wake-smp2/bundle-pair.json`保存两组三证人，原始serial重解与receipt确认实际SMP2；
  各bundle、Kernel和closure identity与对应SMP1归档逐项一致，完整工具closure仍PARTIAL。
  验证tree identity为`d6d4c10b0a7a0bbd28b5a3301f2877a0974c08460dcdab29701f2f0bfcce4e98`，此后仅状态文档更新。
  Python533项中24跳过、其余通过；配置自测确认五个SMP2 profile只改拓扑，不改fixture/build/typed oracle。
  双CPU配置通过不单证实际跨CPU唤醒或迁移；该SMP2归档不含shutdown独立负例，也不覆盖owner-death或最终回收。
  cancel/shutdown的`deleg_bf15841e`定向复审无阻断，复审核验SMP1归档，不扩写为SMP并发证明；整体integration cutover未关闭。

- Endpoint cancel/shutdown公共接线已跑通：`endpoint_wake.c`现在每次执行receive/send/cancel/shutdown四项。
  取消token由公开CREATE授予WAIT_BIND/CANCEL/CLOSE，receiver绑定后经公开waiter snapshot确认发布，
  取消得到`ECANCELED`；关闭发送端得到`EOBJCLOSED`并检查SEND_CLOSED。四worker独立栈，输入/结果原子发布。
  terminal返回与source异步detach分开观测，预算内公开inspect+yield等待waiter清空，不把线程EXITED当同步回收。
  `output/endpoint-cancel-external/bundle-pair.json`绑定同Kernel正常0／坏取消预期125／exact125的PASS/FAIL/PASS，
  并保存旧payload坏例121/exact121的同Kernel回归；正常输入执行全部四项。
  验证tree identity为`e56d6ee6b37fd98b690a917d405b62e1651b7d2cc54f5051029ce2d04ec05291`，此后仅状态文档更新。
  外置GCC Debug／TCG／SMP1；Python532项中24跳过、其余通过；内部focused SMP2为2执行、0跳过、页92/92。
  取消坏例只证伪`ECANCELED`比较；旧wrapper/guest继续承担owner-death、内部回收。
  `deleg_bf15841e`定向复审无阻断，cancel/shutdown公共接线子片已闭合；
  已补shutdown独立证人：`output/endpoint-shutdown-external/bundle-pair.json`绑定同Kernel
  正常0／坏关闭预期126／exact126的PASS/FAIL/PASS，唯一反汇编差异为`EOBJCLOSED`比较改为`EPEERDEAD`。
  正常bundle、Kernel及closure identity与已复审归档一致；新坏例在shutdown返回比较处退出，不独立证伪后续flags。
  该补充验证为GCC Debug／TCG／SMP1，tree identity为`f53933a7922aa7ea96fb43407af6c309a17079dad95bdd30d67d2eb2126c5f7e`；
  Python535项中24跳过、其余通过。仍不关闭完整case退役或整体integration cutover。

- Endpoint receive/send wake公共接线已跑通：`user/integration/root_bundle/endpoint_wake.c`
  用公开`THREAD_CREATE/START`启动worker，经公开Endpoint waiter snapshot确认发布后发送/接收唤醒；
  原子发布worker返回值，公开`THREAD_INSPECT`确认EXITED后读取结果，两worker独立栈不复用。
  每次执行receive及send两条wake路径并检查payload、空queue与waiter清空，不以延时猜测发布顺序。
  `output/endpoint-wake-external/bundle-pair.json`绑定同Kernel正常0／坏payload预期121／exact121的PASS/FAIL/PASS；
  验证tree identity为`00d0a1af4a94588ee8bc9f39b9e599f5654ae07e1fdfc0b3b410772bdc55c42d`，此后仅状态文档更新。
  外置GCC Debug／TCG／SMP1；Python531项中24项跳过、其余通过；内部focused SMP2为2执行、0跳过、页92/92。
  旧`endpoint_blocking`及guest保留；此片不替代owner-death、cancel/shutdown、内部回收，
  不单证worker曾实际sleep、跨CPU竞争或最终页回收；坏例只证伪receive payload首字节检查。
  `deleg_b3799517`定向复审无阻断，receive/send wake公共接线子片已闭合；
  坏例在receive case退出，不构成send路径独立负例；不关闭完整case退役或整体integration cutover。

- Endpoint WAIT公共断言外置接线已跑通：`user/integration/root_bundle/endpoint_wait.c`
  对应旧`endpoint_blocking`的expired/future/receive-retry三项，覆盖空queue过期deadline、
  未来20ms绝对deadline超时及`EMSGSIZE`/只读copyout `EFAULT`后消息仍可重试。
  `output/endpoint-wait-external/bundle-pair.json`绑定同Kernel正常0／坏超时预期113／exact113的PASS/FAIL/PASS，
  验证tree identity为`86b21f3bd296c54562daef8240b54716b36cb88fff4673a955686ccdd7e19095`，此后仅状态文档更新。
  外置GCC Debug／TCG／SMP1；Python530项中24跳过、其余通过；内部focused SMP2为2执行、0跳过、页92/92。
  旧wrapper/guest全部保留，仍承担receive/send wake、cancel、shutdown、owner-death、waiter发布及回收检查。
  返回后时钟观测不单证曾实际blocked，也不能排除提前返回后调度延迟至deadline之后的反例。
  新fixture未绑定lifetime owner，不覆盖旧fixture的owner-death语义；坏例只证伪未来超时返回比较。
  `deleg_8b8003bc`定向复审无阻断，三项公共断言接线子片已闭合；不关闭完整case退役或整体integration cutover。

- `endpoint.phase3_nonblocking`已迁外置`user/integration/root_bundle/endpoint_nonblocking.c`：
  每次执行带MOVE attachment和纯inline两种路径，覆盖slice创建/对齐拒绝、token重复取消、queue-full、
  inspect、带attachment的只读copyout失败重试、消息字段/payload/接收handle及重复shutdown。
  旧guest/wrapper/catalog/incbin和专用domain安装选择已退役，blocking、owner-exit和故障注入保留。
  `output/endpoint-nonblocking-migration/bundle-pair.json`绑定同Kernel正常0／坏queue-full预期9／exact9的PASS/FAIL/PASS；
  验证tree identity为`29b86323fa68c76b3f438c81c497a67058a44a5b7653c8b144a805e9f2cfdc51`，此后仅状态文档更新。
  外置GCC Debug／TCG／SMP1；Python528项测试中24跳过、其余通过；内部active SMP2为46执行、0跳过、页92/92。
  坏例只证伪queue-full比较；外置不测最终页回收，完整工具closure及整体integration cutover仍未关闭。
  三证人的Kernel/bundle摘要与原始serial退出码已重核；`deleg_607fde10`独立定向复审无阻断，公共断言迁移子片已闭合。
  坏例在attachment路径的queue-full比较退出，不单独证伪后续receive或纯inline断言；
  MOVE源handle失效、接收rights/type精确值和不可见capability残留未独立检查，不提升为完整MOVE/rollback生命周期证明。

- Process退出后INSPECT的公共接线子片已跑通：`user/integration/root_bundle/process_inspect.c`
  公开创建带INSPECT/TERMINATE/WAIT权限的INERT对象，经TERMINATE及有界PROCESS_WAIT检查status=37，
  验证EXITED inspect保留同一identity/cookie；再次TERMINATE返回`EOBJCLOSED`，随后inspect记录不变并close。
  `output/process-inspect-external/bundle-pair.json`绑定同Kernel正常0／坏状态预期134／exact134的PASS/FAIL/PASS；
  验证tree identity为`a2c8b261298e3974fe9c0d02157834426e829380cad12cb17d38de9c5ef742de`。
  外置GCC Debug／TCG／SMP1；Python536项中24跳过、其余通过；工具closure仍PARTIAL。
  `deleg_ef2a9037`其余接线无阻断，WAIT退出记录cookie遗漏finding为ACCEPTED；134坏例仅证伪EXITED状态比较。
  随后补操作拒绝的独立0／135／135三证人，`output/process-inspect-operation-external/bundle-pair.json`归档；
  该归档tree identity为`aeae7a1072cd32f1efe80bb78d40ce987bbd4df4d560efea1a5ca0b337ac06e0`。
  正常bundle及Kernel摘要与原归档一致，Python537项中24跳过、其余通过；坏例在再次TERMINATE返回码比较退出，
  不独立证伪后续inspect；反汇编已核对目标拒绝码比较与退出135路径。
  WAIT cookie断言已补：分别核对WAIT和INSPECT记录，独立100坏预期只改变WAIT比较而不改变CREATE输入。
  `output/process-inspect-cookie-external/bundle-pair.json`保存同Kernel正常0／坏100／exact100及134、135回归七次运行；
  原始serial、typed结果和输入摘要已重核，坏例均仅main_status失败，runner/QEMU均0。
  修复后正常bundle已变化；本次tree identity为`8c85aab9f5bd6557539407b88d34e81e997e845825b974c4774e521f1eb01eaf`，
  此后仅状态文档更新。Python538项中24跳过、其余通过；`deleg_731715b0`定向复审核实cookie修复及100证人，
  原finding已关闭，无新阻断，公共接线子片已闭合。
  验收仍只要求拒绝后INSPECT快照不变，不据此声明整个WAIT退出记录不变或资源回收。
  原`process.dead_inspect`完整保留，活动operation阻止finalization及最终页baseline不由本外置子片替代；
  本片只补公开可观察断言，不关闭完整旧case退役或整体integration cutover。

- Call/Completion公共ABI的外置接线子片已跑通：`user/integration/root_bundle/call_completion.c`
  用公开endpoint创建、submit、receive及reply建立请求；覆盖pending、只读copyout和reply copyin失败后的重试、
  跨页receive、重复completion记录、reply后cancel拒绝、deadline超时及显式取消。
  `output/call-completion-external/bundle-pair.json`绑定同Kernel正常0／坏reply status预期107／exact107的PASS/FAIL/PASS；
  验证tree identity为`a47e3e78d2410cfa4115d9265bc24404ca55342ce094a793f0f1d6795f03369e`，此后仅状态文档更新。
  外置GCC Debug／TCG／SMP1；Python527项测试中24跳过、其余通过；内部focused SMP2两项执行、0跳过、页92/92。
  原`call_completion_userspace`及guest暂留，继续检查caller退出后的pending/page回收；
  `call_completion_terminal`仍验证内部exactly-once终态，本片不替代这些内部检查或关闭完整case退役。
  三证人的artifact/bundle/原始serial与typed结果已重核，当前fixture重新编译的正常/坏bundle摘要与归档一致；
  `deleg_ee4bc89f`定向复审无阻断，公共接线子片已闭合；已核实真实跨两页输出与copyin失败后reply authority重试。
  坏例仅证伪首次reply status比较，后续重复read、timeout/cancel无独立负例。

- `waitset_userspace_abi`已迁外置`user/integration/root_bundle/waitset_abi.c`，定向复审`deleg_db97af63`无阻断，公共ABI子片已闭合。
  Endpoint消息和已退出Process均由公开syscall建立；检查NONBLOCK输出count、flags及两个registration，随后delete/close。
  旧guest/wrapper/suite/incbin已退役，内部Endpoint+Process、timeout、token、source capability及blocked-thread death五项保留。
  `output/waitset-abi-migration/bundle-pair.json`绑定同Kernel正常0／坏count预期106／exact106的PASS/FAIL/PASS，
  验证tree identity为`98b242f235a2b4b82af4d40c1e3ccc75cbb549fe2a72fd7a05e572a2b85f2f4b`，此后仅状态文档更新。
  外置GCC Debug／TCG／SMP1；Python526项测试中24跳过、其余通过；内部focused waitset及active SMP2均PASS。
  旧ABI wrapper的caller页基线检查未迁入外置；内部source测试仍检查pending、waiter quota及页基线，不证明外置caller最终回收。
  ACCEPTED：focused profile数量说明已同步为五项，旧Release `60/60`明确为迁移前历史证据。
  输出gap为已映射空间，当前布局成功不证明错误的连续gap验证必被捕获；坏例仅单独证伪count断言。
  整体integration cutover和完整工具closure仍未闭合。

- Waitset公共超时断言的外置接线子片已闭合，`deleg_3bd008b3`复审无阻断。
  `output/waitset-timeout-external/bundle-pair.json`记录同Kernel正常0／坏超时期望108／exact108的PASS/FAIL/PASS，
  验证tree identity为`d0bfe9ddd501315dc563c6a27013ded20acf63e1df5de8051b1d136aea29881c`，此后仅状态文档更新。
  外置仅GCC Debug／TCG／SMP1；Python525项通过、24跳过；内部focused SMP2六项执行、0跳过、页92/92。
  原`waitset_userspace_timeout`及guest暂留，继续检查内部wait_operation与页回收，整体case退役仍待完成。
  当前证据证明绝对deadline返回`ETIMEDOUT`，不证明曾实际blocked；root终态及close成功不证明最终资源释放。

- `common.common_abi`外置第四片已闭合，`deleg_e1febc57`独立复审无阻断。
  覆盖时钟、未分配编号、ACTIVE self/identity、copyout重试、参数及权限拒绝；
  指定cookie由公开`PROCESS_CREATE`设置并在INERT child上回显验证。
  `output/common-abi-migration/bundle-pair.json`绑定同Kernel正常0／坏cookie预期98／exact98的PASS/FAIL/PASS，
  验证tree identity为`22b172b3bcb427a8c9d70d6457dd5bca900389fce7c7bfd1c08904039a05b156`；
  此后仅状态文档更新。外置GCC Debug／TCG／SMP1；内部SMP2为47执行、0跳过、页92/92，
  Python524项通过、24跳过。旧guest/wrapper/catalog/incbin及专用cookie分支退役，内部故障case保留；
  完整工具closure仍PARTIAL，整体integration cutover未关闭。

- `thread.thread_context`外置第三片已闭合：`deleg_e87c85f5`复审核实
  公开`THREAD_CREATE`初始参数和FS/TLS路径、旧入口退役及同Kernel三证人。
  已补外置SMP2三证人，正常0／坏TLS预期91／exact91分别PASS／FAIL／PASS；
  `output/thread-context-smp2/bundle-pair.json`绑定同Kernel与原SMP1相同的bundle输入，
  验证范围为GCC Debug、TCG、SMP2，不单证线程跨CPU迁移。
  入口为`root-thread-context-smp2`、`root-thread-context-bad-smp2`和`root-thread-context-bad-witness-smp2`；
  Python 529项中24项跳过、其余通过。
  测试范围为初始参数与yield前后TLS，不包含寄存器保持检查。
  `output/thread-context-migration/bundle-pair.json`绑定正常0／坏TLS预期91／exact91的PASS/FAIL/PASS，
  验证tree identity为`fac5a3525ecabdfef011e80c132833fda209151958e80b3fdd2444b7d50d0d34`，
  之后状态文档更新不改历史归档。该首轮外置证据为GCC Debug／TCG／SMP1；内部SMP2为48执行、0跳过、页92/92，
  首轮Python523项中24项跳过、其余通过。坏例只证伪首次TLS检查，未独立证伪参数及yield后TLS；closure仍PARTIAL。

- `futex.futex_abi`公共 ABI 第二片已迁为外置`user/integration/root_bundle/futex_abi.c`，
  `deleg_a8515b2b`独立复审无阻断：旧13项断言保留，旧guest/wrapper/catalog/incbin退役，四项内部futex机制测试保留。
  同EFI/ELF的正常退出0、仅破坏mismatch预期退出5及exact5证人分别PASS/FAIL/PASS；
  证据为`output/futex-abi-migration/bundle-pair.json`引用的三次运行，验证时tree identity为
  `3db4184b820040a2f4cc451e99bd03da21a8748fb3837d14db3019e9da51e420`，随后仅状态文档更新不改历史归档。
  外置覆盖GCC Debug、TCG、SMP1；内部SMP2回归49执行/0跳过/页92/92，Python522项通过、24跳过。
  完整工具closure仍PARTIAL，整体integration cutover与外置SMP验证未关闭；首次runner类别接线失败不是ABI断言红证人。

- 2026-10-02 已授权局部 construction-token handoff 与 `process_wait` 首片：修复和同 Kernel
  正常/坏 bundle 已实际运行。`output/construction-handoff/`保存 RED、host matrix、target与
  成对 bundle 证据；旧阻塞档案 `output/integration-first-slice/blocked.md`仅为修复前历史。
  首片继续用 public `PROCESS_EXIT` typed status，不新增 self-report memory object。
  `deleg_7072da2f`的 fresh ownership/锁序与ABI oracle复审无阻断，局部修复及首片已闭合。
  ACCEPTED：交接中的“mutation/恢复SHA相同”已更正为备份/恢复相同；mutation源码SHA未归档，
  复合pending断言只证明能检测丢槽。ACCEPTED：Scaffold的condition FAIL分类与receipt展示已修正，
  runner正常退出后仅condition不匹配记为`condition-failure`，不改变Gate verdict或retention。
  六分支定向测试先红后绿；Python563项中24跳过、其余通过；同Kernel的root-futex-abi正常0、
  argument-width坏例267和exact267证人实跑PASS/FAIL/PASS，receipt均保留，不再误报runner未创建目录。
  整体 integration cutover、完整工具 closure、异步owner publication跨CPU竞争与真机验证仍未关闭。

1. Foundation、Device、VT-d与Storage的整体先后仍是候选调度，不建立现行required Gate；各任务只由自身专题契约、真实依赖和确认后的Gate建立blocker authority。
2. VT-d Stage 1B闭合前继续禁止DMA/AHCI authority；其退出后才按`doc/roadmap/storage-runtime-mainline.md`进入DMA/AHCI和Storage后续阶段。
3. Root main-thread终态最小切片已完成，fresh定向复审已闭合（见文末）；后续顺序仍为integration统一/cutover，
   root自述/Termination Report memory object另属后续，二者均未做，精确范围与启动授权待明确。
   本次仅关闭状态，不自动授权下一架构步骤；standing“推进”不授权实现、build或stage。

任何架构职责、公共ABI、状态机、ownership或高风险失败语义变化，仍须先形成`PROPOSED`候选并完成适用确认和独立复审。

## 未激活候选与既有审计记录

本区保留进入条件、偏差关闭动作及既有调研；不自动组成工程顺序。已完成、已退役与旧验证仅供追溯，
历史环境/工作树/候选计数不得作为本轮观测。恢复任何任务前先核对应owner及真实消费者。

### Release Milestone Snapshot

- 维护者节奏（2026-10-01）：**milestone 不在日常开发里跑** —— 先推完大的，之后再跑；因此开发期工作树可以是 dirty 的，
  不必为了能跑 milestone 提前 commit。
- Release live worktree起止检查存在ABA窗口；可信milestone receipt所需immutable source snapshot必须由Release候选闭合，不塞入Prepare取得事务。
- 当前confirmed phase workflow要求下一阶段前已有完整receipt；Release若需要bounded recovery package，必须由Release owner独立提案，不能用clean checkpoint替代receipt。

### Foundation Cleanup

### 生命周期与资源

- 关闭`DEV-003`：冻结并实现process lifetime scope。普通child默认随parent进入异步subtree termination；只有原子转移到明确
  supervisor/service scope后才能存活。必须覆盖cascade预算、wait/reconcile、cleanup debt和owner死亡。
- 修正memory backing ownership accounting，避免共享mapping重复计费；为超过512 KiB的memory object选择chunked backing或分层metadata，
  不通过放宽固定数组绕过有界性。
- 冻结reaper/account预算、IRQ certified reclaim及manager/driver revoke基础Gate。无法证明reclaim时继续永久quarantine，不能猜测复用vector。


### 契约与观测

- 将receipt、runtime manifest、integration oracle和terminal dump的基础`key=value`词法收敛为统一契约；schema负责类型解释，parser不猜测
  空值、数组或数值进制。
- 关闭`DEV-005`：冻结attenuated kernel-log-read实验ABI及sequence/gap、cursor、blocking、buffer、record framing和reader/service lifecycle；实现
  userspace observability service后删除`SYSCALL_DEBUG_WRITE`及全部授权、dispatcher和integration调用方，不保留wrapper或numeric alias。
- `## Termination Report`（`doc/roadmap/observability.md`，状态`PROPOSED`）**不promote、不实现**：先由第一个真实实验提供"报告里要装
  什么"的实际需求，再一次冻结前缀、容量、提交点及`../abi/`契约。禁止为尚未跑过的消费者预建记录格式。
- 删除旧`ring.v1` shadow的条件必须由新kernel-log-read和terminal evidence覆盖证明，不能仅因新路径存在就移除。
- 全局微内核边界审计中的相关BLOCKER必须在对应ABI扩展或promotion前关闭；详见`doc/roadmap/microkernel-boundary-audit.md`。
- 迁移low-core到实验命名空间：**系统调用编号部分已完成**。`include/zero/abi.h`不再拥有任何系统调用编号：低端段的15个
  已实现编号按职责迁入`include/zero/experimental/`的五个区域头文件（`capability.h` 0x07、`memory_object.h` 0x08、
  `execution.h` 0x09、`clock.h` 0x0a、`debug.h` 0x0b），宏名保持`SYSCALL_<职责>_<操作>`而不引入聚合前缀，低端编号
  不再分配、不再有占位或墓碑规则（`doc/abi/lifecycle.md`第3.1节、§9与`doc/roadmap/entry-abi.md`已同步）。
  nasm侧的编号副本改为由`tools/dev/gen_nasm_syscall_inc.py`从这些头文件生成
  `output/generated/zero_syscall_numbers.inc`；派生产物进output树，二十余个`.nasm`里的手工`%define`副本和
  `mov rax, 3`裸数值已删除，改用共享宏名。
  仍未做：`CAP_RIGHT_*`、`ZERO_ABI_OBJECT_*`、`MEMORY_PROT_*`、`MEMORY_SEAL_*`的路径归位
  （实测引用面：`ZERO_ABI_OBJECT_*` 3个文件 → `MEMORY_PROT_*` 19个 → `CAP_RIGHT_*` 39个；这些是位掩码与连续枚举，
  没有低端占位语义，属文件归位问题）。以`doc/roadmap/defaults.md`第102行"稳定分叉获得独立编号分配"为前提：
  实验编号不需要为将来稳定留余地。
  本轮验证：`make`、`make run-unittest` 51/51 组、`scaffold debug-matrix host-unittest` 4/4、`scaffold debug qemu-integration`、
  `production-efi-ready-smoke`、`production-vtd-deny-all-smoke` 全部通过。迁移过程中踩到一个汇编侧陷阱并已修复：
  把 `cmp rax, -32`（`EPIPE`）机械拆成两个语义码时，正确写法是 `cmp`/`je` 成对；写成两个连续 `cmp` 再跟两个 `je`
  会覆盖标志位，使第一个 `je` 成为死代码，被拆出的第一个码静默失去容忍，production smoke 因此以
  `production init fail 68` 失败（判据与正确写法见 `tools/dev/gen_nasm_syscall_inc.py` 的"汇编侧注意"）。
  **许可证归属（已确认）**：维护者确认这五个区域头属 uapi（用户态入口`include/zero/runtime.h`引用的编号owner），
  列入 MIT 公共契约头。驱动它的是硬约束：`construction.h`（MIT）include 了`memory_object.h`，
  而 MIT 公共头不得 include 非 MIT 的项目头。四处已同步：`LICENSE`枚举、
  `compliance/license-inventory.toml`的`zero-mit-public`规则paths、`tools/scaffold/checkers.py`的
  `MIT_PUBLIC_HEADER_PATHS`、守卫测试`test_checkers.py::test_mit_domain_is_the_confirmed_exact_allowlist`。
  这些头文件进入git索引时还需更新`license-inventory.toml`的计数与摘要（摘要算法：排序后逐条
  `sha256(path + "\0")`）：`zero-mit-public`用 13 /
  `5a2c3e607ec0e678309c9658a7fbe37e897e77389a94a1cf3b1a453a43afd470`；顶层总路径数与摘要用 610 /
  `956c69930a62c96ff4bfe2271e6cf96efa68b559fb2d6082c531053209bdbe3a`。未入索引前保持现值，
  否则`check-license-inventory`会红（该检查读git索引里的inventory再与工作树对比）。
- errno迁移：`doc/abi/lifecycle.md`第10节的语义审计与迁移方案（10.8，`PROPOSED`，已过一轮独立复审，
  findings处置见10.8.8）已就位，数值分配原则（10.7）已由维护者确认：errno数值不对任何外部ABI避让，
  按Zero自己的语义分区组织，数值与用点都不在文档里重复记录。复审推翻了原方案的三处论断——
  `EPIPE`并非单一语义（对象/入口不可用、对端死亡、内部哨兵三类）、`ESRCH`在userspace有多个消费者、
  统计口径漏掉`-SYSCALL_E*`拼写。**两批均已实施并验证**：第一批分配并迁移`EABIEPOCH`/`EBADKIND`/`EDEPTH`，
  第二批把`EPIPE`拆成`EOBJCLOSED`（目标对象/入口已关闭）与`EPEERDEAD`（对端或持有者已死亡）；
  `EPIPE`/`EPROTOTYPE`/`EPROTONOSUPPORT`/`ESRCH`连同别名一起从`abi.h`/`errno.h`删除（现为33个码），
  其数值记为可复用；`syscall.c`的内部不可达状态改为`panic()`（不用`assert()`，它在非DEBUG构建被展开为空）。
  实施要点：**产生点**按语义择一，**判别点**（读该值做分类的地方，如`sched.c`的panic条件、
  `endpoint_capability.c`的wait-result映射、userspace的terminal错误集合）同时接受两个码以保持行为等价。
  验证：`make`、host-unittest（gcc/clang × debug/release 4/4，51个测试组）、`make all QEMU_INTEGRATION_TEST=1`
  均通过；`check repository`除`check-license-inventory`外全过，后者因工作树有未提交改动而拒绝快照校验
  （`post-cutover index has unstaged changes`），与改动内容无关。
  已补`EBADKIND`/`EDEPTH`两处定向测试（都做过反向验证，排除了"跑绿只因没测到"）；
  `ELOOP`需要PCI拓扑fixture，见10.8.7。
  `EINVAL`的用点形态反映的内核内部错误域与ABI错误域共用`int`命名空间的问题另行立项，不属本次迁移。
- 关闭`DEV-007`：冻结指定bundle的基本启动索引、immutable source与root安全启动交接；按KARCH-007/012，
  production/userspace test共用transport，Kernel只启动root，其余内容由root通过普通public ABI处理，不要求首验证器或签发链。
  Root及派生布局不得进入Kernel closure，embedded closure不得成为fallback。关闭动作与顺序见本文件
  `### Root镜像装载与production_init迁移`。

### 未接线实现清理

- 生产代码中存在一批"已实现、有公共头声明、但生产代码从不调用"的函数。它们必须逐个分类处置，不能一律当死代码删除，
  也不能继续无登记地存在。分类规则：
  - 真死代码（无变体取代、无既定计划、连测试也不调用）：删除函数体与头声明。
  - 被变体取代的legacy：给出一条真实消费路径，或按"不为被替换的实验API保留旧名称"删除。两者必须选一个。
  - 计划中未接线：保留，但必须有对应登记说明它等哪个前置。
- 已确认的legacy取代关系：`registry_enroll`、`registry_publish_prepare`、`registry_connect_prepare`分别有
  `registry_enroll_with_contract`、`registry_publish_prepare_properties`、`registry_connect_prepare_properties`变体，
  且生产调用的是变体。`registry.c`的`legacy_contract`分支说明无契约路径仍被支持，因此这三个的处置取决于
  "是否保留无契约provider"这个决定，不能单独删除。
- 已确认的计划中未接线：`zero_experimental_registry_wire_v1_parse_watch_descriptor`与
  `zero_experimental_registry_wire_v1_parse_rescan_descriptor`，对应`current.md`已登记的
  "production ready smoke尚未实际发送`WATCH_CREATE`/`RESCAN`"。
- **已接线（2026-10-01，R1b+R2）**：`elf_image_verify()`（`include/kernel/elf_image.h`、
  `src/kernel/elf_image/elf_image.c`）的生产消费者已建立：`src/kernel/production_init.c` 的启动路径
  改成"构造外层绑定 → 符合性验证 → 按绑定段表映射 → 跳绑定入口"，`container.S` 也改为嵌 ELF。
  原登记的前置（接线步骤）已满足，本条不再挂在"未接线"下；契约 owner 见
  `doc/implementation/elf-image-loading.md`。
- **已退役（74fe586）**：`src/kernel/wait/wait.c`的`wait_registration_*`系列整条路径**已删除**，处置是退役而非接线。
  判定依据是**语义位置被`wait_operation`覆盖**（详见本节后文的`已处置（74fe586）`一条）。
  这里保留的教训是：本条目上一版给出的理由是**错的** —— 上一版写"生产路径经同文件`wait_token_propagate`等调用它们"，
  那是**静态调用点，不是运行时可达**：进入这条状态机需要`wait_registration_prepare`/`arm`，两者在生产
  代码中零调用；`token->registration`只由`wait_token_link_registration`写入，而它唯一的
  非测试调用者是`wait_token_object_link_registration`，那个函数自身也没有消费者。
  教训：**静态被调用 ≠ 运行时可达**，可达性要追到"设置关联字段的那一步是谁调的"。
- **已定案**：`memory_capability_{duplicate,derive,move,close,revoke}`（5个）属**真死代码**，已删除。
  它们是`capability_{duplicate,derive,move,close,revoke}`的薄转发（仅加`process`非空与
  `accepts_install`检查），生产与测试均零调用；真实的通用capability操作走`capability`层
  （`syscall.c:62/155/157/347/355`直接调用），因为duplicate/move/revoke不需要memory语义。
  留着它们会让人以为memory capability有自己的一套duplicate/move语义。
  同文件的`memory_capability_{create,map,map_process,unmap,protect,seal}`有生产消费者（经`syscall.c`），保留。
- **调研结论：MMIO安全授权链未接线，保留并合并登记**（`paging_direct_map_quarantine_mmio`
  与先前登记的`physical_resource_registry_publish`）。
  证据链：(a)`paging_direct_map_quarantine_mmio`（`paging.c:883`）零引用，而它的**查询侧**
  `paging_direct_map_range_quarantined`（`:866`）**被`physical_resource_registry.c:136`使用** ——
  即registry的publish路径在检查quarantine状态；(b)`physical_resource_registry_publish`（零引用）正是
  带`PHYSICAL_RESOURCE_FLAG_DIRECT_MAP_QUARANTINED`的登记入口，它在`:136`要求"若声明已quarantine则必须
  查询为真"；所以**执行侧与登记侧的消费者是同一个缺失的流程**——"发布一个已移除direct-map alias的
  MMIO authority"；(c)phase5 checkpoint描述过这条流程（"永久移除direct-map alias，再发布单页UC MMIO
  authority"），但那是`SUPERSEDED`的设计。
  结论：这不是"职责被接管的退役项"，而是**一条完整但未接线的安全链**（执行+登记两侧齐全、只缺召唤者），
  且牵动direct-map alias与VT-d quarantine语义 → 按准则第二句不成立，保留并挂到DEV-004一并重审。
- **待维护者判断（不属删除桶，但不能继续无登记地挂着）**：
  - `physical_resource_registry_publish`：owner之外零生产调用者，测试13处覆盖它的`-EPERM`语义。
    它是带flags（`DIRECT_MAP_QUARANTINED`、`TEST_ONLY|NON_DEREFERENCEABLE`）与publication校验的
    物理范围登记入口。当前生产的登记走`physical_resource_registry_protect`（`mm/pmem.c`两处）与
    `claim_mmio_*`（`device/claim_authority.c:383`），两者都不经它。
    它的语义只在`doc/abi/checkpoints/phase5-device-v1-superseded.md`（`SUPERSEDED`）里描述过，
    现行文档没有写它等哪个前置。注意`physical_resource_publication_t`**类型**仍是活的
    （`claim_authority.c:176`在生产使用），死的是这个函数入口。
    因它牵动VT-d quarantine与direct-map alias语义（安全面），接入还是删除需维护者判断。
  - `device_claim_spawn_{init,prepare,abort,owner_dead_cleanup}`：生产与userspace均零调用，
    测试4~10处。`doc/abi/lifecycle.md:198`已给它身份（精确运行时/服务软件包内部的C组合辅助面，
    不是独立进程协议、不能独立分发），但没写它等哪个接入点。同属待判。
- **候选池已固化为可重跑的工具**：`python3 tools/audit/unwired_candidates.py`。
  基线（2026-09-25）：零引用（有`.c/.S`定义，src/user/integration/unittests全都不调）**19 个**；
  无生产调用者（只有测试/integration调用）**86 个**；
  无`.c/.S`定义（头内联/类型名，误报）56 个；有非测试调用者 867 个。
  工具头部记录了三类判据与三个局限，重跑前先读它：owner文件内的调用要单独看、静态调用≠运行时可达、
  汇编定义的函数与表驱动/函数指针引用抓不到。
  **这个基线的前两版都是错的**，错因值得留档 —— 三次都是靠"数字反常"才发现过滤条件有洞：
  (a) 把owner文件的整行都当调用者排除，使"被同文件生产函数调用"与"真没人调"混为一类；
  (b) 没先剔除定义行自身，于是"只有定义行"被算成"有调用者"，零引用组恒为0；
  (c) 没把`unittests/`与`hosttests/`纳入扫描，使"只在host测试里被调用"被误报成零引用。
  教训：批量审计的每个过滤条件都要用一个"这组数字合理吗"的自检来验；反常的0或过大的数都是bug信号。
  建议处置顺序：先做语义已查明的（wait族、registry族），再做牵动安全面的（device claim、vtd）。
  本节关闭条件不变：每个候选有明确桶归属和理由。
- **已处置（零引用批第一批）**：删除了`beep`/`beep_short`/`beep_ok`/`beep_error`/`beep_trace`/
  `beep_trace_reset`/`beep_trace_set`及整个`src/arch/x86_64/drv/pc_speaker.c`与`include/arch/x86_64/drv/pc_speaker.h`、
  `buddy_dump_zone`、`sched_dump`（连带其唯一调用者`sched_dump_thread`）、`pci_print_function`。
  判据：全仓引用数=2（定义+头声明）、取地址=0、字符串=0、文档零记载。删除后零引用组从38降到28。
  删`pc_speaker`是摘掉一个未接线的内核侧调试驱动：按项目方向，PC speaker 这类设备若要有用，
  应由 userspace device service 驱动，而不是留在 kernel drv 层。
  注意级联：删除会让"只被被删者调用"的函数变成新的零引用（`sched_dump_thread`就是这样），
  删完要重跑审计脚本再决定下一批。
- **已处置（零引用批第二批）**：删除了`address_space_user_stack_range_ok`、`apic_read64`、
  `apic_mask_lvt`、`boot_cmdline_consume_prefix`、`boot_cmdline_peek`、`ranked_spinlock_try_acquire`、
  `pci_read_config`、`pci_write_config`。零引用组从28降到21。
  这一批的共同形态是**便捷包装**：完整版在用、便捷版没人用。对照证据——`apic_read32`/`apic_write32`
  有8/10个调用点而`apic_read64`零调用；`pci_read_config_segment`被`uacpi_binding.c`与`vtd.c`调用
  而`pci_read_config`（不带segment的版本）零调用；`address_space_user_stack_range_ok_under_active_ref`
  被`sched.c:261`调用而同族的`..._range_ok`零调用。按"不为假想消费者预建立"删除。
  **误报修正**：`__pmem_validate_pfn`不是零引用——它在`include/mm/pmem.h`里经`#ifndef NDEBUG`
  的宏分支`pmem_validate_pfn`在Debug构建中可达，Release下才被`(pfn)`取代。脚本看不到宏展开，
  已把这条局限写进工具头部（第4条）。
- **已处置（零引用批第三批）**：删除`apic_read_lvt`（与已删的`apic_mask_lvt`成对）、
  `paging_protect`（同族的`paging_map`/`paging_unmap`仍在用）。零引用组从21降到19。
  **误报修正（本批又两类）**：`vtd_production_register_{read,write}{32,64}`4个**不是**零引用——
  它们经`.read32 = vtd_production_register_read32`赋值进backend函数指针表（`vtd.c:1589/1860`）；
  `integration_hook_emit`/`integration_hook_query`也不是——它们经`INTEGRATION_HOOK_*`宏在
  生产代码`intr.c`/`sched.c`/`early_serial.c`被使用。
  由此确立一条操作纪律：**零引用结论必须再过一遍引用数反查**（引用数>2即"定义+声明"之外还有引用形式），
  已写进工具头部。
- **"仅测试驱动"那一组（86个）不是待清理项**：项目的测试策略是直接驱动 production 状态机
  （AGENTS.md：test adapter 只替换 host 无法执行的最小底层设施，必须复用 production 状态机），
  所以"有测试消费者、无生产调用者"是**正常形态**。它们与零引用组的区别是**有没有消费者**：
  零引用组没有消费者才可能是死代码；这一组有。只有当一个函数与某个**在用**流程成对
  （另一半在生产用）时，才可能是断口 —— 而这类配对项多数落在零引用组（如
  `process_waiter_attach`/`detach` 两侧都零调用）。
  引用数反查显示 86 个里只有 11 个是"单点测试调用"（引用数=3），其余 75 个被测试多处覆盖。
  结论：这一组不需要逐个处置，工具里的组名已改为"仅测试驱动"并注明它不是候选池。
- **已处置（74fe586）**：`wait_registration` 后端整体退役。
  判定依据不是"没有消费者"，而是**语义位置被 operation 覆盖**：`wait.h` 原注释写明
  `CONDITION here means operation commit, not a condition-only registration wake`；
  而 token 的 operation 后端被 5 个模块真实使用（claim / claim_irq / endpoint /
  process_wait / waitset_capability 经 `wait_token_link_operation`）。
  删除范围：`wait.c` 的 registration 状态机与专属 helper、`wait.h` 的
  `wait_registration_t` + 两个枚举 + 13 个公开面、`wait_token_t` 的
  `registration`/`registration_generation` 字段、`wait_token.c` 的两个对象层包装、
  以及 4 个测试文件里的驱动（共 -1347 行）。
  **遗留项已解决**：`unittests/deadline_test.c` 原以 registration 作 fixture，随退役一并删除；
  现已按 deadline 自己的契约重写（reserve → accept → try_activate 三段 + 到期处理 +
  detach 边界 + budget 语义），不再依赖任何 registration 面。
- **调研结论：属DEV-004范围，保留而非删除**（`device_discovery_remove`）。
  证据链：(a)零引用——这一族里只有它没有使用者，`device_discovery_publish`/`scan_open`/`domain_*`
  都经`discovery_object.c`使用；(b)它不是"被取代的旧变体"：`publish`允许re-publish
  （`discovery.c:235` 只要generation更大就更新slot），所以"设备更新"有路径，而`remove`
  （`:326` `slot->present = false` + 发新ticket）是**设备下线的唯一入口**，
  当前没有设备消失的场景（无热插拔）；(c)它属于discovery（Scan/View）面，而`DEV-004`明写
  "Experimental Device仍公开Catalog/Scan/View、Proposal/Receipt等旧workflow object，
  替代graph projection/claim ABI尚未冻结和迁移"。
  结论：设计位置是"待迁移的discovery面"，不是"职责被接管"→ 按准则第二句不成立，保留并挂DEV-004。
- **已处置（第四份完整调研结论）**：`process_begin_exit_deferred`已删除。
  证据链：(a)零引用（只有定义+声明）；(b)它是`process_begin_exit_info_deferred`的薄包装，
  固定传入`REASON_TERMINATED`+`FLAG_SECONDARY_TERMINATE`；(c)这四个组合（info × deferred）里
  `process_begin_exit_info`与`process_begin_exit_info_deferred`都在生产用，`process_begin_exit`
  有integration测试用，**只有"deferred但不带info"这一格没有召唤者**；
  而且那个预设语义本身在生产是有使用者的（`syscall.c:185-186`自己构造同样的info），
  所以删掉的只是"预设值的便捷包装"，不是语义。
- **调研结论：属于DEV-004范围，保留而非删除**（`device_claim_authority_prepare_mmio`、
  `physical_resource_registry_claim_mmio_subscribe`、`physical_resource_registry_claim_mmio_range_subscribe`）。
  这一组和前面三项**性质相反**，正好落在AGENTS.md反向准则的第二句上：
  - 实现意义确实缩小了：`prepare_mmio`零引用；`claim_mmio_subscribe`零引用（连测试都不调）；
    registry侧真正在用/被测的是`claim_mmio`（测试）与`claim_mmio_range_subscribe_pinned`（经`prepare_mmio`）。
  - 但**设计意义没有缩小**：它们是MMIO资源授权的kernel侧支撑，而`DEV-004`明写
    "替代graph projection/claim ABI尚未冻结和迁移"。当前唯一有backend的profile是COM2
    （`claim_profile_backend.c`检查`COM2_PIO_BASE`/`COM2_ISA_IRQ`，即用PIO+IRQ、不用MMIO），
    所以MMIO侧没有消费者是**"还没有用MMIO的claim流程"**，不是"职责被接管"。
  - 因此按准则"两句话同时成立才移除"，这里不成立 → 保留，并挂到DEV-004：
    冻结claim ABI时连同这批kernel侧支撑一起重审，而不是现在单独删掉其中一个变体。
- **已处置（第三份完整调研结论）**：`physical_resource_registry_lease_pin`已删除。
  证据链：(a)零引用（引用数=2）；(b)`pins`不是"引用计数"而是**防更新的保护**——
  `physical_resource_registry.c:187`在publication更新时检查任何subscriber的`pins != 0`并返回`-EBUSY`，
  `:472`在release时对pinned lease直接panic；`release`/`unpin`在生产用
  （`claim_authority.c:195/513`、`claim.c:1379`）；(c)`pins`的**初值来自`subscribe_pinned`**
  （`:432` `.pins = pinned ? 1 : 0`），所以删掉"主动增加pins"的`pin`不改变任何现有保护，
  unpin仍有配对来源。
  结论：它是"没有消费者的额外能力"（没有任何流程需要跨步骤持有lease），按反向准则移除；
  与它对称的`unpin`保留，因为它在配对`subscribe_pinned`的初始pin。
- **已处置（第二份完整调研结论）**：`memory_object_unmap_in_quiescent`已删除，并修正
  `include/mm/memory_object.h`两处声称"quiescent 入口仅供 finalizer"的注释。
  证据链：(a)零引用（引用数=2）；(b)finalizer **是活的** —— `process_finalize_if_quiescent`
  （`process.c:601`）存在且被调用，但它走的是`address_space_unmap_first_quiescent`（`process.c:624`），
  即**按地址空间逐个拆 mapping** 的视角，而不是 memory object 视角；(c)所以该函数的"仅供 finalizer"
  设计位置已由地址空间侧接管 —— 接上它反而要改 finalizer 的循环逻辑，不是接线问题。
  结论：实现意义与设计意义同时缩小，且注释在描述一个不成立的消费者关系，按 AGENTS.md 反向准则移除。
- **已处置（第一份完整调研结论）**：`process_waiter_attach`/`process_waiter_detach`已删除，
  连带`process_wait_wake_t`类型、`process_waiter_t`的`wake`/`wake_context`字段，
  以及`process_waiters_collect`/`process_waiters_wake`两处不可达的`else`分支。
  证据链：(a)两个函数零引用（引用数=2，反查排除宏/指针）；(b)它们的语义是**上一代回调式等待**
  （参数`wake`/`wake_context`），而生产用的是operation式的`process_waiter_attach_operation`/
  `try_detach_operation`（`process_wait.c:138`、`waitset_private.c:158`，两个生产创建点都走它）；
  (c)`waiter->wake`的唯一写入点是`process_waiter_attach`，所以两处`else`分支运行时不可达。
  结论：实现意义（零消费者）与设计意义（职责已被operation式完整接管，它不提供operation版没有的能力）
  同时成立，按AGENTS.md新增的反向准则移除。
- **剩余11个的真候选（已做引用数反查，引用数=2）**：`arch_fatal_ist_entry`、
  `device_claim_authority_prepare_mmio`（断口，见下）、`device_discovery_remove`、`dmar_runtime_pci`、
  `memory_object_unmap_in_quiescent`、`paging_direct_map_quarantine_mmio`、
  `physical_resource_registry_claim_mmio_subscribe`、`physical_resource_registry_claim_mmio_range_subscribe`、
  `physical_resource_registry_lease_pin`、`process_begin_exit_deferred`、`process_waiter_attach`、
  `process_waiter_detach`。
  这些的形态和"便捷包装"不同：它们看起来是**某个在用流程里的一个步骤**（如`process_waiter_attach/detach`
  一对待用、`memory_object_unmap_in_quiescent`与在用的`memory_object_unmap`配对、
  `physical_resource_registry_lease_pin`与在用的`lease_release/unpin`配对）。
  删掉不会报错，但"该接线还是该退役"属设计意图，逐项登记在此，等维护者判断。
- **登记：`wait_token_object_consume` 是对象层唯一没有消费者的操作**（2026-09-25 用跨模块引用查询发现，
  此前未登记）。证据：`wait_token.h` 的 9 个公开入口里，`finish`/`put`/`cancel`/`bind`/`create`/`revoke`/
  `get_state`/`close` 分别出现在 2~13 个文件（含测试），只有它只出现在「声明 + 实现」两个文件里，**连测试都不碰**；
  它唯一支撑的 `wait_token_consume`（`wait.c:129`）也只被它调用 —— 即整条链没有入口。
  语义不是退役残留：`wait_token_finish` 提交终结（8 个生产消费者），`wait_token_consume` 是在终结后
  用 CAS 把状态置为 `WAIT_TOKEN_CONSUMED`（要求所有 link/operation 引用计数归零），两者是配对的
  两步；缺的是"谁来确认已消费"这一步。按反向准则"实现与设计两方面意义都变小"不成立 → 保留待判断，
  与 `process_waiter_attach/detach` 同属断口形态。
- **基线更新（2026-09-25）**：`tools/audit/unwired_candidates.py` 三次运行结果一致 ——
  零引用从本节早先记录的 19 个降到 **13 个**（本会话已删除 `memory_object_unmap_in_quiescent`、
  `physical_resource_registry_lease_pin`、`process_begin_exit_deferred`、`process_waiter_attach`、
  `process_waiter_detach`，另有 `dmar_runtime_pci` 的 getter 已删、`arch_fatal_ist_entry` 属汇编误报）。
  13 个里 7 个是脚本头部已登记的误报（`__pmem_validate_pfn` 宏、`integration_hook_*` 宏、
  `vtd_production_register_*` 函数指针表），**真候选 6 个**：本节已登记的 5 个（`prepare_mmio`、
  `device_discovery_remove`、`paging_direct_map_quarantine_mmio`、`claim_mmio_subscribe` 及其
  `_range_` 变体）加上本节新增的 `wait_token_object_consume`。
- **交叉验证结论：两个工具的候选池不该合并**。`tools/audit/unwired_candidates.py` 要求
  「有 `.c/.S` 定义」并显式剔除宏展开与函数指针表，是权威口径；`tools/viewer/query.py unused`
  按「对外头里声明、但除声明文件外无人提及」判定，会把 `static inline`（`paging_pte_index`、
  `list_first` 等，真正在用它们的内联也在同一个头里）和 userspace syscall wrapper
  （`zero_experimental_*` 那一族，缺的是 userspace 调用方而非实现）一并报出来。
  后者适合看「模块的对外界面比实际宽多少」，不适合判死；前者才用于清理决策。

- **已定位的断口候选**：`device_claim_authority_prepare_mmio`（`claim_authority.c:372`）零调用者，
  而它的同族`device_claim_authority_prepare_isa_irq`被`claim_profile_backend.c:106`调用。
  IRQ侧已接入、MMIO侧没有：要么claim流程本就该经两条`prepare_*`而MMIO那条漏接，
  要么MMIO走的是另一条路径（`claim_mmio_*`）。属设计判断，需维护者确认哪一种是意图。
- 已知的测试/integration设施不算候选：`*_test_backend`/`*_test_reset`、`integration_test_case_*`、
  `integration_test_platform_*`等由host测试或`src/integration/manifest.c`的表驱动调用，
  它们在"非测试代码里零调用者"是**预期**的。
- **登记：BAR 探测路径属 DEV-004 迁移范围，保留而非删除**（`pci_function_query_bar_info`、
  `pci_function_bar_is_high_half`）。零引用反查显示它们的唯一消费者是`unittests/pci_test.c`，
  生产代码无调用者。但它们是**唯一会写 PCI 配置空间**的路径，而 BAR 信息是 device claim / AHCI
  attach 的前置 —— 那两条路都被 VT-d Stage 1B 挡着。等 DEV-004 冻结 claim ABI 时一起接线。
- **登记：`src/drv/bus/pci.c` 零同步原语，等 rescan 设计一起做**。
  `grep -cE 'spinlock|atomic|mutex' src/drv/bus/pci.c` = 0；`g_pci_functions`链、
  `runtime->bar_probed_mask`/`cached_bar_info`、BAR探测期间对 command/BAR 的配置空间写全部无保护。
  当前只有 boot 单次枚举，没有第二个竞争者需要保护，因此**不预先加锁**；但 rescan / hotplug /
  generation发布锁落地时必须成组设计，不能留到那时才发现链本身不可并发访问。
- **登记：`registry_worker.c` 不在 production/integration 链接行**。`Makefile:94` 的
  `USERSPACE_SERVICE_OBJS` 没有它，因此它只经 `SERVICE_SRCS → HOST_TEST_C_SRCS` 进 host 测试库。
  它不是死代码：它是 connect/rescan 落地路径的实现，而 watch/rescan 恰好是 production 尚未实发的部分。
  等 `DEV-004` 冻结 claim ABI、userspace 服务实际接线时一起看。
- **登记：`call_syscall.h` 的 userspace 入口零消费者**。kernel 侧实现完整（5 个编号只被分派器的
  `case` 引用），缺的是 userspace 调用方 —— 与 endpoint 面（3 个真实消费者）的落差是明确事实，
  应当保留并写清，不能静默挂着。
- **登记：`firmware` 的 4 态枚举只有 2 态有生产者**。`FIRMWARE_FACT_{VALID,UNRESOLVED,REJECTED,STALE}`
  里 `src/` 只产出 `VALID`；relation 侧同理只产 `RESOLVED`/`UNRESOLVED`，`REJECTED`/`STALE`
  只出现在 `validate` 的上界比较和头文件里。这两个是 fail-closed 语义的预留位 ——
  删掉要重审 validate 的上界比较，而 `DEV-001`/`DEV-002` 迁移时大概率还要用。保留，待迁移时确认。
- **登记：`_CRS`/`_PRT`/`_SUN`/`_DSM` 未解析**，因此 PCI function 的 ACPI IRQ 路由与物理插槽身份
  没有建模（`acpi_pci_observation_t` 只存 `irq_line`/`irq_pin`，唯一消费者是 `boot_dump.c` 的打印）。
  `src/drv/bus/pci.md:59` 已指出 `_SUN` 应作为另一类实体建模。归属为 `DEV-001`/`DEV-004` 范围，
  不单独立项。
- **登记：MMIO 资源授权的"已移除 alias"没有发布流程，属 DEV-004 范围**。执行侧与登记侧都已齐备
  （`paging_direct_map_quarantine_mmio` 与 `physical_resource_registry_publish`），但没有任何流程
  发布过"已移除 alias 的 MMIO authority"。当前唯一 profile 是 COM2（PIO + IRQ），没有 MMIO 需求，
  因此不单独接线。
- **登记：`device_discovery_remove` 零引用，属 DEV-004 范围**。discovery 一族里只有它没有使用者；
  `device_discovery_publish` 允许 generation 递增的 re-publish，所以"更新"另有路径。
  它是**设备下线的唯一入口**，缺的是热插拔场景 —— 等 `DEV-004` 冻结 claim ABI 时一起看。
- **已闭合：`resource`/`time` 的架构层归属已由 KARCH-013/014 补齐**。
  原登记指出 `kernel-architecture.md` 的 11 个领域没有覆盖"逻辑配额/记账"或"时钟与 deadline"，
  是架构空缺而非实现偏差（因此不进 DEV 表）。现已补第 12/13 节并转 CONFIRMED：
  KARCH-013（资源配额与授权边界，owner 为 `resource_account` 记账与 `resource_domain` 授权，
  含层级守恒、子域只收紧、净零迁移不被祖先否决、用量不回绕四条硬不变量）、
  KARCH-014（时间基 owner 为 `clocksource`，任何模块不得直接读硬件计数器或自建时间线；
  当前单源、无升级驱动，per-CPU 与运行时校准属接口换代而非新增源）。
  见提交 `6128587`/`1d2026b`/`3d48df6`。
- 关闭条件：每个候选函数都有明确桶归属和理由；删除项通过`make`、`./scaffold check repository`和
  `./scaffold debug-matrix host-unittest`。

### 生成与测试边界

- 将C/NASM/Make/runner共享的syscall、rights、object type、wire/profile和artifact常量收敛到Scaffold单一登记与受控generator；派生产物只进入
  object/output tree并纳入identity、清理和exact-value交叉检查。
- 清除production编译图中的legacy weak hook、兼容wrapper、测试旁路和无consumer seam；测试适配只替换host无法执行的最小底层设施。
- 建立Kernel Closure Manifest、typed Kernel build/action record、Component Build/Provenance Record、Root Bundle Manifest/bundle、System ArtifactSet、
  Platform Applicability Descriptor、Platform Launch Observation及Distribution Release Manifest的唯一owner和typed派生边；外部component/member mutation反例必须证明Kernel
  source/include/generated/config/tool/environment/link closure及Kernel-owned artifact语义不变。
- 按KARCH-012，将userspace Kernel ABI typed completion与Kernel internal dump拆为独立schema owner、semantic-result owner、parser
  condition和verdict；共享transport仍复用KARCH-010唯一terminal owner。物理transport或基础词法复用不得允许dump/log fallback成为ABI oracle；
  同一ABI identity的预期不得按Debug/Release或compiler分叉，构建差异也不得扩大启动时来源明确、权限有界的diagnostic profile的披露authority。
- 为Registry `WATCH_CREATE`/`RESCAN`补齐production端到端Gate，并将Supervisor剩余nonblocking process poll迁入已确认的Waitset lifecycle；
  在此之前不得把watch/rescan或完整supervision event loop写成production闭环。
- 关闭`DEV-008`：冻结唯一typed guest profile/catalog owner，以受控generator或严格派生adapter替换C/Python手写镜像，并增加闭集、顺序、
  suite membership和identity mutation repository反例；`scaffold.toml`继续只拥有Scaffold transaction profile。
- 关闭`DEV-006`：统一Scaffold transaction private root、cleanup和atomic result publication，并继续删除重复shell runner生命周期实现。

### 已知红 Gate：设备验收 lane 的 COM2 子进程（**已挂起，不再推进**）

**处置（2026-10-01）**：维护者判定"production_init 都要退休了，放一下"，因此本条**不再推进**。
下面保留事实与结论，供 R3/R5 参考，不作为待办。

- **事实**：`production-device-efi-ready-smoke` 在**干净的 HEAD `29263e0`** 上就失败（在 HEAD 上建
  干净 worktree 跑同一条 gate，得到完全相同的形态），不是本轮改动引入的。
- **第一层根因（已修）**：COM2 子进程的 spawn request 漏了 `.contract_identity`（整体赋值把该字段
  清零），而 `zero_contract_identity_valid()` 判零值身份无效 → `valid_request()` 假 →
  `spawn_transaction_begin()` 返回 `SPAWN_INVALID_ARGUMENT` → `fail(0x133)`。
  成因：这份 6 字段身份在文件里以字面量重复了两份，第三个使用点漏写；已收敛为一个文件级定义
  `production_contract_identity`，三处引用。**修复保留**（它是对的；回退等于重新引入缺陷）。
- **第二层（已定位到行，不修）**：修复后该 lane 变成**静默挂起**：4 个 CPU 全 idle（CPU0 在
  `src/arch/x86_64/main.c:226` 的内核 idle loop，AP 在 `kernel/cpu.c:237`），串口零输出、无终态。
  机制在 `user/init/production_init.c:2276-2290` 的主循环：`progressed == 0` 且
  `!supervisor_has_active_spawn()` 时调 `service_waitset_block()`，而它构造的等待描述符是
  `.deadline_ns = UINT64_MAX`。**只要 COM2 子进程的事件不来，它就永远睡在那里：既不 ready 也不
  fail，且没有任何输出** —— 与观测完全一致。
- **给 R3/R5 的一条教训（不绑定，供设计参考）**：supervisor 无限期等待事件本身是对的；但"该来的
  事件没来"必须**可观测**，否则对外表现就是无限静止。生产侧复用同类监督结构时，需要显式的完成
  判定或截止语义，而不是靠 harness 超时兜底。

### Root镜像装载与production_init迁移（`DEV-007`关闭动作）

以下是迁移前的`DEV-007`偏差反例，仅用于追溯；production embedded root已删除，generic/device已fail closed，
当前剩余是integration迁移与完整工具closure等未闭合范围，不重新裁定已实施的cutover。

原偏差分两层。
(a) **内容越界**：`src/arch/x86_64/bin/container.S:45`以`.incbin PRODUCTION_INIT_ELF`把`production_init.elf`嵌进Kernel artifact，
而该镜像含`src/arch/x86_64/bin/production_init.nasm`里4个`*_child_start`/`*_end`字节区间（`production_debug_child` 81 B、
`production_registry_child` 1497 B，另两个在acceptance变体）以及整个服务组合 —— Kernel closure因此含KARCH-007排除的
manager/service/provider职责。
(b) **identity未隔离**：改任一个userspace服务的字节会改变`zero.efi`的字节，即外部component变化被吸收进Kernel artifact identity，
违反`doc/architecture/root-bundle-and-kernel-closure.md:130`与`:150`。
偏差登记见`doc/status/current.md`的`DEV-007`；装载器候选契约见`doc/roadmap/boot-environment.md`的
`## Root镜像装载器候选契约`（状态`PROPOSED`）。以下顺序中前一步是后一步的前置，每步独立可验证。

### R编号与既有迁移证据

R编号保持不变；以下R1/R2/R3记录既有实现和旧方案的追溯证据，不再建立外层认证、首验证器或Kernel ELF格式义务。
当前工作状态以上方“当前工作索引”为准。下方R编号清单记录当时顺序，不构成新的执行授权。

```
   R1a  装载器验证逻辑                        ✅ 已完成（2026-10-01）
   R1b+R2  接线 + 布局事实单一来源              ✅ 已完成（2026-10-01，同一批）
   R3-1 成员/Bundle 候选契约                   ✅ 已完成（2026-10-01，PROPOSED 草稿）
   R3-2 成员产物独立化 + 身份断言              ✅ 已完成（2026-10-01）
   R5   bundle 索引/transport 扩到 production（含打包器）  ← **内核侧剩下的唯一一项**；前置是冻结 wire 契约
        （待确认、未编号）格式判据 owner 是否也从首个映像外移
   R4   native_image 退休 → 降级为 userspace 清理（不再等内核侧步骤）

   依赖图：R1a/R1b/R2 ✅ ──> root 映像的加载路径已按绑定
           R3-1/R3-2 ✅ ──> 成员产物独立化（成员由 init 用平台原语启动，内核侧无装载路径）
           R5 ──> 关闭 DEV-007(a)/(b)：只要成员字节还在 `.incbin` 里，改 member 就会改 `zero.efi`。
           （待确认、未编号：格式判据 owner 是否也外移 —— 见 boot-environment 的 root 装载器契约）
           R4 降级为 userspace 清理（`native_image` 的退休时机由 init 侧决定）。
```

每条都要求"替换或删除前**为红**的证人"，不接受"跑绿就行"：

```
   R1a  ✅ 验证逻辑 266 行 + 47 条反例 + 反向验证（摘掉任一条检查后测试必须变红，实测过一次）
   R1b  ✅ 已实测：证人反例（改动前为红）现在**在构建期就被抓住** —— 把
        `include/kernel/root_image_binding.h` 的 `ROOT_IMAGE_ENTRY_POINT` 改成 `0x600000`，
        构建失败并报 `ELF entry 0x400000 != ROOT_IMAGE_ENTRY_POINT 0x600000`
        （改动前同一改动：`make` 退出码 0、故障只在运行期）。
   R2   ✅ 已实测：布局事实收敛为两个 owner（人拥有的 ABI 头 + 从链接产物生成的 layout 头），
        生成器在构建期断言两者一致；`check-production-init.py` 原有的 `0x400000` 字面量保留为第二道。
   R3   证人：改任一个成员源文件（例如 `production_init.nasm` 里 `production_registry_child`
        那一节）而**不改任何内核源** → 当前 `zero.efi` 的字节就会变。这就是 DEV-007(b) 的反例，
        当前为红；完成后必须不再发生。
   R5   证人：内核镜像当前含 userspace 字节（`container.S:45` 的 `.incbin`）；且
        `mk/userspace.mk:42` 的注释表明 playground lane 刻意不过 gate → root 映像没有单一权威来源。
        完成后：内核镜像零 userspace 字节，且全部 root image lane 走同一 route。
   R4   证人（**待实测**）：同一 wire 布局有三份实现（parser 显式偏移 / `production_init.c:963-977` /
        `registry_broker.c:528-545`），故意改一处手工写头的字段偏移 → 预期当前构建 gate 全绿、
        故障只在运行期。若实测不为红，说明该异味已被其它机制挡住，R4 的判定依据要重写。
```

- **R1｜受限ELF装载器**（R1a 验证逻辑**已完成**：`include/kernel/elf_image.h` + `src/kernel/elf_image/elf_image.c`
  + `unittests/elf_image_test.c`，契约 owner 是 `doc/implementation/elf-image-loading.md`；
  **R1b 接线步与 R2 同批做**，因为它需要绑定的来源）。
  - 形态（2026-10-01独立复审后修订）：entry与layout的authority来自**外层绑定的固定prelinked ABI**，
    内核**解析映像只用于符合性验证**（`e_entry`/段布局/保护/内容身份逐项与绑定一致，不一致即fail closed），
    不从映像取得authority。原"映像自述取代常量"的写法与`doc/roadmap/boot-environment.md`的`## 确认边界`
    与`## 启动信任链`两条`CONFIRMED`条款冲突，已改判。
  - 门禁：装载器验证逻辑有host单测，且含"可执行段/flags/entry被改坏即拒"的反例；真QEMU启动到ready。
  - **必须先红的证人**（2026-10-01已实测确认成立）：只把`src/kernel/production_init.c:18`的
    `PRODUCTION_INIT_CODE_VADDR`改成另一个值（实测改成`0x600000`），`env -u CONDA_PREFIX make` **退出码0**、
    含gate的recipe确实执行并通过 —— 该常量在两个产物中零引用，故障只在运行期（反汇编显示镜像非位置无关，
    映射到新地址会访问未映射地址）。R1落地后这条反例必须由gate抓住。
  - 证人入口写清楚：不存在名为`check production-init`的scaffold profile（`scaffold.toml`只有`check.repository`）；
    真实gate是`mk/userspace.mk:64`在构建`production_init.bin`时内联调用的`scripts/check-production-init.py`。
  - 依赖与风险：动内核boot路径。R1只替换"root映像如何被加载"，**不引入首验证器实体**、不依赖Root Bundle envelope
    （外层root policy的载体当前不存在），因此仍可独立推进；但契约须声明该映像在KARCH-012下就是首验证器这一角色。
- **R2｜把布局事实收敛为单一来源**：`src/kernel/production_init.c:18-22`、`src/arch/x86_64/bin/production_init.ld`的
  `. = 0x400000`、`scripts/check-production-init.py:30-31/:95-96`。
  - 注意现状（2026-10-01核实）：三处里**有两处已经互校** —— 改链接脚本会让gate的vaddr/entry断言变红；
    真正零校验的只有内核C常量。**因此R2不得简单删除gate的断言**（那是删掉一层现有保护），
    而是让三处收敛到一个可核对的来源，使"内核常量 == 映像自述 == 链接产物"成为构建期可见的事实。
  - 门禁：只改内核C常量时gate变红（即R1的证人反例被抓住）；链接脚本与gate的现有互校不丢失。
  - 不在本项内：`PRODUCTION_INIT_BOOTSTRAP_VADDR` —— 它属launch description，已作为`initial_argument0`传给userspace，
    由Kernel继续提供，不由映像自述取代。
  - 同源问题（复审附带发现）：`Makefile:107-120`的`PLAYGROUND=1`会把`PRODUCTION_INIT_BIN`重定向到playground镜像，
    而`mk/userspace.mk:42`注释明说该lane**刻意不调用**`scripts/check-production-init.py` ——
    即存在第二条不经gate的root image通道，其链接基址可任意。R2的收敛要覆盖全部root image lane。
- **R3｜member独立化**：把`user/init/production_init.c`承载的服务组合与4个`*_child_start`/`*_end`区间拆成具有各自
  content identity的member产物，经Root Bundle envelope交付。
  - **候选契约已草成（2026-10-01）**：`doc/roadmap/boot-environment.md`的`## Bundle内容与成员独立化候选契约`
    （`PROPOSED`，待独立复审与维护者确认）。本节其余内容是它的执行面。
  - 门禁：外部member内容mutation不改变Kernel artifact identity的repository反例；`production_init`不再持有任何member的代码字节。
  - 依赖：Root Bundle envelope/transport与首验证器fixed launch。**这是大方向改动：须先形成`PROPOSED`候选、完成独立复审和维护者
    确认，不得先写代码制造既成事实。**
  - **路线自审的四条（2026-10-01）**：
    1. **顺序修正（推翻本节上一版的依赖图写法）**：本项门禁要求"改member内容不改Kernel artifact identity"，
       而只要成员字节还在`zero.efi`里（`container.S:45`的`.incbin`），这条就不可能成立 —— 那是R5的结果。
       因此"R5独立"的写法不成立：R3的门禁**只能在R5之后成立**；而R3的产物独立化本身不改变`zero.efi`字节。
    2. **判据owner（原文本漏项）**：`elf_image_verify()`在内核，而service/userspace的spawn契约
       （`include/service/experimental/spawn.h`——**内核零消费者**，全树`src/kernel`对`native_image`零命中）
       是通用ops：`process_create`/`segment_create`/`thread_create(context, process, entry_point, ...)`，
       entry由userspace给。成员映像的结构符合性判定归属见候选契约的未裁定项；**不要**用"launch fact绑定
       执行映像"去证明Kernel必须承担完整符合性判定（独立复审指出这是假二分：首验证器做rich解释、
       Kernel只enforce映射安全不变量同样满足KARCH-012）。
    3. **风险类别**：R3**不动内核ABI**。`native_image`是service公共契约
       （`include/service/experimental/spawn.h`）加userspace实现
       （`user/service/core/native_image.c` 7处、`user/integration/*` 9处、`user/init/production_init.c` 5处）。
       附带异常：`include/zero/experimental/native_image.h`挂在内核命名空间却只有userspace消费者（R4会删它，
       不必单独处理，但要知道它在那里）。
    4. **成员分类（原文本漏项）**：4个区间不是同一类 —— `production_registry_child`是production成员，
       `production_debug_child`（负向断言）与两个`ZERO_PRODUCTION_DEVICE_ACCEPTANCE`下的device child是验收/测试成员；
       按KARCH-012的Production与Test统一边界同envelope、不同candidate归置。
  - **契约裁定（2026-10-01，维护者）**：成员映像的"结构符合性"归**首验证器**，Kernel只enforce映射安全不变量；
    理由是将来要有兼容层支持**自定义binfmt** —— 内核手里有格式白名单就等于"加一种格式得动内核"。
    由此的推论（**待维护者确认**）：同一个理由对首个映像也成立 → R1a 的格式白名单与那 47 条反例应随"描述的生产者"走，
    内核只保留映射安全不变量 + 按绑定映射 + "映射的就是被描述的那段字节"；已作为"待确认"写进 root 装载器契约。
    仍未决：成员描述已不是内核的事（见上条）；剩下的是 **bundle 索引的编码**与它"必须落在 sealed bundle 之内、
    bounded、typed"这两条要求。索引的**位置**已裁定（2026-10-01）：在 sealed bundle 内 —— 外层认证整个容器在前，
    内核随后从已认证容器里读索引。同一处留了一条**纯文本的文档债**：`boot-environment.md` 的 `## 确认边界`
    （`CONFIRMED`）字面禁掉了这个取法，建议改成顺序版措辞，须维护者确认。
  - **R3-3 不再需要（2026-10-01 范围更正的直接后果）**：既然内核不装载成员（成员由init用平台原语启动），
    "把内核的成员装载路径从`native_image`换成'受限ELF+绑定'"这件事在内核侧不存在。成员用什么格式、如何描述，
    是init自己的实现选择；`native_image`（service公共契约 + userspace实现）的退休也因此降级为userspace清理。
    **内核侧只剩 R5**：bundle索引/transport 与移除`.incbin`。
  - **分段（2026-10-01 更新）**：R3-1 候选契约文档（已完成草稿）→ R3-2 四个区间改独立产物、各自 content identity 与 gate
    （**已完成**）→ ~~R3-3~~（见上条：内核侧不存在）→ R4 降级为 userspace 清理。
    **内核侧只剩 R5**：bundle 索引/transport 与移除 `.incbin` —— 它才是关闭 `DEV-007(a)/(b)` 的那一步。
  - **R3-2 已实施（2026-10-01）**：四个成员从"父镜像的文本切片"变成各自独立装配的产物 ——
    `src/arch/x86_64/bin/member/{debug,registry,com2,vga}_child.nasm`（各自 section、各自
    `global *_start/_end`）、各自对象与二进制，`production_init.ld` 显式分段；构建期由
    `scripts/check-member-artifacts.py` 断言"成员产物就是被链接进映像的那段字节"（两个变体都跑，
    含"该变体里没有这个成员"的一致性）。实测身份：通用 debug 81 B / registry 1497 B；
    验收另加 com2 2120 B / vga 449 B。
    证人实测：只改 debug 成员（插一条 `nop`，81→82 B）→ **只有 debug 的产物 identity 变**，registry 未变；
    `zero.efi` 也变（预期：R5 之前成员字节仍随内核镜像交付），还原后三个 hash 逐字节回到基线。
    **更正本节上一版的写法**：R3-2 **确实改变**了 `zero.efi` 的字节（分段布局位移 +136 B）；
    它不改变的是"改成员内容就改 Kernel artifact identity"这个**性质**（该性质仍红，归 R5）。
  - **R3-2 暴露并顺带修掉的三个同类问题**：
    1. **成员之间靠宏耦合**：`SERIAL_TX_*` 这份 wire 布局原写在 registry 成员里、却被 com2 成员使用 ——
       拆开立刻编不过。已抽成共享 include `src/arch/x86_64/bin/member/serial_tx_wire.inc`（一个 owner），
       com2 专用的两个宏留在 com2。这就是"成员今天不是独立产物"的直接证据。
    2. **`BIN_SRCS` 的递归收集**把新成员源当成裸 `-f bin` 目标，integration lane 直接编不过（与
       `playground.nasm` 同一类）。已在 integration 的 `filter-out` 里按变量排除 —— 注意 make 的
       pattern 只认一个 `%`，`%/member/%.nasm` 是无效模式（第二个 `%` 被当字面量）。
    3. **nasm 不做依赖跟踪**：共享 `.inc` 不写进成员装配规则就不会触发重建 —— 已作为显式前置，并与
       成员源、`production_init.nasm` 一起登记进 `SCAFFOLD_BUILD_SOURCE_INPUTS`。
    另：既有 gate `check-production-init.py` 的 "flat binary must contain exactly one denied child marker"
    已覆盖 debug 成员的负向断言 —— 第一次做证人时改 marker 文本正是被它拦下（gate 在正常工作）。
  - **独立复审（2026-10-01，两个fresh context，17条finding）**：已并入候选契约 —— 成员绑定事实的authority归属
    （不得沿用root的构建期常量；候选=首验证器给出的launch typed描述）、"绑定"与pre-boot"已认证外层"的术语区分、
    "结构符合性判定归属"降为未裁定、`content identity`判据owner当前不存在、"共用同一条装载路径"改为
    "需把现有单一硬编码入口抽成以binding为入参"、verify/map之间字节不可变、重复launch与target identity、
    prod-vs-acceptance的artifact identity gate、首验证器内嵌服务组合的去留、`production_debug_child`无launcher
    且断言production安全不变量（原分类当事实写属过度断言）。
    **未做（本轮未处置）**：`doc/implementation/elf-image-loading.md`的作用域从"root单例绑定"扩到"多成员绑定"——
    待"结构符合性判定归属"裁定后再改，避免两次改写。另：`include/kernel/elf_image.h:18`曾残留"未接线"注释，已同步。
- **R4｜`native_image`退休**（R3完成后）：删除`user/service/core/native_image.c`、`include/zero/experimental/native_image.h`、
  `unittests/native_image_wire_v1_test.c`、两处手工写wire头的代码（`user/init/production_init.c:963-977`、
  `user/integration/registry_broker.c:528-545`），以及ABI登记（`doc/abi/lifecycle.md:198/:205`、
  `doc/abi/experimental/native-image.md`）。不保留wrapper、别名或旧parser。
  - 门禁：全树`native_image`零命中；`lifecycle.md`的两个身份行删除；`license-inventory`总数与digest同步。
  - 判定依据：`native_image`是"只有flat一次链接镜像"这个构建事实的补偿机制，不是"区间描述"的一般需求；
    R3拆掉切片后它没有消费者。
  - **R4前不修它的已知异味**（同一布局三份实现、手写头依赖缓冲区初值、编解码自环）：对象已排进删除队列，删除就是修复。

- **R5｜把已实现的EFI bundle transport扩到production root bundle**（与R1/R2并行，但必须在移除`.incbin`之前完成）：
  **修正前一条** —— 我先前写"该实体没有任何设计与实现"是错的：这套 transport **已有`CONFIRMED`设计，
  且已在integration lane实现并运行**。只是文档里不叫"垫片/中间层"，用词是
  `bootstrap bundle transport`（`doc/roadmap/storage-manifest-bootstrap.md:80`）、
  `外置payload handoff`（`doc/implementation/storage-manifest-bootstrap.md:4`）、
  `sealed candidate transport`（同上roadmap`:89`）、`EFI-provider-owned pages`（`:15`）。
  - 已有设计（`doc/roadmap/storage-manifest-bootstrap.md`，`CONFIRMED`）：
    "EFI读取只可作为启动循环的**bootstrap bundle transport**：EFI把ESP上的有界bundle作为opaque boot resource
    交给kernel；kernel只验证handoff范围、所有权、不可变shape和外层绑定的首验证器/root policy，
    再包装为sealed `memory_object`。Bundle/member的签名、密钥域、generation、依赖和profile只由首验证器
    及其后继受权验证器解释。"该transport不构成通用filesystem、block service或运行期文件读取接口。
  - 已有实现（**仅integration lane**）：`src/arch/x86_64/boot/efi/environment.c:446`的`efi_capture_fixed_file()`
    ——`EFI_SIMPLE_FILE_SYSTEM_PROTOCOL`→`open_volume`→`file->open(path, EFI_FILE_MODE_READ)`有界读→
    独占copy成boot resource并记录物理地址与页数；两个固定路径`\EFI\ZERO\TEST.MF`（`:31`）与
    `\EFI\ZERO\RING3.BIN`（`:35`）；上界`RUNTIME_PAYLOAD_MAX_BYTES = 64 KiB`（`:30`）；
    结果经`.runtime_payload`/`.runtime_payload_length`进boot environment typed facts（`:670-671`）。
    **该通道整体在`#ifdef QEMU_INTEGRATION_TEST`内**（`:29-39`是路径与上界、`:414-535`是`efi_file_size()`、
    `efi_capture_fixed_file()`与两个wrapper、`:640-648`是调用），production构建里**连读取代码都不存在**。
    而helper本身已经是通用的：`efi_capture_fixed_file(context, path, maximum_bytes, out_bytes, out_length,
    out_physical, out_page_count)`做有界读 + 严格长度校验 + 独占copy到`boot_services->allocate_pages`并回传物理地址与页数。
  - **形态已由维护者确认（2026-10-01）**："boot_env就是这样用的" ——
    即R5 = 给这套已有transport冻结契约 + 在production侧启用它交付root bundle + 移除`.incbin`，
    **不是发明新实体**；主要工作量不在写读取代码（helper已通用），而在contract与envelope/member wire的冻结。
  - 要冻结的contract，文档已列好清单：locator、envelope/member wire、最大长度、物理页所有权、
    signature/keyring/generation policy、candidate到memory_object的转换和失败处理。
  - **暂定方向（2026-10-01讨论，未拍定）**：容器用现成的**ustar tar**（项目已在
    `tools/scaffold/license_compliance.py:282` 用 `tarfile.USTAR_FORMAT`）；成员identity由`MANIFEST`
    成员或外层绑定提供，**容器不承担authority**；**locator由外层绑定给出，内核不解析容器**。
    讨论与"tar 的有界条件清单"见 `conflict.log` 的"bundle 容器方案"一节。
  - 文档已写死的立场（同文件"验证职责"末段）："当前实现若仍包含更宽embedded closure，只能作为
    `current.md`登记的架构偏差，**不得作为后续contract前的认可fallback或继续扩张**" —— 正对今天的`.incbin`。
  - 门禁（草案）：production lane走同一transport；内核镜像不再含任何userspace字节；
    改任一userspace模块后`zero.efi`的字节与identity不变（这正是`DEV-007(b)`的反例）；
    交付物是bounded、R-only、non-executable的sealed candidate，不自选verifier、不覆盖mode、不为member授予authority。
  - 依赖与风险：冻结envelope/member wire与signature/keyring/generation policy属新实验契约，
    须先形成`PROPOSED`、完成独立复审和维护者确认，不得先写代码制造既成事实。
    它与R3共同关闭`DEV-007`：R5把root移出内核，R3把member移出内核。

### 历史R5分段执行与验收记录

**当前执行边界**

Kernel只拉起指定bundle的root，main thread结束后全局终结并输出有界事实报告；不要求认证、首验证器或专用签发链。
R1/R2/R3已做的ELF与布局工作是过渡实现，R5需要解除其Kernel依赖；不能将历史证据中的旧前置重新用于当前推进。
本次文档改动为unstaged，既有staged改动保持不动，未commit。以下状态快照的验证是先前证据，不冒充本次验证。

**既有状态快照（2026-10-01）**

- 已落地：R1a（受限ELF装载器 + 47条反例）、R1b+R2（接线 + 布局事实单一来源）、R3-1（候选契约草稿）、
  R3-2（成员产物独立化 + 构建期身份断言）。
- 契约位置：`doc/roadmap/boot-environment.md` 的 `## Root镜像装载器候选契约`、
  `## Bundle内容与成员独立化候选契约`（含 `### Bundle的最小内容`、`### Bundle索引的候选形状`）、
  `## 内核终结语义与关机边界候选契约`；装载器字段级判据的owner是 `doc/implementation/elf-image-loading.md`。
- 工作树：本任务的改动全部staged、无未跟踪杂项、**未commit**（维护者明确：milestone不在日常开发里跑，开发期可以是dirty的）。
- 验证入口（按改动范围选跑）：`make` · `./scaffold debug production-efi-ready-smoke`（真OVMF/QEMU）·
  `./scaffold debug-matrix host-unittest` · `make QEMU_INTEGRATION_TEST=1` ·
  `make PRODUCTION_INIT_PROFILE=device-acceptance PRODUCTION_ACCEPTANCE_COMPLETION=1` ·
  `make CC=clang BUILD_MODE=release` · `make PLAYGROUND=1 PRODUCTION_ACCEPTANCE_COMPLETION=1` ·
  `./scaffold check repository`。注意：`release.milestone` 要求clean tree，开发期跑不了。

**R5a｜索引与传输的契约冻结（文档）**

- 依赖：KARCH-007/012已确认指定bundle的root模型，不再等待外层认证、首验证器或专用verified launch。
- 产出：基本索引与locator的唯一字段级owner，明确source不可变性、extent、段数/页/字节预算、stack/bootstrap、
  entry、保护、初始authority上限与失败类别；格式解释归打包方，Kernel只校验启动安全。
- 门禁：字段级候选经独立复审与维护者确认；每条安全要求有拒绝反例与实际消费者，不能只写"typed/bounded"。
- 必须先红的证人：当前root布局由生成头编入Kernel，production不能消费外置索引；先登记实际路径，后续反例必须抓住越界与权限扩大。
- 风险：新experimental编码与初始authority边界；本次架构修订不自动确认字段或数值。
  字段契约已落在`doc/implementation/root-bundle-index.md`，维护者确认首切片，状态`CONFIRMED`；互补独立复审已完成。
  `ACCEPTED`：单object上限使bundle预算收缩到512 KiB；BUILDING只保存描述，CPU初始化后copy/seal；补source账与失败reference结算、
  RX seal/零初始化，并披露DEV-005。重复object上限finding按`DUPLICATE`合并；移除非必要audit_cookie。
  维护者已确认字段/预算、bootstrap ABI迁移、DEV-005保留与受限QEMU首切片；不以CPU seal代替硬件证明。
  本轮核对：普通production未启用deny-all；source import须在activation成功后、scheduler/timer/AP启动前进行。
  DMA专项复审`ACCEPTED`且已直接核对Intel VT-d Rev.5.0 §6.5.4：在AT=00b、完整DRHD覆盖及有效deny-all前提下，
  disabled→enabled的全unit TES完成提供写排空cut，不需要新增quiesce框架。ATS/绕过DMA及preboot table篡改不在该证明内。
  首切片限定无passthrough、device-IOTLB关闭的QEMU q35环境；R5a确认时外置启动尚未实现，
  当前受限lane已完成R5b外置启动（见下节），不冒充真机迟到写实验。

**R5b｜transport扩到production（实现；2026-10-01受限首切片验收闭合）**

- 现状：production `VTD_DENY_ALL_ACTIVATION=1`已接固定EFI路径、physical ledger capture、
  deny-all成功后的sealed source importer，以及ESP/Scaffold artifact交付；generic未启用此路径。
  本轮受限VT-d lane已按sealed source/verified plan构造执行段、stack/bootstrap与完整R/NX bundle view并实际运行外置root；
  generic embedded政策未变。七个map/charge/cap/start失败窗口与target回收、正式transport Gate及fresh复审已闭合；
  仅关闭已确认受限首切片，不关闭全平台支持、R5c或DEV-007。
- 产出：packer、ESP/runner交付和production读取成对接线，Kernel按索引启动root；索引缺失/越界/字段非法/与本次source不符时fail closed，
  **不得回退到内核内置值**。
- 依赖：R5a字段契约确认。同步迁移Kernel ELF判据：映射安全测试留在Kernel，格式测试随打包器走，不丢失危险反例。
- 门禁：真OVMF/QEMU启动到ready；同一Kernel运行两个布局不同的合法root，缺失/越界/非法权限及entry等拒绝路径有反例。
- 必须先红的证人（切片前状态）：当时production外置交付路径不存在；替换前已记录，完成后不能靠embedded fallback跑绿。
- 风险：页ownership、seal与映射之间source替换、首次可运行提交窗口；未认证输入不能被当作安全证明。
- **历史推进记录（2026-10-01，按实施先后；“未完成/待复审”均指当时，不覆盖下方最终验收）**：
  最初有限实现（当时R5b未完成，不是启动PASS）：新增`scripts/pack-root-bundle.py`，从little-endian x86_64
  ET_EXEC解释PT_LOAD，在offset 0输出已确认索引；`make -j2 root-bundle`生成`$(OBJ_DIR)/root.bnd`，
  不生成Kernel布局header。Packer支持不同VA、多段及纯BSS；实际用户窗口从`include/zero/abi.h`读取。
  VT-d production `all`已生成独立bundle artifact，EFI/importer与Scaffold runner已消费它；
  旧embedded root启动链仍保留，bundle验证成功不等于按外置索引执行root。
  `tools/scaffold/tests/test_root_bundle_packer.py`八项测试通过；同一个production索引TU直接验证两个不同VA的packer输出，
  实际generic root产物61488 bytes也返回`ROOT_BUNDLE_INDEX_OK`，以上均是host/产物证据，不是真实root启动。
  `env -u CONDA_PREFIX make -j2 root-bundle all run-unittest`成功，单测53/53；integration构建成功；
  `MAKEFLAGS=-j2 ./scaffold debug-matrix host-unittest --output on-failure`四实例通过。
  entry、RWX次段（保持合法RX entry）、重叠和映像预算各有摘除检查后的红证人，逐项还原核对SHA-256。
  原始日志、反向证人及实际artifact/hash绑定在`output/r5b-packer-evidence/`。
  sealed source逐页读取已接线，host有倒序非相邻页反例；BUILDING只capture，CPU初始化/deny-all成功后copy/seal。
  既有受限q35/TCG lane证据见`output/r5b-import-exercise/`：正常/512 KiB导入成功；非法索引、缺文件与超限
  仅有raw fatal观测（runner-error/exit 1），不是正式拒绝Gate PASS。此前111项Python无归档，不声称本轮复审确认。
  fresh review两项finding均`ACCEPTED`：中严重度真实事务门禁缺口由
  `unittests/root_bundle_import_transaction_test.c`补齐create三处metadata失败、commit临时数组/部分页ENOMEM、
  seal失败、validator拒绝、一次发布与失败不发布、creator结算及真实deferred retire/reap后backing基线；
  低严重度旧状态入口已同步。本轮证据归`output/r5b-transaction-evidence/`，不覆盖target分配故障或DMA实验。
  后续fresh review三项finding均`ACCEPTED`且仅host设施最小修复：实际page identity/live集合阻止重复free伪造归零；
  统一cleanup按安装标记在原GS/allocator/direct map环境先destroy/reap再恢复，四个故意失败窗口真实核对恢复；
  reset拒绝已发布source、begin拒绝存活object/metadata/pages且保持状态，全部调用者迁移无wrapper。
  重复free同页、reset/begin与恢复出口单项mutation均红且还原hash；最终host四配置、构建及符号证据见该目录`review-*`。
  不证明target buddy或跨CPU；修复后独立fresh-context复审仍需非实现者执行。
  后续消费者切片已完成typed creator move、逐页段copy/seal/map、144-byte唯一bootstrap布局及init/playground迁移。
  `make -j2 all run-unittest`、host四配置矩阵及正式production VT-d smoke通过；证据`output/r5b-consumer-*-final.log`。
  同一EFI运行另一两段VA布局，用户态实际验证BSS/tail、跨页payload及bundle view并输出独有marker；
  专用root缺现有final assertions，runner exit 1，不称Gate PASS。缺失/非法/超限raw拒绝及identity见
  `output/r5b-consumer-exercise/`。完整map/charge回滚故障证人现由focused target补齐（见下条）；独立fresh复审仍欠；R5c未完成。
  新增 `src/integration/tests/root_bootstrap.c`，`qemu-root-bootstrap`执行同一production bootstrap事务；
  七窗口覆盖stack mapping metadata失败、stack charge拒绝、第一叶PTE已装后第二叶失败、三次cap安装各自拒绝、
  完整四mapping和三cap已安装后真实`thread_start()`拒绝。逐窗口直接检查INERT/无scheduler引用、
  mapping/charge结算、零引用retire queue与reap前backing；主动真实reap后account全分类及target buddy回到基线。
  catalog绑定后的process引用/PROCESS charge先保留，不伪称全部归零；通过正常catalog delivery/close再回收。
  GCC Debug与Clang Release focused QEMU/TCG单CPU均PASS（`pages=70/70`），host四配置55组通过。
  source destroy单项mutation触发`root source deferred ownership missing`，还原SHA-256后重跑PASS；
  证据`output/r5b-map-transaction-evidence/`。production对象无新增test符号/字符串，repository 17/18，
  唯一失败为dirty/unstaged license inventory。未新增host平行bootstrap，不证明跨CPU、真机或正式transport负例Gate。
  未扩大generic支持、VT-d Stage 1B或DEV-005权限，未关闭DEV-007。
  正式transport门禁已补：`root-bundle-missing/invalid/oversize`复用唯一fatal owner与现有panic parser，
  精确要求EFI `-2`、import `-22`、EFI `-22`，不接受任意runner-error，范围仅为transport拒绝。
  `root-bundle-layout`与`root-bundle-layout-alternate`使用外部`user/integration/root_bundle/` member，
  在两种RX/RW VA布局核对public bootstrap的地址/精确长度、完整跨页payload与8192字节BSS/tail后正常退出；
  复用既有typed acceptance completion，不使用Kernel ring marker作userspace ABI oracle。
  `root-bundle-layout-bad`保持合法输入但故意错误guest断言，必须FAIL；负例换错输入/接受completion也必须红。
  本轮不改Kernel终止语义，仅修production构建中的未使用局部变量；命令/verdict/input identity归
  `output/r5b-transport-gate-evidence/`。只运行新专用Gate，未追加正常root原始证据归档。
  此范围不证明跨CPU协议、async terminal或真机；R5c embedded/generated闭包仍未移除。
  正式Gate fresh review两项P2均`ACCEPTED`：三条拒绝条件显式完整记录exact比较，阻止`-22`前缀冒充`-2`，
  其余substring消费者不变；layout在解引用前断言fixture bootstrap指针`0x1a00000`（偏移退出status=9）。
  layout verdict不读ring marker，但raw decoder仍依赖readable ring，先decode再删ring只证明前者。
  focused Python先红后绿、实际错误输入证人及专用Gate证据归`output/r5b-transport-gate-evidence/review-*`。
  当时修复后独立fresh-context复审待完成，未关闭R5b；当前处置见下方。未改VT-d、终止语义或R5c，未追加正常root归档。

- **最终逐项验收（2026-10-01）**：
  - R5a依赖及actual consumer：字段/预算与DMA受限前提已确认；EFI physical ledger → CPU初始化/deny-all成功后的
    sealed source → 同源verified plan → 执行段、stack/bootstrap、完整R/NX bundle view → `thread_start()`实际接线。
    同步迁移144-byte bootstrap及init/playground；受限路径不读embedded布局或回退。Generic旧ELF consumer尚在，归R5c，不能声称全树格式迁移完成。
  - 真OVMF/QEMU到ready：既有`production-vtd-deny-all-smoke`正式PASS（`output/r5b-consumer-smoke-final.log`）；
    本轮只核对既有证据，不重跑或追加正常root原始归档。
  - 同一Kernel、不同合法布局：`root-bundle-layout`与`root-bundle-layout-alternate`均正式PASS，guest核对
    public bootstrap地址/精确长度、跨页payload、8192字节BSS/tail及RW；五个正式Gate共用EFI
    `78c3b60441562e28919278f73e41860c038767d3e189d748161230f074e1f149`。
  - 拒绝与无fallback：missing/invalid/oversize分别精确匹配EFI `-2`、import `-22`、EFI `-22`；
    越界、RWX、entry落BSS/padding等由同一production validator的host反例覆盖，不将非法magic的target Gate说成逐字段target实验。
    packer的entry/RWX/重叠/预算摘除证人均红并核对还原；合法完成不能冒充拒绝。
  - Ownership/失败回收：真实import/段事务的create/commit/seal/validator/copy反例及deferred reaper已有host证据；
    七个完整bootstrap map/charge/cap/start窗口在GCC Debug、Clang Release真实QEMU/TCG单CPU均`pages=70/70`，
    catalog引用/PROCESS charge先保留，正常delivery/close后才归零。55/55 host组、四配置4/4已有证据；不宣称terminal同步reap。
  - Review处置：import真实事务门禁缺口、旧状态入口两项`ACCEPTED`；host page identity/live、统一cleanup恢复、
    reset/begin活引用拒绝三项`ACCEPTED`；正式Gate errno前缀碰撞与bootstrap指针遗漏两项P2 `ACCEPTED`。
    前述事务/map修复后的非实现者fresh-context复审无新finding（本次交接确认）；最新正式Gate定向fresh复审
    `deleg_2b57f94e`确认两P2闭合、无新finding。该review是辅助技术结论，不新增架构或硬件authority。
    `output/r5b-transport-gate-evidence/review-*`归档120项与source 10项SHA-256本次全数核对无失配，
    9份归档manifest与summary终态相符：旧偏址误PASS，修复后errno碰撞/偏址/layout-bad均FAIL，五正式Gate PASS。
  - 验收结论：已确认的受限VT-d production首切片无剩余R5b阻塞门禁，**在此scope关闭R5b**。
    Generic仍embedded；crossCPU协议、真机、async terminal未验证；raw decoder仍依赖readable ring，
    layout verdict不读marker不等于decoder独立。以上是限制，不自动新增为本片实现任务。
    Kernel字节与closure identity不受root/member变化影响尚未证明，必须由R5c另验，DEV-007保持开放。

**R5c｜移除 `.incbin`，关闭 `DEV-007(a)/(b)`**

- **2026-10-01受限实现（维护者已授权；未宣称全R5c关闭）**：VT-d production使用独立`BUNDLE_OBJ_DIR`与
  `.bundle-config`；Kernel config仅保留实际terminal personality、低两位Kernel故障注入和机制参数。
  `container.S`只保留AP trampoline，root ELF/generated布局不再是production TU/link前置；generic/integration仍保持原支持政策。
  `scripts/kernel-closure.py`是Kernel Closure Manifest唯一生产者，Make `kernel-closure`生成记录，Scaffold BuildResult引用；
  source/license混合记录仍是whole-build诊断。VT-d snapshot/release角色改为`symbols/efi/root-bundle`，ESP同步交付bundle。
  实际红证人：合法debug member插入`nop`时旧EFI摘要改变；首个不合法尾部`nop`被member checker拒绝，未作成功build证据。
  绿证人：普通member、acceptance member、root布局三次实际重建，ELF/EFI/Kernel closure相等、bundle不同，恢复后摘要完全回基线。
  证据：`output/r5c-closure-evidence/red-valid-member.json`、`green-mutations.json`及对应build logs；GCC Debug，dirty tree。
  默认generic/integration构建、VT-d host 55/55组、Scaffold 502项（24 skipped）、GCC Release产物检查和正式missing/invalid/oversize/layout/alternate/VT-d smoke通过。
  generic embedded与integration独立fixture不消失；未验证真机、全编译器矩阵或统一test root，fresh-context复审由父context另派。

- 使用当前工作树的真实 ELF/EFI 做隔离 release 引用验证；不建立全闭包声明。
- **2026-10-01复审五项P2（均 `ACCEPTED`）处置**：
  1. bundle 最终 `root.bnd` 迁至 `BUNDLE_OBJ_DIR`，Make ESP、Scaffold role/config、namespace 与 snapshot 同步消费；
     `review-red-bundle.json` 记录 generic→device→generic 错取 device 旧产物，`review-green-bundle.json` 记录往返恢复。
  2. Kernel `.S.d` preprocessing 与 `.S.o.d` GAS depfile 成对校验/消费，NASM 使用实际 `-MD/-MT`；
     `review-assembly-header.log` 证明 preprocessing-only header 修改重装配，host `.S.d` 也恢复增量消费。
  3. 工具 provenance 补解释器、已载入模块及 GCC 查询得到的 cc1/collect2/lto1/lto-wrapper/as/ld/plugin 路径摘要；
     **仍 `PARTIAL`**：未证明 runtime shared-library、未执行的 dynamic import、非compiler shell/构建工具
     （包括实际trace中的`/bin/sh`、`find`、`sha256sum`、`cmp`、`git`）与完整构建execution全闭包，
     不称 actual-complete，也不以 object hash 替代工具 provenance。本 finding 尚不能关闭。
  4. `Makefile` 为真实入口，`mk/kernel.mk`/`mk/bundle-config.mk`/`mk/userspace.mk` 分属实际构建 owner；
     bundle-only flags 与成员排序真实修改/重建不改 Kernel ELF/EFI/closure；Kernel owner 修改改变 identity。
     Kernel C object 用 source-bound random seed 消除 GCC LTO object 随机摘要，未改变平台政策。
  5. snapshot 与 ProductionArtifactSet 明确引用独立 `kernel_closure`，归档 `kernel-closure.json` 并验证 ELF/EFI binding；
     隔离现产物 readback 与 missing/tampered/mismatch 三拒绝证人见 `review-witness-results.json`。
  证据统一在 `output/r5c-closure-evidence/review-*`；GCC Debug/Release dirty tree，默认generic/integration build、
  VT-d host 55/55、Scaffold/repository 定向复验；许可证Gate受未stage/新增文件限制，不代替 staged 验收。
  全R5c/DEV-007仍开放；generic embedded/integration fixture偏差、受限VT-d q35/IOTLB off/no passthrough政策不变。定向fresh复审`deleg_045bd0a8`确认P2-1/2/4/5在上述受限scope闭合、无新finding；
  P2-3保持`ACCEPTED`/`PARTIAL`，不是完整工具provenance验收。

- **工具provenance独立剩余登记（P2-3，`ACCEPTED`/`PARTIAL`）**：当前查询路径摘要不是实际完整execution闭包；
  `/bin/sh`、`find`、`sha256sum`、`cmp`、`git`及工具runtime library仍未覆盖，未执行dynamic import亦未证明。
  关闭门禁：在真实Kernel构建中逐项绑定实际执行工具与runtime输入，并由consumer校验缺失/篡改拒绝；
  必须先制造“仅更换实际shell/build工具或runtime输入、compiler driver不变”的红证人，再证明identity改变或拒绝，
  不能用object hash稳定或GCC查询冒充Clang实现。风险为工具实现变化未进入identity；本片不增加工具框架或宽trace。
  本次GCC/Clang Debug/Release实际`make -j2`重生成显式五类exclusion的manifest；Clang真实查询为driver/as/ld，
  没有强塞GCC cc1/plugin；四产物发布checker、Clang合法member `nop` mutation/恢复及missing/tampered/mismatch
  closure拒绝证人见`output/r5c-closure-evidence/final-verification.json`及`final-*-manifest.json`。
  专用Clang Release layout/invalid Gate在已确认q35/TCG受限环境实际PASS，layout-bad以真实非零guest退出/panic按预期FAIL；
  精确manifest/条件、同EFI摘要与命令见`final-gates.json`和`final-gate-clang-*-manifest.json`。
  真实Clang layout snapshot的独立artifact archive readback及missing/tampered/mismatch拒绝亦PASS；
  当前ReleaseTransaction production producer仍固定GCC，本次只验证共享archive reader，不冒充完整Clang release事务。
  Scaffold Python suite实际505项、24 skipped、OK；dirty tree不称clean milestone。
  R5c/DEV-007整体保持开放；generic启动政策与integration fixture本片未改，真机/完整工具闭包未验证。

- **2026-10-01 generic/device fail-closed cutover（维护者已授权；未宣称全DEV-007关闭）**：
  所有无已证明source隔离的production lane（generic、device-acceptance）在`production_init_bootstrap()`入口立即
  `production_init_fail("source-isolation", -ENOTSUP)`，早于`resource_domain_create_root`，不建立半成品root/process/thread，
  不伪root exit、不改报告。删除production embedded root链：`container.S`的`.production_init` incbin、`elf_image`
  （`include/kernel/elf_image.h`/`src/kernel/elf_image/`/`unittests/elf_image_test.c`）、`scripts/gen-root-image-layout.py`、
  generated布局头、linker `.production_init` KEEP、objcopy `-j .production_init`、`-DPRODUCTION_INIT_ELF`及`BIN_OBJS += PRODUCTION_INIT_BIN`；
  `root_image_binding.h`收敛为audit cookie（唯一消费者`production_init_launch`）。危害ELF反例保留在真实packer测试
  `tools/scaffold/tests/test_root_bundle_packer.py`；integration fixture与AP trampoline保留。全部production build profile
  （含故障注入）改交付独立`root-bundle` role并`make all root-bundle kernel-closure`；Kernel config只保留terminal personality与
  故障注入低两位（bundle-only config不再进Kernel identity）。
  证据：`output/r5c-generic-cutover-evidence/`（`red-baseline.json`、`green-mutations.json`）。
  GCC/Clang Debug/Release `production-generic`实际scaffold构建PASS；generic/device isolation拒绝Gate（`production-isolation-reject-smoke`、
  `-bundle-missing`、`-device-smoke`）PASS；`production-vtd-deny-all-smoke`、`root-bundle-missing`、`root-bundle-invalid`、
  `qemu-root-bootstrap`保持PASS；`make all QEMU_INTEGRATION_TEST=1`退出0。
  **已迁移profile**：`production-generic`、`production-generic-acceptance`、`production-device-acceptance`、
  `production-device-acceptance-completion`（artifact model：`production-init` role → `root-bundle` role）；`production-init-fail-smoke`、
  `production-kernel-fatal-smoke`及其release变体（launch故障注入迁到已支持VT-d隔离lane，实际PASS）；release步骤`production-ready-smoke`→
  `production-isolation-reject-smoke`、`production-device-smoke`→`production-isolation-reject-device-smoke`（步骤名显式写isolation-reject并改指isolation拒绝Gate）。
  **挂起/不可用（保留原范围，未改写成fatal假覆盖）**：`production-device-efi-ready-smoke`（既有静默挂起，device completion）；
  `production-com2-mismatch`（device lane completion挂起，未能在VT-d device lane验证，已从milestone移除）；
  `production-qmp-unknown`、`production-shipping-timeout`、`production-deadline-nmi`及其release变体（原场景要求generic/device
  completion或timeout/NMI，completion已不存在；从milestone移除，profile保留原expectation）。以上挂起profile已在`scaffold.toml`就地
  挂起注释（明确运行阻断原因、保留原expectation、不按名读作支持），不再只靠状态文档标记。
  **未关闭/未验证**：integration仍使用独立embedded fixture（其外置root的隔离lane与completion owner另行裁定，本slice不开）；
  工具provenance仍`PARTIAL`；未验证真机与完整编译器矩阵产物检查；device-acceptance completion静默挂起未定位；
  `check-active-device-integration-artifacts`（`scripts/check-active-device-integration-artifacts.py:15`要求符号`integration_test_case_active_com2_revoke`）
  **本来即红**（非本slice引入）：该符号只出现在checker自身，未在任何source/header定义；祖先`3ebba72`（移除已被case表接管的案例共享声明头）
  删除了`include/integration/tests/cases.h`，符号随案例表接管一并消失。本slice未改该checker，登记`DEFERRED`，不影响本片声明。
  `check repository`在未staged的dirty tree上17/18（仅`check-license-inventory`未staged所致）。
  需要fresh-context复审并裁定device completion owner与integration外置root。
  **复审F1-F4最小修复（待fresh复审）**：F1 release步骤名显式改`isolation-reject`（见上，避免按名把PASS读成“生产ready并启动root”）；
  F2 删除`mk/kernel.mk`的`-I$(abspath $(OBJ_DIR))`C侧生成头seam与`tools/scaffold/checkers.py`的`generated/`允许面
  （全树已无C侧`<generated/...>`消费者，NASM syscall编号`.inc`走自己的`-I`保留）；F3 在`scaffold.toml`就地挂起注释
  qmp-unknown/shipping-timeout/deadline-nmi/com2及其release变体（保留原expectation、不改成fatal；现catalog不表达运行时阻断故仅精确注释）；
  F4 `tools/scaffold/tests/test_release.py`的`test_archived_artifact_set_rejects_noncanonical_member_path`fixture把退役`production-init`
  角色改`root-bundle`，保留EFI非规范路径检查本意并做修错会红证人。**informational**：`check-efi-reproducible.sh`第5个实参无消费者，
  已从`tools/scaffold/artifact_validation.py`调用点最小删除。证据：`output/r5c-generic-cutover-evidence/review-*`。
  **登记DEFERRED（预存，不阻本片）**：F5 `[release.milestone]`现有5个`production-artifacts`步骤（含`production-vtd-deny-all-artifacts`），
  而`tools/scaffold/release.py`的`_write_milestone_receipt`只接受4个artifact set（generic / generic-acceptance / device-acceptance /
  device-acceptance-completion），vtd-deny-all未纳入receipt；该冲突在`git HEAD`已存在（`git show HEAD:scaffold.toml`第77-83行与
  `git show HEAD:tools/scaffold/release.py`的4项`required`集合），非本slice引入，未修。F6 见上`check-active-device-integration-artifacts`。

- 产出：删除root的`.incbin`、`generated/root_image_layout.h`等root派生Kernel输入，以及root/member对Kernel的configuration/link反向影响。
- 门禁（**由红转绿**）："改一个成员源文件不改变Kernel artifact identity"的repository反例 ——
  今天为红并已实测（改debug成员一条`nop`，`zero.efi`的hash随之改变），完成后必须不再发生；还须改变root布局及acceptance成员，
  检查Kernel字节与closure输入均不变，不能只证明某一个member不改变hash。
- 依赖：R5b真实外置路径可用；风险是只删payload却留下生成布局或variant选择的隐性依赖。
- 关闭后同步更新`doc/status/current.md`的`DEV-007`状态。

- **历史只读调查（2026-10-01；当时未实施cutover，当前VT-d处置见上方）**：当前依赖不是只剩一条`.incbin`。
  `container.S:40-46`在所有非integration构建嵌入root ELF，VT-d外置lane也不例外；linker的`.production_init`为KEEP，
  Make objcopy仍复制该section。`mk/userspace.mk:93-101`无条件生成布局并作为production/host Kernel TU前置；
  `production_init.c`非integration无条件include生成头，generic分支还执行ELF验证与embedded copy。
  `root_image_binding.h`布局常量在generic仍是真实消费者，audit cookie在所有launch路径仍用，不能整头盲删。
  Make的全局CFLAGS/OBJ_VARIANT/CONFIG_STAMP混入root选择、userspace flags、profile与注入mask；
  `libzero.so`前置含production flat binary，`SCAFFOLD_BUILD_SOURCE_INPUTS/DEPENDENCY_RECORDS`混入root/member/service。
  Scaffold BuildResult的`source_license_closure`是混合build-input license diagnostic，不是独立Kernel Closure Manifest；
  全仓repository identity/profile identity可继续用于重现，但不能冒充Kernel closure identity。
  Production BuildResult仍登记`production-init` flat role，release snapshot/archive与release-artifact checker依赖它；
  `scripts/check-release-artifacts.py:185-230`甚至要求production恰有一个embedded section并抽取校验，
  `scripts/check-efi-reproducible.sh:14`也复制该section，必须与Make转换列表成对迁移，不能保留相反的验收合同。
  integration则在`container.S:13-39`嵌入ring3 fixture、broker/supervisor，main仍走`integration_test_run()`，另交付TEST.MF/RING3.BIN。
  不应为删除production root而一并删除AP trampoline（Kernel-owned）或破坏仍有消费者的integration fixture。
- **历史最小路径（当时建议；VT-d部分现已授权实施，generic/integration未迁移）**：先拆Kernel与bundle的构建owner/变量、config stamp、正向source/generated/link输入及
  identity记录，使bundle build/check/role归外部artifact-set；保留共同public ABI依赖和Kernel实际terminal personality，
  将device-acceptance/root选择/用户态注入选项与Kernel机制参数分开，而非机械删除所有宏。
  在已经支持的受限VT-d lane切断embedded section、ELF/layout前置与include，cookie保留为Kernel bootstrap关联值；
  配对迁移objcopy/link、checker、Scaffold snapshot/ESP及production发布消费者，不能仅删role令发布缺bundle。
  验收需实际重建后分别变root布局、普通member及acceptance成员，核对Kernel ELF/EFI逐字节与
  Kernel source/include/generated/config/link/tool closure identity均不变，bundle identity必须变化；同时重跑定向启动/拒绝门禁。
  现有“同EFI换runtime fixture”只证明runtime输入可换，不能替代这个build mutation证人。
- **历史冲突（generic/device已裁定并实施fail closed，不再待裁）**：当时generic `VTD_DENY_ALL_ACTIVATION=0`靠embedded root可启动，
  但KARCH-012禁止embedded fallback，且外置source契约要求DMA不可写；直接换外置会缺隔离证明，强制VT-d会收缩平台支持。
  建议先做不改变支持政策的build-owner拆分，再决定是否允许generic暂时明确fail closed/不支持root启动，或为其提供实际可证明的
  source隔离前提；AI不代定移除generic、全平台强制VT-d或新的硬件合同。保留generic embedded只能是登记偏差，不能据此关闭全R5c。
  第二个范围裁定是“先关闭受限production闭包，integration userspace test迁移后续”是否可作为分段交付；
  当前integration embedded fixture/test入口与已确认统一root模型仍冲突，production切片完成不等于统一production/test或全DEV-007闭合。
  若保持分段，需明确尚存偏差，不以legacy integration snapshot要求反向污染production closure；不重建旧认证链。

**顺带收敛**

- 格式判据归描述生产者已确认，随R5b迁移；不再要求Kernel支持ELF，不将root布局常量留作fallback。
- R4（`native_image`退休）降级为userspace清理：`user/service/core/native_image.c`、
  `include/zero/experimental/native_image.h`、两处手写wire头、ABI登记（`doc/abi/lifecycle.md:198/:205`、
  `doc/abi/experimental/native-image.md`）；时机由init侧决定，不再是内核侧步骤。

**欠的治理动作 / 待裁项**

- 对本次KARCH-007/012与roadmap同步修订做fresh-context复审；该复审不能把已明确不要求的认证链重新作为blocker。
  首轮finding处置：调试披露、测试/Gate、服务/storage旧启动链、main-thread终结、输出失败与报告候选七类均`ACCEPTED`，
  已同步对应owner文档；测试/工程部分finding与复审期间已完成修改重叠，按`DUPLICATE`合并，不恢复认证链。
  定向复审已完成：首轮主要语义冲突已解除；披露profile与审计必经认证链两项残留均`ACCEPTED`并定向修正。
  `AGENTS.md`同步仍被保护文件授权超时阻止，不能把它的旧摘要当作当前架构裁定。
- R5a冻结已完成：locator/schema、段数/字节/页预算、authority请求边界与失败类别由`root-bundle-index.md`拥有。
  摘要仅作证据绑定，不是认证前置；更改已确认边界仍需维护者裁定。
- 已挂起不推进：`production-device-efi-ready-smoke` 的静默挂起（见上文"已知红 Gate"，随production_init退休消失）。

### 不做清单（显式排除，以免反复议）

- **不做：签名 / keyring / generation 的完整 anti-rollback。** 理由：`doc/roadmap/storage-manifest-bootstrap.md`
  已写它"等待 Secure Boot/TPM 或等价外部不可回滚状态"；现在落地是给尚未存在的 key 分发故事建机制。
  进入条件：出现真实的 key 分发与 rollback 需求。
- **不做：强制首验证器、外层authenticated root policy与后续verified launch签发链。**
  理由：KARCH-007/012不要求这些机制，不是"暂时没实现"；root是否验证成员由其自行决定。
  重新进入条件：出现真实需求并明确修订职责，不以"完整实现"为由恢复旧前置。
- **Kernel不做：Root Bundle的member policy、依赖解析、service选择。** 理由：KARCH-012将其交给root自行处理，不要求首验证器。
- **本轮Root迁移不做：device / storage / VFS / driver bundle。** 这是当时切片的范围排除，不是项目永久不做；
  长期阶段由各专题roadmap拥有，当前不将其复制成执行队列。
- **不做：`include/service/**` 的搬迁。** 理由：已登记为 service public contract
  （`doc/abi/lifecycle.md:199-204`），有既定的"迁入 component-owned SDK"计划且要求许可证审计先行；
  抢跑会让两侧都失去 owner。
- **Kernel不做：ELF成员装载器。** Kernel不规定binfmt，成员由root处理；R5同时将首个映像的格式判据移到描述生产者。
- **不做：为 playground 等 lane 保留绕过 gate 的 root 映像通道。** 理由：`mk/userspace.mk:42` 当前刻意
  不过 gate —— 那正是 R2 要收敛的旁路。

历史顺序：R5a → R5b → R5c；R5a及受限R5b已完成，全R5c未闭合。R4由userspace真实消费者迁移决定，不作为Kernel外置启动前置。
历史进入条件中的R5a字段确认已完成；ownership、source不可变性、映射或authority安全无法证明时拒绝启动的要求仍有效。
任何一条要动"不做清单"里的项，先写明真实需求与职责变更理由。

## Device Graph与Firmware Provider

进入条件：不得扩展遗留`device_t`、`driver_t`、`bus_t`或新增kernel builtin driver；每批保持当前boot-static行为和公共契约不变。

- 关闭`DEV-002`：`src/kernel/device_graph/`的core/pci/firmware/catalog/validate拆分已完成，core与provider已在**编译期**分离：
  `device_graph_facet_t`取代了内嵌的`pci_function_fact_t`，投影的PCI字段迁至`device_graph_pci_projection_t`，
  provider入口迁至`device_graph_pci.h`/`device_graph_firmware.h`（`device_graph.h`不再include任何provider头），
  私有头拆成core侧`internal.h`与provider侧`pci_internal.h`，core的通用登记入口`device_graph_add_entity`接手entity创建，
  `device_graph_add_pci`降为"构造facet + 调用通用入口"的adapter。
  判据可机检：`core.c`的`.d`依赖零provider头；`device_graph.h`的函数签名零provider类型。
  剩余：relation侧的provider-neutral化（`reconcile_pci`仍直接写`DEVICE_GRAPH_REL_BUS_PARENT`），以及owned typed fact
  storage的完整形态（含`firmware_attachment_t`的typed attachment化，与DEV-001相关）。
- 关闭`DEV-001`：修复uACPI过渡实现的mapping、OpRegion、SCI/GPE/Notify和S5失败边界，随后将完整uACPI迁入userspace
  `firmware_service`；kernel只保留boot-critical typed facts、SCI/PM机制和scoped OpRegion broker。
- 实现provider identity、provider-local key、immutable evidence和typed attachment；ACPI pointer、DT offset/phandle和UEFI handle不得进入
  通用entity或形成跨provider union。
- 建立bus facet和显式reconciliation transaction；未匹配PCI evidence保持unresolved，不能静默降级为platform device。
- 关闭`DEV-004`：从operational graph生成受权Catalog projection并冻结replacement claim ABI，不维护第二份authority database；
  property/record namespace必须可扩展而不修改core固定allowlist；同步迁移全部consumer并删除旧workflow对象。
- 冻结并实现通用`INTERRUPT_EVENT`：non-wrapping sequence、persistent delivery、coalesced/overflow、Waitset source、exact ACK、
  verified mask/rearm和owner-death revoke。
- 在graph identity、generation、resource ownership和requester reconciliation闭合前，不开放userspace DMA authority或driver bootstrap。

## VT-d Stage 1B

当前Stage 1A只证明无fault deny-all activation及失败矩阵。Stage 1B必须完成：

- 稳定读取并drain `FSTS/FRI/PPF/PFO`，保持fault record persist-before-ack。
- 证明`FECTL.IP`、APIC pending/in-service和final drain达到quiet，所有等待均有明确timeout和commit后fail-stop策略。
- 冻结独立fault epoch identity和handoff线性化点，并用QEMU 9.2.1双epochfault-delivery acceptance验证late record不会误归属，
  新fault不会在unmask、drain或terminal窗口丢失；该结果不等于真机VT-d/IRQ验证。
- 将overflow、drain failure和commit后hardware uncertainty绑定现有activation authority、receipt及sticky fatal/quarantine终态。

停止条件：Stage 1B闭合前继续禁止AHCI requester attach、DMA/pin/IOVA、allowing domain和userspace DMA claim。

## Scaffold与供应链

- Archive transform、Python/toolenv、Clang toolchain和Git materialization的Prepare integration仍未授权；任何真实consumer必须分别重新提案。
- uACPI、musl、nanoprintf或其他第三方consumer在新增/升级并准备作出`source-derived`、reproducibility或正式KARCH-012 release claim前，才分别建立与其artifact、
  源码取得、许可证和验证owner匹配的typed receipt/checker；不得直接套用OVMF schema。许可证lane只要求exact来源、license/NOTICE、patch、分发限制和逐path inventory，
  不要求先建立逐组件receipt framework或通用receipt schema。
- 完整绑定BuildResult、RunSpec、ArtifactSet、oracle和receipt identity；同一profile的compiler/mode结果不得通过latest convenience文件错误复用。
- 先确认统一transaction result schema，再迁移BuildResult的`conditions/evidence/identity`和typed `ERROR/TIMEOUT`；确认前保持
  `scaffold.build-result.v1`事实描述，不让文档提前宣称已实现。
- 继续将QEMU stdout/stderr、serial、QMP和events拆成typed channels；QEMU/Make子进程和剩余runner owner迁入Scaffold `DebugSession`。
- 结构化argv取代Build路径中的`sh -c`；所有运行默认值只来自TOML ProfileCatalog，ambient environment不得静默补值。
- 真实ATA target出现前不重建AHCI injection Gate；届时使用named injection和DebugSpec，不恢复旧数字mask。

## 后续阶段

- **Kernel终结语义与关机边界**（本片已实现，完整覆盖仍未闭合）：见KARCH-012与`doc/roadmap/boot-environment.md`的
  `## 内核终结语义与关机边界候选契约`。它规定三件事：root退出导致**终结**（不是启动失败）；Kernel**不判断**root退出的
  成功与否，只提交事实加root自述的终止报告（报告机制的唯一owner仍是`doc/roadmap/observability.md`的`## Termination Report`）；
  **关机不属于Kernel**——它是持有ACPI电源管理资源的userspace服务的事，Kernel只负责资源授权。报告字段协议尚未确认，不抢跑实现。
  已裁定（同日）：触发点=root的**main thread**终止，而main thread=**Kernel为这个target创建的那个线程**（不需外层指定，
  也不新增外层契约）；非main线程的退出不影响进程（POSIX式，且今天实现已经如此）；"终结资格"不随任何authority转交。
  最新已认可动作=actual main EXITED、本地IF=0直接fail-stop、现NMI IPI有界attempt stop、最小事实输出、本地halt；
  传播期间允许remote操作，不加admission封口，不逐thread EXITED/cleanup/reap，不保证全部CPU响应；不建后代级联机制。
  全机停止只凭独立availability/delivery/ACK/coverage证明；不得当作DMA/effect回收证明。最小事实信封编码已确认并接线，
  root自述/Termination Report对象的字段契约仍未确认且不激活；两者不能混写为整个终态wire未定。
  后续启动由resource-domain等capability right表达，不要求专用launch authorization；载体capability可转交，但不转移终结资格。
- 未激活的storage/runtime长期路线仅链接`doc/roadmap/storage-runtime-mainline.md`，不在本TODO重复展开阶段列表。
- 当前只在前置条件满足时，由本TODO登记一个已激活阶段及其关闭动作；未激活的长期阶段不是当前执行清单。Service topology和bootstrap
  bundle职责分别见`doc/roadmap/services.md`与`doc/roadmap/storage-manifest-bootstrap.md`。

## Root main-thread终态最小切片：已完成，fresh定向复审闭合

精确编码已经确认并接线；`root_main_start`同READY提交binding，实际EXITED短路保持IF=0，
仅导出envelope/boot/唯一scalar primary，不执行普通cleanup/reap。Termination Report object仍独立PROPOSED。

`deleg_91f8fbd4`处置：
- **ACCEPTED — 非main真实process-wide来源丢失**：绑定root的process exit/terminate/fault在`sched_lock`首次冻结，
  不依赖caller，首次user-return COMMIT fault同入口；RUNNING main不由请求提前claim。Host执行真实DYING/primary producer，
  反例见`/tmp/root-nonmain-red.log`；public ABI fixture增加`nonmain-process-exit`，不人工伪造target primary。
- **ACCEPTED — isolation拒绝被init-fail截断**：独立`isolation-reject` outcome，精确匹配source-isolation/-95，
  runner/capture/profile/test成对迁移；其他panic、前缀错误码及合法root终态不能通过。
- **ACCEPTED — 旧VT-d诊断Gate不兼容最小信封**：`production-vtd-deny-all-smoke`及release派生明确挂起，
  从active milestone移除；原ring/sidecar/messages conditions保留，不削弱同名命题，不新增披露路径。
- **ACCEPTED — canonical词法过宽**：仅termination原始物理行和root schema强制单ASCII space，
  拒绝TAB/双空格/VT/NBSP；LF/CRLF合法，其他kind维持旧行为。行为RED见`/tmp/root-canonical-red.log`。
- **REJECTED — 显式main PROCESS_EXIT必须补primary**：未提交DYING时primary真实不存在，合法absent；
  不造scalar primary、不恢复普通process封口/drain/cleanup，main source/status已独立冻结。

**关闭结论**：`deleg_69cec2e2` fresh定向复审核实上述四项`ACCEPTED`修复及新增section selector，无新增阻断；
父context采纳，仅关闭本最小切片及其复审。显式main PROCESS_EXIT补primary维持`REJECTED`，不提升为整体R4/R5c、
integration统一、full-stop、业务验收或clean milestone完成，也不自动授权下一架构步骤。
证据归`output/root-terminal-review-fix-evidence/manifest.json`：验证前mixed tree identity为
`7ec01e70b5f6587ef11d41d13e9b2b54dc1c207eeed39b4ccbce746adde528c9`，绑定真实验证树，不把整树差异归为本片。
归档23项source hash匹配；fresh重新核读8次run/8个profile的serial、dump、receipt及identity一致。
真实nonmain PROCESS_EXIT在单CPU/SMP2均报告main process-exit/42、primary normal/42；bare main退出status为NA且primary absent。
Fresh实际执行Python 92项OK、selector 14项及diff检查通过；既有host 55/55、矩阵4/4、Python 520项OK（skip 24）、
repository 17/18（dirty index）仅作为此前验证，不冒充本次重跑。本次随后仅修改current/current_todo，tree identity因此改变；
归档hash保持原值，不重跑归档或扩大测试。当前仅事实判据可PASS，coverage unknown时全机stop validator仍ERROR。
未覆盖仍保留：fault/terminate逐项target注入、remote blocked/wait callback、start引用失败各窗口、NMI丢失/ICR失败、
其他fatal抢owner、真机DMA/effect；完整工具closure仍`PARTIAL`，既有milestone 4/5依赖问题不在本片扩大修复。
不声称全CPU静止、reap或关机；root自述/Termination Report memory object仍为后续PROPOSED，不在本片实施。
