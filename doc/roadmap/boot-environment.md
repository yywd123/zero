# Boot Environment分层与后续路线

状态：`CONFIRMED`

确认范围：长期Boot Environment职责及KARCH-007/008同步规则。明确标为`PROPOSED`的Paging/PAT与Framebuffer章节不在确认范围内。

当前状态机、provider边界和已知限制见`doc/implementation/boot-environment.md`；当前偏差与验证结果见`doc/status/current.md`，发布证据边界见
`doc/gates/boot-firmware.md`。历史重构输入见`doc/archive/boot-environment-migration.md`，不得作为当前事实源。

## 确认边界

- Boot environment只拥有provider-neutral的有类型范围、owner、addressability、cache class、firmware lifecycle、resource ledger和不可逆
  handoff transaction；它不是根策略、构件目录、service locator、device graph、driver registry或丰富配置语言。
- Query authority只在同步consumer callback的动态作用域内有效；consumer必须在成功返回前把长期需要的事实导入自身owner，不得保存
  provider-private pointer、protocol handle或过期query context。
- Firmware departure前必须seal allocation并冻结最终memory-map所依赖的boot-owned ledger；`boot_env_finalize()`成功后query关闭、firmware
  exit、最终memory facts和ownership handoff均不可回退。
- Boot environment只交付immutable firmware-table snapshot、启动关键typed facts和有界opaque candidate。完整ACPI/AML、device matching、
  manifest/signature policy、service selection及driver lifecycle属于认证userspace service。
- 首验证器identity和固定launch description由已认证外层精确绑定；待验证bundle只能作为bounded、R-only、non-executable sealed candidate
  交接。Kernel不从candidate解析入口、重定位、依赖或丰富签名策略。
- 当前接口、实现、偏差和Gate证据分别由公共header、`doc/implementation/boot-environment.md`、`doc/status/current.md`和
  `doc/gates/boot-firmware.md`拥有；roadmap不记录文件布局、容量、当前完成度或执行TODO。

