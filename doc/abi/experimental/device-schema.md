# Experimental Device ABI epoch 2 schema

状态：`IMPLEMENTED EXPERIMENTAL EPOCH 2; EPOCH 1 SUPERSEDED`

Epoch 2 在记录流中新增 `DEVICE_LOCATOR`（type 19，48 bytes，CRITICAL，紧随 summary）。
locator 是记录的位置键；`identity` 由内核从 locator 派生，发布方不再提供；`generation`
是记录 revision，`incarnation` 是住户 epoch，均由内核分配。claim 绑定并排他于
`(locator, incarnation)`。本 epoch 已启用 `LEGACY_IO` 和 `PCI_FUNCTION` 发布；
`PCI_FUNCTION` 由 Kernel 通过自身 config 读取复核 segment/BDF、vendor/device、revision/class，
不凭 provider 声明直接建立 locator。

本文记录 `device.md` 对象模型的当前字段级契约。本文中的record size、字段宽度、operation shape、numeric
allocation和hard limit是experimental epoch 1事实；实现与header不支持的设计项明确标为epoch 2候选。

本schema仅用于解释当前实现和迁移测试。下一Device epoch会重置扁平view records、private PCI binding、
固定property registry及IRQ专用operation；新numeric allocation在provider-neutral graph和通用
`INTERRUPT_EVENT` contract冻结后重新分配，不保留本表alias。

## 0. Numeric Registry

### 0.1 Syscall

| Value | Operation |
|---:|---|
| `0x7f000100` | catalog scan |
| `0x7f000101` | scan next |
| `0x7f000102` | view describe |
| `0x7f000103` | view revalidate |
| `0x7f000104` | claim propose |
| `0x7f000105` | proposal describe |
| `0x7f000106` | receipt open |
| `0x7f000107` | receipt state read |
| `0x7f000108` | receipt/control state wait |
| `0x7f000109` | receipt forget |
| `0x7f00010a` | claim commit |
| `0x7f00010b` | MMIO map |
| `0x7f00010c` | MMIO unmap |
| `0x7f00010d` | catalog open |
| `0x7f00010e` | control state read |
| `0x7f00010f` | control revoke |
| `0x7f000110` | bundle describe |
| `0x7f000111` | 已空出；PIO read 迁至 x86_64 私有区 `0x7f008000` |
| `0x7f000112` | 已空出；PIO write 迁至 x86_64 私有区 `0x7f008001` |
| `0x7f000113` | IRQ arm |
| `0x7f000114` | IRQ wait |
| `0x7f000115` | IRQ delivery read |
| `0x7f000116` | IRQ ACK |
| `0x7f000117` | IRQ mask |
| `0x7f000118` | publish |

### 0.2 Kobject Type

| Value | Type | Epoch 1 use |
|---:|---|---|
| 15 | discovery catalog | active |
| 16 | discovery scan | active |
| 17 | discovery view | active |
| 18 | claim proposal | active |
| 19 | claim receipt | active |
| 20 | claim control | active; internal claim authority also uses this type |
| 21 | resource bundle | active |
| 22 | device PIO resource | allocated, not instantiated by the active claim path |
| 23 | claim MMIO resource | active |
| 24 | claim MMIO mapping | active |
| 25 | claim IRQ resource | active |
| 26 | claim PIO resource | active |

Object type `8..14` are retired Device V1 allocations and are permanent tombstones. The current tree does not reuse them.

### 0.3 Record Type

| Values | Records |
|---|---|
| 1..7 | `DEVICE_SUMMARY`, `DEVICE_PROPERTY`, `VIEW_RESOURCE`, PIO/MMIO/IRQ detail, `IRQ_DELIVERY` |
| 8..9 | `PROFILE_HEADER`, `PROFILE_RESOURCE_REQUEST` |
| 10..17 | proposal summary, group member, resource, typed detail, risk, install |
| 18 | `RECEIPT_STATUS` |
| 19 | `DEVICE_LOCATOR` |

No other record type is allocated in epoch 2. In particular, there is no allocated `CLAIM_STATUS`, `BUNDLE_SUMMARY`
or bundle-specific resource type.

### 0.4 Publish request（epoch 2 additive）

`0x7f000118` 接受一个固定 920-byte 请求。它是 additive 入口，不改变已有对象/记录形状；
`PUBLISH` right 是 Catalog 的 bit4，生产 root 的 bootstrap catalog capability 取得它。

```text
offset  size  field
0       4     size = 920
4       2     epoch = ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH
6       2     flags = 0
8       8     expected_generation
16      2     property_count (<=8)
18      2     resource_count (<=8)
20      4     reserved0 = 0
24      16    class_identity
40      48    locator
88      16*8  properties
216     88*8  resources
```

locator 使用 public `publish_locator` 形状；当前接受 `LEGACY_IO` 和
`PCI_FUNCTION`。`PCI_FUNCTION` 的 `legacy_base/legacy_length` 必须为 0，BDF 与
vendor/device/revision/class 必须与 Kernel config 读取一致。resource 是 tagged record，
不使用 union：

- `key/length/operation_rights/minimum_granularity/policy0/policy1/type/flags/policy_flags`
  与现有 Device resource 语义一致；`flags` 和 `policy_flags` 必须为 0。
- PIO：`detail0=base`、`detail1=length`、`detail2=width_mask`；`detail3/detail4=0`。
- MMIO：`detail0=physical_base`、`detail1=length`、`detail2=page_granularity`、
  `detail3=cache_policy`；`detail4=0`。
- IRQ：`detail0=route_kind`、`detail1=source`、`detail2=trigger`、`detail3=polarity`；
  `detail4=0`。
- `resource_epoch` 不由调用者提供；Kernel 在首次发布时为 1。
- `expected_generation=0` 表示首次发布；同一 locator 已有 LIVE 记录时返回 `-EEXIST`。
- `expected_generation!=0` 只接受与该 generation 匹配、且 locator/class/flags/properties/
  resources/private_binding 均未变化的 update；成功时 generation 递增、incarnation 不变。
  generation 不匹配返回 `-ESTALE`；evidence/resources 变化返回 `-ENOTSUP`。replacement/remove
  仍由 P7 拥有，未实现。
