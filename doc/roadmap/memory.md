# Address Space 与 Memory Object

本文记录 Zero 的用户/内核虚拟地址边界、address space、mapping、memory object、用户内存访问和 TLB 一致性约定。

## Page-granular Ownership Handoff Stream

状态：`DEFERRED FUTURE EXTENSION; NOT PART OF MEMORY OBJECT EPOCH 1`

基于`memory_object`的IPC未来可以支持按页流式所有权移交。该能力暂不进入基础ABI、基础实现或当前稳定性Gate。
未来若实现，它可以成为标准通道的默认可选优化：当数据流、rights、quota和硬件前置条件允许时，普通runtime/service protocol
应自动使用；应用不需要按设备特调。它必须仍由显式stream
object或typed memory-object mode表达，不能改变普通完整memory object、memory slice或普通mapping的语义。长期模型不
固定单向producer/consumer关系：任一受权端都可以在自己完成当前页后，把页所有权和访问权转给另一端，数据可以随所有权
方向流动。首版可以只实现有限方向、有限访问权限和有限回收操作，但不能把这些限制写死为对象模型。

```text
current owner owns page i and has the permitted mapping
    -> current owner completes/finalizes page i
    -> kernel revokes current owner effect and completes TLB/cache/DMA ordering
    -> page i ownership transfers to the other authorized endpoint
    -> new owner mapping becomes present with attenuated rights
    -> new owner reads or updates according to the transfer contract
```

消费者可以预留整个逻辑范围，但尚未移交的页必须是明确的non-present reservation，带有不可伪造的stream identity、
logical page index、object generation和fault mode。`page_t`、physical address和PTE pointer都是kernel内部实现细节，
不能成为consumer可保存或跨process传递的page identity。消费者访问未就绪页时，page-fault handler只有在该PTE属于有效stream
reservation、faulting access满足权限且page index仍处于`PENDING`时，才可建立fault participant并通过统一
`wait_operation`等待；普通未映射、权限错误、NX violation或stale generation仍然是普通fault，不能被解释成“等待数据”。

### Page State与方向

至少需要表达：

```text
UNAVAILABLE -> OWNED(A) -> FINALIZING(A -> B) -> OWNED(B)
                              \-> ERROR/CANCELLED/REVOKED
OWNED(B) -> FINALIZING(B -> A) -> OWNED(A)   # 首版可不实现，但状态和authority需预留
```

- `OWNED(endpoint)`页只能由当前owner按当前rights访问；owner完成页后不得继续写入或建立新的可写alias。
- 转移是kernel-owned commit，必须先确认producer没有其他可写alias，撤销所有producer mapping/effect并完成必要的
  TLB shootdown、cache ordering和device-DMA quiesce或同步，再发布消费者authority。普通shared writable alias不允许
  与该stream transfer并存。
- `FINALIZING`是独占转移闸门：同一stream/page的transfer、cancel、revoke、map/protect和owner-death cleanup
  只能有一个winner。winner确定后禁止创建新的producer writable alias；loser只能观察terminal state并幂等detach。
- alias检查覆盖所有受kernel记录的address-space mapping、derived slice、pinned/DMA view和controller lease；不能只
  检查发起transfer的单个process。若存在无法枚举或无法撤销的writable/DMA alias，transfer必须拒绝或进入quarantine。
- 新owner获得的rights由transfer contract决定，首版可以只授予bounded read authority；可写新owner、反向转移和page reuse
  可以延后实现，但必须有明确的reserved rights/operation slots，不能把对象模型固定成单向。
- stream mapping的“读未就绪页会等待”是该typed stream contract的一部分；普通完整memory object mapping不得出现同样的
  隐式等待。Runtime可以把stream read/等待封装成普通顺序读取接口，但必须保留deadline、cancel和terminal error语义。
- 页序号、stream generation、owner generation和终态错误必须进入typed state，不能靠普通`#PF`原因猜测。

### Cancellation、Backpressure与Failure

- 每一页最多一个owner；重复transfer、stale completion、跨generation fault和越权page index必须fail closed。
- stream必须支持端点error、端点cancel、任一owner death和terminal publication；
  任何等待中的fault participant必须得到唯一terminal result。
- consumer读取尚未移交页会阻塞当前thread并可被deadline、cancel、owner death或stream terminal state唤醒；
  不得在page-fault路径执行无界读取、filesystem、driver callback或普通IPC。
- 每个端点的transfer quota、outstanding reservation和reclaim quota必须有界。另一端不消费或窗口已满时，当前owner必须获得
  backpressure或显式`EAGAIN`，不能无限制地转移页。
- 允许按连续页或bounded batch提交，以摊薄每页锁、TLB和event成本；batch不能改变每页ownership和failure语义。
- 任一端点death、cancel和reservation timeout必须定义页最终归属：进入stream-owned quarantine、由存活端点显式
  reclaim或销毁；不能留下既无owner又可重新映射的page。

首个候选contract采用以下终态基线，除非真实consumer提出更严格需求：

| 事件 | `UNAVAILABLE`页 | `PENDING`页 | `FINALIZING`页 | `OWNED(other)`页 |
| --- | --- | --- | --- | --- |
| endpoint death/cancel | 释放reservation/metadata，保持不可fault | `STREAM_ERROR`并释放reservation，正在转移则等待winner | 等待当前winner完成，失败则quarantine | 已转移页进入quarantine，不自动返回 |
| survivor explicit reclaim | 释放reservation/metadata | `STREAM_ERROR`并释放reservation，正在转移则等待winner | 等待当前winner完成，失败则quarantine | reclaim后由survivor重新获得bounded authority |
| successful EOF | `EOF`并释放未使用reservation/metadata | `EOF`并释放未使用reservation/metadata | 当前transfer完成后发布EOF | 保持当前owner，按stream close回收 |
| revoke/timeout | terminal error并释放reservation/metadata | terminal error并释放reservation/metadata | 完成或quarantine，不报告成功 | 撤销后quarantine或销毁 |

任何terminal stream result必须包含stream generation、logical page range、first failure和ownership cleanup status。
`#PF`等待只能返回该typed terminal result，不能把EOF、cancel、peer death和普通fault混成同一个错误。

消费者或任一端点死亡/取消后，已移交页默认进入quarantine。存活端点只能使用独立、显式、可审计的reclaim authority
逐页或按bounded batch回收；stream不会自动把页返还给producer，也不会因为旧owner仍持有handle就恢复访问。reclaim
完成前，quarantine页不可映射、不可DMA、不可重新转移。若没有存活且有权的reclaimer，stream owner/supervisor负责最终
销毁；其死亡不能留下可复用的孤儿页。

### DMA与适用范围

被设备DMA写入的页只有在DMA ownership、cache coherency、write completion和device revoke语义闭合后才能转移。DMA
endpoint可以使用同一双向stream机制，但每次DMA方向必须在transfer authority中明确，并且设备不得保留旧owner的写权限。
不能把page handoff当作绕过pin、IOMMU、cache policy或driver quiesce的快捷路径。DMA、非一致性cache或无法证明alias
关闭时，只禁用page handoff层，仍可使用批量memory-object transfer、固定ring buffer或其他已证明的zero-copy路径，
不得直接退化为无界copy。首个候选consumer应是明确的producer/consumer流式数据服务；普通匿名共享内存、随机访问文件
映射和一般IPC默认仍使用普通memory object/slice。

该机制的主要收益是降低大对象首包延迟、避免中间copy并支持bounded pipeline；主要成本是每页状态/配额、可能的每页
TLB shootdown、fault wakeup、cache/DMA ordering和取消复杂度。实现应优先验证bounded batch、预取窗口和每CPU/每domain
accounting，避免逐页全局锁或逐页IPI。只有真实consumer证明这些收益超过批量memory-object transfer或固定ring buffer
时，才进入独立implementation contract；进入contract后，标准runtime默认对符合条件的stream选择该优化，不要求consumer
自行选择page protocol。

### Handoff Ordering Contract

具体架构的cache操作可以不同，但实现contract至少必须证明以下偏序；缺少任一步不得发布consumer mapping：

```text
producer stops writes / controller completes DMA
    -> persist or perform required cache ownership transition
    -> close producer writable and DMA mappings under stream gate
    -> complete TLB/IOTLB invalidation and required remote acknowledgements
    -> publish consumer page authority and present mapping
    -> consumer acquire barrier before reading
```

CPU-coherent但device-noncoherent平台仍需明确clean/invalidate方向；IOMMU平台必须证明requester detach或权限收窄、
IOTLB completion和late-DMA处理。Kernel不得在无法证明旧owner effect已消失时同时向consumer发布可读页。

### Resource Bounds

独立contract必须冻结或由创建参数绑定上限：logical pages、resident pages、page-state metadata bytes、outstanding
reservations、fault participants、pending notifications、batch pages、prefetch window、stream lifetime和accounting
domain。所有上限计入producer/consumer/domain quota；耗尽只能backpressure、`EAGAIN`或明确terminal failure，不能隐式
分配无界page metadata或wait operation。

