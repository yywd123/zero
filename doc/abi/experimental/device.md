# Experimental Device ABI epoch 2

状态：`IMPLEMENTED EXPERIMENTAL EPOCH 2; EPOCH 1 SUPERSEDED`

> 正文中的“第一epoch”保留 epoch 1 历史设计语境；当前 numeric allocation、record schema 和
> `PUBLISH` 以 `device-schema.md` 与 `include/zero/experimental/device.h` 为准。

本文定义 Device V1 被取代后的当前对象、事务和 record 模型。字段级 layout 和全部当前 numeric allocation 由
`device-schema.md`、`include/zero/experimental/device.h`、`include/kernel/kobject.h` 固化。Epoch 1 已分配
`0x7f000100..0x7f000118` 全部25个syscall、object type `15..26`、record type `1..19`及当前
object-local rights；不兼容修改必须推进 `ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH`，不得重解释现有值。

成熟度和命名规则见 `../lifecycle.md`；长期安全语义见 `../../roadmap/device.md`。

Epoch 1仍是当前实现事实，但不再是下一版设计基础。确认缺陷包括扁平Catalog、固定property allowlist、
PCI-specific private binding、Catalog与旧device tree脱节，以及专用`irq_wait/read/ack`无法进入通用waitset。
替代ABI必须按`../../roadmap/device-graph.md`重建graph projection、provider records、claim-group facts和
通用`INTERRUPT_EVENT`；允许重用经过重新review的事务语义，不保留epoch 1编码兼容。

## 1. 目标

新 ABI 需要同时做到：

- discovery 与 authority 分离。
- manager 审查的内容与 kernel 最终提交的 authority 完全一致。
- minimum safe claim group 的扩大明确可见并整体提交。
- proposal 消费、ownership 建立和多 process capability installation 只有一个 commit 结果。
- required resource 不再由 manager 在 accept 后逐项 derive 和手工 rollback。
- driver 只获得 owner-bound typed resource capability，不获得裸 port、physical address、GSI 或 kernel index。
- revoke 一旦接受即不可逆；kernel 持有并最终推进 cleanup obligation。
- owner death、manager authority loss、topology change 和 hardware cleanup failure 都有明确 terminal 语义。
- 第一轮可支撑 COM2 mediated PIO+IRQ 与 QEMU VGA MMIO 两个不同消费者。

非目标：

- direct TSS IOPB。
- DMA/IOMMU、MSI/MSI-X、raw PCI config、通用 reset/power。
- 任意 PCI BAR 或任意 GSI 授权。
- 跨重启持久化 experimental record。
- 为 Device V1 保留 compatibility alias。

## 2. Review 后的核心选择

### 2.1 Proposal 冻结完整结果

`CLAIM_PROPOSAL` 不是资源摘要或建议。它必须冻结 commit 后可能出现的最大 authority：

- manager authority domain。
- target process incarnation。
- minimum safe group 和扩大原因。
- topology/group/member generation。
- first-epoch required resource profile；optional resource留到后续epoch。
- 每项 resource 的 type、range、rights、attributes 和 owner binding。
- manager `CLAIM_CONTROL` rights。
- driver `RESOURCE_BUNDLE` rights。
- commit 时必须安装的 typed resource rights。
- output capability reservation 和 caller-defined install tag。
- expiry、proposal identity 和 manifest identity。第一epoch不要求cryptographic digest；manifest identity只用于
  immutable records、receipt和audit关联，不承担authority。

commit 不再接受可扩大 authority 的 rights、range、resource 或 target 参数。调用者 review 什么，kernel
就提交什么。字段级契约见`device-schema.md`。

### 2.2 Required resource 在 commit 时安装

proposal profile 把资源分为：

- `REQUIRED`：driver 安全启动和控制该设备必须具备。对应 typed capability 在 claim commit 中与 claim、
  control 和 bundle 一起安装。
- `OPTIONAL`：不影响设备进入安全 owned state，可在之后通过 bundle 打开；proposal 已冻结其最大范围和rights。