- identity/generation/incarnation/topology_generation/evidence 不由调用者提供；Kernel
  从 locator 和已校验事实派生。

## 1. 基础类型与安全边界

### 1.1 Identity

以下 identity 使用两个little-endian `uint64_t`，共16 bytes：

```text
device_identity
proposal_identity
claim_identity
request_identity
manifest_identity
audit_identity
delivery_identity
```

- 全零非法。kernel分配的identity在其定义的retention/epoch范围内不复用；达到计数上限时对应transaction或claim
  fail-stop/terminal，不允许wrap。
- identity由kernel或caller按对应规则生成，但不可猜测性不承担authority。
- authority始终来自capability table和object binding。
- `request_identity`由manager选择，在同一catalog manager domain内用于幂等propose和receipt recovery。
- 同一`request_identity`配不同profile、target或view返回`-EEXIST`，不能重解释旧transaction。

当前`process_identity`另为64-bit、非零、不回绕的process/address-space incarnation identity，与现有
当前descriptor-based `PROCESS_INSPECT`一致；它不是PID，也不属于上述128-bit identity集合。

### 1.2 Resource Key

`resource_key`是64-bit、非零、object-scoped key：

- view record中的key只能与该`DEVICE_VIEW`一起使用。
- proposal创建时kernel把被接受的view key映射为proposal key。
- proposal、bundle和typed resource内部保存完整device/generation/resource binding。
- kernel从不把用户提供的key用于global resource lookup。
- key不是physical address、port、GSI、vector、BDF或capability handle。
- proposal和其commit后bundle共享同一个claim-manifest resource-key namespace；view key只用于propose输入，
  kernel在proposal中重新分配manifest-scoped key。

### 1.3 Manifest Identity

第一epoch不要求引入cryptographic hash实现。`manifest_identity`是kernel分配的非复用opaque identity，用于
日志、receipt和proposal records关联。它不是content digest，不承担防篡改；proposal object immutability和
commit时的object/authority revalidation才是安全边界。

未来若真实跨process审计需要canonical digest，可新增critical record，不改变当前identity语义。

## 2. Common Record Header

所有immutable description和profile record以8-byte header开始：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 2 | record type |
| 2 | 2 | record flags |
| 4 | 4 | record size，不含alignment padding |

公共flag：

```text
CRITICAL
PRIVILEGED_DETAIL
```

规则：

- `size >= 8`且不超过stream maximum。
- 下一个record从`align_up(cursor + size, 8)`开始。
- padding bytes和reserved字段为零。
- unknown output `CRITICAL` record仍由kernel完整返回；caller parser必须报告unsupported ABI且不能继续解释stream。
- unknown output noncritical record可按size跳过。Unknown input record一律返回`-ENOTSUP`。
- record type的singleton/repeated规则由所属object schema定义。
- 第一epoch已知fixed input/output record要求`size == declared_size`，unknown output才能按size跳过。
- kernel输出完整record；是否认识unknown `CRITICAL` record由caller parser判断，kernel不会猜测caller能力。

## 3. Immutable Describe Operation

`DEVICE_VIEW`、`CLAIM_PROPOSAL`和`RESOURCE_BUNDLE`使用同一个operation shape：

```text
describe(object, cursor, user_buffer, capacity, flags) -> span_size | 0 | -errno
```

- `cursor`是调用者保存的object-local byte offset，初始为0。
- 每次最多返回一个完整record及其zero padding。
- 成功返回record span size，caller以`cursor += span_size`推进。
- 返回0表示end of stream。
- `capacity == 0`时只返回下一个record所需span size，不copy、不推进。
- `0 < capacity < span_size`返回`-EMSGSIZE`，不附带required size；caller先以capacity 0 probe。
- user-copy fault返回`-EFAULT`。
- cursor不对齐、越界或落在record中间返回`-EINVAL`。
- `flags`第一epoch必须为0。
- immutable object对同一cursor重复返回相同bytes。

这种shape不需要in/out cursor copyout，也不会因output fault改变object状态。

## 4. Device View Records

### 4.1 `DEVICE_SUMMARY`, 72 bytes, singleton critical

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 16 | device identity |
| 24 | 8 | device generation |
| 32 | 8 | topology generation |
| 40 | 16 | device class identity |
| 56 | 4 | device flags |
| 60 | 2 | resource count |
| 62 | 2 | property record count |
| 64 | 8 | reserved |

第一epoch device flags：

```text
PRESENT
CLAIMABLE
TRUSTED_UNISOLATED
```

### 4.2 `DEVICE_LOCATOR`, 48 bytes, singleton critical

Must immediately follow `DEVICE_SUMMARY`; exactly one per view.

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 2 | locator kind (1 PCI function, 2 legacy I/O) |
| 10 | 2 | evidence (1 kernel verified, 2 provider attested) |
| 12 | 4 | reserved |
| 16 | 2 | PCI segment |
| 18 | 1 | PCI bus |
| 19 | 1 | PCI device |
| 20 | 1 | PCI function |
| 21 | 1 | reserved |
| 22 | 2 | PCI vendor id |
| 24 | 2 | PCI device id |
| 26 | 1 | PCI revision |
| 27 | 1 | PCI class |
| 28 | 1 | PCI subclass |
| 29 | 1 | PCI prog_if |
| 30 | 2 | reserved |
| 32 | 8 | legacy I/O base |
| 40 | 8 | legacy I/O length |

Epoch 2 发布 `LEGACY_IO` 和经过 Kernel config 复核的 `PCI_FUNCTION`。
`PCI_FUNCTION` 的 caller `resource_count` 必须为 0；Kernel 用自身 PCI fact
的 `pci_function_query_bar_info` 生成有效 MMIO BAR 资源。sizing 失败或 size=0
时按 0 处理，不发布该 BAR。
summary 中的 `identity` 由内核从该 locator 派生，发布方不提供；claim 绑定并排他于
`(locator, incarnation)`，`incarnation` 由内核分配，本 epoch 恒为 1。

