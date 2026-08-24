# Storage Runtime 主线执行契约

## 状态

本文冻结从当前EFI runtime payload bootstrap到真实storage-backed userspace的长期单人开发主线。它记录已经确认的
实现顺序、阶段退出Gate和停止条件；各阶段的具体状态机、ABI编号、wire layout和故障矩阵仍必须在进入实现前由独立
implementation contract冻结。

确认决策：

```text
first block backend     = isolated secondary ICH9 AHCI
second block backend    = virtio-blk after storage/VFS and native runtime MVP
driver placement        = no builtin driver image/segment; signed bundles carry all drivers
bootstrap transport     = EFI-loaded signed bundle set plus embedded minimal verification/handoff root
first disk layout       = GPT + one read-only FAT32 partition
production trust        = authenticated bootstrap delegates to signed manifest
first payload format    = Native Image Wire V1
```

## 最终端点

本主线完成时，必须存在以下真实production路径：

```text
EFI-accessible bootstrap bundle set (optional target transport)
    -> boot-environment opaque physical resources
    -> kernel handoff-boundary validation
    -> sealed memory_object / R-only bundle views
    -> userspace bundle-set/member verification
    -> production VT-d deny-all activation + fault readiness
    -> base-system service launch and required device-graph generation
    -> driver-bundle verification, launch and claim orchestration
    -> claim-bound Ring 3 AHCI driver
    -> read-only block service
    -> GPT partition view
    -> read-only FAT32 filesystem service
    -> bounded sealed file view
    -> signed production manifest verification
    -> Native Image parse
    -> production-shared spawn transaction
    -> supervisor-owned ordinary application/service
```

随后闭合：

```text
filesystem backend
    -> VFS namespace/mount/open
    -> backend session capability
    -> process-local runtime fd table
```

最后增加virtio-blk作为第二个异构block backend，验证DMA/block/filesystem上层没有依赖AHCI私有状态。完成不等于
production init自身已外置，也不等于POSIX、write、pager、dynamic linking、NVMe或真机stable promotion完成。

## 工作纪律

- 单一大型机制阶段：当前阶段未通过完整Gate前，不并行展开下一大型机制；
- 每个阶段至少两个本地提交：先冻结契约，再提交实现和证据；
- 新public/experimental ABI必须由具体consumer需求反推，不预留通用字段；
- start/enable/publish前失败必须回滚到基线，commit后失败必须进入quarantine、terminate/reconcile或fail-stop；
- 不能证明requester deny-all、IOTLB completion、bus-master disable或signature validity时必须fail closed；
- production和integration artifact、disk、manifest、payload及key identity分别记录，不允许隐式耦合；
- 不保留过时wrapper或平行测试近似实现；测试复用production core/backend；
- 每阶段保持GCC/Clang Host、repository static、artifact、focused QEMU、active aggregate和production acceptance。

Identity固定为domain-tagged SHA-256：hash输入是exact ASCII domain tag bytes（不含NUL）、`LE64(byte_length)`和exact artifact
bytes。Tag registry固定为：

```text
ZERO-ID-DISK-V1
ZERO-ID-MANIFEST-ENVELOPE-V1
ZERO-ID-MANIFEST-SIGNATURE-V1
ZERO-ID-PAYLOAD-V1
ZERO-ID-KERNEL-ELF-V1
ZERO-ID-KERNEL-EFI-V1
ZERO-ID-BOOTSTRAP-ARTIFACT-V1
ZERO-ID-BOOTSTRAP-MEMBER-V1
ZERO-ID-BOOTSTRAP-CLOSURE-V1
ZERO-ID-ED25519-KEY-V1
ZERO-ID-SYSTEM-V1
```

分别记录raw logical disk bytes、exact signed manifest envelope、signature field bytes、sealed payload file bytes、kernel ELF/EFI、
production bootstrap artifact以及每个embedded closure member。Source image、private runtime snapshot和运行后disk分别记录，
不能把逻辑文件hash、容器hash和构建identity混称为同一个值。