第一轮 COM2 profile 的 PIO 与 IRQ 都是 required；VGA 的单页 MMIO 是 required。这样不会出现 claim 已成功、
driver 只拿到 MMIO 却因 quota 无法取得 IRQ 的部分 authority 状态。

### 2.3 Commit 结果不依赖 copyout

proposal 创建前先预留全部 output capability slot 和 quota。proposal record 提供每个 future handle 与 opaque
install tag；这些 handle 在 commit 前 lookup 返回明确的 pending 结果，不可操作。

future handle在reservation时就取得非零generation。proposal abort、close、expiry或precommit失败必须使该
exact handle永久终止；slot以后复用时必须推进generation，旧bootstrap中的future handle永远不能命中新authority。
proposal record还明确标记handle属于manager table还是target table。Manager不得在自己的table lookup target-local
handle；数值若碰巧命中manager table也只代表manager自身entry，不会获得target authority。真正的target binding来自
proposal中的process incarnation和reservation transaction。manager-local control handle不能写入target bootstrap。

manager 可以在 inert process 的 bootstrap 中写入 future target-local handles。`claim_commit()` 只消费
proposal handle并通过 syscall返回寄存器报告结果，不在 commit 后执行可能失败的 descriptor copyout。

proposal创建时还向manager安装一个不可transfer的`CLAIM_RECEIPT` query authority，并分配非复用transaction
identity。receipt绑定exact proposal、catalog manager domain和manager process incarnation；proposal消费后仍然
有效，在manager显式forget transaction或domain死亡前可查询：

```text
PREPARED
COMMITTING
COMMITTED
ABORTED
REVOKING
TERMINAL
```

commit 调用线程在返回前死亡或调用者不确定结果时，以 receipt 和已知 future handle 为事实源，不重复建立
第二个 claim。transaction identity单独不授予query authority；transaction state由catalog index保存。只有terminal
receipt可显式forget以释放index和retained transaction quota；已经打开的receipt仍可读取冻结terminal snapshot，
直到其handle关闭，并继续计入receipt object和capability quota。已发布claim仍可由control观察。

`claim_propose()`必须把proposal、receipt和隐藏的catalog request-index entry作为同一publication transaction发布，
proposal handle通过syscall寄存器返回，receipt handle只记录在proposal summary中，不生成install record。request
index在publish前不可见，publish callback只对已预分配entry做release publication；因此不会出现capability已可见但
`receipt_open()`仍返回unknown，或index指向未发布transaction。proposal publish前不存在exclusive device
reservation；如果返回路径丢失，manager以caller-selected request identity调用receipt open恢复query authority，
不能按可猜transaction identity查询其他domain。

### 2.4 不为每次 IRQ 分配 capability

一轮评审曾考虑让 `irq_wait()` 返回一次性 `IRQ_EVENT` capability。该模型具有清晰的 exactly-once ACK，
但会为高频 IRQ 产生 capability slot churn、quota 压力和 generation 消耗，并没有消除 level/edge、coalescing
和 rearm 的硬件语义问题。

本草案改为稳定、owner-bound 的 typed IRQ capability：

- `irq_wait()` 返回一次性 delivery identity 和 delivery record。
- authority 始终来自 IRQ capability；delivery identity 不是 capability，也不能单独 ACK。
- `irq_ack(irq, delivery_identity, flags)` 只接受当前 outstanding delivery，防止 stale/double ACK。
- 同一 IRQ capability 第一轮最多一个 outstanding delivery。

这保留现有 sequence 机制的实现优势，但不再把裸 sequence 当作授权凭据或独立生命周期对象。

## 3. Object Model

### 3.1 `DEVICE_CATALOG`

持有者：trusted device manager。

职责：

- 打开 discovery scan。
- 针对 `DEVICE_VIEW` 和 inert owner 创建 proposal。
- 查询 proposal/claim receipt。

