# Root Bundle启动索引候选

状态：`CONFIRMED`（2026-10-01维护者确认）；仅覆盖本文首切片，不建立稳定ABI。

本文是R5a的字段级owner，后半部分记录R5b分段实现与受限验收。上层边界见`../architecture/root-bundle-and-kernel-closure.md`；
执行顺序仍由`../status/current_todo.md`的R5a/R5b/R5c拥有。本文不建立稳定ABI，不新增认证、成员目录或服务协议。

## 要解决的问题与实际路径（R5a确认前的历史基线）

当前R5c受限构建切片：`VTD_DENY_ALL_ACTIVATION=1`且非integration时，root与member使用`output/bundle/`及独立config；
Kernel只依赖自身source/depfile输入、机制配置、AP trampoline和link成员。`make kernel-closure`由`scripts/kernel-closure.py`
生成独立记录，BuildResult引用；bundle的content identity仍是实际`root.bnd`摘要，System ArtifactSet只组合引用这些产物。
`Makefile`实际入口包含`mk/kernel.mk`；bundle专有配置/成员选择归`mk/bundle-config.mk`，配方归`mk/userspace.mk`。
汇编preprocessing/GAS depfile成对纳入记录，NASM用实际`-MD/-MT`；release归档独立closure并验证ELF/EFI摘要绑定。
工具记录含实际producer解释器/已载入模块与compiler查询的实现路径，但coverage仍为`PARTIAL`，不构成完整工具闭包证明。
普通member、acceptance member与root布局实际build mutation证据见`output/r5c-closure-evidence/green-mutations.json`。
全部production lane已删除embedded root与root派生generated布局输入；`EXTERNAL_ROOT=1`的production构建（隔离lane及`production-unisolated`未隔离lane）经LoadFile2捕获bundle，并在source import时按模式处理：隔离模式要求VT-d deny-all ACTIVE，未隔离模式显式登记受信TCB DMA路径（KARCH-015）后继续；`EXTERNAL_ROOT=0`的generic/device-acceptance无external root交付路径，仍在bootstrap入口fail closed（`TE`前提从`TE`起只覆盖设备DMA这一路，范围见`vtd-deny-all-activation.md`）。integration fixture保留为未迁移偏差（DEV-015），不宣称全DEV-007闭合。
generic cutover复审F1-F4已做最小修复（release步骤名显式isolation-reject、删除C侧`-I$(OBJ_DIR)`/`generated/`允许面seam、`scaffold.toml`就地挂起注释、`test_release.py`fixture退役角色改`root-bundle`），待fresh复审；F5（milestone 5个artifact set vs receipt只收4个）登记`DEFERRED`，证据`output/r5c-generic-cutover-evidence/review-*`；F6（`check-active-device-integration-artifacts`要求已删除符号`integration_test_case_active_com2_revoke`）已于2026-12-06关闭——device-acceptance lane退役后该脚本与它的调用点、`qemu-active-device` debug spec、`catalog.py`里`active-device-only`的映射一起删除。
定向fresh复审`deleg_045bd0a8`确认R5c P2-1/2/4/5受限闭合；P2-3仍`ACCEPTED`/`PARTIAL`。
当前manifest显式排除runtime library、未执行dynamic import、compiler subprocess trace、非compiler shell/build工具与完整build执行观测；
GCC/Clang Debug/Release定向重生成与Clang合法member mutation/恢复证据归`output/r5c-closure-evidence/final-*`。

R5a确认前的历史基线（不表示当前实现）：Kernel曾消费root ELF生成的布局头并嵌入映像；该embedded/generated链现已删除，Kernel只独立校验外部sealed source。
EFI已有`efi_capture_fixed_file()`有界读取，但位于`QEMU_INTEGRATION_TEST`内。
`boot_env_runtime_payload_view()`只允许BUILDING阶段，而当前root在`boot_env_finalize()`之后创建；不能晚读这个accessor。

本候选把基本映射索引放在bundle开头。Kernel读取固定前缀和有界段表，其余字节只作为opaque source交给root。
首个生产者可解释ELF并生成段表，但Kernel不解析ELF。其他生产者可以使用不同binfmt。

## Locator与编码候选

EFI从本次启动EFI image所在volume读取`\EFI\ZERO\ROOT.BND`，不扫描其他volume或猜测备用文件。
固定路径是当前transport约定，不进入root布局或member identity；替换该文件即可选择另一个bundle，无需重编Kernel。
不新增命令行路径parser。其他provider将来必须交付同形physical view，不增加backend框架。

Bundle offset 0为唯一索引位置；既有experimental wire风格为显式小端、逐字段读取，不依赖C结构padding。
不采用ustar目录定位：Kernel无需遍历目录，root可在索引之后自行放置ustar或任意格式。不是两套容器parser。
所有未列出的字段、flag和尾部索引扩展均拒绝；index长度必须精确等于header与段表长度，bundle其余部分不作结构验证。