### 4.3 `DEVICE_PROPERTY`, variable, repeated noncritical by default

Fixed prefix 32 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 4 | property namespace |
| 12 | 4 | property key |
| 16 | 4 | value type |
| 20 | 4 | value length |
| 24 | 8 | reserved |

value紧随prefix。当前epoch 1 discovery publication只接受：

```text
U32
```

PCI vendor/device/class等用于manager匹配的信息通过property表达；kernel不把property当resource authority。
物理地址、port和GSI使用独立privileged detail record，不放入普通property。

第一epoch必须定义足够支持真实消费者的property registry：

- device class identity `LEGACY_UART_16550_COMPATIBLE`，使用公共header中的canonical low/high words。
- property `PLATFORM_INSTANCE = COM2`。
- property `PCI_VENDOR_ID`、`PCI_DEVICE_ID`、`PCI_CLASS`、`PCI_SUBCLASS`、`PCI_PROG_IF`。
- device class identity `QEMU_BOCHS_VGA_TESTED`，使用公共header中的canonical low/high words，只匹配已验证
  `1234:1111` model/profile。

Epoch 1已为record family分配symbolic numeric values：`DEVICE_SUMMARY=1`、
`DEVICE_PROPERTY=2`、`VIEW_RESOURCE=3`、`PIO_DETAIL=4`、`MMIO_DETAIL=5`、`IRQ_DETAIL=6`；公共flags为
`CRITICAL=bit0`和`PRIVILEGED_DETAIL=bit1`，定义于`include/zero/experimental/device.h`。Proposal/profile/
receipt allocation为`8..18`，完整表见第0节。

Encoding规则：`record size == 32 + value length`；当前U32长度恰为4并使用little-endian，随后4-byte
stream padding必须为零，使下一record保持8-byte aligned。后续value type必须通过新epoch或显式扩展分配后才能接受。

### 4.4 `VIEW_RESOURCE`, 96 bytes, repeated critical

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 8 | view-local resource key |
| 16 | 2 | resource type |
| 18 | 2 | resource flags |
| 20 | 4 | resource policy flags |
| 24 | 8 | maximum operation rights |
| 32 | 8 | logical length |
| 40 | 8 | minimum granularity |
| 48 | 8 | type policy word 0 |
| 56 | 8 | type policy word 1 |
| 64 | 16 | owning device identity |
| 80 | 8 | owning device generation |
| 88 | 8 | resource epoch |

第一epoch resource type numeric values为`PIO=1`、`MMIO=2`、`IRQ=3`。Resources必须按unsigned
resource key严格递增；detail record如存在，必须紧随对应`VIEW_RESOURCE`。

普通record不公开raw base/GSI。type policy示例：PIO width mask、MMIO allowed protection/cache、IRQ trigger
class。manager需要审计raw hardware detail时使用catalog privileged describe right取得detail record。

### 4.5 Privileged Detail Records

`PIO_DETAIL`, 40 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 8 | view-local resource key |
| 16 | 8 | port base |
| 24 | 8 | length |
| 32 | 4 | width mask |
| 36 | 4 | reserved |

`MMIO_DETAIL`, 48 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 8 | view-local resource key |
| 16 | 8 | physical base |
| 24 | 8 | length |
| 32 | 8 | page granularity |
| 40 | 4 | cache policy |
| 44 | 4 | reserved |

`IRQ_DETAIL`, 40 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 8 | view-local resource key |
| 16 | 4 | route kind |
| 20 | 4 | source/GSI ID |
| 24 | 4 | trigger |
| 28 | 4 | polarity |
| 32 | 8 | reserved |

Catalog增加`DESCRIBE_HARDWARE` right。由具有该right的catalog创建的view获得不可扩大的
`DESCRIBE_HARDWARE` right，并把detail records冻结进自己的immutable stream；普通view省略它们。第一epoch
`PROPOSE`要求view具备hardware detail right，proposal必须把granted PIO/MMIO/IRQ raw detail作为critical record
输出，确保manager实际review将要授予的concrete hardware authority。

## 5. Claim Profile Input

`claim_propose()`输入是一个contiguous profile record stream，maximum 4096 bytes。所有record必须canonical
8-byte aligned且padding/reserved为零。Unknown record即使noncritical也返回`-ENOTSUP`，因为这是authority request，
不能让caller误以为kernel接受了被忽略的policy。

### 5.1 `PROFILE_HEADER`, 64 bytes, first singleton critical

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 16 | caller-selected request identity |
| 24 | 4 | profile flags |
| 28 | 2 | resource request count |
| 30 | 2 | reserved |
| 32 | 8 | manager control install tag |
| 40 | 8 | target bundle install tag |
| 48 | 16 | reserved |

第一epoch profile flags必须为0。

### 5.2 `PROFILE_RESOURCE_REQUEST`, 80 bytes, repeated critical

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 8 | view-local resource key |
| 16 | 2 | expected resource type |
| 18 | 2 | requirement: REQUIRED or OPTIONAL |
| 20 | 4 | request flags |
| 24 | 8 | requested operation rights |
| 32 | 8 | requested offset |
| 40 | 8 | requested length |
| 48 | 8 | type request word 0 |
| 56 | 8 | type request word 1 |
| 64 | 8 | output install tag; required resource必须非零，optional必须为零 |
| 72 | 8 | reserved |

- offset+length必须checked且是view resource非空子范围；不支持subrange的type要求offset=0且length等于full。
- operation rights必须是view maximum的非空子集。
- 第一epoch只支持`REQUIRED`，`OPTIONAL`返回`-ENOTSUP`。COM2要求PIO和IRQ均为REQUIRED；VGA MMIO为
  REQUIRED。Optional bundle open留到后续epoch，避免第一轮引入第二套capability-producing transaction。