## 固定 48-bit 用户虚拟地址 ABI

状态：`CONFIRMED`

### 决定范围

本决策确定 x86_64 用户态可使用的 canonical address 范围与 kernel half 的基本边界，不决定：

- ELF image、heap、stack 和 mmap region 的具体地址。
- kernel image、direct map、vmalloc 和 MMIO window 的具体高半布局。
- ASLR entropy 和随机化算法。
- 用户虚拟地址分配器的数据结构。
- 是否支持 32-bit compatibility process。

### 决策

Zero 初始和长期默认用户 ABI 固定使用低半 48-bit canonical virtual address range：

```text
user canonical lower half
    0x0000000000000000
    ...
    0x00007fffffffffff

non-canonical hole
    0x0000800000000000
    ...
    0xffff7fffffffffff

kernel canonical higher half
    0xffff800000000000
    ...
    0xffffffffffffffff
```

约定：

- 用户 mapping 只能位于低半 48-bit canonical range。
- 高半 canonical range 全部保留给 supervisor-only kernel mappings。
- 用户页表项不得把高半页面标记为 user-accessible。
- 当前实现只支持四级分页；固件已设置`CR4.LA57`时在boot早期明确panic。页表运行时代码不保留
  未验证的五级构造、遍历或销毁分支。
- 未来如果实现LA57，用户ABI仍保持48-bit lower-half boundary；LA57只能先用于内核physical direct
  map、kernel virtual layout或其他supervisor mapping扩展。
- 未来若确有需求扩大用户地址范围，必须作为显式 ABI 版本或 process property 单独设计，不能因运行机器是否支持 LA57 而静默改变。
- 用户最低页面范围保留不可映射 null guard；最少包含 virtual page zero。
- 用户最高边界附近保留不可映射 top guard，防止长度运算跨入 non-canonical hole 或 kernel range。
- 精确 guard 大小在后续布局议题确定，但所有公共验证 helper 必须使用统一常量，而不是散布 magic address。

### 采用原因

- 用户 pointer validation、loader、runtime 和 IPC descriptor 不依赖机器是否启用 LA57。
- 同一用户二进制和服务协议在不同 x86_64 平台保持相同地址语义。
- 高半全部为 kernel 可以简化 U/S permission auditing 和 canonical range checks。
- 128 TiB 用户地址范围足以满足当前系统目标。
- 未来LA57可以独立用于解决大物理内存direct map等内核需求，而不扩大用户ABI面。
- 预留 null/top guard 可以更稳定地检测空指针和边界 overflow。

### 不采用的方案

不采用用户地址范围随 LA57 自动扩展到 57-bit lower half 的方案。

主要原因：

- user/kernel boundary、pointer sanitizer 和 address allocator 会依赖启动机器。
- 同一进程镜像在不同机器上的可映射地址集合不同。
- IPC、debugger 和 core/fault record 处理需要额外区分 address-width mode。
- 当前没有需要超过 128 TiB 用户虚拟空间的具体需求。

也不采用把用户空间限制在明显小于低半 48-bit range 的固定窗口。

主要原因：

- 没有安全收益要求牺牲大量可用 VA。
- 具体 stack/mmap 隔离可以通过区域布局和 guard page 实现，不需要缩小整个 ABI range。

### 实现不变量

- 所有用户 RIP、RSP、FS base、用户 pointer 和 mapping range 必须先通过 canonical lower-half 验证。
- range validation 必须检查 `start + length` overflow，不能只验证起始地址。
- 长度为零的参数语义必须由各 syscall 明确规定，不能绕过 pointer validation 后被后续代码重新解释。
- 用户 mapping 的每一级 page-table entry 都必须满足 user-accessible chain 要求；kernel mappings 的 U/S 位必须关闭。
- 用户 mapping 不得覆盖 null guard、top guard、kernel half 或 non-canonical hole。
- kernel 不得通过仅比较单个地址来验证跨页 buffer；必须验证完整区间和访问类型。
- 未来LA57开关不得改变公开的用户地址上限常量。
- 用户返回 context 中的 RIP/RSP 超出用户范围时不得执行 `IRETQ/SYSRETQ`。
- 当前TLB shootdown和address-space active CPU tracking只对四级分页负责。未来引入五级模式时必须
  重新执行同等SMP Gate，不能把现有四级证明直接外推。

### 五级分页重评边界

当前四级`paging_create_pgd()`复制PML4 entries `[256, 511]`，其含义是共享48-bit canonical高半。
该操作不能原样用于五级分页：LA57下CR3指向PML5，root entries `[256, 511]`表示57-bit canonical
高半，不等于Zero当前从`0xffff800000000000`开始的48-bit kernel高半。

若未来重新实现LA57，至少必须明确构造：

```text
PML5[0]   -> process-private user PML4
PML5[511] -> shared or explicitly managed kernel PML4
```

其中user PML4只允许当前48-bit低半，kernel PML4只暴露明确的supervisor mappings。若kernel需要
扩展到多个PML5 entry，应使用显式kernel root-entry集合和传播协议，不能机械复制`[256, 511]`。
直接执行LA57工作还必须同时重做early page table、AP bootstrap、root create/destroy、canonical
validation、TLB shootdown和测试矩阵。
- 用户提供的裸地址只在其所属 process address space 内有意义，不能跨 process 解释。

### 专题影响

- `entry-abi.md` 的返回用户态验证必须使用统一 user range helper。
- `execution.md` 的 thread context 中 RIP、RSP 和 TLS base 必须限制在该范围。
- `capability.md` 和 `ipc.md` 不能把用户 virtual address 当作全局对象 identity。
- `testing.md` 需要覆盖 non-canonical pointer、跨 top boundary、overflow length、null page 和 kernel-half access。
- `phases.md` 的 Phase 1 page table 必须把高半映射设为 supervisor-only，并验证用户 fault isolation。

### 未决问题

- null guard 和 top guard 的精确大小。
- 用户 ELF、heap、shared mapping、stack 和 bootstrap page 的区域布局。
- PIE/ASLR 是否从 Phase 1 开始启用。
- 用户 stack 最大大小、增长方向和 guard policy。
- kernel high-half 的 image/direct-map/vmalloc/MMIO 具体布局。
- 在出现超过四级kernel VA/direct-map能力的真实需求后，是否以及如何重新实现LA57。

## 用户 Mapping 权限基线与 W^X

状态：`CONFIRMED`

### 决定范围

本决策确定普通用户 mapping 的默认 executable policy、Phase 1 的 W^X 要求和典型区域权限，不决定：

- memory object rights 的完整位集合。
- JIT/code generation 的最终 seal 和 transition API。
- file-backed executable mapping 的 pager 协议。
- execute-only mapping 是否支持。
- kernel text/data/direct-map 的精确 page permission 切分。

### 决策

Zero 从 Phase 1 起对用户 mapping 强制严格 W^X，并采用 NX-by-default：

- 同一用户 mapping 不允许同时具有 WRITE 和 EXECUTE 权限。
- 普通 map/protect 接口不得创建 RWX mapping。
- 未显式请求并获准 EXECUTE 的用户 mapping 必须设置 NX。
- 用户 stack、heap、anonymous memory、shared memory 和普通 writable data 均为 RW + NX。
- 用户 executable code 为 R + X，不可写。
- 用户 read-only data 为 R + NX。
- guard page 不 present，不以仅清除 READ/WRITE 模拟。
- kernel 为用户 process 建立的 bootstrap data、IPC buffer 和 capability descriptor pages 默认不可执行。
- MMIO mapping 必须 NX，即使底层 resource 可读写。

典型权限：

```text
ELF text       R-X user
ELF rodata     R-- user, NX
ELF data       RW- user, NX
heap           RW- user, NX
stack          RW- user, NX
shared memory  RW- or R-- user, NX
MMIO           RW- or R-- user, NX, explicit cache type
guard          not present
```

ELF/loader 构造 executable image 时，不直接映射 RWX：

```text
create/map writable NX pages
    -> copy and relocate image
    -> validate final segments
    -> protect code mapping to RX
    -> start thread
```

从 writable NX 到 executable RX 的转换必须执行所需 page-table synchronization 和 TLB invalidation。

未来支持 JIT 时，必须使用显式的 write-to-execute transition、seal 或双 mapping policy。不能通过放宽普通 map flags 允许长期 RWX。

### 采用原因

- 防止用户进程把可写数据页直接作为代码执行，降低代码注入面。
- 从 Phase 1 建立正确 ABI，避免 runtime 和 loader 先依赖 RWX 后再难以收紧。
- NX-by-default 让 executable permission 成为显式授予，而不是遗漏 flag 时的默认结果。
- loader 的 writable-build、RX-finalize 流程足以加载静态和动态重定位代码。
- MMIO、stack 和 shared IPC memory 不应成为意外执行来源。