它是稳定 manager authority domain，而不是裸 PID。第一 experimental epoch 采用 fail-stop policy：catalog
root不可transfer、不可duplicate，并绑定一个manager process incarnation。proposal、view、scan、control、receipt
和kernel内部reference都不延长manager-domain liveness。manager process死亡、catalog root close或显式root
revoke会原子标记domain dead、abort全部precommit proposal、拒绝新commit并使全部active claim开始不可逆
revoke。支持manager restart接管active claim的persistent policy暂缓。

### 3.2 `DEVICE_SCAN`

一个有界、弱一致的枚举 cursor：

- 不固定整个 topology snapshot，不长期 pin device tree。
- 每次 `scan_next()` 最多返回一个 `DEVICE_VIEW`。
- 长扫描中设备可能新增、移除或重复出现，caller按 device identity + generation 去重。
- 第一轮不提供 kernel filter；manager从 view record执行策略匹配。

### 3.3 `DEVICE_VIEW`

一个 device generation 的 immutable inspect object：

- 保存有界 flat records。
- 可在设备移除后继续读取已复制的描述，用于诊断。
- 不保留 claim reservation，不是 authority。
- 用它创建 proposal 时，kernel重新验证当前 topology和generation；过期返回 stale/removed。

### 3.4 `CLAIM_PROPOSAL`

immutable、one-shot、expiry-bound review object，同时拥有 output capability reservations。

绑定：

- catalog authority incarnation。
- manager authority/process policy。
- exact inert target process incarnation。
- proposal identity、manifest identity 和 expiry。
- safe group、resource profile 和所有 future handles。

close/expiry/cancel 在 commit linearization 前释放 reservations。close 与 commit 并发只有一个 winner。
linearization 后 proposal close不能撤销已经成立的 claim。

### 3.5 `CLAIM_CONTROL`

安装位置：manager capability table。

第一轮 rights：

- inspect claim state。
- request revoke。
- wait terminal result。

限制：

- 不可 transfer、不可跨 process derive、不可用于 resource operation。
- 普通 close 等价于 relinquish manager control，并触发该 claim revoke，避免 orphan claim。
- manager process death或catalog authority终止同样触发revoke。

未发布future control handle不能被单独close；只能通过proposal cancel或manager-domain death释放reservation。
control publication与table close竞争时，close若先线性化则commit abort；publication若先线性化则close接受revoke。
需要观察terminal的caller应调用`claim_revoke()`后保留control直到`claim_wait_terminal()`完成；关闭sole control会
放弃该wait authority，receipt仍可在transaction被forget前查询transaction/terminal摘要。

### 3.6 `RESOURCE_BUNDLE`

安装位置：exact inert owner process。

职责：

- inspect committed resource profile。
- 第一epoch只读审计committed resource profile；optional typed resource open暂缓。

限制：

- target process incarnation bound。
- 不可 transfer、不可跨 process derive、不可 revoke group。
- 不能打开未出现在proposal中的resource，也不能扩大type、range、rights、cache policy或IRQ mode。
- required resource已经在commit中安装，不依赖bundle逐项打开。

### 3.7 Typed Resource

第一轮 object：

- `PIO_RESOURCE`
- `MMIO_RESOURCE`
- `IRQ_RESOURCE`
- `MMIO_MAPPING`

所有 typed resource 和其效果都绑定：

- claim identity。
- owner process incarnation。
- device/group generation。
- resource identity与resource epoch。
- parent revocation domain。

owner binding 必须传递到MMIO PTE、IRQ route、wait registration和其他副作用；仅关闭handle而保留mapping或
unmasked route不算revoke完成。

## 4. Claim Workflow

### 4.1 Discovery

```text
scan_open(catalog) -> scan
scan_next(scan) -> device_view | END
describe(device_view, cursor, buffer) -> whole records
```

`DEVICE_VIEW` possession不预留设备。`scan_next()` 到 `claim_propose()` 之间出现 stale 是正常竞争结果。