- duplicate resource key、互相overlap而policy不允许的request、未知type/policy全部拒绝。
- control、bundle和每个resource install tag必须非零且在profile内唯一。
- canonical stream恰为一个`PROFILE_HEADER`和其声明数量的resource request，无trailing record/bytes；resource
  request按unsigned view-local resource key严格递增。

## 6. Propose Operation

```text
claim_propose(catalog, view, target_process,
    profile_address, profile_size, expiry_ns) -> proposal_handle | -errno
```

- target capability必须具有inspect、bind-lifetime和install-capability authority。
- target必须严格为同一process incarnation的`INERT`状态。
- expiry使用absolute monotonic ns，必须`now < expiry <= now + MAX_PROPOSAL_TTL`。
- profile在任何reservation前完整copyin、验证并形成kernel snapshot。
- 幂等canonical request tuple由catalog incarnation、target process incarnation、view device identity/generation、
  absolute expiry和canonical profile bytes组成。
- 同manager domain的相同request identity：
  - exact same target/view/profile且proposal仍prepared：返回同一proposal handle。
  - 已进入commit/terminal：返回`-EALREADY`，caller用`receipt_open()`。
  - 任一输入不同：返回`-EEXIST`。
- 成功前，proposal与receipt在manager table、bundle和required resources在target table的所有slot/quota均已
  reservation。proposal handle通过RAX返回。

### 6.1 `receipt_open`

```text
receipt_open(catalog, request_identity_low, request_identity_high) -> receipt_handle | -errno
```

- 只搜索当前catalog manager domain。
- 原子安装一个新的、不可transfer的receipt query handle；它不属于generic duplicate语义。
- unknown request返回`-ENOENT`。
- manager-domain death后普通用户代码不再运行；kernel cleanup不依赖receipt。
- transaction state在`receipt_forget()`前由catalog index保留；关闭某个receipt handle不删除idempotency record。

```text
receipt_forget(receipt) -> 0 | -errno
```

只允许terminal transaction。成功后从catalog request index删除；现有receipt handles仍可读取冻结terminal
snapshot，但不能再次`receipt_open()`。Manager必须forget旧terminal transaction以释放per-domain quota。

## 7. Proposal Records

Canonical order：summary、group members、resources、risk records、install records。Group member按device identity
bytes升序；resource按proposal-local key升序且detail紧随；risk按`(kind, affected identity, detail word)`升序；
install按caller install tag升序。

### 7.1 `PROPOSAL_SUMMARY`, 128 bytes, singleton critical

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 16 | request identity |
| 24 | 16 | proposal identity |
| 40 | 16 | manifest identity |
| 56 | 8 | receipt handle, manager-local |
| 64 | 16 | reserved; future output mapping只见install records |
| 80 | 8 | target process identity |
| 88 | 8 | expiry ns |
| 96 | 8 | topology generation |
| 104 | 4 | proposal flags |
| 108 | 2 | group member count |
| 110 | 2 | resource count |
| 112 | 2 | output install count |
| 114 | 2 | risk record count |
| 116 | 4 | total record count |
| 120 | 8 | reserved |

### 7.2 `PROPOSAL_GROUP_MEMBER`, 56 bytes, repeated critical

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 16 | device identity |
| 24 | 8 | device generation |
| 32 | 4 | expansion reason mask |
| 36 | 4 | member flags |
| 40 | 8 | group generation |
| 48 | 8 | reserved |

Expansion reasons：`REQUESTED`、`ISOLATION`、`RESET`、`SHARED_RESOURCE`。

### 7.3 `PROPOSAL_RESOURCE`, 104 bytes, repeated critical

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 8 | proposal-local resource key |
| 16 | 16 | owning device identity |
| 32 | 8 | owning device generation |
| 40 | 8 | resource epoch |
| 48 | 2 | resource type |
| 50 | 2 | requirement |
| 52 | 4 | granted flags |
| 56 | 8 | granted operation rights |
| 64 | 8 | granted offset |
| 72 | 8 | granted length |
| 80 | 8 | granted policy word 0 |
| 88 | 8 | granted policy word 1 |
| 96 | 8 | reserved |

对MMIO，granted policy words必须编码mapping granularity、offset alignment、allowed protections和cache policy；
map offset相对granted subrange起点。Driver无需知道physical base即可构造合法mapping。对PIO编码width mask；对IRQ
编码route mode、trigger service语义和maximum outstanding delivery。

每个resource record后必须紧随同key的proposal-scoped concrete detail record：

- `PROPOSAL_PIO_DETAIL`：与`PIO_DETAIL`同layout，但key属于manifest namespace。
- `PROPOSAL_MMIO_DETAIL`：与`MMIO_DETAIL`同layout，但key属于manifest namespace。
- `PROPOSAL_IRQ_DETAIL`：与`IRQ_DETAIL`同layout，但key属于manifest namespace。

这些records始终`CRITICAL`，不因普通driver bundle隐藏raw detail而从manager proposal中省略。

### 7.4 `PROPOSAL_RISK`, 40 bytes, repeated critical

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 4 | risk kind |
| 12 | 4 | risk flags |
| 16 | 16 | affected device identity or zero for group-wide |
| 32 | 8 | detail word |

第一epoch risk kind：`GROUP_EXPANDED`、`TRUSTED_UNISOLATED`、`SHARED_RESET`、`SHARED_RESOURCE`。

### 7.5 `PROPOSAL_INSTALL`, 56 bytes, repeated critical

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 8 | caller install tag |
| 16 | 8 | future handle |
| 24 | 8 | resource key, 非resource object为0 |
| 32 | 2 | target table: MANAGER or OWNER |
| 34 | 2 | object kind |
| 36 | 4 | install flags |
| 40 | 8 | object-local operation rights |
| 48 | 8 | reserved |

object kind至少包含receipt、claim control、resource bundle、PIO、MMIO、IRQ。

第一epoch不为receipt生成install record；receipt handle只在summary中。`output install count`只统计future
claim control、bundle和required typed resources。Exactly one manager control install、one owner bundle install、
以及每个required resource exactly one owner typed-resource install；不得有optional或unreferenced typed install。
install object kind、resource key、rights和unique tag必须与profile/granted resource一致。