### 不采用的方案

不采用 Phase 1 暂时允许 RWX、以后再收紧的方案。

主要原因：

- 用户 runtime、loader 和测试容易形成对 RWX 的长期依赖。
- 后续收紧会变成用户 ABI 破坏，而不是内部加固。
- 页表和 protect API 从一开始就需要正确表达 execute permission，额外实现成本有限。

不采用通过普通“特权 process” capability 直接允许长期 RWX 的方案。

主要原因：

- RWX capability 一旦泄漏会直接扩大代码注入能力。
- JIT 需要的是受控状态转换和 cache/TLB synchronization，不是永久绕过 W^X。
- driver 和系统服务没有创建 RWX 页面的正常需求。

### 实现不变量

- page-table API 必须拒绝用户 mapping 中 WRITE 与 EXECUTE 同时出现。
- 用户 mapping 默认 NX；调用方省略 execute flag 时不能得到 executable page。
- `protect` 不能通过一步请求产生 RWX 中间态。
- writable-to-executable 转换完成 TLB shootdown 前，不能认为旧 writable translation 已失效。
- executable mapping 的 backing memory 必须满足来源和 rights policy，不能仅因 caller 请求 EXECUTE 就授权。
- process 没有 target mapping right 时，不能修改其 segment permissions。
- shared memory 在一个 process 中映射 RX，不自动允许其他 process 获得 EXECUTE。
- kernel copy_to_user 或 loader 写入只能发生在 writable mapping 阶段。
- thread start 前，entry RIP 所在 mapping 必须 user-accessible 且 executable，但不可写。
- user RSP 所在 mapping 必须 user-accessible、writable 且 NX。
- MMIO、kernel-shared metadata 和 kernel entry stack 永远不得作为用户 executable mapping。
- W^X violation 必须返回稳定错误，不能静默删减 caller 请求的权限。

### 专题影响

- `entry-abi.md` 的 thread start validation 必须检查 RIP mapping executable、RSP mapping writable/NX。
- `capability.md` 需要把 memory object 的 WRITE 与允许建立 EXECUTE mapping 的 authority 分开表达。
- `services.md` 的 loader 必须先构造 writable NX image，再 finalize 为 RX/R+NX/RW+NX segments。
- `device.md` 的 MMIO mapping 必须固定 NX，并受 cache-type policy 约束。
- `testing.md` 需要验证 RWX request 被拒绝、stack execute fault、code write fault 和 protect shootdown。
- `phases.md` 的 Phase 1 ELF loader 不得依赖 RWX shortcut。

### 未决问题

- JIT 使用同一 mapping 的 staged transition，还是 writable/executable 两个互斥 alias。
- executable authority 是 memory object right、process right，还是 loader 专用 operation。
- execute-only page 是否值得支持。
- file-backed executable mapping 的内容验证和 page cache ownership。
- 修改 executable mapping 时是否需要显式 instruction-cache synchronization abstraction，以支持未来非 x86 架构。

## Executable Mapping 的显式 Seal

状态：`CONFIRMED`

### 决定范围

本决策确定 loader 构造 executable mapping 的最终提交点，以及 seal 对普通 process/memory 权限的不可逆语义，不决定：

- seal syscall 的名称和参数。
- executable authority 的具体 capability right。
- JIT object 和动态代码生成协议。
- debugger software breakpoint的具体 overlay 数据结构。
- file-backed executable mapping 的 pager 实现。

### 决策

executable image 使用显式 seal 提交：

```text
map writable + NX
    -> copy image
    -> apply relocations
    -> validate final content and segment boundaries
    -> change final code mapping to RX
    -> seal executable range/object
    -> allow thread start at sealed entry
```

seal 语义：

- seal 是普通 memory/process 管理权限下不可逆的状态转换。
- sealed executable mapping 不得重新获得 WRITE。
- sealed executable backing range 不得 resize、truncate 或以会改变 executable bytes 的方式重绑定。
- 普通 map/protect 接口不能撤销 seal。
- 复制或转移 capability 不能增加突破 seal 的权限。
- 普通 thread 的 initial RIP 必须位于已 seal、user-accessible、executable 且不可写的 mapping。
- 共享 executable backing object 被 seal 后，任一普通映射者都不能修改其内容。
- seal 不关闭或弱化 NX/W^X；它在 W^X 基础上提供最终代码完整性边界。

seal 不等于禁止系统进行受控调试。debugger 对 sealed code 的修改不通过普通 WRITE/protect 权限完成，而通过独立、目标绑定的 debug capability 和内核 debug mechanism 完成。该机制不得把 sealed mapping 暴露为用户可见 RWX，也不得默认修改共享 executable backing page。

### 采用原因

- loader 在重定位期间仍可使用 writable NX mapping，不需要提前永久锁定半构造 image。
- 显式提交点清楚区分 construction phase 和 executable phase。
- thread start validation 可以要求 entry mapping 已完成最终 seal。
- seal 后普通 process compromise 不能仅凭残留 mapping/protect authority 修改已执行代码。
- debugger 可以通过正交 debug authority 工作，不需要破坏全系统 W^X 和 seal 语义。

### 不采用的方案

不采用 mapping 第一次获得 EXECUTE 就自动永久 seal。

主要原因：

- loader 的验证、重定位失败回滚和多 segment 原子提交更难组织。
- execute permission 与 image 最终提交不是完全相同的生命周期事件。
- 显式 seal 可以把多个 mapping 的最终状态作为 loader transaction 的明确边界。

不采用持有普通 process protect right 即可把 sealed RX 改回 writable NX。

主要原因：

- protect authority 泄漏会直接变成修改已执行代码的能力。
- sealed code 的完整性无法成为稳定安全不变量。
- debugger、JIT 和 loader 的特殊需求应由专门协议表达，而不是削弱普通 mapping API。

### 实现不变量

- seal 前 mapping 仍必须遵守 W^X，不能用 RWX 作为中间态。
- seal 提交必须验证目标范围当前不可写且具有允许的 executable backing authority。
- seal 后所有普通 WRITE、resize 和重新绑定请求必须稳定失败。
- seal 状态必须属于内核可信 metadata，不能由用户 descriptor 声称。
- seal 与 capability transfer、mapping creation 和 process teardown 的竞争必须有唯一原子结果。
- shared sealed backing object 不能因某一 process 的 debug 操作被全局修改。
- thread initial start 时必须重新验证 RIP mapping 的 seal、execute、user 和 non-write 属性。
- debug patch 不得改变 backing object 的普通 seal 状态。
- process exit 后，private debug overlay 和 sealed mapping references 必须按对象生命周期安全释放。

### 专题影响

- `entry-abi.md` 的 thread start validation 增加 executable seal 检查。
- `capability.md` 需要区分 WRITE、MAP_EXECUTE 和 SEAL 等 authority，具体划分后续确认。
- `services.md` 的 loader 负责执行 image finalize 和 seal，然后才启动首个 thread。
- `debugging.md` 定义不破坏普通 seal 的 debug attach 和 code patch authority。
- `testing.md` 需要验证 seal 后 write/protect/resize/transfer escalation 均失败。

### 未决问题

- seal 作用于整个 memory object、指定 page range，还是独立 executable image object。
- 多个 code/rodata/data segment 的 seal transaction 如何原子提交。
- dynamic linker 在 process 内运行时由谁持有 finalize/seal authority。
- JIT 是否使用独立 code object 和一次性 seal，还是支持受控多代 code replacement。
- debug overlay detach 后如何恢复原始 sealed page 和 instruction state。

## Experimental Memory Slice Epoch 1

状态：`CONFIRMED`

Historical Phase 3 V1引入该模型；active native接口现为Experimental Memory Slice epoch 1。它使用独立、
immutable、capability-visible memory-slice kobject。slice持有parent memory object strong reference，并在
内核可信metadata中固定page-aligned offset、length和
maximum mapping protections。

Slice 是强制 authority 边界，不是 IPC descriptor 中可由 sender 重新声明的元数据：

- `offset + length` 必须检查 overflow，范围完整落在 parent logical size 内。
- V1 length 必须 non-zero，且 attachment range 必须已 committed。
- map 只能建立该 slice 固定 object range 的 mapping，不能通过参数扩大。
- requested protections 必须是 slice maximum protections 的子集，并继续满足 parent seal 和 W^X。
- slice 不能 commit、seal、resize 或创建子 slice。
- parent capability close/revoke 不销毁已创建 slice；slice 自身持有 parent strong reference。
- slice capability close/revoke 不追溯撤销已经提交的 address-space-owned mapping。
- IPC receive 只安装 slice capability，不自动选择 VA 或建立 mapping。

