# Phase 5 Device V1 实验检查点（SUPERSEDED）

> 状态：`SUPERSEDED`。本文保留旧 checkpoint 的实现、失效模式和验证证据，不再作为目标 ABI。
> 项目已确认允许跨 Phase 3/4/5 做 pre-production ABI 重置；新 Device ABI 必须按
> `doc/abi/lifecycle.md` 进入 `include/zero/experimental/`，不得为本文接口保留兼容 alias。

时态说明：除明确引用现行`doc/abi/lifecycle.md`的句子外，本文中的“当前”“现有”和现在时都只指该Phase 5 V1检查点当时的实现与
证据，不描述当前工作树；现行实现和Gate事实只由`doc/status/`记录。

本文记录从clean HEAD `420edf0a45f7d66ab7df0efbe0858945d91cc363`开始推进的Phase 5 V1历史设计与当时实现。
当时的公共声明`include/service/device_v1.h`和状态机`regression/src/service/device_v1.c`均已删除，不再描述当前代码事实；本文只保留其
历史系统调用、描述符、句柄流程、运行时协议和失效证据。

本文记录当时的dirty Phase 5 checkpoint，不是clean milestone或冻结完成态。当时实现包含synthetic ring3
driver production/integration纵切：可信 device/resource snapshot、
minimum safe group、claim proposal/token/accept、generation、revoke cleanup plan、resource attenuation、
manager/claim/resource kobject与syscall adapter，以及固定容量userspace manager helper。其后已增加COM2真实
mediated PIO/IRQ3、受控MMIO mapping和production VGA VRAM末页load/store Gate。DMA、IOMMU、raw PCI config、通用reset/power和
direct IOPB仍不在该检查点实现范围。

该检查点当时的可靠证据与声明边界：

- host tests `35/35`、普通kernel/EFI build和`git diff --check`通过。
- Release完整guest表已增长到`58 tests × 100 iterations`；外部suite预算为300秒，单项内部watchdog仍为5秒，
  不通过放宽单项deadline隐藏停滞。
- 最新release guest seed `1592594996`通过`5800/5800`、0 skip/failure、pages `131/131`；interleaving seed
  `3237998146`通过`580/580`。Topology SMP1为`45 executed + 13`精确remote-only skips，SMP2/4/8均
  `58/58`、0 skip，pages分别`89/89`、`131/131`、`216/216`。
- COM2 mediated PIO曾通过release QEMU `57/57`；两阶段revoke回归曾通过`114/114`。
- Integration MMIO 继续以`TEST_ONLY | NON_DEREFERENCEABLE` fixture证明registry-backed UC/NX user PTE、
  revoke unmap和remote TLB ACK。Production另由trusted Bochs VGA publisher动态发现`1234:1111` BAR0，关闭并
  读回确认PCI bus master、选择BAR末页、永久移除direct-map alias，再发布单页UC MMIO authority；ring3 init
  保存原值、写入两种64-bit pattern、读回并恢复，随后unmap/revoke并验证旧resource不能重新map。
- 当前PIO gate最终代码host `35/35`、2 CPU release QEMU repeated `116/116`和4 CPU production exact smoke
  通过；4 CPU repeated两次均命中既有Phase 5 userspace启动前process timeout，不能据此归档Phase 5。
- physical registry并发/alias/lease加固后，2 CPU release QEMU seed `193`连续3轮通过`174/174`、0 skip、
  pages `89/89`；4 CPU seed `424242`单轮通过`58/58`、pages `131/131`；4 CPU production exact
  lifecycle/ready/hash smoke通过。futex death cleanup测试现等待`PROCESS_FINALIZING -> PROCESS_DEAD`提交，MMIO
  residency barrier使用delivery-ACK节流重试，不再以IPI洪泛或中间状态误报失败。
- 当时工作树尚未提交，也未运行Phase 5 milestone snapshot。
- 不再以归档当前 V1 ABI 为目标；下一次 Device milestone 应在新 experimental ABI 上完成，并在 manifest
  中明确 maturity。该 V1 Gate 只作为机制安全性和重写回归基线。
- Phase 5接口归属审查已完成：direct-map query/UC commit、PCI BAR destructive probe、address-space、deferred
  cleanup、EFI pointer normalization、PCI config access和generic device presentation均使用职责owner；通用
  claim/resource/MMIO authority类型和实现位于`device_authority.[ch]`。既有`SYSCALL_SYNTHETIC_DEVICE_*`名称
  只作为旧 checkpoint/fixture 标识存在，不表示通用kernel mechanism仍由synthetic provider拥有；重写时
  直接删除，不保留 compatibility alias。