### 4.2 Proposal

manager先创建不会运行的target process、image、stack、bootstrap和普通IPC endpoint，然后提交：

```text
claim_propose(
    catalog,
    device_view,
    inert_target_process,
    expiry,
    requested_resource_profile,
    output_install_tags
) -> proposal
```

kernel执行：

1. 验证catalog authority和target process incarnation。
2. 要求target严格处于`INERT`且capability table仍接受reservation。
3. 重新计算minimum safe group并验证topology/generation。
4. 解析requested profile，拒绝裸address/port/GSI和未知critical request。
5. 形成exact granted profile。
6. 在manager table中立即安装proposal和receipt，并为control预留future slot；在target table中为bundle和required
   typed resource预留slot、quota与table-local future handle。
7. 创建immutable proposal records和manifest identity。

proposal创建不独占设备、不启用硬件、不改变bus mastering或IRQ状态。proposal数量、record bytes、TTL和
reservation数量都有hard limit。

### 4.3 Review 与 Bootstrap

```text
describe(proposal, cursor, buffer) -> summary/group/resource/risk/install records
```

manager必须把unknown critical record视为unsupported。install tag只由caller解释；kernel不理解bootstrap
offset或driver image layout。manager可在commit前把proposal给出的future target handles写入自己的inert
bootstrap transaction。

### 4.4 Commit

```text
claim_commit(proposal) -> 0 | errno
```

commit 不接受新的target、rights、resource或installation参数。

commit admission在proposal/receipt transaction lock下原子完成`PREPARED -> COMMITTING`。它是commit与close、
expiry、cancel和第二个commit之间的winner边界：

- admission之前的纯copyin、参数或临时资源失败保持proposal为`PREPARED`，future handles仍pending，caller可重试。
- admission成功后proposal不可重试。之后任何preparation、hardware或capability publication失败都使receipt进入
  `ABORTED`、proposal entry进入terminal tombstone，并使全部future handles进入same-generation canceled tombstone。
- proposal close/expiry若先取得该边界则进入`ABORTED`；commit随后只能从receipt观察结果。
- `COMMITTING`后的proposal handle不再提供取消权。成功commit后它成为same-generation stale tombstone。

prepare阶段必须完成所有可能失败的工作：

- 取得kernel-only group acquisition ticket，串行化该safe group的commit preparation、topology mutation、
  owner transition、quarantine和recovery。它不是proposal reservation，只在commit admission后存在。
- revalidate manager/catalog/proposal/target authority。
- revalidate target仍为`INERT`且reserved slots有效。
- revalidate safe group、topology、resource epoch和exclusive ownership。
- 预分配claim/control/bundle/typed-resource object和cleanup bookkeeping。
- 绑定owner与manager lifetime subscription。
- admission并预留required resource的claim-global kernel资源：IRQ route/mask/registration bookkeeping、MMIO
  physical lease和bounded mapping quota，以及PIO operation gate。owner选择的virtual address仍可在map时因
  owner-local冲突失败，但不能因kernel延迟claim-global admission而使required resource不可用。
- 对需要的硬件执行安全 acquisition preparation，例如mask IRQ、disable bus mastering、建立deny-all
  containment或必要quiesce。第一轮COM2/VGA不启用DMA。每个profile必须定义commit后、driver activation前的
  exact hardware state；未列入该state的device programming由driver在commit后完成。

如果preparation部分改变硬件后失败，kernel负责恢复safe unowned baseline；无法证明安全baseline时将设备
置为`QUARANTINED`，使proposal stale且禁止claim。group acquisition ticket直到ownership提交、完整rollback或
group-wide quarantine发布后才能释放。用户不执行硬件补偿。

唯一commit linearization point原子完成：

1. 消费proposal。
2. 建立whole-group ownership。
3. 发布claim generation和revocation domain。
4. 把`CLAIM_CONTROL`安装到manager reserved slot。
5. 把`RESOURCE_BUNDLE`和全部required typed resource安装到target reserved slots。
6. 把receipt发布为`COMMITTED`。