Exact bootstrap artifact identity当前直接以Make生成并由`container.S` `.incbin`的`PRODUCTION_INIT_BIN`
（`output/.../src/arch/x86_64/bin/production_init.bin`）完整原始bytes作为`ZERO-ID-BOOTSTRAP-ARTIFACT-V1`输入。
Bootstrap closure receipt是独立identity：按component ID的unsigned ASCII byte order排序，编码为`LE32(member_count)`，随后
对每个member编码`LE16(id_length) || id_bytes || 32-byte ZERO-ID-BOOTSTRAP-MEMBER-V1 digest`，再把完整ordered bytes作为
`ZERO-ID-BOOTSTRAP-CLOSURE-V1`输入。重复ID、未知成员或非canonical顺序拒绝。

## 阶段 0：计划与信任边界

### 固定边界

当前实现仍保留Embedded bootstrap closure作为过渡基线；它不定义长期production形态。长期规则是kernel/EFI artifact不包含
`builtin_driver`或任何device driver image/segment。EFI可以交接一个或多个签名bundle；每个bundle可以承载多个具有独立
component identity的service、driver或provider member，不是“一包一个进程”。所有driver、block/filesystem provider和
device manager都来自签名bundle member。
这不会改变运行期Storage必须通过真实block device读取的边界。

过渡期embedded bootstrap closure包含：

```text
production_init
firmware service image
first AHCI Ring 3 driver image
block provider image and bootstrap manager
GPT partition provider image
FAT32 filesystem provider image
all runtime/native-image code required to start those images
manifest signature verifier and embedded keyring
Native Image/spawn/supervisor core
```

这是传递闭包：负责发现固件、建立设备图、取得首个block backend并读取启动盘的组件不能从它们负责解锁的磁盘加载。
它们可以作为一个或多个bootstrap bundle的member，也可以在过渡期作为production init artifact的linked/incbin member，
但必须分别进入bundle-set/bootstrap closure receipt。首版canonical component roster固定为：

```text
production-init-bin
firmware-service-bin
ahci-driver-bin
block-provider-bin
gpt-provider-bin
fat32-provider-bin
embedded-keyring-bin
bootstrap-config-bin
```

`production-init-bin`包含其linked userspace runtime、Native Image、spawn、supervisor、manifest verifier和service composition
代码。其余成员必须由各工作包生成独立flat binary并作为明确Make输入嵌入`production_init.bin`；具体唯一path在对应artifact
contract冻结。`bootstrap-config-bin`使用单独binary contract记录影响closure行为的规范化构建配置。Member产物或规范化配置
bytes变化必须改变closure identity；仅未进入规范化配置且不改变任何产物bytes的host构建环境变化不承诺改变identity。
普通应用、非bootstrap service、不参与首个storage unlock的后续driver和工具从storage启动。过渡期的`production_init`或首个
storage closure外置需要明确的boot module/initrd handoff；EFI bundle方案就是该handoff的长期形态，不得通过普通runtime文件
路径隐式实现。

### EFI Bootstrap Bundle Set

目标bundle set只允许来自EFI已经可访问的ESP或等价firmware filesystem，不依赖Zero尚未启动的AHCI/virtio driver。EFI provider按
embedded locator、bundle-set/bundle/member最大长度、页对齐和固定wire version读取一个或多个bundle，把各自独占物理页登记为
opaque boot resource；EFI不创建kernel `memory_object`，不赋予capability，也不决定candidate是否可执行。

长期加载分层如下：

- `base-system` bundle承载一组基础userspace service，例如`firmware_service`、`device_manager`、`system_manager`及其传递依赖；
  每个member仍是独立process、identity和lifecycle，不因同包而共享kernel authority。
- `driver` bundle承载一个或多个driver/provider及其明确的userspace runtime依赖。`device_manager`按device-graph generation执行
  匹配、选择和启动，kernel只验证bounded claim plan及硬件安全约束。