- milestone前四类接口反例测试已经加入：quarantine后UC重标失败、用户VA边界/overflow、PCI BAR首次
  destructive sizing与cache hit/恢复、generic device provider detail hook。`device_authority.c`也已按低风险边界
  拆为core、MMIO、PIO、IRQ四个translation unit和一个private internal header；中央revoke transaction、resource
  derive/install rollback、shared wait、COM2 policy和fixture state仍留在core，避免为机械拆分扩大共享状态面。
  该次机制拆分没有修改当时的syscall编号、descriptor layout、ring3协议、claim/revoke状态机和硬件cleanup顺序；
  这不是继续归档旧 ABI 的要求。
- 最终长跑Gate同时修复了integration-only MMIO residency barrier的跨generation IPI ACK竞态：固定向量IPI
  不是计数队列，handler入口ACK会留下pending vector并污染下一轮。测试现保持一个未完成request，在APIC EOI
  之后发布completed，leave等待该request quiescent；guest 5秒watchdog和外部Gate预算均未放宽。

## 1. 复用边界

本节以下内容是被替换设计的历史契约，仅用于迁移、回归和提取仍然成立的安全不变量。

`device_v1_core_t` 是固定容量、无 malloc、无环境回调的单 owner 状态机。后续可由两类组件复用：

- kernel trusted mechanism：在 copyin 后形成可信 snapshot，再调用 core；实际 capability/kobject 与硬件
  revoke 由 kernel adapter 根据返回 claim/cleanup plan 提交。
- ring 3 device manager：保存丰富 mirror 与匹配策略，但只能把 core proposal 当作审计和决策输入，不能
  把裸 identity、address、port 或 IRQ number 当作 authority。

core 不提供并发同步。调用方必须串行化同一实例的所有 API。所有输入必须是调用方拥有的稳定 snapshot；
函数执行期间不得并发修改输入或 core。

## 2. 固定容量

V1 容量是 ABI 的显式一部分：

| 项目 | 上限 |
|---|---:|
| devices | 32 |
| resources per device | 8 |
| dependency edges | 96 |
| outstanding proposals | 8 |
| active claims | 8 |
| stable identity bytes | 16 |

容量不足返回 `DEVICE_V1_RESOURCE_EXHAUSTED`，不得隐式分配或截断。公开 struct 只含固定宽度整数、数组
和 `bool` 内部 occupancy；不含 pointer、`size_t`、bitfield、malloc-owned buffer 或环境 handle。

## 3. Identity、Generation 与 Snapshot

`device_v1_identity_t` 是 16-byte stable opaque identity。全零非法；同一 snapshot 内不可重复。identity
表示逻辑 device，不表示 pointer、BDF、ACPI path 或权限。

每个 device 带非零 `generation`：

- stable identity 可跨 snapshot 保持。
- reset、remove、claim revoke、driver death 或 rebind 必须使 generation 单调增加。
- generation 回退被拒绝。
- generation exhaustion 是 terminal policy error，返回 `DEVICE_V1_GENERATION_EXHAUSTED`，不得 wrap。

snapshot 带非零、严格单调增加的 `epoch`。`device_v1_snapshot_replace()` 验证 identity、resource、edge、
range overflow 和 generation 单调性；替换成功使全部 outstanding proposal 失效。存在 active claim 时，
其 member 必须仍存在，generation 与完整 typed descriptor 必须字节一致；重新计算的 dependency 闭包、
member 顺序与 reasons 也必须完全相同。改变 claimed member 或让新 dependency 扩大/缩小 active group 必须
先 revoke。

## 4. Typed Resource Descriptor Only

V1 resource type 是：

```text
PIO, MMIO, IRQ, DMA_CONSTRAINT, BUS_CONFIG, RESET, POWER
```

descriptor 包含 stable resource identity、base、length、rights、type、flags 和两个 type-specific
attributes。它只描述可信 discovery 结果，不授予访问。V1 core 不解释或执行 `flags/attributes`；MMIO
adapter把`attributes[0]`解释为page granularity、`attributes[1]`解释为cache policy，并要求它们与kernel
physical resource registry逐字段一致。

禁止以裸 physical address、port、GSI、BDF 或用户自报 descriptor 调用硬件机制。实际 authority 只能由
active claim 加 descriptor identity 经 `device_v1_resource_derive()` 得到。

派生规则：