capability/ownership publication线性化点之前失败：没有claim、没有可见output authority；若已通过commit
admission，则transaction terminal为`ABORTED`。该点之后发现的任何错误：claim已成立并进入kernel-owned revoke，
不恢复proposal或尝试用户态rollback。

group acquisition ticket在commit时原子转换为active ownership；其他proposal和topology mutation不能观察或
操作半准备hardware state。

### 4.5 Start Failure

commit成功后manager才启动target首个thread。如果bootstrap finalize、capability patch或thread start失败：

- target保持inert或被terminate。
- owner death/terminate触发claim revoke。
- manager可通过`CLAIM_CONTROL`等待terminal。
- 不逐项关闭required resource来模拟事务回滚。

## 5. Generic Capability Transaction Requirement

当前 `capability_consume()`、`capability_install()` 和 `capability_batch_*()` 不能原子完成“一项consume +
两个table的多个fresh-root install”。实现本ABI前需要一个有界generic capability publication transaction。

最小能力：

```text
prepare transaction
reserve hidden slots in manager and target tables
add proposal consume
add fresh object installations
revalidate authority and reservations
commit all entries with one non-failing publish callback
abort all reservations
```

约束：

- capability derivation lock先于按地址排序的table locks。
- leaf、slot、quota、derivation node和object都在commit前准备。
- reserved future handle lookup返回pending，不得看到半安装authority。
- process table stop-accepting/destroy能安全abort reservation。
- commit callback不得分配、copyout、阻塞或失败。
- abort把所有future handle切换为same-generation canceled tombstone，不能以相同slot/generation重用；slot复用前
  必须推进generation，之后旧handle返回stale。

该primitive应保持通用，但第一实现可有固定上限：两个table、一个consume和有界output installs。

## 6. Flat Record Framing

所有 view/proposal/bundle/control description 使用：

```text
uint16_t type
uint16_t flags
uint32_t size
uint8_t  payload[size - 8]
padding to 8-byte alignment
```

规则：

- little-endian fixed-width integer。
- `size >= 8`，不包含尾部alignment padding。
- record、stream和record count均有hard limit。
- padding和reserved字段必须为零。
- 不包含用户pointer、`size_t`、C enum ordinal、nested array graph或kernel index。
- `CRITICAL` flag表示caller parser不能跳过unknown output type；kernel仍返回immutable bytes，parser向其调用者报告
  unsupported ABI。`-ENOTSUP`只用于kernel收到unknown input profile record/type/policy。
- unknown noncritical record可以按size跳过。
- singleton/repeated record type和canonical order由每个object schema定义。
- cursor是object-local byte offset；初始为0。
- capacity 0返回下一个record span size；非零buffer放不下时返回`-EMSGSIZE`，cursor不前进。
- copy fault、malformed cursor和其他失败均不推进cursor。
- immutable object对同一cursor重复读取返回相同bytes。

第一轮 record families：

- device identity/generation/property。
- group member与expansion reason。
- resource identity/type/maximum authority。
- risk/containment requirement。
- output future handle/install tag。
- proposal summary/expiry/manifest identity。
- claim state/terminal result/audit identity。

physical address、port和GSI只在具备相应privileged inspect right的record中显示；普通driver不需要通过描述值
重新请求authority。

## 7. Resource Selectors 与 Profile

resource identity 是opaque、generation-bound selector，不是global lookup key。它至少绑定：

- proposal/claim identity。
- device identity和generation。
- safe-group generation。
- resource table epoch、type和parent resource。

kernel只在当前view/proposal/bundle内部解析resource identity，不在全局namespace中按用户输入查找。

profile entry至少表达：

- resource identity。
- expected type。
- requirement；第一epoch只接受required。
- requested operation rights。
- attenuated offset/length。
- resource-specific policy，例如MMIO protection或IRQ delivery mode。
- output install tag（required only）。