该语义明确区分三件事：slice是mapping creation authority，address-space mapping是ongoing effect，
unmap/protect/terminate或owner-bound lease才是effect lifetime control。普通RAM mapping可以保持“source
capability revoke不追溯撤销effect”的语义，但MMIO、DMA、IRQ、debug overlay和owner-bound shared mapping
必须通过独立mapping/lease/claim lifetime提供可验证revoke postcondition；不能把关闭source capability描述成
已撤销所有既有effect。

选择独立 slice kobject，而不是在 Phase 3 同时把通用 capability entry 扩展为任意 object scope，
用于把 memory range 强制语义局部化，避免将 IPC transaction、capability scope 和 VM mapping 三项
高风险重构绑定在一起。长期若增加通用scoped capability，也不能静默改变epoch 1 slice ABI；不兼容变化
必须推进experimental epoch。

当前精确syscall、rights和descriptor见`doc/abi/experimental/ipc.md`；历史checkpoint见
`doc/abi/checkpoints/phase3-v1.md`，只描述旧commit。

## 基础 Memory Object 的 Backing 边界

状态：`CONFIRMED`

### 决定范围

本决策确定基础 memory object 表示的物理资源类型，以及 MMIO、DMA 和 file-backed memory 是否复用同一基础对象，不决定：

- 普通 RAM pages 是 eager 还是 lazy allocation。
- memory object 的 resize 和 page commitment API。
- page array、radix tree 或其他内部索引结构。
- file-backed pager protocol。
- DMA object 和 MMIO resource capability 的具体接口。
- copy-on-write 和 snapshot。

### 决策

Zero 的基础 memory object 只表示由内核普通物理内存管理器拥有和记账的 RAM pages：

- backing pages 来自普通可分配 RAM，而不是设备 BAR、任意 physical range 或未受管固件内存。
- memory object 具有明确 byte size，并按 page 管理其 backing。
- memory object 可以在同一 process 或多个 process 的 address space 中建立独立 mapping。
- 每个 mapping 独立选择 virtual address、offset、length 和不超过 object/capability authority 的 protection。
- memory object 可以作为 ELF/image 构造、anonymous memory、shared memory、IPC bulk payload 和普通 bootstrap data 的基础。
- memory object 生命周期独立于任一 mapping；关闭一个 mapping 不自动销毁仍被 capability/reference 持有的 object。
- backing page 在 object、mapping、pin 或其他合法 reference 仍存在时不得返回物理 allocator。
- memory object 支持 seal metadata；executable seal 的范围粒度后续继续确认。

以下资源不伪装为普通 RAM memory object：

- MMIO 使用 device/MMIO resource capability 和专用 mapping path。
- DMA 使用 DMA object，负责 pin、direction、device/domain 和 IOVA 生命周期。
- 任意 physical address 不通过通用 memory object 暴露给用户态。
- file-backed memory 不让基础 object 理解文件、inode 或 filesystem protocol；以后通过明确的 pager/backing extension 或独立对象类型实现。

关系：

```text
RAM memory object
    -> ordinary managed pages
    -> anonymous/shared/image/IPC mappings

MMIO resource
    -> device-owned physical range
    -> cache-type constrained MMIO mapping

DMA object
    -> pinned pages + device/domain + IOVA
    -> explicit teardown ordering

file-backed mapping
    -> future pager/backing protocol
    -> not embedded filesystem logic in base memory object
```

### 采用原因

- 普通 RAM、MMIO 和 DMA 的权限、cache type、回收和撤销规则本质不同。
- 基础 memory object 保持简单，适合作为 capability transfer 和 shared memory 的通用对象。
- MMIO 需要绑定 device resource ownership，不能仅凭普通 MAP right 建立。
- DMA 需要 pin accounting、IOMMU mapping 和 device quiesce，不能由普通 mapping 生命周期隐式表达。
- file-backed fault 需要与 filesystem/page-cache/pager 协议交互，不应让 ring 0 理解 inode 或文件路径。
- 专用对象可以在 API 层保持明确的权限边界，避免一个接受任意 backing/type/flags 的危险通用 map 接口。

### 不采用的方案

不采用一个统一 memory object 从一开始同时表示 RAM、MMIO、DMA 和 file-backed backing。

主要原因：

- 通用 rights 很难同时安全表达 WRITE、EXECUTE、device access、pin 和 pager authority。
- object destroy 必须按 backing type 分叉复杂 teardown，容易出现错误回收顺序。
- MMIO cache attributes 和 device revocation 与普通 RAM mapping 不兼容。
- DMA page ownership和 CPU mapping reference 不是同一概念。
- file-backed object 会把高层 filesystem policy带入基础内核对象。

也不采用 Phase 1 只提供“直接向 process 分配并映射匿名页”、以后再抽象 object 的方案。

主要原因：

- ELF loading、shared bootstrap、IPC payload 和跨进程 mapping 会很快需要稳定 backing identity。
- 直接 mapping API 会把 page ownership 绑定到 address space，随后迁移到 object model 时需要重写生命周期。
- 从一开始使用最小 RAM object 可以避免形成不可转移的私有页特例。

### 实现不变量

- 普通 memory object 只能引用由内核普通 RAM allocator 管理的合法 pages。
- 用户不能通过 memory object create/import 传入任意 physical address。
- object size、page count、offset 和 mapping length 运算必须检查 overflow 和 page alignment。
- mapping protection 必须同时受 object state、capability rights、process mapping right 和 W^X policy 限制。
- object 被多个 process 映射时，每个 mapping 必须有独立 metadata 和 teardown。
- object backing page 在最后一个 object/page reference 释放前不得归还 allocator。
- executable seal、read-only seal 或未来 resize seal 必须存储在内核可信 object metadata。
- MMIO mapping 不得通过普通 memory object map path 建立。
- DMA pin 不得仅通过普通 mapping reference 表达，必须由 DMA object/reference 单独记账。
- file-backed pager 以后加入时不能让 filesystem service 向内核传递裸 kernel pointer 或任意 physical page ownership。

### 专题影响

- `capability.md` 需要为普通 memory object 定义 create/map/share/seal rights，并与 MMIO/DMA rights 分离。
- `ipc.md` 的 Phase 3 大 payload 使用 immutable memory-slice capability；普通 RAM memory object
  仍是 slice 的 backing identity。
- `services.md` 的 loader 使用 RAM memory object 构造和 seal image。
- `device.md` 必须定义独立 MMIO resource 和 DMA object，不能复用普通 memory map syscall 绕过 ownership。
- `testing.md` 需要覆盖跨 process mapping、independent protection、mapping teardown 和 object lifetime。
- `phases.md` 应在 capability/IPC 大对象传输前建立最小 RAM memory object。

### 未决问题

- object 是否允许 grow/shrink，以及 seal 后的规则。
- sparse object 是否进入基础实现。
- memory object page metadata 使用连续 array 还是稀疏索引。
- object mapping 是否允许同一 process 内 alias，以及如何执行 W^X alias policy。
- read-only、write seal 和 executable seal 的统一状态模型。

## Memory Object Size 与 Commitment 分离

状态：`CONFIRMED`

### 决定范围

本决策确定 memory object 的逻辑 size、backing page commitment 和 zero-fill 时机，不决定：

- commit syscall 的名称和 descriptor ABI。
- object grow/shrink。
- 自动 lazy commit mapping policy。
- overcommit、swap 或 page reclamation。
- huge page commitment。
- file-backed pager fault。

### 决策

memory object 的逻辑大小与物理页面 commitment 分离：

- object create 定义 page-aligned logical size，但不要求立即分配全部 backing pages。
- 未 committed range 在 object metadata 中明确表示为 absent/uncommitted。
- 显式 commit 操作为指定 page-aligned range 分配普通 RAM pages。
- 新 committed pages 在操作对用户可见前必须完成 zero-fill。
- commit 对请求范围呈现全有或全无语义；失败时不能留下调用者不可预期的部分 commitment。
- 已 committed range 的重复 commit 要么是幂等成功，要么返回明确状态；具体 API 以后确定，但不能重复分配新 page 覆盖原内容。
- mapping 可以覆盖 object logical range，但访问 uncommitted page 的行为必须由 mapping policy 明确。
- Phase 1 不启用自动 lazy commit；访问 uncommitted page 视为未处理用户 page fault。
- 以后可以增加允许 fault-time zero-page/lazy commit 的 mapping/object policy，但必须明确 quota reservation、OOM、并发 fault 和 cancellation 语义。

Phase 1 loader 流程：

```text
create object with logical size
    -> explicitly commit image pages
    -> zero-filled pages become available
    -> map writable NX
    -> copy/relocate
    -> protect/seal final segments

create stack object
    -> explicitly commit initial stack pages
    -> map RW + NX with guard

create bootstrap object
    -> explicitly commit all required pages
    -> fill bootstrap data
    -> map with final protection

validate all required pages committed
    -> thread_start
```

### 采用原因