Header候选为80 bytes：

| offset | bytes | 字段及含义 |
|---|---|---|
| 0 | 16 | ASCII `ZEROBOOTINDEXEXP`，恰好16 bytes、不含NUL，experimental schema标识，不是顺序版本 |
| 16 | 4 | `index_bytes`，80 + 40 × segment_count |
| 20 | 4 | `segment_count` |
| 24 | 8 | `bundle_bytes`，必须等于provider实际读取长度 |
| 32 | 8 | `entry`，初始instruction pointer |
| 40 | 8 | `stack_base`，Kernel创建的RW/NX stack起点 |
| 48 | 8 | `stack_bytes`，stack映射字节数 |
| 56 | 8 | `bootstrap_address`，Kernel创建的R/NX bootstrap页地址 |
| 64 | 8 | `bundle_address`，opaque source的R/NX用户映射起点 |
| 72 | 8 | `reserved0`，必须0 |

不携带业务`audit_cookie`；Kernel沿用本次bootstrap的关联值，该值不授予authority，root业务标记放opaque内容。

每个段记录40 bytes，按header后的顺序排列：`source_offset:u64`、`file_bytes:u64`、`virtual_address:u64`、
`memory_bytes:u64`、`protection:u32`、`reserved:u32`。保护使用本候选的R=4、W=2、X=1，仅接受R、RW、RX。
这些数值沿用已有段表表示，不表示Kernel仍解析ELF。段记录reserved必须0。
Source offset相对完整bundle；root映像不另设强制格式或成员名。

Schema发生破坏性变化时同步替换所有生产者/消费者与缓存，并登记精确contract identity，不滚动v1/v2。
上述magic仅为识别候选字节布局，正式experimental identity登记仍是实现前门禁。

## 预算与完整拒绝规则

预算只剩结构性约束：段数1..8；索引最多400 bytes；stack为1..32个4 KiB页；bootstrap为1个4 KiB页。

**bundle 与 root 映像没有字节上限**（2026-12-06 删除 `ROOT_BUNDLE_MAX_BYTES` /
`ROOT_BUNDLE_IMAGE_MAX_BYTES`）。原先那两个数（512 KiB、128 KiB）没有任何机制撑着：它们既不
保护 RAM（段对象在 create 时就按页记入配额，超了就是 `-EDQUOT`/`-ENOMEM`），也不保护地址空间
（每个区间都要过用户窗口检查），更不保护信任（能改 bundle 的人就是启动权持有者）。实际留下的界
全部是从物理事实推出来的：

- bundle 字节数必须与索引自报的 `bundle_bytes` 相等，且等于来源对象的 `size` 与页数；
- 每个区间（stack / bootstrap / bundle / 各段）页对齐、无溢出、在用户窗口内、互不重叠；
- EFI 取字节时不再传上限：界是 LoadFile2 报出的文件大小，以及随后按该大小分配页是否成功。

代价是启动期能读多大的 bundle 取决于机器内存与那块盘，而不是内核里的常数——这正是想要的形状：
模块的体量由"能不能装进物理内存"和"读它要多久"决定，由 IO 记账去观察，不该由常数先砍一刀。

Kernel先在局部plan验证全部内容，再分配root执行映像：

- Provider非空tuple完整，page base对齐，page_count等于ceil(bundle_bytes / 4096)，完整页范围可达、无溢出，
  ledger不与Kernel、固件facts、command line或其他resource重叠。长度0、短读、超限与索引长度不符均拒绝。
- 索引与所有字段读取必须在实际长度内，先检查再乘加；用减法或checked arithmetic判定范围，不接受wraparound。
- 每段`memory_bytes > 0`且`file_bytes <= memory_bytes`；`file_bytes == 0`允许纯零初始化段。
  非空source范围位于`[index_bytes, bundle_bytes)`；允许不同段读取相同source字节，因为目标均为独立copy，不形成共享可写alias。
- VA必须4 KiB对齐；按页向上取整后的目标范围位于Kernel实际`USER_VADDR_MIN..USER_VADDR_MAX`窗口，
  不接受bundle提供另一套用户窗口。所有段、stack、bootstrap和完整bundle用户映射的页范围两两不交叠。
- entry必须位于RX段的实际file-backed字节范围内，不能落在BSS、页尾padding、stack或bundle view。
  stack和bootstrap必须位于同一真实用户窗口；初始rsp取stack末尾减16并满足既有thread context验证。
- 保护不在R/RW/RX集合、未知位、RWX、未对齐、越界、预算超限或reserved非零均拒绝。不校验段顺序或成员目录。
- 每个目标段的完整页先由既有commit路径清零，再复制file_bytes，BSS与页尾padding保持零；RX object在copy完成后
  必须执行既有executable seal再映射，RW/R段不能取得执行权限。