- requested range 必须是 descriptor `[base, base + length)` 的非空子范围。
- requested rights 必须是 descriptor rights 的非空子集。
- 派生结果绑定 claim identity、owner identity、device stable identity 和 generation。
- core 返回 typed authority record，不映射 MMIO、不开放 PIO、不绑定 IRQ。

MMIO另有固定容量、无malloc的kernel trusted physical resource registry。publication绑定device identity、
device generation、resource identity、physical interval、page granularity、cache policy和flags；EFI memory map
中的RAM/buddy来源、loader/kernel占用、非MMIO firmware范围和runtime MMIO先作为protected interval发布，
`EfiMemoryMappedIOPortSpace`不作为可页映射physical MMIO处理。registry拒绝这些保护区间上的MMIO、任何
physical interval overlap，以及同一physical interval的cache alias。所有protect/publish/claim/validate/reset
访问由同一IRQ-safe lock线性化，区间判断使用已验证的inclusive end，支持合法的`UINT64_MAX`顶端区间而不发生
加法回绕。derive通过resource identity查registry并要求完整descriptor一致；map重新验证registry generation，
只能从registry publication计算物理地址，不能直接信任authority内缓存的descriptor base。

当前bootstrap direct-map window整体登记为cache-alias protection。production可解引用MMIO publication与该窗口
重叠时fail closed；只有同时标记`TEST_ONLY | NON_DEREFERENCEABLE`的paging fixture，或已经由paging层验证
`DIRECT_MAP_QUARANTINED`的单页production resource，才能忽略纯direct-map alias保护，并且仍不能绕过RAM、
kernel、firmware等任何其他保护。Production quarantine仅在AP启动前接受一页、要求identity mapping，必要时拆分
2 MiB leaf，清除共享identity/higher-half PTE并执行cache flush；恢复direct-map不在当前API范围。

SMP TLB sender使用全局IRQ-safe事务锁序列化mailbox发布和ACK等待。竞争CPU关闭本地中断以阻止同CPU中断重入，
但在等待sender lock时持续service本地mailbox，避免多个CPU互占对方mailbox形成环形等待。该修复由100轮和
interleaving Gate覆盖。

physical publication更新现使用固定容量claim-level lease。MMIO derive在同一registry lock事务中同时取得
`physical_resource_claim`和lease，更新先把slot推进到`DRAINING`，使新claim和旧claim validation立即返回stale，
再在registry lock外调用lease revoke。synthetic adapter将整个device claim推进到既有两阶段cleanup，完成MMIO
PTE unmap和remote TLB ACK后才释放lease；最后一个lease释放后更新才提交新registry generation。cleanup fault保持
pending publication并交给typed reaper，reaper成功后自动重试同一publication。callback context由lease强引用保护，
且callback、kobject release和TLB等待都不在registry lock内执行。

当前只允许UC registry claim和mapping。WC仅作为registry publication/cache-alias冲突测试输入，不能形成MMIO
claim。QEMU paging-only fixture只在`QEMU_INTEGRATION_TEST`发布，host使用同一测试标记；production snapshot和
registry都不发布该fixture。`NON_DEREFERENCEABLE`表示测试只允许验证PTE、unmap和TLB ACK，禁止把它当成安全
load/store目标。真实可解引用fixture当前不可得，因此不扩大声明边界。

## 5. Minimum Safe Group

snapshot dependency edge 的 reason mask 可包含：

```text
ISOLATION
RESET
SHARED_RESOURCE
```

edge 是不可拆分约束，不是有向授权。`device_v1_claim_propose()` 从 requested device 对三类 edge 取传递
闭包，得到 minimum safe group。proposal 按 snapshot device 顺序输出完整 member set，每个 member 带
generation 和使其进入闭包的 reason union。requested member 的 reasons 也可包含 group 内相邻约束，便于
审计整个 blast radius。

如果闭包任一 member 已被 claim，proposal 失败；不得退回不安全 subset。group 扩大不会静默 accept，
caller 必须把完整 proposal 原样传给 accept。

## 6. Proposal 与一次性 Accept

proposal 绑定：

- snapshot epoch；
- owner identity；
-完整、固定顺序的 group members；
- 每个 member generation 与 reasons；
- kernel-retained 128-bit one-shot token；
- absolute monotonic expiry；
- issuing manager capability authority incarnation。

core 同时保留 proposal 的精确副本和 manager authority incarnation。纯 core API 仍以完整 proposal 做
常量时间匹配；kernel syscall adapter 不把 token 当作用户可提交的 lookup key。propose 安装一个不可委托、
一次性的 proposal kobject capability，用户可见 proposal 中两个 token word 均清零；accept 只接收该 handle，
再从内核对象取得 retained proposal。换用另一 manager authority lineage 返回 terminal authority error。

