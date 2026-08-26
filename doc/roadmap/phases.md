# 实施阶段与验收Gate

KARCH-011同步修订状态：`CONFIRMED; EFFECTIVE`

KARCH-011已最终确认；本文件只记录长期阶段依赖、目标、进入/退出条件和非目标。当前实现、dirty-tree结果、测试数量、具体commit和
下一工作包分别由`doc/status/`、Scaffold result、ABI checkpoint及Git维护。

## 通用规则

- 阶段完成、公共header、`V1`名称、production使用、验证关卡或clean milestone都不会自动建立稳定分叉。
- 每阶段先冻结职责、ownership、状态机、失败语义和资源上限，再修改公共ABI和实现。
- Host、QEMU、KVM、simulator和真实硬件只证明各自环境；未运行或`SKIP`不能写成PASS。
- 自动化release入口为`./scaffold release milestone`；旧snapshot命令和目录只属于历史checkpoint。
- 当前test catalog和required result由Scaffold动态解析，roadmap不固定易腐测试总数。

## Phase 0：Concurrency Gate

目标：建立可证明的SMP执行、锁序、IPI、TLB shootdown、terminal stop和资源回收基础。

退出条件：

- 同一thread不会同时在两个CPU运行，跨CPU状态发布具有明确线性化点和内存序。
- Address-space attach/detach、TLB invalidation和页表回收不会形成双漏、use-after-free或未确认复用。
- panic/fatal stop具有唯一owner、有界ACK/timeout和不可恢复终态。
- 并发Gate覆盖xAPIC/x2APIC、适用SMP拓扑、确定性交错和资源基线。

## Phase 1：最小Ring 3

目标：建立用户地址空间、syscall/exception entry、copy boundary、基本调度和用户返回验证。

退出条件：

- User/kernel地址边界、NX/W^X、canonical RIP/RSP、CS/SS、RFLAGS和mapping permission在返回用户态前集中验证。
- Bad pointer、非法descriptor和未知syscall fail closed，不泄漏kernel布局或部分提交。
- Ring 3 fault、thread exit和process exit具有明确terminal语义。

## Phase 2：Capability与多线程

目标：建立typed capability、rights attenuation、move/derive/revoke、resource accounting及多线程生命周期。

退出条件：

- Stale handle不命中新对象；失败的move/derive不改变原authority。
- Last-reference、owner death、process exit和resource-domain teardown具有唯一cleanup owner。
- 多线程start、preemption、exit和xstate context switch在SMP下保持一致。

## Phase 3：Endpoint、Wait与Futex

历史Phase 3 V1只由`doc/abi/checkpoints/phase3-v1.md`解释。当前实验接口由Memory Slice、Endpoint和Wait专题拥有；历史编号按
`doc/abi/lifecycle.md`处置。

目标：

- Bounded Endpoint queue、immutable attachment authority和all-or-nothing capability transfer。
- Formal wait operation、absolute deadline、cancel、source close/revoke和thread death的唯一终态。
- Private Futex比较、wait/wake、unmap和process death cleanup。

退出条件：queue full/empty、timeout、cancel、copyout fault、close/revoke和ABA窗口不会丢wake、双重消费或泄漏authority。

## Phase 4：Init、Spawn、Registry与Supervision

历史Phase 4 checkpoint只描述旧提交；当前Construction、Native Image、Spawn和Registry身份由ABI专题维护。

目标：

- Ring 3 production init使用唯一`spawn_transaction`创建受限native image和资源域。
- Registry publication、connect、watch/rescan、provider death、session和restart generation由userspace service协议拥有。
- Kernel只提供process、memory、capability、IPC、wait和安全revoke机制，不实现service policy。

退出条件：Spawn失败不留下半运行process；provider death撤销publication；restart后旧session不重定向；cleanup failure形成有界debt而不回滚已提交业务事实。

## Phase 5：Device基础与首个用户态Driver

目标：建立provider-neutral operational graph、typed resource claim、PIO/MMIO/IRQ authority、claim/revoke和受权Catalog projection。

进入条件：firmware/provider identity、device generation、safe group、resource range和owner死亡语义已经冻结。

退出条件：

- 裸BDF、port或physical address不能直接授权；Catalog、scan、proposal和receipt不成为第二份authority database。
- Claim commit全有或全无；driver death后PIO/MMIO/IRQ作用达到`RELEASED/RETAINED/QUARANTINED`等明确终态。
- 设备重新签发前重新验证当前identity、generation、group和旧作用处置。

Experimental Device历史实现和当前偏差见ABI checkpoint及`doc/status/current.md`，不从本Phase外推DMA或真实硬件支持。

## Phase 6：Async Call、Completion与Waitset