- 不检查root ELF header、section、relocation或member signature；不要求hash匹配才能启动。Host packer/receipt计算摘要绑定证据，
  hash不能代替上述安全检查，也不证明runtime incarnation。

## Source lifetime与不可变性

EFI在退出固件前读满文件、验证EOF和长度，保留独占`EfiLoaderData`页并交给boot ledger；读取成功不证明认证或同一时刻的文件快照。
即使host修改文件导致读到混合字节，Kernel也只对实际交付的byte sequence作安全检查，不保证其业务一致性。

在canonical direct map完成且boot environment仍为BUILDING时，只取得并验证physical tuple及对应ledger resource身份，保存Kernel-owned
有界描述；不在此时调用memory-object commit/seal。当前`cpu_init_self()`在finalize后才建立ranked lock所需per_cpu。
Finalize后、CPU初始化完成且平台source保护前提成立时（隔离模式要求隔离机制生效；未隔离模式要求按KARCH-015完成TCB路径登记），Importer重新验证保存范围可达与resource未释放，
在私有memory object中清零全部页后复制实际bytes，seal整个范围`NO_WRITE`，成功后一次发布source object与实际长度。
禁止在finalize后调用BUILDING accessor；禁止保留或解引用EFI virtual pointer。
索引读取和全部段copy只消费这一份已seal source，不再读取provider指针。
Kernel-owned写alias不作为公开写入口，import提交后禁止修改copy；任何进程均不能获得该object的写或重新映射authority。
NO_WRITE不是对DMA的证明：隔离模式下仍依赖实际生效的隔离机制，未隔离模式下设备DMA属显式登记的TCB路径；
都不能据seal声称设备已静默或已隔离。

首次索引校验之前直到全部段copy完成，必须针对实际生效的模式满足source保护：

- **隔离模式**：必须能证明DMA不能写source copy或执行目标页；copy前亦须建立这一保护，避免边copy边写入。R5b的隔离候选路径
  须绑定实际`vtd_runtime_activate_deny_all()`成功结果、requester覆盖与未开放allowing domain的事实（当前条件编译的VT-d Stage 1A
  路径只是候选证明入口，不是所有平台已满足的证据；实际调用点`src/arch/x86_64/main.c:184-195`，只有`VTD_DENY_ALL_ACTIVATION`构建启用；
  普通production路径不能据此声称已隔离）。
- **未隔离模式（KARCH-015 `TRUSTED_UNISOLATED`）**：不要求证明“DMA不能写source copy”；要求设备组按KARCH-015归类、
  受信driver由root/userspace策略显式授权、该设备DMA作为TCB路径显式登记authority归属，并不得声称source对DMA不可写或已隔离。

当前root构造在`:219`，位于scheduler/timer/AP启动之后。source import必须安排在隔离模式deny-all成功之后（未隔离模式在对应
TCB路径登记之后）且scheduler/timer/AP启动之前，不能简单在现有root构造函数开头晚取BUILDING view，也不能在BUILDING阶段提前commit。
硬件依据已核对Intel VT-d Rev.5.0（D51397-017）§6.5.4：disabled→enabled转换必须在设置`GSTS.TES`前排空
untranslated（AT=00b）读写，写排空表示效果已对CPU可见。现有`vtd.c:988-1018`逐unit验证TES并再次全体验证后发布ACTIVE。
隔离模式下，在规范适用、全部相关DMA经过已覆盖DRHD、deny-all tables有效且无translated/ATS或绕过DMA的环境内，
该转换完成可作为TE前写事务的cut；之后才分配、清零并复制source与执行页，无需新增全机设备quiesce框架。
WBF只证明table更新可见性，当前不带DR/DW的IOTLB命令不能独立充当排空证明；孤立TES状态也不能替代上述转换和环境前提。
此结论不覆盖AT=10b、peer destinations或TE前恶意DMA篡改table backing，不能追溯证明整个preboot环境安全。
首切片建议限定现有无passthrough、`device-iotlb=off`的QEMU q35 lane并核对实际执行配置；这是受限环境，不承诺任意真机。
现有默认smoke没有制造迟到写窗口，不将启动PASS当作物理posted-write drain实验；物理排空结论依据规范，运行证据分别标注。
隔离模式下无该路径或仍有无法证明受限的requester时不能用NO_WRITE或QEMU默认行为代替证明，也不能据此路径启动root；
未隔离模式按KARCH-015的`TRUSTED_UNISOLATED` TCB路径登记处理（不要求本段的DMA不可写证明，也不得宣称已隔离）。
是否将首切片限定于该平台路径，以及Stage 1A能否为这个范围提供充分证据，是进入R5b前必须确认的硬件条件；
不在R5内悄悄重构VT-d或宣称Stage 1B通过。