- EFI bootstrap bundle set只需要包含解锁首个storage backend所需的传递闭包，通常是`base-system`加首个block backend所需的
  driver/provider bundle；不需要把所有未来服务和驱动预装进EFI资源。
- storage可用后，其他基础服务、普通driver bundle和工具从已验证storage file view加载。启动期EFI加载与运行期加载复用同一
  bundle/member verification、dependency、generation、claim、READY、publish和restart contract。

Kernel接管后只验证handoff的物理范围、重叠、长度、页所有权和immutable resource shape，并确认bundle set绑定到embedded
bootstrap policy。每个candidate先作为不可执行的opaque boot resource包装为kernel-owned immutable `memory_object`并建立R-only、
`NO_WRITE` sealed view。最小bootstrap verifier先验证bundle-set envelope、每个member的exact hash、strict Ed25519 signature、签名域、
system identity、key epoch、generation floor和dependency，再按依赖启动`base-system` members；通常先启动`firmware_service`，
required graph generation发布后才启动`device_manager`的claim orchestration。该验证core与manager后续验证driver/provider bundle
member的公共路径共用。bundle不得携带
raw handle、BDF、IOVA或额外rights；driver仍必须通过Device claim、DMA/IOVA和VT-d ownership事务获得硬件权限。

长期只保留embedded bootstrap system-component identity/policy、bootstrap config和opaque-resource handoff等最小信任根；它们不包含driver image、
driver profile或driver-specific初始化。首个bundle set包含受root policy认证的`base-system` members，以及AHCI driver、block provider
等storage unlock所需的driver/provider members；GPT/FAT32 provider可在block service可用后从storage加载，除非具体bootstrap profile
将其列入传递闭包。`firmware_service`由bootstrap verifier验证为system component后先启动；`device_manager`仍是该bootstrap管理域中的
driver验证与claim orchestrator。若bundle set缺失、重复、超限、未认证或generation不满足，必须fail closed，
不得回退为任意ESP文件执行。该bundle transport contract完成前，production继续使用过渡期embedded closure。

### Driver Manager Authority

`device_manager`是每个受权管理域中可编排driver启动与硬件claim的userspace role：它通过公共路径验证bundle member identity、signature、dependency、
profile和restart policy，按`Catalog match -> INERT process -> claim commit -> start -> READY -> service publish`启动driver。
其他来源只能提供opaque candidate bytes，不能因文件来源、manifest条目或自称driver而取得设备权限。

但manager不是capability root：kernel仍是唯一的PIO/MMIO/IRQ/DMA/VT-d authority issuer。Kernel只向由embedded bootstrap policy
精确认证的manager identity授予不可转授的manager authority；每项claim还必须匹配kernel device-graph generation、resource policy、
resource bounds和claim generation。manager death/revoke使其所编排的未转移claim进入既有owner-bound cleanup，driver不能保留
orphan authority。bundle验证决定“谁可请求启动”，kernel claim transaction决定“实际能取得什么资源”。

`firmware_service`是独立system component，不属于`device_manager`。它消费kernel交付的immutable firmware
snapshots和attenuated SCI/OpRegion authority，运行完整uACPI/AML并发布provider attachment、relation和resource
candidate；kernel device graph与resource arbiter重新验证后才形成Catalog/claim事实。Firmware service不能因
解释AML获得raw physical、PIO、GSI、PCI config或DMA authority，driver bundle也不能绕过该边界。

VFS同样属于userspace：VFS service只拥有namespace、mount、path resolution和`open`控制平面；成功`open`后返回filesystem/backend
session，后续read不经中央VFS转发。VFS不因管理mount获得block、DMA或driver authority，filesystem provider也不因被mount而获得
额外硬件权限。

未认证bootstrap locator由embedded closure唯一冻结：固定GPT partition type GUID、必须恰好一个匹配partition、固定ASCII 8.3
manifest path、最大envelope长度和envelope version。零个或多个候选、路径歧义或超限均fail closed。