目标：建立独立`wait_operation`、多源Waitset及capability-safe Call/Completion。

退出条件：

- Waitset registration、cursor、level-triggered scan、timeout、cancel、source revoke/close和blocked thread death不遗留operation或quota。
- Accepted Call恰有一个terminal Completion；reply/cancel/timeout/server death/drop不双重完成。
- Publication+enqueue、reply publication+dequeue及output copy fault具有明确commit前后语义。
- Production service event loop只注册live generation，不把Registry policy下沉到kernel harness。

精确ABI由`doc/abi/experimental/`维护，当前实现由`doc/status/current.md`维护。

## Phase 6后：Syscall Interception与ABI Server

进入条件：debug authorization lease、target safe-stop/memory authority及Call/Completion终态已闭合。

目标：

- Target-bound interception session、versioned architectural frame及observe/filter/rewrite/emulate。
- Debug attach和spawn-time ABI binding使用独立authority来源。
- Native hostcall防递归、deadline、cancel、server death、target death和safe detach fail closed。

首版只验证64位自定义ABI或Linux x86-64 server；i386仅允许由64位DBT/runtime模拟，不开启compatibility mode或直接执行32位程序。

## Phase 7：DMA、IOMMU与首个Block Consumer

进入策略：consumer-first，不先实现无真实消费者的通用DMA框架。

顺序：

1. 完成operational graph、trusted requester reconciliation、Catalog projection和`INTERRUPT_EVENT`前置。
2. 完成VT-d deny-all Stage 1，包括fault-status稳定drain、APIC quiet/final drain和双epoch真实fault delivery。
3. 为首个隔离AHCI consumer实现4 KiB pin accounting、direction、IOVA、blocked/allowing domain、requester attach/block及IOTLB completion。
4. 冻结AHCI claim、Bus Master最后开启、quiesce/reset、revoke及单扇区只读Block Service。
5. 只有第二个真实异构consumer证明需求后，才泛化多BAR/IRQ、MSI/MSI-X、WC、optional resource或复杂safe group。

停止条件：无法唯一证明requester、group、IOMMU ownership、fault delivery、quiesce或commit后hardware postcondition时fail closed；不提供
`TRUSTED_UNISOLATED` fallback。

## Phase 8：Storage、VFS与Native Runtime

精确长期顺序和Gate由`doc/roadmap/storage-runtime-mainline.md`维护：

1. Ring 3只读Block Service。
2. GPT partition view。
3. FAT32 fixed-file view。
4. Strict Ed25519 signed manifest。
5. Storage-backed Spawn及production service payload。
6. Userspace VFS namespace/mount/open和runtime fd。
7. Native Runtime与基础工具MVP。
8. Virtio-blk第二backend验证上层契约不依赖AHCI。

VFS只管理namespace/mount/open；成功open后的数据面由client直连filesystem/backend session。Kernel不增加通用file、mount或block policy对象。

## Phase 8.2：网络与Socket

进入条件：第二个真实DMA consumer、network device isolation及userspace driver/service lifecycle已闭合。

目标：userspace network stack和socket service使用现有IPC/capability/session机制；kernel只保留NIC资源、DMA/IRQ隔离及不可绕过的安全约束。

## Phase 8.3：Observability与Debug工具链

目标：userspace observability service读取attenuated kernel ring，普通日志经IPC进入用户态后端；debug manager使用独立authorization lease，
不持有service restart或driver authority。Terminal fatal path不依赖userspace服务存活。

## 外部用户态ABI兼容

Linux、Windows及其他compatibility profile在Zero原生服务、VFS、network、debug和lifecycle基础稳定后推进。兼容层位于userspace，不修改Zero
原生ABI安全语义；规划名称不是已分配身份或支持承诺。

## 主线切换

- 同一时刻只展开一个尚未闭合的大型机制阶段；安全修复、回归测试、小型observability和不改变职责的机械迁移可以并行，但不能同时推进
  多个会改变ABI、ownership、生命周期或硬件authority的主线阶段。
- 实验接口换代同步迁移仓库内全部consumer并删除旧入口，不增加wrapper、旧类型别名、双布局或forwarding路径。
- 稳定分叉从精确实验修订建立新的稳定身份；原实验身份继续演进，不原地promotion。
- 当前实现与确认架构不一致时在`doc/status/current.md`登记偏差，不能修改roadmap伪装实现已满足目标。
- 阶段退出只在对应Gate、证据边界和未覆盖范围明确后记录；实现完成不替代架构/ABI确认。

## 性能阶段

性能优化在正确性、资源上限和观测能力稳定后进行。任何fast path必须与基础路径行为等价，并保留fallback、负向测试和可解释的性能基线；
不得以性能为由绕过authority validation、revoke postcondition或fail-closed语义。