## KARCH-012 Root Bundle同步规则

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-26 KARCH-012 FINAL CONFIRMATION`

- Production、integration、debug和recovery使用同一Root Bundle envelope与transport contract；共同格式不表示共同成员、authority、mode或
  artifact identity。
- Boot environment只交付opaque、bounded、R-only、non-executable sealed Root Bundle view，并验证extent、ownership、addressability和seal；
  不读取member、role、dependency、test plan、manifest policy或capability plan。
- 首验证器是Root Bundle丰富语义的第一个解释者。`init`、`system_manager`、service、driver、provider和test dispatcher均在首验证器后通过
  verified launch authorization启动，不进入Kernel closure或embedded fallback。
- 精确Kernel closure与外部component/Root Bundle identity分别记录；外部内容变化不得反向选择或改变Kernel source、generated input、configuration、
  link member或artifact语义。

## Early Page-Table Entry Import候选契约

状态：`PROPOSED; MAINTAINER CONFIRMATION REQUIRED BEFORE IMPLEMENTATION`

当前`paging_entry_phys_addr()`只验证地址部分，不能承担firmware page-table entry的完整安全导入。Pre-Pivot候选限定为四级分页
（`CR4.LA57=0`）、`EFER.NXE=1`、`MAXPHYADDR=32..52`，并按已验证的`PDPE1GB`能力接受1 GiB leaf。Machine probe还必须通过
architecture-specific CPUID/MSR证明page-table memory-encryption C-bit和key-ID语义未启用；无法证明时该boot environment不受支持：

- Walker跳过`P=0` entry，不解释其中software data；任一`P=1` entry超出Zero支持子集时整体失败。
- 以level-aware decoder替换`alignment + large_leaf`参数。Decoder按PML4/PUD/PMD/PTE及leaf/non-leaf唯一解释地址、`PS`、PAT位置和
  reserved mask；成功只返回physical base、leaf种类和cache selector。
- Present entry中的architecture reserved位一律拒绝，包括超`MAXPHYADDR`地址位、large-leaf alignment reserved位、PML4 bit 7、未验证
  `PDPE1GB`时的PUD `PS`及bits 59..62的unsupported protection-key语义。
- Bits 9..11作为firmware software-available位允许但丢弃；当前模式明确ignored的bits 52..58及non-leaf bit 6/8允许但丢弃，不继承其
  ownership或software identity。
- PTE bit 7是4 KiB PAT，2 MiB/1 GiB leaf bit 12是large PAT。Canonical helper按
  `selector = PWT | (PCD << 1) | (PAT << 2)`跨leaf size解码和重编码；early projection与runtime split共用该helper。
- Runtime `2 MiB -> 4 KiB`及`1 GiB -> 2 MiB -> 4 KiB`split发布后，全部child必须与原leaf保持continuous physical mapping、
  `RW/US/NX/A/D/G`及cache selector等价；新non-leaf不得继承原leaf `PWT/PCD/PAT`。
- 所有split allocation failure必须发生在publication前，保持原entry逐位不变、释放owned page且不产生部分TLB effect。1 GiB两阶段split
  必须在private pages中完整构造后一次发布。
- 多页`paging_direct_map_set_uc()`采用prepare/commit。Plan只保存physical range、expected raw entry/level/attributes及owned private pages；
  commit在paging serialization domain内从canonical root重新walk并精确revalidate后才首次发布。
- Pre-Pivot只允许higher-half direct map及可选bootstrap identity alias仍以cacheable方式到达目标range；发现其他cacheable alias时拒绝。
  每个alias path最多需要4个page-table page，总预算最多8页；overflow、allocation或revalidation失败产生零visible effect。
- 第一次page-table publish后不再执行可失败步骤。全部started CPU必须完成pre-change cache rendezvous、alias转换、TLB invalidation及ACK后才
  发布成功；无法证明hardware postcondition时只能fail-stop。
- EFI在projection前验证`IA32_PAT == X86_PAT_STANDARD`，切换CR3后kernel只复核、不重写。

确认前必须完成Intel/AMD公开架构依据复核及fresh-context审查。最低反例覆盖memory-encryption/key-ID未知、各level reserved/ignored/software
位、`MAXPHYADDR=48/52`、`PDPE1GB`缺失、`P=0`非零entry、selector 0..7全部leaf-size转换、全部split allocation failure、多页UC
allocation/revalidation/alias/cache/TLB failure、容量512/513及membership coalescing。Host seam只能调用production decoder/selector/split逻辑。

## Future Raw Framebuffer交接

状态：`PROPOSED`

- Boot framebuffer可以作为optional provider-neutral artifact交接，为无显卡driver时的fallback输出提供linear scanout surface；它不预先固定
  display manager、driver binding或正式display provider对象模型。
- Artifact只包含exact physical byte extent、width/height、pitch、pixel format/channel mask和cache preference；不得包含PCI identity、BAR
  index、connector、EDID、mode-setting authority、runtime owner或firmware protocol pointer。
- Exact byte extent与page-aligned mapping/protection extent必须分开记录，并验证全部乘加、pitch、mask、physical range及cache alias。
- Runtime consumer必须通过normal physical-resource和mapping authority保护extent与cache class；framebuffer不是普通RAM，不进入buddy。
- 后续display driver只能通过已验证resource containment、generation、lease和cache compatibility接管；BAR包含关系或device path只能作为hint，
  不能证明ownership。
- 该候选不预留无producer enum，不进入x86/UEFI hard-required profile；首个fallback consumer与首个接管driver共同证明最小ABI后再实施。

## KARCH-007同步规则

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- 外部来源认证一个immutable root-policy descriptor tuple；kernel constructor在同一线性化点选出唯一tuple和boot instance，冲突或无法
  normalize时不发布root-policy domain。
- 首验证器使用外层绑定的固定prelinked ABI或完整launch description，不能从待验证包读取entry、relocation或layout。
- `boot_env_finalize()`后的firmware exit、final memory map、ownership和query closure不可回退；失败只能safe stop、等待预认证恢复或进入
  system terminal state。
- 普通command line只允许non-secret、non-security whitelist selection；安全模式必须由认证root descriptor绑定。

## KARCH-008同步规则

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- Boot environment不运行完整ACPI/DT provider，不拥有device graph或driver。
- `firmware_service`以新provider source/incarnation解释完整namespace、method、Notify/GPE及dynamic relation；native pointer/handle只存在于
  provider-private attachment。
- 已复制并由kernel接纳的immutable facts可在provider death后保留；依赖在线method的operation立即stale。Provider replacement不等于
  physical remove，只有存在/resource/security fact变化或online dependency是claim prerequisite时才撤销受影响claim。