签名manifest必须至少绑定：

```text
schema/version
system identity and generation
payload identity
filesystem path
exact byte length
SHA-256 digest
Native Image policy identity
bootstrap capability plan identity
restart policy
signature key identity and keyring epoch
```

首个signature contract固定为strict Ed25519，不允许运行时算法选择、Ed25519ph混用或manifest携带公钥。`key_id`是32-byte
`ZERO-ID-ED25519-KEY-V1` identity，以32-byte canonical public key为exact bytes；只从embedded keyring按key-id选择。验证必须拒绝
`S >= L`、non-canonical point、small-order/identity/mixed-order key或R和任何长度偏差。`A`与`R`解码后必须是非identity、
torsion-free prime-order subgroup成员（`[L]P = identity`），随后只接受exact equation
`[S]B = R + [SHA-512(R || A || M) mod L]A`。实现必须通过RFC 8032、Wycheproof或等价的canonical、torsion和mixed-order
正负向量。
具体第三方来源、license、source receipt和freestanding SHA-512实现必须在signature implementation contract中冻结。

Manifest不签“解析后的语义对象”，而签唯一版本化binary envelope中的exact manifest bytes。Wire contract必须固定magic、version、
little-endian整数、字段顺序、每字段长度、UTF-8/ASCII限制、path规则、unknown/duplicate拒绝和signature字段排除方式。签名输入固定为
`"ZERO-SYSTEM-MANIFEST-V1" || LE16(envelope_version) || LE64(exact_unsigned_length) || exact_unsigned_bytes`；这些整数直接使用
wire field的canonical bytes。

Embedded keyring携带`keyring_epoch`和`minimum_system_generation`。Manifest generation低于下限或key epoch不匹配时拒绝；提升下限或
撤销旧key必须发布新的bootstrap artifact。没有TPM NV/可信可写状态时，首版只保证真实性、完整性和bootstrap-artifact-defined
rollback floor，不保证同一允许generation内的freshness；该限制必须进入machine receipt，不能宣称完整anti-rollback。
Embedded closure还固定`expected_system_identity`，manifest必须先与其exact匹配，generation floor和key scope不得跨system identity
复用。该字段是32-byte `ZERO-ID-SYSTEM-V1` identity，exact bytes来自embedded deployment identity descriptor；首版descriptor
是有界ASCII deployment name，具体值和最大长度在manifest contract冻结。

Signed manifest的production trust有独立前置Gate：当前`zero.efi`、其内嵌`production_init.bin`和closure identity必须由外部信任根
认证并精确固定。可接受机制包括Secure Boot签名验证加TPM NV/固件单调版本策略、不可替换介质上固定exact identity，或等价的
外部不可回滚pinning。Secure Boot签名或只读介质单独都不证明anti-rollback。未完成该Gate时，signed manifest只证明“由当前
bootstrap内嵌key授权”的功能真实性，lane必须命名为`signed-storage-development`，不能声明authenticated production trust。
若旧bootstrap本身可回放，则明确不存在跨bootstrap anti-rollback。
在signature Gate完成前，任何hash-only磁盘只可称为development evidence，不能称为production trust。

### 退出Gate

- 本文通过独立审查；
- AHCI、bootstrap、GPT/FAT32、signed manifest四项决策写入事实源；
- authenticated bootstrap是阶段6 production trust的强制进入Gate；在此之前只允许signed-storage-development证据；
- 所有后续阶段有明确进入条件和停止条件。

## 阶段 1：VT-d Deny-all Activation

### 目标

把现有host-only activation plan、table transaction、fault log/readiness和legacy invalidation模型接入真实QEMU
`intel-iommu` production backend。首次translation enable前，全部枚举RID必须指向blocked domain，fault delivery必须ready。

### 子阶段