profile不能请求proposal/view未列出的resource，也不能以raw hardware value替代resource identity。

## 8. Typed Operations

### 8.1 PIO

第一轮仅mediated 8/16/32-bit scalar read/write。

后续batch必须：

- 整批先完成range、width、rights和count验证。
- 有明确maximum operation count和execution budget。
- 不声称hardware atomic；如果执行中途失败，返回completed prefix count。
- 不允许无界poll、sleep或string/REP I/O。

### 8.2 MMIO

```text
mmio_map(resource, offset, length, vaddr, protections) -> mapping
mmio_unmap(mapping)
```

要求：

- mapping page rounding后的完整physical range都在authority内。
- 只接受physical registry已发布、无RAM/firmware/cache alias冲突的resource。
- 第一轮只接受UC、R/RW、NX。
- mapping capability和PTE都owner/claim bound。
- revoke必须摘除PTE、完成所需TLB ACK后才释放physical lease。

### 8.3 IRQ

```text
irq_arm(irq)
irq_wait(irq, deadline, wait_token?) -> delivery record
irq_ack(irq, delivery_identity, REARM | KEEP_MASKED)
irq_mask(irq)
```

delivery record至少包含：

- opaque delivery identity。
- trigger/mode flags。
- bounded coalesced or overflow indication（硬件可观测时）。

语义：

- route初始masked。
- `irq_arm()` 建立首次delivery状态并执行首次hardware unmask；unmask失败时route保持masked且不产生delivery。
  已有outstanding delivery时调用`irq_arm()`失败。
- 第一轮每个IRQ最多一个outstanding delivery。
- delivery发布前kernel先mask或确认route仍masked。
- delivery identity只在同一IRQ capability、claim generation和outstanding delivery中有效。
- ACK exactly-once；stale/double ACK返回stale，不影响新delivery。
- `REARM`仅在device已service后执行hardware unmask；失败保持masked。
- outstanding delivery被close/遗弃不会隐式ACK，route保持masked。
- delivery identity在claim/resource epoch内单调且不复用；达到上限时强制revoke，不wrap。它同时绑定claim、
  resource epoch和current outstanding delivery。
- delivery发布是persistent state：copyout fault、timeout、cancel或waiter死亡都不消费delivery，后续同一IRQ
  capability的`irq_wait()`返回相同identity与record直到ACK。第一轮只允许一个active waiter。
- revoke与ACK竞争后不得让旧unmask穿透。
- 第一轮不保证“一个delivery等于一个物理edge”；它表示driver必须drain/service该source。

## 9. Claim Revoke 与 Terminal State

claim state：

```text
ACTIVE
    -> REVOKING
        -> RELEASED
        -> QUARANTINED
        -> REMOVED
```

- `ACTIVE`：claim已提交，owner-bound resource可按profile使用。
- `REVOKING`：不可逆；新open、map、PIO、arm和wait立即失败。已开始operation按各type规则settle。
- `RELEASED`：全部authority/effect已撤销，必要reset/baseline完成，group可重新claim。
- `QUARANTINED`：kernel已证明旧owner无法继续PIO/MMIO/IRQ/DMA影响系统，但无法恢复可安全重新分配的
  hardware baseline；禁止reclaim，等待人工诊断或更高层恢复。
- `REMOVED`：旧generation已不存在；旧resource identity永久stale，新发现generation是新对象。

如果kernel无法证明containment，例如无法阻断仍可能访问内存的DMA，不得返回`QUARANTINED`后继续运行；
必须进入现有fatal/fail-stop安全策略。

```text
claim_revoke(control) -> accepted
claim_wait_terminal(control, deadline, wait_token?) -> terminal record
```

revoke accepted的线性化点关闭所有新resource operation并把cleanup obligation交给kernel。caller timeout或
cancel只停止等待，不取消cleanup。terminal record冻结revoke reason、cleanup result、generation变化、
reclaimable状态和audit identity。

## 10. Rights 与 Transfer Policy