Provider页沿用现有boot-lifetime `NEVER_RECLAIM`保留并归boot ledger；未映射copy由有界bootstrap owner承担，
不能把只在map发生的root `QUOTA_COMMITTED_PAGES` charge当作import backing保护。
root映射建立后由mapping持有reference并承担既有mapping charge，bootstrap owner释放creator reference。
可回滚失败先解除已建立mapping，再释放所有creator reference；用buddy页、object引用与mapping charge各自基线验证。
不可回滚catalog绑定后的terminal分支单列保留费用，不声称资源回到基线。R5不新建通用provider回收协议或修复全系统backing账。
数据页部分：provider 与未映射 copy 各占 bundle 大小（最多 2×bundle），root 映像为各段映射页之和，
stack ≤32 页，bootstrap 1 页；
不含页表、object metadata、线程Kernel stack等费用，这些仍须使用既有account/allocator并处理ENOMEM。资源账不能把该数据页估算当完整预算。

## 初始上下文与authority：不增加可编程plan

本候选不让bundle提交任意capability列表、object指针、physical address、配额、manager identity或debug权限。
初始process self、main thread self与root resource-domain能力沿用当前`production_init_bootstrap()`逐项安装的rights，
不是自动采用更宽的`THREAD_RIGHT_MASK`。resource-domain沿用当前Kernel创建的实际root account，不因索引扩大quota。
现有device catalog准入仍绑定Kernel实际创建的root process，不依据名称、audit_cookie或bundle自述。
不新增DEBUG_ROOT、DMA、IRQ、设备claim或任意target install权限。

但当前`process_create_production_bootstrap()`还隐式设置`bootstrap_debug_write_authorized=true`，
使实际root可调用受限`DEBUG_WRITE`；这不是上述三个capability，也不是DEBUG_ROOT。它是已登记的`DEV-005`偏差。
R5候选保留该既有seam供当前root消费者使用，必须明确：任何被选择的root均取得它，普通child不取得，cookie或标签不能取得它。
删除依赖attenuated kernel-log-read与observability消费者，不能在R5中凭空删调用方，也不新增debug policy wire。

因此本轮不需要通用initial authority plan wire。首次切片固定真实现有bootstrap机制，仅外移布局并交付bundle数据。
这不关闭现有bootstrap/资源账或硬件隔离的其他偏差，不宣称当前root account已提供整个系统的可用性隔离。

Root必须取得bundle用户地址与精确长度。现有128-byte production bootstrap不含这两项，故需要experimental契约同步迁移。
候选是在同一bootstrap记录中显式增加`bundle_address`与`bundle_bytes`字段，更新size与精确contract identity，迁移所有消费者；
不暗用reserved字段、不双布局分派、不保留旧parser。精确bootstrap新布局在维护者确认本候选边界后由ABI owner登记，
不能仅凭现有magic/version猜测兼容性。启动参数继续使用argument0=bootstrap address、argument1=实际record size，FS base=0。

## 提交与失败

唯一可运行提交点沿用首次`thread_start()`；此前process/thread保持INERT，没有用户代码可观察半安装状态。
非法输入在创建process之前拒绝；分配、映射、capability安装失败时不启动线程，不尝试另一bundle或embedded fallback。
若已有不可回滚的catalog绑定等副作用，本次boot进入有界启动失败terminal，不重试root构造，也不伪称完整回滚。
错误记录区分INPUT_INVALID、RESOURCE_FAILURE与INTERNAL_FAILURE诊断类别，不新增public errno或业务PASS判据。
固件阶段无法进入共同terminal transport时有界safe stop；Kernel terminal设施ready后经唯一owner有界报告并停止，输出失败仍停止。

本候选不实现main-thread终结或Termination Report buffer；其方向服从KARCH-012，不能以启动ready证据声称生命周期闭合。

## 反例与实现门禁

R5b的最小host反例必须覆盖：header截断、未知magic、段数0/9、长度失配、reserved非零、加法/roundup溢出、source越界、
纯BSS entry、entry落padding、RWX、段页重叠、stack/bootstrap/bundle view冲突、来源大小与索引自报不一致、
零source tuple、完整physical页范围越界和source发布前失败不留半状态。
实际source构造必须覆盖多 MiB bundle（没有字节上限，只有"自报 == 实际"与窗口）；commit、seal、发布、段copy与map各失败窗口分别检查reference、buddy页和charge。
真实target须证明finalize/CPU初始化后的首次commit/seal时序，以及source隔离条件不成立时拒绝启动；host CPU空值豁免不能作证。