## 8. Commit 与 Receipt

```text
claim_commit(proposal) -> 0 | -errno
```

- caller只提交proposal handle。
- success linearization不执行user copy。
- commit正在进行时并发调用返回`-EINPROGRESS`。
- commit admission原子执行`PREPARED -> COMMITTING`并战胜close/expiry/cancel。admission前失败保持PREPARED；
  admission后失败永久ABORT、tombstone proposal及future handles。已commit proposal handle返回`-ESTALE`；receipt是
  authoritative result。

Receipt state：`PREPARED`、`COMMITTING`、`COMMITTED`、`ABORTED`、`REVOKING`、
`TERMINAL_RELEASED`、`TERMINAL_QUARANTINED`、`TERMINAL_REMOVED`。

### 8.1 `RECEIPT_STATUS`, 128 bytes

```text
state_read(receipt_or_control, user_buffer, capacity, flags)
    -> exact_record_size | -errno
```

`flags`第一epoch必须为0；capacity 0返回required size，不copy；不足返回`-EMSGSIZE`；copy fault返回`-EFAULT`；
读取不消费或推进state。

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header, size=128 |
| 8 | 16 | request identity |
| 24 | 16 | proposal identity |
| 40 | 16 | manifest identity |
| 56 | 16 | claim identity; precommit为0 |
| 72 | 8 | prepared proposal handle; 非PREPARED为0 |
| 80 | 8 | state sequence |
| 88 | 4 | receipt state |
| 92 | 4 | state flags |
| 96 | 4 | commit errno; 0或正errno number |
| 100 | 4 | cleanup errno; 0或正errno number |
| 104 | 4 | revoke reason |
| 108 | 4 | reserved |
| 112 | 8 | committed timestamp ns |
| 120 | 8 | terminal timestamp ns |

- transaction accounting保持到`receipt_forget()`或manager-domain death，受per-domain hard limit约束；第一epoch
  不使用按时间自动丢弃terminal record。
- forget删除request index和retained transaction accounting；已有receipt handle继续读取冻结terminal snapshot，
  直到close，并继续占用receipt object和capability quota。后续`receipt_open()`返回`-ENOENT`。
- `state sequence`每次状态变化递增且不wrap；exhaustion使该transaction进入terminal error，不影响其他claim。

### 8.2 State Wait

Receipt和claim control共享：

```text
state_wait(object, observed_sequence, deadline_ns, wait_token, flags) -> 0 | -errno
```

- 当前sequence不等于observed时立即成功。
- flags支持`NONBLOCK`；nonblock要求deadline=0且wait_token=0。
- blocking使用absolute monotonic deadline与现有one-shot wait token。
- 成功只表示state可能变化；caller随后`state_read()`。
- timeout/cancel不改变receipt、claim或cleanup。

## 9. Claim Control Status

Epoch 1没有分配独立`CLAIM_STATUS` record。`control_state_read()`要求control `READ_STATE` right，并返回与
receipt相同的128-byte `RECEIPT_STATUS` snapshot；其claim identity、state sequence、commit/cleanup errno、
revoke reason和timestamps来自同一transaction事实源。未来增加独立claim audit/epoch record需要推进epoch或
分配明确扩展，不能把先前设计中的144-byte草图当作现有ABI。

```text
claim_revoke(control, reason, flags) -> 0 | -errno
```

- flags第一epoch为0。
- 首次成功线性化为`REVOKING`并关闭新operation。
- 首次accepted reason冻结。已在REVOKING或terminal且reason相同返回0；不同reason返回`-EALREADY`，不改变cleanup。
- unknown reason返回`-EINVAL`；reason是caller audit reason，不改变cleanup policy。

## 10. Bundle Records

Epoch 1 bundle stream只返回committed resources，按manifest resource order逐项返回104-byte
`PROPOSAL_RESOURCE` record。它不返回summary、install、risk或raw privileged detail，也没有分配
`BUNDLE_SUMMARY`/`BUNDLE_RESOURCE` record type。Cursor以104-byte span推进；capacity 0 probe、`-EMSGSIZE`和
immutable reread规则与其他describe operation一致。

Epoch 1全部resource均为required，bundle只用于driver审计committed profile，不提供`OPEN_OPTIONAL` operation。
Optional resource和lazy open留到后续epoch单独设计幂等publication语义。

## 11. Typed Operation Schemas

### 11.1 PIO

```text
pio_read(resource, offset, width) -> value | -errno
pio_write(resource, offset, width, value) -> 0 | -errno
```

- width只接受1、2、4。
- read成功值零扩展到64-bit并位于低`width * 8` bits，因此bit63始终为0，不与负errno编码冲突。
- offset+width必须完整位于granted subrange。
- 第一epoch不提供batch。

### 11.2 MMIO Map

`MMIO_MAP_REQUEST`, 64 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | descriptor size=64 |
| 4 | 2 | experimental epoch |
| 6 | 2 | flags |
| 8 | 8 | resource offset |
| 16 | 8 | length |
| 24 | 8 | target virtual address |
| 32 | 16 | caller-selected map request identity |
| 48 | 4 | protections: READ/WRITE only, NX implicit |
| 52 | 4 | mapping flags |
| 56 | 8 | reserved |

```text
mmio_map(resource, request_pointer) -> mapping_handle | -errno
mmio_unmap(mapping) -> 0 | -errno
```

- flags第一epoch为0；mapping flags只允许`FIXED_NOREPLACE`。
- full page-rounded range必须被resource authority覆盖。
- only UC in first epoch。
- request identity在同一MMIO resource内幂等：exact same request返回既有mapping handle，不同request参数返回
  `-EEXIST`。mapping state保留到unmap或claim revoke；丢失RAX后caller可用相同request重试恢复handle。
- request descriptor在VA reservation或PTE mutation前完整copyin一次。
- mapping和PTE必须与idempotency entry形成all-or-nothing publication。

### 11.3 IRQ Delivery