1. ~~冻结production table backing、register I/O、timeout、sticky quarantine和boot ownership。~~
2. ~~用production buddy/DMA32 allocator建立root、256 context和blocked root backing。~~
3. ~~构造deny-all image并按coherency执行writeback。~~
4. ~~连接FECTL/FEADDR/FEDATA、dynamic vector、handler、initial drain和unmask。~~
5. ~~连接RTADDR、write-buffer flush、global context invalidation、global IOTLB invalidation。~~
6. ~~最后统一enable translation并readback。~~
7. ~~发布immutable activation receipt和machine evidence。~~

上述Stage 1A production happy path已经实现，并由`production-vtd-deny-all-smoke`验证为`ACTIVE`。Stage 1整体仍保留完整
fault-delivery稳定drain和真实故障矩阵等Stage 1B工作。

### 退出Gate

- 所有DRHD fault-ready、root-installed、context/IOTLB-complete、TES readback enabled；
- root install前失败可全量回滚；root install后任一失败sticky quarantine并保留table/vector ownership；
- fault record persist-before-ack，overflow和drain失败进入fail-stop；
- QEMU production lane证明translation从disabled变为enabled且generic production ready仍完成；
- 此阶段仍不attach AHCI requester、不开放DMA ABI、不启用bus master。

### 停止条件

- 任一枚举RID无法唯一归属DRHD；
- fault delivery、register readback或invalidation completion无法形成有界等待；
- 需要queued invalidation、interrupt remapping、RMRR或多种translation mode才能继续。

## 阶段 2：DMA/IOVA Primitives 与 AHCI Claim事务

### 目标

先实现D2 AHCI需要的kernel-private typed DMA角色、page pin accounting、direction-bounded低4 GiB IOVA、blocked domain、
requester attach/block和immutable fault receipt；这些primitive不能单独发布claim-bound runtime ABI。随后在同一D2事务Gate中
冻结并实现DMA authority、受控PCI config、精确AHCI profile、claim commit/rollback/revoke和runtime wrappers。

### 固定首版范围

```text
page size        = 4 KiB
IOVA             = 4 KiB aligned, below 4 GiB
directions       = memory-to-device, device-to-memory, bidirectional
requester group  = one trusted singleton
mapping count    = bounded by fixed D2 role count
```

不实现通用scatter/gather、PASID、ATS、PRI、SVA、64-bit IOVA、trusted-unisolated fallback或任意BDF输入。

### D2原子事务

顺序分三段：precommit只验证并reserve所需domain/pin/IOVA/config资源，Bus Master保持关闭且driver不可见；claim commit记录
contained assignment ownership，但仍不安装BAR/config给driver。Postcommit containment activation建立blocked domain并attach requester，
pin/map全部角色并等待IOTLB completion，随后安装BAR/config authority、enable Memory Space，最后enable/readback Bus Master。
任一commit前失败由同一transaction逆序回滚；commit后activation失败或运行期故障由同一claim generation执行
revoke/quarantine，service publish前必须完成或fail-stop，不能把DMA状态留给后续阶段接管。

受控PCI config只允许D2需要的identity/BAR5/Command读取、Memory Space/Bus Master修改和独立controller reset，不提供raw ECAM或
任意offset。只接受`0000:00:04.0`、RID `0x0020`、`8086:2922`、`01/06/01`、singleton group。

### 退出Gate

- 合法DMA只能访问已pin且direction允许的页；
- stale、越界和错误direction fault绑定claim generation；
- requester block和IOTLB completion发生在unmap/unpin之前；
- faulted generation在requester block/invalidation、Bus Master disable和controller quiesce/reset后，与fault handler、in-flight
  ISR和RID-generation切换建立quiescent barrier，再完成最终FRCD drain和fault epoch handoff；全部pending record persist/ack后
  才允许unmap、terminal publication或rebind，失败sticky禁止新generation；