Host packer负责实际binfmt符合性；Kernel host seam必须调用production索引验证逻辑，不另写平行判据。
真实OVMF/QEMU证据需要同一Kernel启动两个不同VA布局的root，并验证缺文件/非法索引无embedded fallback。
R5c另证明root/member变化不影响Kernel TU/generated/config/link closure与ELF/EFI bytes。
上述为验收条件；分段证据与最终受限验收见下文，不将历史“尚未运行”当当前状态。

## 纯索引实现切片（此前证据；当前接线见下一节）

`include/kernel/root_bundle_index.h`与`src/kernel/root_bundle_index/root_bundle_index.c`提供Kernel私有
`root_bundle_index_verify()`：输入是 typed `const uint8_t *index`、`index_readable_bytes`、独立的
`actual_bytes`以及Kernel实际用户地址窗口。前者仅描述完整bundle offset 0的不可变可读前缀；后者由importer
独立确认，描述真实bundle长度，不得从短buffer大小或wire自述推断。先检查header可读，再检查完整段表可读，
最多读取400 bytes；source范围、wire长度相等和完整bundle用户映射仍使用`actual_bytes`。
调用方必须持有完整已commit、全范围`NO_WRITE` sealed source的存活引用，并确保前缀与后续段copy同源、
Kernel写alias不再修改及DMA隔离。局部索引副本也必须来自该source；函数不验证这些前置条件，不证明段字节可读。
逐字段小端读取，只输出有界、无borrowed pointer的`root_bundle_plan_t`；所有检查成功后一次赋值，任何失败
保持out全字节不变。段映射大小与bundle view按完整4 KiB页计，stack pointer取已验证stack末尾减16。
该函数不解释ELF、opaque member或mode/policy，不分配、复制或映射，不替代transport/importer的physical tuple、
ledger、seal、source lifetime与DMA隔离证明。kernel侧`elf_image`/embedded路径已删除，本函数是唯一root launch描述消费者。

`unittests/root_bundle_index_test.c`直接调用同一个production函数；`unittests/main.c`注册独立测试组。
本切片的host证据覆盖wire拒绝、完整页窗口及相交、entry、预算边界和失败不发布plan；另用真正160/400字节
前缀验证独立的实际bundle长度、索引截断与source EOF边界，不要求复制整个 bundle 为连续 buffer。
索引固定在offset 0，400字节不跨4 KiB页；已seal source第一页即可提供该前缀，后续页无需连续。
此前纯索引切片尚无importer；当前生产接线见下节。不新增页集合API或分页copy框架。
`memory_object_commit()`逐页分配order-0 backing，现有`memory_object_range_acquire()`是页对齐operation guard，
不是字节读取接口，也不证明`NO_WRITE`；后续真实importer必须独立核对seal、实际长度和生命周期后取得第一页。
真正跨页的是root段source copy，待其真实消费者接线时在root侧实现并验证，不能从`pages[0]`连续读完整bundle。
本轮不证明非连续页copy、source构造、commit/seal/map回滚、EFI或真实启动时序。
完整R5b/R5c仍按本文门禁执行，独立复审由非实现context承担。

## EFI → sealed source importer 首切片（此前证据；当前消费者见下节）

`src/arch/x86_64/boot/efi/environment.c`在 production `VTD_DENY_ALL_ACTIVATION=1`构建复用
`efi_capture_fixed_file()`读取固定 `ROOT.BND`，上限512 KiB；integration仍读取自己的runtime payload。
Generic `VTD_DENY_ALL_ACTIVATION=0`政策不变，尚不支持bundle导入。

`src/kernel/root_bundle_index/root_bundle_import.c`的唯一静态`bootstrap_owner`在BUILDING保存physical tuple及
ledger resource id；完整页范围逐页用canonical页表translate核对，record必须匹配且`NEVER_RECLAIM`。
`main.c`在finalize、`cpu_init_self()`及deny-all调用成功后、scheduler/timer/AP之前导入；importer另检查
`VTD_RUNTIME_ACTIVE`。逐页commit清零并复制实际bytes后全范围`NO_WRITE` seal，同一逐页只读逻辑读取至多400字节
索引并调用已有validator，成功才发布source与plan。失败destroy未映射object的唯一creator引用；target释放沿
既有deferred retire/reap，启动失败terminal没有运行idle reaper，不声称同步buddy回基线。

此前Source creator引用保留在bootstrap owner，没有公开capability或用户映射；provider页继续归ledger。
此前`production_init_bootstrap()`消费embedded ELF，**当时不是外置启动PASS**。跨页source只读使用真实`pages[]`访问，
无callback/void payload；host以倒序非相邻页覆盖跨两次页边界、EOF与全范围seal检查。执行目标copy/map、bootstrap
bundle字段迁移、mapping引用交接及完整失败窗口账本仍未完成。