accept 还重新验证当前 epoch、member generation 和 exclusive ownership。成功后 token 被消费；再次 accept
返回 `DEVICE_V1_STALE`。expired token 被消费。snapshot replacement 清除全部 token。tampered copy 不消费
retained valid proposal，避免未认证输入仅凭猜中 token 销毁别人的 proposal。

同一 group/member generation 同时最多存在一个 exclusive owner。accept 先验证全部 member 和 claim slot，
再一次写入 claim；失败不留下 subset ownership。

token 只是 core 内部的一次性索引，不再承担用户边界的不可猜测性安全声明。production 当前可在 CPU 支持时
混入 `RDRAND`，但没有可验证的 boot/UEFI RNG handoff 时，clock/address 混合不被描述为安全 entropy。
syscall 安全性来自不可伪造的 proposal capability、同一 manager capability lineage、owner identity 和
retained record 绑定，而不是猜测 token 的难度。

## 7. Revoke、Driver Death 与 Cleanup Plan

`device_v1_claim_revoke()` 验证 claim identity 与 owner。`device_v1_driver_dead()` 对指定 owner 的全部 claim
先计算数量、验证输出容量并 preflight 所有 generation/epoch，再开始 mutation，避免容量不足或 exhaustion
导致部分 revoke。

kernel adapter 还把 active claim 绑定到实际执行 accept 的 manager capability lineage。该 manager cap 被
close/revoke，或 manager process crash 导致 capability table teardown 时，dependency callback 进入同一
两阶段 revoke cleanup；driver owner 即使仍存活也不能留下 orphan claim。owner death subscription 继续独立
有效，任一端先死亡都只提交一次 revoke。

每个 revoked member generation 增加一，snapshot epoch 增加，全部 proposal 失效，claim 从 active table
移除。core 导出固定容量 cleanup plan；每个 resource entry 包含 device identity、旧/新 generation、
resource identity/type 和最低动作 mask：

| Resource | Minimum cleanup action |
|---|---|
| all | revoke authority |
| PIO/BUS_CONFIG/POWER | disable access |
| MMIO | unmap |
| IRQ | mask |
| RESET | reset |

plan 是mechanism adapter的待执行清单，不表示硬件动作已完成。当前core使用两阶段revoke：prepare将claim
冻结为`REVOKING`并导出plan，不修改generation/epoch；adapter完成PIO gate close、MMIO unmap、TLB ACK、
waiter/IRQ cleanup后才commit generation并删除claim。失败保持cleanup debt并由typed reaper重试，不能重新
derive、operation或claim。真实BAR cache alias和IRQ硬件cleanup仍必须由对应adapter Gate证明。

PIO gate由claim持有，按resource identity使用固定容量slot，状态为`OPEN/CLOSING/DRAINED`。active operation
count由adapter lock保护：begin在锁内完成authority/range验证、active增加和port计算，真实`in/out`在锁外执行，
end回锁减少active。revoke prepare在同一锁内关闭claim全部PIO gate；若存在在途operation则返回`EBUSY`作为
cleanup debt，不中和UART、不commit generation/epoch，也不等待。新operation立即返回`EKEYREVOKED`；最后一个
operation将gate推进到`DRAINED`后在锁外排队typed reaper。显式revoke同样总会为未完成cleanup排队，不要求用户
再次调用revoke。

## 8. Error 与 Transaction Rules

- 所有 output 仅在 `DEVICE_V1_OK` 时可作为新状态使用；driver-death 的 required plan count 是容量错误时的
  唯一例外。
- `STALE` 表示 epoch/generation/token 已过期或 token 已消费。
- `TAMPERED` 表示 opaque token 命中 retained proposal，但 authority 或绑定字段不一致。
- `ALREADY_CLAIMED` 表示 exclusive owner 冲突，或试图通过 snapshot replacement 改变 active member。
- `RIGHTS_EXPANSION` 与 `RANGE_EXPANSION` 明确区分两类 attenuation 失败。
- core identity/token counter/epoch/generation 不 wrap；embedding adapter 也不得把耗尽静默映射为新 identity。
- userspace cleanup 将 `ESTALE`、`EBADF`、`EKEYREVOKED` 统一视为 handle 已终止，不再重试形成 cleanup debt。

## 9. Host Gate

`regression/unittests/device_v1_test.c` 覆盖：