`IRQ_DELIVERY`, record type 7, 64 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | common header |
| 8 | 16 | delivery identity |
| 24 | 8 | resource epoch |
| 32 | 8 | delivery sequence |
| 40 | 4 | delivery flags |
| 44 | 4 | coalesced count; unknown为0 |
| 48 | 8 | timestamp ns; unavailable为0 |
| 56 | 8 | reserved |

第一epochflags：`LEVEL_SERVICE_REQUIRED`、`EDGE_OBSERVED`、`OVERFLOW`。

COM2 route报告`LEVEL_SERVICE_REQUIRED`语义，即driver必须drain UART source，不保证一delivery一edge。

`IRQ_WAIT_REQUEST`, 48 bytes：

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | descriptor size=48 |
| 4 | 2 | experimental epoch |
| 6 | 2 | flags |
| 8 | 8 | deadline ns |
| 16 | 8 | wait token; 0表示uncancelable wait |
| 24 | 8 | reserved |
| 32 | 16 | reserved |

```text
irq_arm(irq) -> 0 | -errno
irq_wait(irq, request_pointer) -> 0 | -errno
irq_delivery_read(irq, user_buffer, capacity, flags) -> 64 | -errno
irq_ack(irq, delivery_identity_low, delivery_identity_high, flags) -> 0 | -errno
irq_mask(irq) -> 0 | -errno
```

- `irq_wait()`只等待persistent delivery state，不写用户output；request在block前完整copyin一次，wait token 0允许
  blocking但不能显式cancel。
- `irq_delivery_read()`非阻塞snapshot当前outstanding record。capacity 0返回64；不足返回`-EMSGSIZE`；copy fault
  不消费delivery。Snapshot在IRQ lock下复制到kernel local后释放lock，再执行user copy。
- ACK flags恰有一个：`REARM=bit0`或`KEEP_MASKED=bit1`。
- arm时已有outstanding delivery返回`-EALREADY`。
- `irq_arm()`在route masked且无outstanding delivery时均可调用，包括KEEP_MASKED ACK或显式mask之后。
- `irq_mask()`遇到outstanding delivery只确保hardware masked，不消费delivery。
- ACK exact identity，double/stale返回`-ESTALE`且不得unmask。

## 12. Object-Local Rights

第一epoch采用“object type先验证，rights再按该type解释”。symbolic rights：

| Object | Object-local numeric allocation |
|---|---|
| Catalog | `SCAN=bit0`, `DESCRIBE_HARDWARE=bit1`, `PROPOSE=bit2`, `RECEIPT_OPEN=bit3`, `PUBLISH=bit4` |
| Scan | `NEXT=bit0` |
| View | `DESCRIBE=bit0`, `PROPOSE=bit1` |
| Proposal | `DESCRIBE=bit0`, `COMMIT=bit1` |
| Receipt | `READ_STATE=bit0`, `WAIT_STATE=bit1`, `FORGET=bit2` |
| Claim control | `READ_STATE=bit0`, `REVOKE=bit1`, `WAIT_STATE=bit2` |
| Bundle | `DESCRIBE=bit0` |
| PIO | `READ=bit0`, `WRITE=bit1` |
| MMIO | `MAP=bit0` |
| Mapping | `UNMAP=bit0` |
| IRQ | `ARM=bit0`, `WAIT=bit1`, `READ_DELIVERY=bit2`, `ACK=bit3`, `MASK=bit4` |

第一epoch所有Device object entry flags禁止generic transfer和cross-process derive。Catalog、proposal、receipt、
control、bundle和typed resource也禁止same-process duplicate。View/scan同样禁止duplicate，减少lineage和quota
复杂度。

每个published Device entry自动包含generic `CLOSE` right；proposal/install record中的object-local rights不含该bit，
kernel在publication时按object policy加入。Unknown object-local rights bits全部拒绝。

当前kobject/capability core已分配全部Catalog/Scan/View、Proposal/Receipt、control/bundle和typed resource rights。
Catalog root是one-shot fresh root；任何close、revoke或table destroy结束domain authority并推进已commit claim cleanup。
Scan/View只保留domain storage，不能维持Catalog authority。Discovery、claim commit、control/bundle、PIO/MMIO和IRQ
syscall已分配并接user-copy。Receipt/control共享state wait已实现，每个对象最多一个waiter并支持absolute
monotonic deadline、one-shot wait token和NONBLOCK。IRQ wait同样支持blocking/NONBLOCK；delivery、revoke、
deadline、wait-token cancel和capability close竞争同一formal-wait terminal。

`close`由generic capability operation提供；object-specific close effect按`device.md`定义。Generic descendant revoke
不对driver开放，whole claim revoke只来自control、owner death、manager-domain death、topology或kernel policy。

## 13. Error Contract

| Condition | Error |
|---|---|
| malformed record/flags/alignment/range | `-EINVAL` |
| unknown profile record/type/policy | `-ENOTSUP` |
| describe buffer too small | `-EMSGSIZE` |
| invalid/closed handle | `-EBADF` |
| reserved future handle before publication | `-EAGAIN` |
| explicitly aborted reservation while table remains live | stored tombstone `-ECANCELED` |
| target/manager capability table destroyed | `-EBADF` |
| old handle after slot generation changes | `-ESTALE` |
| wrong object type | `-EINVAL` |
| insufficient right or wrong owner/domain | `-EPERM` |
| view/proposal/resource/topology stale | `-ESTALE` |
| device generation removed | `-ENODEV` |
| proposal expired before commit admission | `-ETIMEDOUT` |
| same request identity with different input | `-EEXIST` |
| commit already passed prepared state | `-EALREADY` |
| commit currently admitted | `-EINPROGRESS` |
| device/group claimed, revoking or acquiring | `-EBUSY` |
| group quarantined | `-EIO`; receipt/claim status报告QUARANTINED |
| capability quota | `-EDQUOT` |
| physical slot/pool capacity | `-ENOSPC` |
| precommit allocation | `-ENOMEM` |
| user memory access | `-EFAULT` |
| wait timeout/canceled | `-ETIMEDOUT` / `-ECANCELED` |
| parent claim revoke after operation lookup | `-EKEYREVOKED` |
| hardware operation failure | `-EIO` with state/status record |