Scaffold现有VT-d build将packer的`root.bnd`登记成独立artifact，debug snapshot复制该role，production runner核对
输入/私有ESP摘要后stage固定路径；原始bundle参与artifact-set identity，不进入Kernel runtime test mode。
受限q35/TCG/max/4 CPU、`device-iotlb=off` lane直接观测source verified（61104 bytes/15页），另经同一个runner
观测512 KiB/128页成功、非法magic在import拒绝及缺文件在EFI拒绝，未fallback到旧root。最大/非法输入是host字节
fixture，不是新业务policy。证据目录：`output/r5b-import-exercise/`；超一字节在EFI拒绝（`-EINVAL`）。
上述target exercise未覆盖分配/seal故障注入或DMA物理实验；负例退出为runner-error/exit 1，
只能称raw fatal观测，不能称正式Gate PASS。此前111项Python结果没有归档，不作为本轮复审确认。

### 真实事务失败窗口门禁（host，2026-10-01）

Review中严重度门禁finding `ACCEPTED`：原测试仅构造object测read，没有执行import事务。
`unittests/root_bundle_import_transaction_test.c`现调用同一私有production事务；target入口继续负责
CPU/VT-d/ledger前置检查，host只准备physical/direct-map fixture，不证明这些硬件前置条件。
只用显式`ZERO_HOST_TEST`固定metadata/page分配设施及一次seal错误出口，没有weak替换、新可变callback或平行事务。
Create三次metadata分配、commit临时数组与分配0/1/2页后的ENOMEM分别执行真实回滚；seal/validator拒绝不发布。
成功覆盖跨两页边界与512 KiB、全范围NO_WRITE、copy尾页零填充、唯一creator引用与禁止重复发布。

已有`unittests/kobject_host.c`默认同步retire adapter；本组暂时禁用并恢复它，以GS fixture及只在host豁免`cli`
的IRQ设施执行**真实production deferred queue/reaper**。失败后直接观测CLOSING、strong_refs=0、retire_queued、
release尚未执行、已commit backing仍存活；主动`kobject_reap()`后析构一次、metadata/page计数回基线。
这不是host同步析构冒充deferred，也不是target buddy allocator/跨CPU调度证据。Production terminal仍不运行idle reaper。
逐项摘除destroy、失败不发布、部分页free、seal错误处理及validator拒绝均使本组断言红，并核对还原SHA-256；
命令、日志及mutation结果见`output/r5b-transaction-evidence/`。低严重度旧状态finding `ACCEPTED`，已同步current_todo入口。
Mapper/bootstrap/完整mapping charge回滚、target故障注入及R5c closure仍不在本轮完成范围。

后续fresh review三项finding均 `ACCEPTED`，本轮仅修host设施：
- 中：`object_page_free()`按实际分配的page identity集合及live位核对，拒绝外来/重复free并记录
  `invalid_page_frees`，不再用free次数冒充资源归零；production teardown保持不变。
- 低：本组独有`CHECK`跳转统一cleanup，按安装标记先在正确GS、allocator和direct map环境
  destroy唯一creator并有限reap，再恢复设施。四个故意失败窗口（GS、direct map、已发布source、
  已retire backing）都返回false，外层核对GS、两侧direct map、allocator关闭、同步retire adapter与资源基线。
  release清空host `last_object`避免cleanup解引用已析构对象；检测坏free后不重复destroy或无限reap。
- 低：host `reset`改为返回状态，有source时 `-EBUSY`且不改owner；host `begin`有存活对象、
  metadata或页集合时同样拒绝。全部调用者已迁移，不保留wrapper；misuse核对source/ref及统计状态保持。
  合法顺序为release/reap后再begin/reset。以上seam均限于 `ZERO_HOST_TEST`，未扩大公共production ABI。

实际先红后绿、重复free同页及reset/begin/cleanup独立mutation、恢复hash、最终host四配置矩阵与
production符号检查见 `output/r5b-transaction-evidence/review-*`。本轮不新增target buddy、跨CPU、DMA或启动证明；
当时修复后的独立fresh-context复审仍需非实现者执行；当前闭合记录见本文最终受限验收，不以实现者自检代替。

## sealed source → 执行段/完整bundle映射消费者（2026-10-01）

受限production `VTD_DENY_ALL_ACTIVATION=1`、非integration分支消费同一个verified plan；无隔离的非integration分支在bootstrap入口fail closed，不再有embedded分支。`root_bundle_take_launch_source()`以typed一次性move交付唯一creator引用，清空原owner且禁止重导入。
段构造调用真实create/commit，经sealed source逐页read复制file bytes，commit零填充保留BSS/tail；RX执行既有seal，
其余段保持R或RW/NX。stack为RW/NX，bootstrap与完整source为R/NX。bootstrap唯一experimental布局为 attachment_list（magic `0x5a414c54`、header 24、entry 16、BASE 112、FWMW 40、CRC32）；
`bundle_address`/`bundle_bytes` 在 BASE payload 的 offset 80/88；公共契约及 init/模板 root（原 playground，见 `user/root_template/`）/integration 消费者同步迁移。
映射持有引用后、首次thread_start前释放全部memory object creator；source无公开可重映射capability。
首次可运行提交点、initial rights、DEBUG_WRITE偏差、VT-d与终止报告均未改变。