- 大 object 不必在 create 时立即消耗全部 physical memory。
- loader 可以在 thread start 前显式发现 allocation failure，避免首个 instruction 或 stack access 才 OOM。
- commit 提供明确的 zero-fill 和 quota accounting 点。
- logical size 稳定后，可以逐步增加 sparse/lazy behavior，而不修改 object identity 和 mapping API。
- Phase 1 不需要在 page-fault path 中实现 allocator failure、并发 commit 和 process quota rollback。

### 不采用的方案

不采用 create 时无条件 eager 分配全部 pages。

主要原因：

- 大 shared object、未来 sparse object 和预留地址范围会浪费物理内存。
- create size 与实际使用量无法分开记账。
- 以后增加 lazy allocation 会改变 create failure 和 zero-fill 语义。

Phase 1 不采用所有页面首次访问自动 lazy allocation。

主要原因：

- page fault handler 立即需要处理 OOM、quota、并发 fault 和 teardown race。
- process 可能在已经运行并产生副作用后才发现关键 stack/image page 无法分配。
- fault-time allocation 扩大初始 ring3 bring-up 的调试面。

### 实现不变量

- object logical size 和 committed page set 必须在内核可信 metadata 中分开记录。
- commit range 必须 page-aligned、位于 object size 内，并检查 offset + length overflow。
- 新 page 在安装到 object page index 前必须清零，或保证其他 CPU/process 在清零完成前不可见。
- commit failure 必须回滚本次新分配 pages 和 quota reservation。
- 并发 commit 同一 page 只能安装一个 backing page，其他竞争者不能泄漏 page 或覆盖内容。
- committed page 在 object reference、mapping、pin 或其他合法 reference 存在时不得释放。
- uncommitted page 不能意外映射到未清零的 allocator memory。
- Phase 1 thread start validation 必须确认 entry、initial stack 和 required bootstrap ranges 已 committed。
- uncommitted fault 不能被错误记录为 kernel page-table corruption；它是明确的 object/mapping state。
- 以后增加 lazy commit 时，不能绕过 process/object quota 和 zero-fill 保证。

### 专题影响

- `entry-abi.md` 的 initial thread context validation 需要检查关键 mappings 已 committed。
- `capability.md` 需要定义谁拥有 COMMIT authority，以及 authority 是否可转移/衰减。
- `services.md` 的 loader 显式 commit image、stack 和 bootstrap ranges。
- `ipc.md` 发送 memory slice 时必须验证 attachment range 已 committed，或协议明确允许 sparse input。
- `testing.md` 需要覆盖 commit rollback、zero-fill、concurrent commit、uncommitted fault 和 quota failure。
- `phases.md` 的初始实现可以先用简单 page array，支持 create/commit/map/unmap，不要求 lazy fault。

### 未决问题

- commit authority 是独立 right，还是包含在 resize/write-management right 中。
- decommit 是否支持，以及对现有 mappings、pins 和 contents 的语义。
- object grow 后的新范围默认 uncommitted；shrink 如何处理 mappings。
- commit 是否允许指定 physical constraints，例如 DMA32；普通 object 默认不应承担 DMA policy。
- lazy commit 是否要求 create/commit 时预留 quota，还是 fault 时实时申请。
- 全零 committed pages 是否可以内部共享只读 zero page，并在写入时 copy-on-write。

## Mapping 地址选择与冲突语义

状态：`CONFIRMED`

### 决定范围

本决策确定普通 memory mapping 的地址选择模式、hint 语义和已有 mapping 冲突行为，不决定：

- 用户 VA allocator 的 tree/interval 数据结构。
- ELF、heap、stack 和 mmap region 的具体地址布局。
- ASLR 算法。
- atomic mapping replacement 的 API 和支持对象。
- guard reservation 是否作为独立 mapping object。

### 决策

普通 mapping 支持两种明确模式：

```text
ANYWHERE
FIXED_NOREPLACE
```

#### ANYWHERE

- caller 提供 length、alignment 和可选 address hint。
- 内核在目标 process 允许的用户 VA range 内选择完整空闲区间。
- 返回实际选择的 base address。
- hint 只是搜索偏好，不保证命中。
- 内核选择必须满足 alignment、guard、user range、mapping safety constraints和mapping authority；ASLR、image、
  stack、heap和mmap region placement policy由loader/runtime决定，不由kernel按ABI或profile选择。
- ANYWHERE 不得覆盖或拆分已有 mapping。

#### FIXED_NOREPLACE

- caller 提供精确 page-aligned base address 和 length。
- 只有完整目标范围当前空闲且满足所有 policy 时才成功。
- 与任意已有 mapping、guard reservation 或保留范围重叠时稳定失败。
- 不执行隐式 unmap、truncate、split 或 replace。
- 适用于非 PIE image、固定 ABI page、明确 stack layout 和 loader 构造。

普通 map 接口永不隐式覆盖已有 mapping。

需要替换现有 mapping 的场景，例如：

- debug private executable overlay。
- future pager page replacement。
- atomic image replacement。
- copy-on-write resolution。

必须使用专用 atomic replace mechanism。该机制单独验证旧 mapping identity/generation、expected range、new backing、permissions 和 shootdown，不复用普通 FIXED map 形成 `unmap + map` 窗口。

### 采用原因

- ANYWHERE 支持 ASLR、普通 shared memory 和 runtime 自动分配。
- FIXED_NOREPLACE 支持 loader 和固定 ABI，同时不会误删现有 mapping。
- 显式 no-replace 避免错误地址参数成为任意内存覆盖原语。
- 并发 loader/runtime mapping 时，冲突结果清晰且可重试。
- 专用 atomic replace 可以保证 executable/debug/pager 场景不存在短暂无映射或错误权限窗口。

### 不采用的方案

不采用所有 mapping 地址必须由 caller 精确指定。

主要原因：

- 每个 runtime 都需要重复实现安全 VA allocator 和并发冲突处理。
- ASLR 和 guard placement 难以形成统一 policy。
- service/IPC shared mapping 的调用者通常只需要任意合适地址。

不采用所有 mapping 地址都由内核决定且 fixed address 只作为 hint。

主要原因：

- 非 PIE image 和某些明确 ABI mapping 需要精确位置。
- loader 必须能够验证并构造固定 virtual layout。
- hint 失败后静默换址可能产生不可执行 image，而不是明确错误。

不采用类似传统 `MAP_FIXED` 的隐式覆盖语义。

主要原因：

- 一个错误 pointer 可以静默销毁 stack、code 或 bootstrap mapping。
- unmap old + map new 的中间状态与其他 CPU、fault 和 debugger 竞争复杂。
- replace 需要比普通 map 更强的 authority 和事务验证。

### 实现不变量

- 所有 mapping range 必须 page-aligned并检查 base + length overflow。
- ANYWHERE 返回范围必须完整位于统一 user range，且不触碰 null/top guard。
- FIXED_NOREPLACE 与任何现有 mapping/reservation 重叠时不得产生部分修改。
- map failure 不能留下部分 PTE、mapping metadata 或 object references。
- mapping metadata 的插入与页表安装必须具有定义明确的提交/rollback 顺序。
- 普通 map 不得隐式调用 unmap existing range。
- concurrent map 同一空闲范围只能有一个成功者。
- address hint 不能绕过 alignment、W^X、object rights 或 process mapping rights。
- atomic replace 以后实现时必须验证 expected old mapping identity/generation，防止 ABA replacement。
- replacement 对 active CPUs 完成 TLB shootdown 前，不得释放旧 backing 或恢复目标执行。
- kernel internal mapping API 与 user mapping API 必须分开，不能用 ANYWHERE/FIXED 用户 flags 映射任意 kernel physical page。

### 专题影响

- `entry-abi.md` 的 loader/thread bootstrap 可以对固定 ABI range 使用 FIXED_NOREPLACE。
- `services.md` 的 loader 对 PIE image 可使用 ANYWHERE，对固定 image 使用 FIXED_NOREPLACE。
- `debugging.md` 的 code overlay 使用专用 atomic replace，不调用普通 fixed map 覆盖 sealed code。
- `capability.md` 需要区分普通 MAP authority 和更强的 REPLACE authority，若后者公开。
- `testing.md` 需要覆盖 overlap、concurrent map、hint fallback、fixed collision、rollback 和 replace ABA。
- `phases.md` 的初始 VM allocator 至少实现空闲区间查询、ANYWHERE 和 FIXED_NOREPLACE。

### 未决问题

- ANYWHERE 默认 alignment、large alignment 上限和 hint 搜索方向。
- guard reservation 是特殊 mapping metadata 还是 allocator reservation。
- process/loader placement hint与kernel safety constraints的最终分界。
- atomic replace 是否只允许内核内部机制，还是向 pager/debug capability 受控开放。
- mapping metadata generation 的位宽和更新规则。
- 同一 object 在同一 process 多次 alias mapping 的限制。

## 当前 Address Space 的 Fault-Safe User Copy

状态：`CONFIRMED`

### 决策