`ENODEV`和`EINPROGRESS`若尚未进入公共errno subset，需要在experimental namespace中显式声明并做toolchain
static assertion，不能私自复用其他值。

Unknown critical output record由caller parser拒绝；kernel `describe()`只返回对象的immutable bytes，不因无法知道
caller支持集合而主动返回`-ENOTSUP`。

通用precedence：先验证table/handle存在性，再验证generation或same-generation tombstone，再验证object type、
owner/domain/right、terminal object state、removed/stale topology、busy/admission conflict，最后报告allocation或
hardware failure。已知removed优先于普通topology stale。Nonterminal `receipt_forget()`返回`-EAGAIN`；reserved或
tombstone future handle不能由普通close取消，返回其lookup error；ABORTED proposal commit返回stored abort errno，
若无更具体原因则`-ECANCELED`。

## 14. Initial Hard Limits

| Item | Limit |
|---|---:|
| live scans per catalog domain | 4 |
| live views per catalog domain | 16 |
| transactions/request-index entries per catalog domain | 8 |
| live receipt objects, global fixed pool | 16 |
| committed claims per catalog domain | 8 |
| proposal TTL | 5 s maximum |
| profile bytes | 4096 |
| immutable record stream bytes per object | 16384 |
| discovery devices | 16 |
| discovery resources/properties per device | 8 / 8 |
| safe-group members implemented | 1 |
| resources per proposal/profile | 8 |
| output future handles per proposal | 10, bounded by publication maximum 16 |
| required resources per first-epoch profile | 8 |
| optional resources per first-epoch profile | 0 |
| risk records per proposal | 8 |
| MMIO mappings per claim | 8 |
| active IRQ waiter per IRQ resource | 1 |
| outstanding IRQ delivery per IRQ resource | 1 |
| IRQ resources per claim | 1 |
| physical MMIO leases per claim | 1 |
| state waiters per receipt/control | 1 |
| group acquisition waiter | 0; concurrent admission returns EBUSY |
| PIO batch operations | 0, unsupported |

Limits受catalog manager domain和target resource account共同约束。第一epoch扩展resource domain categories：

```text
DEVICE_OBJECTS
DEVICE_MAPPINGS
DEVICE_IRQ_BINDINGS
```

generic capability slot仍计入`CAP_ENTRIES`，wait/deadline计入已有category。Cleanup bookkeeping和terminal state
capacity必须在claim publication前预留，不能只依赖未归账global fixed pool。

## 15. Generic Capability Publication Transaction

这是kernel-internal contract，不是用户 ABI。

### 15.1 Initial Bounds

```text
maximum capability tables: 2
maximum consumed entries: 1
maximum fresh-root installs: 16
maximum adopted reservations: 16
```

propose publication使用manager+target两table、0 consume、2 visible installs和全部future output reservations；
claim commit使用同一proposal transaction ownership、1 consume，并adopt而不是重新分配control/bundle/required
typed resource reservations。Receipt已在propose时存在，不在commit重复安装。

### 15.2 Conceptual API

```text
publication_init(transaction)
publication_add_consume(transaction, table, handle, expected_type, rights, authority)
publication_add_install(transaction, table, object, rights, flags, install_tag)
publication_add_reservation(transaction, table, install_tag)
publication_prepare(transaction, visible_handles, future_handles)
publication_adopt(transaction, proposal_reservation_set)
publication_commit(transaction, nonfailing_publish, context)
publication_abort(transaction, terminal_error)
```

当前第一实现对应`capability_publication_*()`内部API，保持两个独立ownership对象：

- `capability_publication_transaction_t`拥有本次visible fresh-root install和可选consume。
- `capability_publication_reservation_set_t`在第一次commit后独立拥有future handles，直到adopt、abort或任一参与
  table destroy。

实现按两阶段提供`add_install/add_future/prepare/commit`以及`add_consume/adopt/add_adopted_install`。IPC
`capability_batch_*`继续只负责COPY/MOVE escrow，不与fresh-root publication合并。

### 15.3 Reservation State

Capability entry增加`TOMBSTONE`，并把`RESERVED` owner从IPC-specific `reserved_receive`泛化为stable publication
reservation：

```text
reservation object pointer
reservation index
quota-charged flag
reserved generation
terminal errno for TOMBSTONE
```

- reservation object在整个prepared lifetime地址稳定。
- reservation set状态为`EMPTY -> BUILDING -> PREPARED -> ADOPTING -> ADOPTED`，任一步也可由唯一owner转入
  `ABORTED`。`BUILDING`和`ADOPTING`分别防止两个producer或两个adopter共享同一set。
- table entry中的owner backlink不仅要求地址稳定；transaction/set必须在所有backlink被commit、tombstone或table
  destroy移除前保持存储有效。derivation lock下的`PREPARED -> COMMITTING/ABORTED/ADOPTED`选出唯一terminal
  owner，loser不得再释放owner storage。
- table destroy/stop-accepting能claim reservation abort ownership。
- lookup相同generation的RESERVED entry返回`-EAGAIN`。
- abort原子执行`RESERVED -> TOMBSTONE`并保存`terminal_error=-ECANCELED`；exact-generation lookup在slot下一
  incarnation前返回该error。allocator可复用TOMBSTONE slot，但必须先推进generation；之后old handle返回
  `-ESTALE`。Consumed proposal成功commit转为same-generation `TOMBSTONE(-ESTALE)`。
- table destroy使所有lookup统一返回`-EBADF`，不再承诺tombstone diagnostic。
- 跨两table reservation中任一table destroy会先终止整个transaction/set；surviving table保留same-generation
  canceled tombstone，dying table随后统一返回`-EBADF`。

### 15.4 Prepare

Prepare完成全部target leaf allocation、quota reservation、future handle确定、fresh derivation node allocation、
fresh object strong-reference transfer准备和consume entry authority snapshot。