失败按成功mapping账本先unmap，再destroy尚未交接的creator；thread_start失败只unmap mapping引用，不能再次destroy。
capability table与process/thread/domain creator相应释放；catalog绑定完成后其持有的process费用保留，provider页仍为
ledger NEVER_RECLAIM。terminal前不运行idle reaper，不声称target buddy页、mapping charge或跨CPU回收到基线。

Host真实段事务覆盖metadata/page/seal失败、全source seal拒绝、跨页copy、纯BSS/tail清零及creator move后重复take拒绝，
deferred reaper资源证人沿用同一fixture。`make -j2 all run-unittest`与GCC/Clang Debug/Release host矩阵通过；
`production-vtd-deny-all-smoke`正式PASS。证据为`output/r5b-consumer-{build,matrix,smoke}-final.log`。
同一EFI另运行entry/text `0x1000000`、RW BSS `0x1800000`的两段root，用户态实际验证跨页payload、8192字节BSS/tail
及bundle view后发出`zero: external root layout verified`。证据`output/r5b-consumer-exercise/layout-verified/`。
该专用root不产生现有production完整final assertions，因此runner返回exit 1；只称用户态执行直接观测，不称正式Gate PASS。
缺文件/非法magic/超512KiB输入保留同目录`missing/invalid/oversize-verified` raw拒绝证据，没有embedded fallback。

完整bootstrap故障证人由`src/integration/tests/root_bootstrap.c`执行同一`production_init_launch()`，
只通过integration编译边界中的typed stage hook、mapping metadata分配故障及既有paging分配故障设施驱动。
七窗口：stack metadata ENOMEM、stack committed-page EDQUOT、跨2 MiB边界第一叶已装后第二叶ENOMEM、
process/thread/domain三次cap安装分别EDQUOT、四个mapping与三个cap成功后以非法RIP触发真实thread_start EFAULT。
quota在account创建前设定，不改已发布account；没有weak替换、可变函数指针或production test_mode。
回滚出口直接验证未启动、leaf/mapping清空、committed/cap charge归零及零引用retire状态，
reap前backing仍存在；主动reap后检查thread charge归零与process引用（观察引用加catalog保留引用）。
catalog不可回滚绑定只在start拒绝窗口保留PROCESS charge；fixture走正常open/close delivery解除绑定，
再释放观察引用并reap，所有account分类归零及target buddy逐窗口回到基线。不reset live catalog。
`qemu-root-bootstrap`（GCC Debug）与`qemu-root-bootstrap-clang-release`（Clang Release）在QEMU/TCG单CPU
直接完成七窗口，终态`executed=1 skipped=0 failures=0 pages=70/70 PASS`；host矩阵四实例55组通过。
source destroy单项mutation由`root source deferred ownership missing`抓住，还原hash后重跑PASS。
日志、decoded ring、构建/production符号隔离见`output/r5b-map-transaction-evidence/`。
此focused lane不运行device fixture的预先catalog绑定，不替代EFI import/VT-d、跨CPU或真机证明，
也不是完整bootstrap的host实现。当时非实现者fresh-context复审、正式transport负例Gate仍待完成，当前见下节及最终验收。
（历史切片陈述）该切片当时Kernel仍包含embedded root及root派生布局输入；后续generic cutover已删除这些输入。

## 正式transport拒绝与不同布局执行门禁

`./scaffold debug root-bundle-missing`、`root-bundle-invalid`、`root-bundle-oversize`使用同一
production VT-d acceptance EFI和private ESP，fixture由Scaffold snapshot派生；实际fixture替代
System ArtifactSet中的root-bundle role，缺文件时该role不存在，不沿用原始bundle identity。
唯一terminal owner仍输出fatal/panic；`dump-text.v1`以显式`record_match_policy = "exact"`完整行比较EFI begin `-2`、import `-22`与
EFI begin `-22`，另由runner拒绝completion与不完整terminal。此oracle只证明transport拒绝，
不是userspace ABI或业务证明；panic文本是当前transport错误合同，不读取private ring判定业务。