每个 process address space 包含统一的 supervisor-only kernel high-half mappings。因此 CPU 正在使用目标 process CR3 时，ring 0 可以通过该 process 的低半 virtual address直接访问其用户 mapping。

但所有来自用户态的 pointer/buffer/string/descriptor 访问必须通过统一 fault-safe user-copy abstraction，普通 kernel code 不得直接解引用用户 pointer。

基础 helper：

```text
copy_from_user
copy_to_user
clear_user
copy_string_from_user
validate_user_range
```

Phase 1 推荐语义：

```text
validate canonical lower-half range
    -> check start + length overflow
    -> enter controlled user-access region
    -> direct copy using current address space
    -> user-access page fault uses exception fixup
    -> return success or -EFAULT
```

- 不要求每次 copy 前完整 walk 所有 PTE；硬件实际访问检查和 fault-fixup 提供最终验证。
- syscall descriptor 必须先复制到 kernel-owned buffer，再从稳定副本验证和使用，避免重复读取造成 TOCTOU。
- copy helper 不在返回后保留裸 user pointer。
- 长期共享、大 payload、跨 process 共享和异步 I/O 使用 memory object capability/slice，而不是让 kernel 长期 pin 或保存普通用户地址。
- `ipcbuf`/memory object 解决长期共享和大数据生命周期，但不能替代所有短小 syscall 参数的安全 copy。
- 跨 process 调试/管理访问使用专用 process/debug mechanism，不允许普通 kernel caller 随意切 CR3 后解引用另一 process pointer。

### Mapping 并发

同 process 其他 thread 可能并发 unmap/protect。user-copy 必须使用明确同步策略：

- copy path 与 mapping mutation 建立 address-space read-side stabilization，或使用可恢复 fault/sequence retry protocol。
- 不在持有不允许 fault/block 的 spinlock 时执行可能 page fault 的 user copy。
- mapping 在 copy 中途失效时，helper 返回明确 failure/partial result policy；Phase 1 建议基础 fixed-size descriptor copy 全部失败，不向 caller 暴露半初始化 kernel struct。
- 需要跨 syscall 长期稳定的内存必须转为 memory object mapping/pin，而不是依赖一次 range validation。

当前实现已经选择address-space user-return writer作为需要预解析backing的有界output transaction的
mapping-mutation gate。它取得active reference、验证完整可写PTE并阻止unmap/protect/teardown替换backing，
直到transaction release。它不是一般page pin，也不阻止已经在用户态运行的sibling或shared alias观察/修改
bytes。普通短user copy仍使用fault fixup；只有状态改变型syscall需要在不可逆commit窗口执行非失败发布时才
使用该transaction。

### SMAP 准备

Phase 1 helper API 必须为以后启用 SMAP 保持单一入口：

```text
stac
    -> minimal fault-safe copy region
clac
```

- AC flag 不能跨 block、schedule 或返回用户态泄漏。
- exception fixup 必须恢复 user-access state。
- 不允许各子系统自行散布 `STAC/CLAC`。

### 采用原因

- 直接使用当前 CR3 的用户 mapping 性能好，不需要 bounce address space 或逐页预遍历。
- fault fixup 把坏用户 pointer 转换为 syscall `-EFAULT`，而不是 kernel panic。
- kernel-owned descriptor copy 消除常见用户并发修改 TOCTOU。
- memory object 保持其擅长的长期共享语义，user-copy 保持短参数接口简单。
- 统一 helper 为 SMAP、统计和 fault injection 提供集中控制点。

### 实现不变量

- user-copy 必须验证完整 range 和 overflow，不能只验证起始地址。
- kernel-mode user-access fault 只有在明确 fixup region 内才能转换为 `-EFAULT`；其他 CPL0 page fault 仍为 kernel bug。
- user-copy 不得访问 kernel half 或 non-canonical range。
- copy_from_user 的 destination 必须是 kernel-owned valid buffer。
- descriptor 验证后只能使用 kernel copy，不能再次读取用户原结构作关键决定。
- user pointer 不得存入长期 kernel object 作为跨 syscall identity。
- user-copy active 状态必须 per-CPU/per-thread正确处理 nested exception。
- copy helper 不得在 active kernel SIMD section 或不允许 fault 的 context 中调用，除非以后明确支持。
- mapping teardown 和 user-copy 竞争不能造成 kernel use-after-free 或访问已重分配 physical page。
- 将来启用 SMAP 后，普通 kernel code 默认不能访问 user pages。

### 专题影响

- `entry-abi.md` 的 syscall dispatcher 使用 user-copy helper 读取 descriptor和写回结果。
- `execution.md` 的 kernel preemption/blocking 规则需要定义 user-copy critical region。
- `ipc.md` 的 inline descriptor 使用 copy，大 payload 使用 memory object attachment。
- `debugging.md` 的跨 process access 使用专用目标检查，不复用 current-process user pointer helper。
- `testing.md` 需要覆盖跨页 bad pointer、concurrent unmap、partial range、non-canonical address、fixup 和未来 SMAP。

### 未决问题

- 普通fault-safe user copy是否进一步使用sequence retry；当前有界output transaction已使用user-return writer。
- large copy 是否允许返回 partial byte count，基础 syscall descriptor copy 默认全失败。
- 大于4 KiB、非RAM、分散range、shared alias原子观察和持久结果是否统一改用immutable result/completion object。
- user-copy 是否使用手写汇编 exception table，还是统一 fault context metadata。
- 是否引入 annotated `user_ptr<T>` 类型帮助静态审计。

### Phase 3 Receive Result Delivery 补充

Phase 3 endpoint receive 需要写回 inline payload、metadata 和 receiver-local capability handles。
因此实现前必须补齐 fault-safe `copy_to_user`，并明确 writable user range 与 concurrent
unmap/protect 的稳定化协议。

状态改变型 receive 不允许：

```text
publish target capability / dequeue message
    -> copy_to_user fails
    -> caller 无法判断 commit 是否发生
```

必须在commit前建立有界output transaction，并在capability/message commit排他窗口完成全部fallible validation后、
state mutation前执行不可失败direct-map publication。Future handle bytes可被shared alias提前观察但仍不可lookup；
kernel不承诺user bytes与kernel state形成单一全局原子瞬间，只保证错误返回不修改fitting descriptor且authority
可见前output完整。当前精确契约见
`doc/implementation/user-output-transaction.md`，历史checkpoint transaction见
`doc/abi/checkpoints/phase3-v1.md`。

## 映射与固定页生命周期

- 普通RAM映射是目标地址空间持有的可查询作用；来源能力位置关闭或授权撤销不追溯拆除既有映射。映射定位使用精确实例，裸VA
  不能用于破坏性重试。映射提交必须通过当前操作的稳定结果交付实际所选地址与映射实例。
- 拆除先推进映射变更世代，冻结并排空关闭前缺页/安装参与者，再执行最终页表项清除和TLB世代发布；旧操作引用不能越过最终安装
  闸门补写页表。基础版禁止替换或解除承诺仍有映射/固定页的对象页。
- 页表页记录精确分配实例、层级、父边、共享属性和读者域；复用前清除全部父项/根引用，完成页表结构缓存失效和软件读者宽限。
  地址空间只能释放私有分支，共享内核分支服从独立所有者。
- 固定页是有类型内部作用，访问方式同时受映射权限、对象/切片授权、封印和对象页状态约束；会修改内存的固定页不能来自只读、
  已封印可执行或正在交接的页。解除映射不自动解除固定页。
- 物理页复用必须合取对象页绑定、处理器/设备转换、固定页、缓存/历史写入、读者宽限和隔离保留状态；单一引用归零、TLB确认、
  进程退出或超时均不充分。

## 调试Overlay

- Debug code patch只能建立目标私有RX overlay或等价作用，不修改共享sealed backing、不授予目标writable executable/RWX映射。
- Patch提交前停止所有可能执行目标页的Thread并验证expected bytes；提交/移除完成页表转换、TLB及架构指令同步后才能恢复执行。
- Revoke/detach无法证明overlay安全移除时保持目标暂停并保留/隔离作用；时间和日志不能把该状态改写为已恢复。

## Memory Object Extent Metadata 与容量边界

状态：`PROPOSED`

本文提出把 `memory_object` 的 per-4K 页指针数组替换为连续段（extent）列表，并让页元数据按
commit 的实际页数增长。它不改变 `Memory Object Size 与 Commitment 分离` 的已确认决策：
create 仍只定义逻辑大小，commit 仍负责物理页分配和 zero-fill。
动态配额/运行时扩容见 `doc/roadmap/resource-account.md`；本文只定义 memory object 侧的
元数据形状、分配顺序和 charge 点。

本文为候选，尚未经独立复审；未实现的条目不得当作现状引用。

### 要解决的问题

当前实现把“逻辑大小”直接变成“每页元数据”：