generic prepare在claim-specific commit admission前任一失败：所有临时reservation释放，consume source保持可见，
object ownership回到caller。Claim进入`COMMITTING`后采用15.3的tombstone abort规则，不恢复proposal可提交性。

Propose prepare必须在同一两table transaction中完成proposal/receipt visible installation、隐藏catalog request
index entry和所有future reservation；任一table停止accepting则全部不发布。Publish callback原子release-publish
capabilities、receipt PREPARED state和request index visibility；`receipt_open()`忽略hidden entry。Proposal object
持有reservation set。Target death在proposal发布后会abort transaction、把receipt置为ABORTED并tombstone所有
future handles。`receipt_open()`和`receipt_forget()`由同一catalog index lock串行化。

### 15.5 Commit

Commit持锁顺序：

```text
capability derivation lock
    -> unique capability tables by address order
```

在锁内：

1. revalidate每个table仍accepting。
2. revalidateconsume entry generation/type/rights/authority和derivation node。
3. revalidate并从proposal reservation set原子adopt全部reservation owner/index/table/generation。
4. initialize fresh root derivation nodes；该步骤使用已分配内存且不能失败。
5. transfer reservation ownership到published objects，然后detach consumed proposal entry；proposal destruction
   不再能abort已adopt reservations。
6. attach全部fresh roots到RESERVED entries。
7. 把全部entries切换为OCCUPIED。
8. 调用nonfailing publish callback。

publish callback只允许release-store预初始化对象的publication state和receipt state；不得获取ranked lock、分配、
copy user、执行hardware或唤醒可能重入capability的callback。

完成锁内publication后释放locks，再统一wake dependency和执行deferred close/revoke work。

### 15.6 Device Claim Staging

group acquisition ticket下先创建不可操作的`CLAIM_STAGED`对象和完整immutable authority graph。它已占用group
acquisition状态，但不对用户可见。Capability publish callback执行单一release transition：

```text
CLAIM_STAGED -> CLAIM_ACTIVE_OWNED
```

所有typed operation先acquire-load claim publication state；只有`ACTIVE_OWNED`可进入。Group/topology mutation必须先
取得同一group ticket，因此不能与staged/commit窗口并发。

`CLAIM_ACTIVE_OWNED`就是唯一ownership publication state；group ticket释放只是锁外bookkeeping，不是第二个
语义transition。Capability commit失败时，释放capability locks后在group ticket下移除staged claim并恢复
baseline。Hardware callback永不运行在capability locks内。

## 16. First-Epoch Owned-Quiesced Profiles

### 16.1 COM2 PIO+IRQ

Commit成功、driver尚未运行时必须满足：

- COM2 PIO interval `0x2f8..0x2ff`只通过owner-bound mediated PIO capability可访问。
- PIO operation gate已建立且没有in-flight operation。
- ISA IRQ3 route已解析，external vector已预留，handler已registered masked。
- 第一epoch只允许平台allowlist中证明COM2独占PIO decode且IRQ3无其他active sharer的QEMU/firmware topology；
  否则COM2 profile不claimable。未来shared IRQ必须把全部consumer纳入safe group或使用共享controller service。
- IOAPIC route mode/trigger/polarity已按trusted topology验证，route保持masked，没有outstanding delivery。
- UART interrupt enable register为0。
- UART modem control为0。
- FIFO按已确认16550-compatible sequence清理；任何status/data drain都有固定iteration bound，持续输入导致无法
  quiesce时commit abort或quarantine，不允许无界循环。
- LCR处于项目定义的safe 8N1 baseline。
- driver必须重新配置UART，然后`irq_arm()`首次unmask。

上述UART neutralization属于profile-specific trusted acquisition/cleanup mechanism，不进入通用ABI record。

Revoke顺序至少为：关闭新PIO/IRQ operation、drain PIO、mask IRQ、unregister handler、释放vector、执行UART
safe-unowned cleanup、撤销wait/delivery、commit RELEASED和推进claim/resource epoch。

### 16.2 QEMU VGA Scratch MMIO

Publication前boot-time trusted discovery已经满足：

- PCI bus mastering关闭并读回确认。
- framebuffer BAR memory decode保持enabled。
- 只在已验证QEMU Bochs VGA model/profile中选定专用测试页；不得把任意VGA BAR末页泛化为scratch contract。
- registry还必须证明该页不被boot framebuffer、console、firmware runtime或其他kernel/user mapping使用。
- scratch direct-map alias永久quarantine且不能恢复。
- physical registry以UC、4 KiB granularity发布exact range。

Claim commit时必须取得并订阅exact physical registry lease、revalidate device/resource/registry generation和
publication字段、保证没有user mapping，并预留至少一个required mapping accounting unit。

commit不改变BAR内容，不创建user PTE。Driver之后选择FIXED_NOREPLACE VA建立UC、R/RW、NX mapping。

Revoke必须先关闭新map/operation，摘除全部PTE，完成remote TLB ACK，确认mapping list空，再释放physical lease并
commit RELEASED。Direct-map quarantine不恢复。

## 17. Epoch 2 Candidates And Non-Goals

1. Epoch 2 candidate：manifest identity升级为canonical cryptographic digest。
2. Epoch 2 candidate：跨子系统通用state-read/state-wait operation；epoch 1保持Device专用。
3. Epoch 2 candidate：MMIO map request identity在unmap后的retention/forget API。
4. Epoch 2 candidate：catalog fail-stop后的外部terminal audit authority。
5. Epoch 2 candidate：独立claim/bundle status records、optional resource和lazy open。
6. Non-goal：DMA/IOMMU、MSI/MSI-X、shared IRQ、PIO batch、任意BAR/GSI授权和Device V1 compatibility。
7. Mechanism detail：COM2 LCR baseline和FIFO drain常量进入实现测试，不进入公共ABI。

这些问题不阻挡epoch 1 layout header；涉及layout或语义的不兼容变更必须推进ABI epoch。