- allocation、pin、map、attach及每个completion失败点回到预期基线；
- 新ABI的descriptor、rights、object type和runtime wrapper均有Host/QEMU证据；
- 无IOMMU或identity/resource mismatch时BAR和bus master均不交付；
- Bus Master在blocked domain、全部IOVA map和IOTLB completion后最后开启；
- revoke时先阻止driver BAR访问，再disable/readback Bus Master，随后stop/reset、block requester、unmap/unpin；
- 无法证明安全停止时quarantine/fail-stop，不发布terminal released。

IOMMU fault使用独立紧急顺序：先persist immutable raw/decoded fault，立即拒绝新I/O、把requester切回blocked domain并等待
context/IOTLB completion；随后停止driver/BAR访问、disable/readback Bus Master、mask、reset/quiesce，最后才unmap/unpin。
普通revoke顺序不能覆盖或延迟该fault containment顺序。

## 阶段 3：Ring 3 AHCI 与只读 Block Service

### 目标

实现固定port 0、slot 0、polling、单PRDT、单sector `READ DMA EXT` driver，并通过Registry发布generation-bound只读
block service。

### 磁盘拓扑

QEMU显式增加独立次级`ich9-ahci` controller和独立readonly raw disk。该disk不是ESP、不由OVMF提供payload，也不使用默认
southbridge AHCI。Runner记录source image、private snapshot和运行后hash。

### Block wire首版

```text
sector size       = 512
request length    = bounded byte range; first profile exactly one 512-byte sector
queue depth       = 1
operation         = READ only
transport         = paired one-way Endpoints + transaction tag
reply authority   = generation-bound reply/session capability
client buffer     = writable 512-byte memory-slice attachment
session           = provider generation bound
provider role      = backend-neutral block wire; first implementation may transparently forward to AHCI
```

AHCI driver只DMA到driver-owned独占4 KiB bounce page；IOMMU从不把client slice所在页映射给设备。Completion后driver用CPU把前512 bytes
复制到client slice，`[512,4095]` canary验证bounce page越界但不是client隔离边界。Call attachments、write、flush、discard、
partition和filesystem不进入本阶段。

### 退出Gate

- startup IDENTIFY验证ATA、512-byte logical sector和LBA48 capacity；
- 独立client至少100次跨LBA读取并逐sector匹配host image；
- data page `[512,4095]` canary不变；
- generation 1 active-read crash、generation 2重新claim/read、generation 3 resident；
- 第二并发request有界backpressure，malformed/stale request只产生request-local error；
- 完整D2正负矩阵和事件相对顺序通过。

## 阶段 4：GPT Partition View

### 目标

在block service之上建立独立Ring 3 partition provider。该Gate只发布一个generation-bound只读partition block session，
不同时实现filesystem。

### GPT首版

- protective MBR校验；
- primary GPT header和entry array CRC32；
- 固定512-byte sector；
- 最多128 entries、单个受支持basic-data partition；
- LBA范围、乘加和重叠全部有界；
- 拒绝hybrid MBR；partition必须完全位于usable LBA且不覆盖primary/secondary GPT metadata；
- 首版只使用完整有效的primary GPT；secondary不作为fallback。若读取secondary，则header、disk GUID、usable range和entry
  array必须与primary一致，否则fail closed；不执行repair。

### 退出Gate

- malformed protective MBR、primary header/CRC/entry array、范围、重叠或候选数量fail closed；
- partition session只暴露相对LBA和有界capacity，不暴露parent block authority；
- provider death/restart使旧session明确失败，新generation可重连。

## 阶段 5：FAT32 Fixed-file View

### 目标

在partition session上建立read-only FAT32 service，并把固定文件物化为独立、页尾清零、完整范围`NO_WRITE` sealed
memory object/slice。首个Gate只支持embedded locator和manifest列出的ASCII 8.3 path，不同时实现通用VFS。

### FAT32首版

- read-only FAT32；
- 只支持ASCII uppercase 8.3 short names；
- 固定有界path/component/file/cluster-chain/read-budget；
- 支持root和有限子目录、regular file、连续或链式cluster；
- 拒绝LFN、symlink语义、write、日志、repair和file-backed mmap。