```text
memory_object_create
    object->pages      = nr_pages * sizeof(page_t *)   8 B/页
    object->page_seals = nr_pages * 1 B

memory_object_commit
    临时 pages[]       = nr_pages * sizeof(page_t *)   8 B/页
    每页 buddy_alloc(order 0)
```

因此 `MEMORY_OBJECT_METADATA_MAX_BYTES=1024` 把对象硬限制在 128 页（512 KiB），
超过返回 `-E2BIG`（`include/mm/memory_object.h:31-32`、`src/mm/memory/memory_object.c:346-358`）。
即使删掉这个常量，commit 的临时 `pages[]` 仍受 `kmalloc` 2048 字节上限约束，
最多只能到 256 页（`src/mm/memory/memory_object.c:390`）；而且每页单独 `order 0` 分配，
虽然 buddy 支持到 order 10（`include/mm/buddy.h:20`），对象层完全没有利用
（`src/mm/memory/memory_object.c:400-401`）。

这不是资源隔离应有的形状：512 KiB 是 1 KiB 内部元数据预算的副作用，不是用户可预期的
对象上限。真实业务无法预知峰值，AI/大缓冲/共享内存都会撞上它。

需要区分两件事：本候选解决的是 **metadata cap**，让 `create` 不再因为逻辑大小被拒绝；
它不解决用户路径 `memory_capability_create` 仍然 create+commit 整对象、首次 commit 就
分配全部物理页的问题。稀疏/按需增长需要 range commit 和 per-page presence（P0），
这是 CONFIRMED 已有、实现尚未闭合的独立缺口；本候选不把它冒充为已解决。

### 提议模型

#### Extent

```c
typedef struct memory_object_extent {
    page_t *head;       /* buddy block 首项 */
    size_t first_page;  /* 本 extent 覆盖的第一个逻辑页号 */
    uint8_t order;      /* 块覆盖 2^order 个连续物理页 */
} memory_object_extent_t;

static_assert(sizeof(memory_object_extent_t) == 24);
```

`head` 是该 buddy block 的对齐首项；`order` 用于释放；`first_page` 是显式的逻辑页号，
不从累计值推导。extent 覆盖 `[first_page, first_page + 2^order)`，物理上各 extent 可以互不连续。
显式 `first_page` 是为了让将来的 range commit/decommit 能表达空洞；本切片仍只实现
whole-object commit，不把“覆盖 `[0, nr_pages)`”写成 extent 表示本身的前提。

块始终按完整 `2^order` 使用：分配时选择 `2^order <= remaining`，因此不需要 `used_pages` 字段。
剩余不是 2 的幂时拆成多个完整块，例如 5 页 = order 2 + order 0。

#### 元数据分块

extent 数组本身不能固定在一个 inline 数组里，否则只是把 128 页悬崖换成 MAX_RUNS 悬崖。
用 4 KiB metadata chunk 按需增长：

```c
typedef struct memory_object_extent_chunk {
    size_t first_page;   /* 本 chunk 第一个 extent 覆盖的逻辑页号 */
    uint16_t count;
    uint16_t capacity;
    memory_object_extent_t extents[];
} memory_object_extent_chunk_t;
```

chunk 必须走 `object_page_allocate(ZONE_NORMAL, 0)`（host 测试下会被 fixture 替换），
不能直接调用 `buddy_alloc`；它不使用 memory_object，避免递归。小对象优先使用对象内 inline
extent 槽或 kmalloc（例如 ≤4 个 extent 不额外占页）；超过 inline 容量再用 4 KiB chunk。
这不是新的固定上限，只是避免“1 页对象也额外吃 2 个元数据页”的物理放大。

commit 是单写者窗口（`committed=false` 时 map/seal/range_acquire 全部拒绝）：期间按
`first_page` 顺序追加 extent，chunk 满了再拉一页；commit 末尾按已知 chunk 数一次性分配
连续目录数组并把 chunk 指针展平进去。目录分配失败时回滚全部 extent/chunk。之后目录只读，
`page_at` 二分目录再在 chunk 内线性扫（单 chunk 最多约 254 个 extent）。

seal 同样按对象大小选择：`nr_pages <= 2048` 时用 kmalloc 的单块 seal 数组（最多 2 KiB）；
更大时用 4 KiB chunk 和 `uint8_t **seal_chunks` 目录，按 `page_index / 4096` 直接索引。
目录和 chunk 都在 commit 时分配；`seal_at` 不遍历链表。第一阶段不引入 sealed-range list；
如果以后证明 seal 元数据成为主要开销，再单独评估范围表示。

#### create / commit / map / free

```text
create(size) / create_accounted(size, account)
    校验 size 非零、页对齐取整、size + 4095 不溢出、nr_pages 计算不溢出
    只分配 memory_object 结构体，不按 size 分配 pages/page_seals/extent
    account 通过 create_accounted 绑定；NULL 只允许具名 boot account
    返回 0、-EINVAL、-ENOMEM 或 -EDQUOT

commit(object)
    1. delta = nr_pages - object->charged_pages
       resource_account_charge(account, RESOURCE_COMMITTED_PAGES, delta)
       失败 -> -EDQUOT，尚未分配任何页
       object->charged_pages = nr_pages
    2. 分配 seal 元数据和 extent 元数据（小对象 inline/kmalloc，大对象 chunk）
    3. remaining = nr_pages; next_page = 0
       while remaining:
         order = min(BUDDY_MAX_ORDER, floor_log2(remaining))
         while order >= 0:
             head = object_page_allocate(ZONE_NORMAL, order)
             if head: break
             order--
         失败 -> 释放已分配 extents/chunks/seals，debit 本次 charge，返回 -ENOMEM
         追 {head, first_page=next_page, order}
         zero-fill 2^order 页
         next_page += 2^order; remaining -= 2^order
    4. 展平 extent 目录；在 object->lock 内发布 committed=true
    5. 任一步失败都回滚页、元数据和本次 quota charge；charge/debit 都在 object->lock 外

map(range)
    使用 extent cursor 顺序迭代，逐 4K 安装 PTE（第一阶段）
    cursor 处理起始/结束页落在 extent 中间、以及 future range commit 的空洞
    page_at 只用于单页查询，不在逐页循环里反复二分

free
    按 extent 调用 buddy_free_reclaimed_block(head, extent->order)
    释放 extent/seal 元数据；若 charged_pages 非零，在受控路径 debit 后清零
```

`create` 不再返回 `-E2BIG`；大小失败来自算术溢出、domain quota 或 commit 时的物理内存不足。
但 `create` 本身仍不分配数据页，用户路径的 create+commit 仍是 eager whole-object；
不能把“metadata 上限删除”写成“稀疏大对象已经可用”。

#### 物理连续性与 2 MiB 映射

extent 只承诺“逻辑 VA 连续、物理按 run 机会性连续”，不承诺整个对象物理连续。
分配从大 order 往小尝试，碎片化时退化到更小 extent 或 order 0；这保留了当前
“有空闲页就能成功”的语义，同时让连续大块自然合并。

大页是核心路径，不是可选优化：页表层先支持 PMD leaf，`memory_object` 对
`order >= 9` 且满足条件的完整 extent 优先安装 2 MiB 映射；4 KiB 只用于小对象、
碎片 extent、未对齐、权限/seal 不一致或 partial range 的显式回退。不能把整条内存路径
默认写成“先 4K，以后再说大页”。

2 MiB 映射的必要条件（不是充分条件）：

```text
extent.order >= 9
head 的物理地址和目标 VA 都按 2 MiB 对齐
映射范围完整覆盖该 extent（不存在 partial extent）
整个 2 MiB 范围的 protections 和 seal 一致
没有与已有 mapping/reservation 重叠
```

更关键的是页表层必须先支持 PMD leaf 的 map/unmap/protect/translate/split。当前
`paging_unmap_unlocked` 遇到 `PAGE_PS` 走 `not_mapped` 返回 `-ENOENT`，而
`memory_object_unmap_in_mode` 丢弃逐页 unmap 的返回值并继续摘除 mapping；如果只加一个
2 MiB map helper，就会留下 present 的 PMD，页回收后形成悬空映射。P6 必须同时：

- 新增 2 MiB map/protect/unmap/translate 路径；
- unmap 遇到不支持的粒度时返回错误并保留 mapping，不能忽略；
- 明确混粒度映射的 split 规则，或禁止在未 split 的 2 MiB range 上做 4K 操作。

1 GiB 页需要 order 18，超过当前 `BUDDY_MAX_ORDER=10`，不在本候选范围。
seal 是 4K 粒度；不能为了大页把不同 seal 的页合并成一个 PTE。D8 在页表层 PMD
支持落地前保持 `OPEN`，但 P0a/P6 是 P1 之前或同批的核心前置，不再延后。
页表层拆分/部分 unmap 失败必须保留原 mapping 并返回错误，不能静默摘除。

### 不变量