- malformed snapshot、重复 identity/resource、range、epoch 与 generation 单调性；
- isolation/reset/shared-resource 传递闭包与 reasons；
- tampered generation、subset accept、expiry、snapshot invalidation 和 token replay；
- same-generation exclusive owner；
- descriptor subrange 与 rights attenuation；
- owner mismatch、revoke generation update 和 typed cleanup actions；
- driver death 多 claim 容量 preflight 与 cleanup。
- PIO read/write在途、两个operation、begin-vs-close、owner death、manager detach、backend无adapter lock和
  capability close race；最后一个operation触发typed cleanup，不使用sleep/spin drain。

这些host tests不替代QEMU或真机证据。当前已有QEMU真实COM2 PIO/IRQ3、production VGA VRAM BAR末页
load/store和SMP MMIO revoke证据；IOMMU containment仍不在Phase 5范围，AHCI/virtio/ECAM等DMA或控制BAR没有
被授权，也不能由VGA证据推导为安全。

## 10. Synthetic Ring3 Production Lifecycle

production bootstrap 的 `reserved_authority0` 是 synthetic device manager capability。`production_init`
和 QEMU integration ring3 runner 都链接 `regression/user/synthetic_manager_v1.c`，kernel integration 不复制 manager
policy。helper 使用调用方提供的固定 workspace，无 malloc，并通过共享 `spawn_v1` 路径完成：

1. snapshot synthetic device/resource。
2. 创建 inert driver process、code/stack/bootstrap/thread。
3. 在 shared spawn 的 pre-start hook 中 propose owner、accept claim、derive resource。
4. 把 command receive、reply send 和 resource capability 在 start 前安装并按 `bootstrap_tag` patch。
5. start driver，经 control endpoints 执行 WRITE、READ、WAIT、ACK，验证 value 和 sequence。
6. terminate、`PROCESS_WAIT`，由 owner death revoke claim/resource；manager 持有的旧 resource read 和旧
   claim revoke 必须返回 `EKEYREVOKED`。
7. 重新 snapshot/propose/accept/derive/spawn generation 2，并重复协议验证。

production成功路径现使用COM2 lifecycle marker；旧 checkpoint 的早期稳定纵切是mediated PIO，两代driver
都执行16550 internal loopback并验证owner-death revoke。synthetic driver flat image
由 artifact gate 检查固定 RX、无 BSS、无 relocation、无 undefined symbol；production 与 integration isolation
gate 还要求 manager helper 位于 ring3 ELF 而不是 kernel policy namespace。

## 11. 历史阻断与关闭结果

以下项目曾阻断 Device V1 Gate。它们现用于说明机制重写必须保留的回归覆盖，不再是继续旧 ABI 的任务列表：

1. [x] address-space mapping registry已增加publication strong ref和锁内dispatcher pin；active unmap并发不再
   使用无保活裸mapping指针。
2. [x] proposal handle并发close与accept已使用capability consume/detach线性化：consume在
   derivation/table锁下验证handle、type、rights和authority并摘除entry；close与accept只有一个
   winner。accept消费后任一失败都会cancel proposal或revoke已建立claim并释放object，成功路径不再
   执行可能失败的proposal close。host与QEMU强制close-first/consume-first交错验证“成功可见claim，
   失败无claim”。
3. [x] MMIO已接入固定容量trusted physical interval/cache-type registry，descriptor base不再是map信任根；
   registry访问已加锁、顶端区间无溢出、runtime MMIO受firmware保护，publication update通过claim-level lease
   主动drain既存claim/PTE并等待TLB ACK。Production trusted publisher动态发现VGA BAR0末页并在direct-map
   quarantine后发布，ring3真实load/store/revoke marker已通过。该完成项只覆盖明确的无DMA VRAM页，不覆盖任意BAR。
4. [x] owner-death cleanup失败会交给typed reaper，并在成功后complete lifetime debt和继续process finalization。
5. [x] IRQ ARM/ACK使用hardware operation成功后的commit或可重试rollback，不先推进software sequence/state。
6. [x] cleanup action由adapter mechanism执行，失败形成kernel-owned typed cleanup debt；用户态不负责推进
   irreversible revoke transaction。

旧 V1 的 COM2 IRQ3、owner-death mask/unregister/UART neutralize、VGA MMIO load/store和完整software/QEMU
Gate已经完成。新 ABI 必须保持这些安全证据，但不得复制其 snapshot/index/逐资源derive workflow。

可读性、ownership、状态机和学习入口的完整问题清单见
`doc/archive/reviews/2026-07-learning-and-phase5-audit.md`的“2026-07 Phase 5 学习者走查”。