`root-bundle-layout`与`root-bundle-layout-alternate`的source owner为`user/integration/root_bundle/`，
不进入Kernel production TU/include/generated/link。RX/RW分别为`0x1000000/0x1800000`和
`0x2400000/0x2800000`；bootstrap/bundle地址为`0x1a00000/0x2000000`。guest只消费public
bootstrap，检查精确bundle长度、完整跨页payload在bundle view和执行段一致、8192字节BSS/tail为零及RW可写。
全部成功才`PROCESS_EXIT(0)`，失败为非零退出；复用已有acceptance completion owner、schema和parser，
host verdict不使用ring marker作ABI oracle；raw decoder仍要求readable ring，先decode再删除ring的单测
只证明verdict不读marker，不证明端到端独立ring可用性；不把该fixture结论当生产init lifecycle证明。
`root-bundle-layout-bad`故意错误跨页字节断言必须红；负例换错拒绝位置或合法layout completion必须红。
实际focused命令、typed结果、EFI/input identity与反向证人归`output/r5b-transport-gate-evidence/`。
仅此专用Gate，不追加正常root归档；不改变budget/authority/VT-d/main-thread terminal机制。
未覆盖跨CPU协议、async terminal与真机，不将这些扩成本轮新待办。R5c仍未关闭。

正式Gate fresh review两项P2均`ACCEPTED`，当时修复后尚待独立复审；当前闭合记录见下方：
- substring误把EFI `-22`当作missing的`-2`：新增typed记录策略`record_match_policy`（`exact/contains`），
  默认保留旧contains行为；三条transport Gate显式exact，不原地改变其他substring消费者。
- layout未核对bootstrap指针：guest在解引用前精确断言fixture预期`0x1a00000`，失败退出status=9；
  此常量是外部fixture预期，不引入Kernel共享事实或第二套Kernel布局owner。
focused Python先红后绿、真实oversize喂missing oracle、合法bootstrap地址偏移及正式专用Gate的
命令/终态/EFI与输入hash归`output/r5b-transport-gate-evidence/review-*`；不追加正常root归档。

### 最终受限验收与复审闭合（2026-10-01）

R5b仅在已确认无passthrough、`device-iotlb=off`的QEMU q35 VT-d production首切片关闭；
逐项门禁裁定由`../status/current_todo.md`的R5b最终验收记录拥有。非实现者事务/map fresh复审无新finding
由本次交接确认；最新正式Gate定向fresh复审`deleg_2b57f94e`确认上述errno exact与bootstrap指针两P2已闭合、无新finding。
Import真实事务门禁/旧状态入口、host page identity/live、cleanup恢复及reset/begin拒绝 finding均`ACCEPTED`且修复保留。
本次只读核对`review-sha256.json`120项、`review-source-sha256.json`10项无失配，9个归档manifest终态与summary一致。
五正式Gate PASS；修复后errno碰撞、合法bootstrap偏址及layout-bad均按真实拒绝/非零guest退出FAIL。
七个map/charge/cap/start窗口的GCC Debug/Clang Release QEMU TCG单CPU、`pages=70/70`与55/55、host matrix 4/4
是既有执行证据，不冒充本轮重跑。各历史切片中的“待复审/未完成”只表示当时阶段。

全部production lane（generic/device-acceptance/VT-d）的Kernel已无root派生generated/config/link依赖；integration fixture仍为未迁移偏差。
VT-d production已拆除这些反向依赖；whole-build混合identity只用于诊断，不冒充独立Kernel closure。
R5b闭合不证明全树ELF判据迁移、R5c/DEV-007闭合、crossCPU、真机或async terminal；raw decoder仍要求readable ring。
这些限制不自动扩大首切片范围；本轮不改实现、VT-d、终止语义或保护文件，不追加正常root原始归档。


## 已确认的首切片取舍

1. Locator：固定volume内路径与offset-0索引使Kernel不解释ustar目录或命令行选择器；代价是一次启动只选一份该路径下的bundle。
2. Authority：不增加任意plan，沿用实际现有bootstrap rights；代价是R5不解决更丰富初始authority配置，且必须同步迁移bootstrap数据交付ABI。
3. Source：BUILDING只保存physical描述，CPU初始化后建立独立sealed copy；代价是保留provider页与copy，数据页峰值1314816 bytes，暂不优化回收。
4. Budget：8段/128 KiB执行映射/32页stack/512 KiB bundle是首次切片边界；更大bundle等待真实consumer，不为其扩建存储机制。
5. Hardware：要保证索引校验与段copy同源就不能忽略DMA；首切片应限定到有可核对隔离证据的环境，代价是不能立即宣称generic平台可用。
6. Debug seam：保留当前DEV-005意味着任意选定root可写受限debug marker；删除它需要真实替代消费者，不是这次外置布局改动的免费附带项。

维护者已确认上述取舍，可以进入R5b；bootstrap新字段的精确ABI登记与全部消费者迁移仍须成对完成，不暗用reserved字段。

DMA迟到写的规范依据已核对，首切片限定上述QEMU环境；不以本次确认宣称generic支持、Stage 1B通过或真机实验完成。