| ID | 不变量 | 状态 |
| --- | --- | --- |
| D1 | `create` 只构造对象，不按逻辑 size 分配 per-page 元数据；复杂度 O(1) | `ASPIRATIONAL`（P1/P3） |
| D2 | extents 精确覆盖当前 committed 页集合，无重叠；本切片 whole-object commit 时即 `[0, nr_pages)`，future range commit 允许空洞 | `ASPIRATIONAL`（P0/P1/P2） |
| D3 | 物理连续性只是分配结果，不是用户可依赖的对象属性 | `ASPIRATIONAL`（P2） |
| D4 | commit 全有或全无；失败回滚所有新页、extent/seal 元数据和本次 quota charge；charge 在分配任何页之前 | `ASPIRATIONAL`（P1/P2；当前 per-page commit 只覆盖页回滚） |
| D5 | 不存在固定 per-object 字节上限；失败来自算术溢出、物理内存/元数据不足或 domain quota | `ASPIRATIONAL`（P3/P5） |
| D6 | committed pages 的 charge 点在 commit、按对象一次，map/unmap 不再 charge/debit；account 归属和可变配额由 `doc/roadmap/resource-account.md` 唯一拥有 | `ASPIRATIONAL`（P5） |
| D7 | seal 仍是每页/范围语义；seal 操作不在对象 spinlock 内分配内存 | `ASPIRATIONAL`（P4） |
| D8 | 大页是核心路径：完整 2 MiB extent 必须优先 2 MiB；4 KiB 仅在小对象、碎片、未对齐、权限/seal 不一致或 partial range 时回退；页表层 PMD 支持是 P0a | `OPEN`（P0a/P6） |
| D9 | create/map syscall 的公开语义和 construction/device ABI 不变；删除 `-E2BIG` 是放宽失败集合，但集成测试 `src/integration/tests/memory.c:207` 和旧文档仍断言它，需 P8 迁移 | `OPEN`（P8） |
| D10 | 单对象容量策略由 resource domain quota 表达，不由 memory_object 常量表达 | `ASPIRATIONAL`（P5、resource-account 候选） |

### 不采用的方案

| 方案 | 不采用原因 |
| --- | --- |
| 保持 128 页，或把 1024 改成 2048 | 只是把悬崖从 512 KiB 移到 1 MiB；`pages[]` 仍 O(页数)，kmalloc 上限仍在 |
| 整个对象一个 `{start, count}` 连续段 | 碎片化时成功语义变成“必须有足够大的连续块”；buddy order 10 也无法表达更大对象 |
| 完整 folio/compound page（head/tail、refcount、split/merge） | 当前没有 page cache/大匿名页消费者；会把 mapping、seal、teardown 全部卷入，超出本切片 |
| commit 时按最坏情况预分配 per-page 数组 | 连续对象也要付 O(页数) 元数据；与“集合”定位不符 |
| 声称 extent 最坏情况一定比 per-page 数组省 | 不成立：24 B/页的最坏情况可能比 8 B/页 `pages[]` 更贵；选择 extent 的理由是常见连续段的开销和去掉 512 KiB 悬崖，不是 worst-case 更小。metadata 页必须单独记账/受限 |
| 把 extent 数组固定在对象结构体里 | 小对象为 MAX_RUNS 付固定内存，大对象仍撞新上限 |

### 落地前置

| ID | 缺什么 | 当前证据 | 解锁 |
| --- | --- | --- | --- |
| P0 | range commit / per-extent presence：CONFIRMED 要求 commit 指定 page-aligned range，当前只有 whole-object `bool committed`；本候选先用 whole-object，但 extent 表示已允许空洞 | `memory.md:605-632`；`memory_object.c:372-417` | D2/D9 |
| P0a | 页表层 PMD leaf 支持：map/unmap/protect/translate/split；partial unmap/protect 失败保留 mapping；1 GiB 路径明确拒绝或拆分 | `paging.c:400-552`、`:640-665`、`:747-752` | D8 |
| P1 | extent 数据结构与 create/commit/free 的页遍历替换；先只用 order 0，行为保持 | `memory_object.c:331-417`、`:225-250` | D1/D2 |
| P2 | 大 order 分配、逐级 fallback、zero-fill、失败回滚；碎片化测试 | `buddy.h:20`、`buddy.c:279-286` | D2/D3/D4 |
| P3 | extent 元数据 inline/kmalloc/chunk 分层；删除 `MEMORY_OBJECT_MAX_PAGES`/`METADATA_MAX_BYTES`，同时替换 host fixture 对该宏的数组长度依赖 | `memory_object.h:31-32`；`memory_object.c:92-94` | D1/D5 |
| P4 | seal 元数据 kmalloc/chunk 分层与 `seal_at`；seal_range 不分配 | `memory_object.c:301-322`、`:847-864` | D7 |
| P5 | `memory_object_create_accounted` / boot account 绑定；对象保存 `charged_pages`；commit 先 charge、release 精确 debit；移除 map/unmap 的 committed-page charge | `memory_object.c:494`、`:781`；`memory_capability.c:47-49`；`resource_account.c:73-100` | D6/D10 |
| P6 | memory_object 对合格 extent 优先 2 MiB、条件不满足回退 4 KiB；map/unmap/protect 使用 P0a 的 PMD 路径 | P0a；`memory_object.c:534-535`、`:756-758` | D8 |
| P7 | 导出 `page_at`/`seal_at`/extent cursor；迁移 guest_loader、root_bundle_import、production_init、integration tests 与 4 个按值构造的 host fixture；fixture 增加 order 建模 | `guest_loader.c:16,27`；`root_bundle_import.c:105-111`；`unittests/*_test.c` 的 `.pages/.page_seals` | 全部 |
| P8 | 迁移 `src/integration/tests/memory.c:207` 的 -E2BIG 断言；同步 `doc/status/current.md:690`、`doc/learning/virtual-memory.md:140,218`、`doc/implementation/root-bundle-index.md:72`；错误码矩阵补 -EDQUOT | 同上 | D9 |

### 复审处置（2026-10-25）

| finding | 处置 |
| --- | --- |
| BLOCKER：累计 first_page + 只读 extent 把 whole-object commit 固化，与 CONFIRMED range commit 冲突 | `ACCEPTED`：extent 改为显式 `first_page`，允许空洞；P0 单列 range commit/per-extent presence，本切片仍只做 whole-object |
| BLOCKER：quota charge 在分配和 zero-fill 之后，quota 不是 admission control | `ACCEPTED`：commit 先 charge delta，再分配；对象保存 `charged_pages`，失败回滚 charge |
| BLOCKER：2 MiB 映射条件缺页表层 PMD 支持，unmap 丢弃 -ENOENT 会留下 present PMD | `ACCEPTED`：D8 保持 OPEN；P6 扩为 PMD map/unmap/protect/translate/split，禁止忽略 unmap 失败 |
| MAJOR：chunk 直接调 buddy 会击穿 host fixture；小对象 3 页放大 | `ACCEPTED`：统一走 `object_page_allocate`；小对象 inline/kmalloc，大对象 chunk |
| MAJOR：extent 最坏 24 B/页，可能比 pages[] 更贵 | `ACCEPTED`：删除“worst-case 更省”的错误论据；metadata 单独记账/受限，优化目标改为常见连续段和去悬崖 |
| MAJOR：目录“按页增长 + 二分”不可同时实现 | `ACCEPTED`：commit 单写者窗口内链式追加，末尾一次性展平为连续目录 |
| MAJOR：P7 漏掉 guest_loader/root_bundle_import/按值 fixture；P5 缺 account 来源 | `ACCEPTED`：P7 列出消费者与访问器；P5 增加 `create_accounted` 和 boot account |
| MAJOR：eager whole-object commit 与 metadata cap 混为一谈 | `ACCEPTED`：问题陈述明确只解决 metadata cap；range commit 是 P0 独立缺口 |
| MINOR：used_pages 死字段；buddy_free 不校验 extent order；逐页 page_at 在 spinlock 内 | `ACCEPTED`：删除 used_pages；free 用 `buddy_free_reclaimed_block`；逐页循环用 extent cursor |
| MINOR：-E2BIG 的 integration test/旧文档未迁移 | `ACCEPTED`：P8 列出 `src/integration/tests/memory.c:207` 与三处文档 |

### 未决问题

- seal 元数据用 per-page chunk，还是改成 sealed-range list；如果对象达到 GiB 级，1 B/页是否仍是可接受的上界。
- 对象在 capability transfer 后的 account 归属：charge 一次跟对象走，还是每个 consumer 的 domain 分别计量。
- extent 数量超过什么程度算碎片化失败；是否要单独的 extent count 上限，而不是静默退化成 order 0。
- 2 MiB mapping 的 helper、TLB shootdown、split/merge 和与 seal 边界的组合规则。
- `memory.md` 的 CONFIRMED 条目写“commit 指定 page-aligned range”，当前实现只有 whole-object commit；range commit 是独立缺口，不应由本候选顺手改变语义。