Epoch 1 rights 已按object type分配，bit位置可以跨object type复用。Catalog、Scan、View、Proposal、Receipt、
Control和Bundle分别使用bit 0起的object-local operation bits；PIO使用bit 0/1，MMIO使用bit 0，Mapping使用
bit 0，IRQ使用bit 0..4。Published entry按对应mask加入generic `CAP_RIGHT_CLOSE`；Device object不开放generic
duplicate、transfer、derive或descendant revoke。精确symbol与numeric值见`device-schema.md`第12节。

第一轮Device object默认：

| Object | Same-process duplicate | Cross-process transfer/derive | Explicit revoke |
|---|---|---|---|
| Catalog | no | no | root authority policy |
| Scan/View | optional inspect-only | no | close only |
| Proposal | no | no | close cancels precommit |
| Claim receipt | no | no | close drops query authority |
| Claim control | no | no | yes |
| Resource bundle | no | no | no group revoke |
| Typed resource | no | no | parent claim owns revoke |
| MMIO mapping | no | no | explicit unmap, parent revoke |

以后若出现跨process driver domain真实需求，应设计明确的owner-domain object，不通过放开generic transfer绕过
当前process-incarnation binding。

## 11. Error Direction

epoch 1 errno contract由`device-schema.md`固定，至少区分：

- malformed input / unknown critical record。
- insufficient right / wrong manager authority / wrong owner。
- proposal expired。
- view/proposal/topology/resource generation stale。
- device removed。
- group already claimed、revoking或quarantined。
- target不再inert或capability table停止接受install。
- quota、slot或record-size exhaustion。
- commit transaction in progress、committed或aborted receipt。
- hardware preparation失败。
- revoke accepted但terminal wait timeout/cancel。

syscall errno不作为commit事实的唯一来源；receipt是结果歧义时的authority。

## 12. Quota 与 Hard Limits

第一轮必须为以下项目定义并测试hard limit：

- 每catalog authority的scan/view/proposal数量。
- view/proposal retained record bytes。
- proposal TTL和每group outstanding proposal数量。
- 每proposal resource profile和output reservation数量。
- active claim/control/bundle/typed-resource数量。
- MMIO mapping数量和mapped bytes。
- IRQ waiter和outstanding delivery数量。
- PIO batch count（若实现）。
- cleanup obligation和retained transaction/receipt数量。

proposal不得在commit admission前独占设备；否则可通过积累proposal阻止其他manager。reservation只消耗调用方
capability/quota，并受短TTL限制。

## 13. Lock 与 Linearization Direction

候选锁序：

```text
device/claim core lock
    -> manager/target process state locks（address order）
    -> capability derivation lock
    -> manager/target capability table locks（address order）
```

physical registry和hardware callback不能在capability table lock内执行。需要跨域prepare ticket时，ticket
必须在commit前准备，commit操作non-failing；否则延迟到typed resource activation/open。

更强的phase规则：任何capability derivation/table lock持有期间都不得获取device、claim、topology、physical
registry或hardware lock，也不得执行object close/revoke callback。capability publication/removal只发布状态或
排队已经预分配的cleanup work；claim transition和hardware cleanup在释放capability locks后执行。group
acquisition ticket先串行化group prepare，再进入短capability commit section。

必须定向验证：

- commit vs proposal close。
- commit vs target first thread start。
- commit vs target terminate/table stop-accepting。
- commit vs manager death/catalog revoke。
- commit vs topology/generation update。
- revoke vs PIO in-flight。
- revoke vs MMIO map construction/PTE publication。
- revoke vs IRQ wait/delivery/ACK/unmask。

## 14. COM2 Happy Path