独立implementation contract必须逐项冻结BPB派生几何、FAT32 cluster-count判定、FAT容量、active FAT、数据区边界、坏/保留
cluster、链环、提前/缺失EOC、chain length与file size关系、目录环和累计read budget；所有算术checked，矛盾或budget耗尽
fail closed。

Filesystem service最小authority和顺序固定为：memory create/map/protect/seal、slice create和Endpoint transfer；创建parent object，
本地RW映射填充并清零页尾，protect为R或unmap以撤销全部本地WRITE，对完整rounded range seal `NO_WRITE`，创建R-only slice，
最后attachment transfer。
Slice不持有seal authority，caller不获得parent writable authority。

### 退出Gate

- 从真实AHCI partition session读取固定manifest和Native Image文件；
- malformed BPB/FAT/directory/cluster chain fail closed；
- service death/restart使旧session明确失败，新generation可重连；
- caller只获得R-only sealed slice，不获得block、filesystem cache或writable backing authority。

## 阶段 6A：Signed Manifest Verifier

### 目标

Production init通过filesystem service按embedded locator取得binary envelope，执行strict Ed25519、keyring epoch、rollback floor、
schema和policy验证。该Gate不启动payload。

进入authenticated production lane前必须先闭合authenticated bootstrap Gate；否则同一实现只进入明确命名的
`signed-storage-development` lane。

### 退出Gate

- signature、key identity、keyring epoch、expected system identity、generation floor、schema、path、length、digest、Native Image policy和bootstrap plan
  identity全部验证；
- capability plan identity只能索引embedded、版本化allowlist；实际rights/object set由本地策略产生，manifest不得携带raw handle、
  BDF、IOVA或额外rights；
- corrupt envelope/manifest/signature/key-id/generation/schema/policy均fail closed；
- verifier source/license、RFC 8032和异常向量、canonical wire和host-generated signatures均有证据。

## 阶段 6B：Storage-backed Spawn

### 目标

取得已验证manifest candidate和payload file view，验证payload长度/SHA-256，再使用现有Native Image parser、spawn transaction和
supervisor runtime启动普通应用。

### 退出Gate

- corrupt payload/hash/Native Image/capability plan均不启动child；
- payload变化改变disk/manifest/payload identity，不改变kernel或embedded bootstrap artifact；
- start前失败无运行半process，start后交付失败terminate/wait/reconcile；
- ordinary application由storage启动并由supervisor观察正常退出/重启。

## 阶段 7：Production Service迁移与多Payload边界

### 目标

按依赖顺序将非bootstrap production service和更多test payload迁移到storage package。每次迁移保留固定identity、明确
capability plan和独立artifact evidence。

### 退出Gate

- 至少一个长期production service和一个ordinary app由signed manifest启动；
- 多payload只通过版本化manifest entries扩展，不允许任意地址、raw handle或kernel policy；
- service dependency/restart policy有界，旧generation不接管新session；
- production init仍只承担bootstrap composition和信任根，不演变成文件数据面代理。

## 阶段 8A：VFS Namespace、Mount 与 Open

### 目标

建立Ring 3 VFS控制平面：namespace、mount、bounded absolute/relative lookup和root/cwd directory session。`open`成功后返回
filesystem/backend session，后续I/O不经过中央VFS。本Gate不同时引入runtime fd整数层。

### 退出Gate

- 从真实AHCI disk mount FAT32，通过VFS path读取配置或Native Image并启动应用；
- VFS death只影响新path操作，已打开backend session按其provider lifecycle继续或明确peer-death；
- filesystem/VFS/block任一restart产生新generation，不静默接管旧session；

## 阶段 8B：Runtime FD 与同步包装

### 目标

建立process-local fd table，把fd映射到capability、interface identity和session metadata；提供同步`open/read/close`最小包装，
底层使用paired Endpoint transaction/completion并保持可扩展async协议。

### 退出Gate