1. manager创建inert UART driver process、image、stack、bootstrap和command endpoints。
2. manager通过catalog打开scan。
3. scan返回COM2 generation的device view。
4. manager读取view records并选择COM2。
5. manager提交required PIO + required IRQ profile和install tags，得到proposal。
6. manager完整读取proposal，确认safe group、PIO/IRQ authority、expiry、future handles和manifest identity。
7. manager把future PIO/IRQ/bundle handles写入inert bootstrap。
8. manager调用`claim_commit(proposal)`；kernel原子安装control、bundle、PIO和IRQ authority。
9. manager启动driver；driver使用PIO配置UART，`irq_arm()`完成首次unmask，wait delivery，drain UART后
   ACK+REARM。
10. driver death或manager revoke使claim进入REVOKING；kernel mask/unregister IRQ、关闭PIO gate，并执行COM2
   profile定义的safe-unowned cleanup。terminal为RELEASED后推进claim/resource epoch并允许重新bind；除非
   topology确实变化，device generation不因此改变。

## 15. VGA Happy Path

1. manager发现QEMU VGA device view。
2. proposal profile请求已审计、已quarantine direct-map alias的单页UC MMIO resource。
3. commit原子安装control、bundle和MMIO resource到inert owner。
4. owner映射R/RW+NX页面，执行受限load/store测试并恢复原值。
5. owner调用`mmio_unmap()`，触发PTE removal和所需remote TLB ACK；这只结束该mapping，不撤销claim或
   MMIO resource。
6. manager随后请求revoke，或owner death触发revoke；kernel撤销全部mapping后释放physical lease，claim
   terminal为RELEASED。旧resource和mapping capability不能重新操作。

## 16. Contract Closure 与后续范围

普通读者review确认control/bundle分权容易理解：manager决定assignment是否继续，driver只使用已批准resource。
其主要建议已吸收：commit参数最小化、proposal冻结完整结果、统一describe framing、删除`bundle_open`的显式
current-process参数、用resource identity而不是模糊selector。

批判性review提出并已吸收：

- future handle + receipt，避免copyout后unknown commit。
- required resource profile与output quota在proposal阶段预留。
- unknown critical record不能跳过。
- transitive owner binding。
- `QUARANTINED`替代含糊的`FAILED_SAFE`。
- commit先形成contained assignment，不在提交时隐式启用DMA/bus mastering。
- 不为每次IRQ分配capability。
- commit admission使用group acquisition ticket，禁止两个prepare同时操作同一hardware group。
- aborted future handle的exact generation永久失效。
- receipt拥有独立query authority，transaction由显式forget和quota控制retention。
- required resource在commit前完成claim-global admission。
- 第一epoch catalog root绑定单一manager process incarnation。
- capability locks内不进入device/hardware cleanup。
- IRQ delivery在copyout fault后保持可重读，identity不wrap复用。

第一epoch已由`device-schema.md`和实现关闭：exact profile/record layout、有界two-table capability publication
transaction、future-handle tombstone、receipt retention、独立typed handles、scalar-only PIO、persistent IRQ
delivery record、Device object-local rights，以及COM2/VGA owned-quiesced profile。

以下是明确的epoch 2候选或当前非目标，不是epoch 1未决allocation：

1. Epoch 2候选：persistent manager-domain接管；epoch 1保持single-process fail-stop catalog root。
2. Epoch 2候选：optional resource与bundle lazy open；epoch 1全部resource为required。
3. Epoch 2候选：独立`CLAIM_STATUS`、`BUNDLE_SUMMARY`或bundle-specific resource record。Epoch 1 control读取
   `RECEIPT_STATUS`，bundle describe复用`PROPOSAL_RESOURCE`，不得从设计草图推导未分配record type。
4. 非目标：DMA/IOMMU、MSI/MSI-X、shared IRQ、PIO batch和未审计硬件profile。
5. Epoch 2候选：catalog fail-stop后的外部terminal audit authority；它不阻挡当前kernel cleanup正确性。
6. 非目标：Device V1 compatibility alias、低编号syscall重新启用或object type `8..14`复用。

公共C layout已进入experimental epoch 1 header；任何不兼容修改必须推进
`ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH`并同步迁移仓库内producer、consumer和测试，不保留兼容alias。