- close先移除fd entry再close capability；dup通过capability duplicate和entry copy；
- spawn只显式继承选定fd/capabilities；
- fd table不进入kernel或中央VFS，provider death产生明确错误。

## 阶段 9：Native Runtime 与基础工具 MVP

### 目标

按Phase 8.1扩充freestanding runtime：allocator、thread/futex包装、fd table、console/file I/O、argv/environment、time/random和
一致错误转换；提供最小command runner以及process/service/device/claim/log/mount诊断。该阶段不实现active exec、pager、
dynamic linking或复杂shell job control。

### 退出Gate

- storage-backed ordinary app可使用正式fd/file/console runtime，无integration-only probe；
- command runner可启动allowlisted signed-manifest application；
- 诊断工具只通过正式capability/session读取状态；
- runtime/provider death和错误转换有Host/QEMU证据。

## 阶段 10：Virtio-blk第二Backend与Resource Contract泛化

### 目标

先冻结由该QEMU virtio function真实提出的replacement device-graph resource与modern PCI transport需求，再增加独立Ring 3
virtio-blk backend，复用同一DMA/IOVA、block wire、filesystem和VFS上层，验证抽象不是AHCI特例。

### 固定边界

- 使用第二块独立readonly disk，不复用OVMF ESP；
- 单queue、polling或最小notification、READ only；
- 固定virtio identity/profile、PCI capability traversal和config/notify subregion；要求`VIRTIO_F_VERSION_1`和
  `VIRTIO_F_ACCESS_PLATFORM`及`VIRTIO_BLK_F_RO`，任一缺失或协商失败均拒绝；拒绝未冻结feature；virtqueue
  descriptor/avail/used/request/status DMA角色全部有界；virtio requester也必须通过trusted singleton safe-group/alias proof；
- 每个requester/claim generation使用独立IOMMU domain、IOVA namespace、pin/map ledger和fault receipt；只复用状态机代码，
  不共享mapping authority；
- 只有真实consumer证明需要后才扩展多BAR、MSI/MSI-X和多queue。

### 退出Gate

- 同一GPT/FAT32 image可由AHCI和virtio block provider分别读取并产生相同file/payload identity；
- filesystem/VFS/manifest/spawn代码不按backend分支；
- 两个provider共用manager、DMA ownership和revoke机制，没有复制第二套事务状态机；替代contract只扩展virtio实际证明需要的
  resource集合、PCI subrange和queue surface。
- 通用negative Gate覆盖resource顺序变化、额外未请求BAR、unsupported identity，以及实际引入optional resource或vector时的
  部分失败原子性；shape相同的未知设备不得被generic core猜中。

## 全程Artifact与验证

每阶段至少保持：

```text
GCC/Clang Host units
Scaffold/Python format and image tests
repository static Gates
GCC/Clang production and integration artifacts
focused QEMU fault/restart lanes
active aggregate and page/quota baseline
production generic/q35 acceptance
disk/manifest/signature/payload/kernel/init hash receipts
git diff --check
independent final review with no blocker/high/medium
```

Storage image mutation必须证明kernel和embedded bootstrap identity按阶段契约保持不变；key mutation、signature mutation、payload
mutation和filesystem corruption分别有独立negative Gate。任何测试不得通过sleep、概率重跑、放宽timeout或production test hook
伪造安全completion。

## 全局停止条件

出现以下任一项时停止当前阶段并重新review：

- 需要外置production init、initrd/boot module或kernel内VFS；
- 需要无IOMMU trusted fallback、任意BDF/raw PCI config或driver提交requester authority；
- 需要write、journal replay、filesystem repair、pager、dynamic linking或active exec；
- 需要Call attachments、通用scatter/gather、64-bit IOVA、MSI-X或多queue才能完成首个AHCI Gate；
- 无法证明fault readiness、requester deny-all、IOTLB completion、bus-master disable或pins安全保留；
- signature canonicalization、key ownership、algorithm implementation或license无法审计；
- 为推进后续阶段必须弱化当前resource/page/capability/artifact baseline。
