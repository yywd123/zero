# Zero Architecture Roadmap

本目录用于记录 Zero 后续架构实现前已经确认的约定、总体方针、专题设计和阶段计划。

这里的文档以专题划分为主，以实施阶段为辅。旧的总体规划文档暂时保留在原位置，作为讨论输入和历史参考；只有经过重新讨论并确认的内容，才会作为既定决策写入本目录。

## 文档原则

- 每次只讨论一个范围明确的问题。
- 方案经确认后才写入对应 Markdown 文档。
- 未经确认的建议不能写成既定架构。
- 已确认决策与未决问题必须明确区分。
- 文档描述长期责任边界和实现约定，不为当前原型 API 保留兼容性。
- clean milestone 保存验证证据，不自动冻结原生 ABI；成熟度、experimental namespace 和 promotion 规则
  以 `doc/abi/lifecycle.md` 为准。
- 实现发现原决策不可行时，先重新讨论，再修改文档和代码。
- 专题文档记录稳定约定，阶段文档记录依赖关系、迁移顺序和验收条件。
- 实际代码进度和验证结果不与长期设计混写。

## 决策状态

专题中的条目使用以下状态：

```text
PROPOSED    已提出，尚未确认
CONFIRMED   已确认，后续实现默认遵守
SUPERSEDED  已被新的确认决策取代
DEFERRED    当前阶段明确不决定
```

进入 `CONFIRMED` 前，需要至少明确：

- 要解决的问题和适用范围。
- 采用的方案。
- 不采用的主要替代方案及原因。
- 必须保持的实现不变量。
- 与其他专题的依赖或影响。
- 当前仍然保留的未决问题。

## 计划专题

后续按讨论进度逐步创建专题文档，不预先填充未经确认的设计：

```text
principles.md
    总体目标、ring 0/ring 3 边界、机制与策略划分

concurrency.md
    并发执行上下文、所有权、生命周期、锁、IPI/TLB 与前置验收 Gate

defaults.md
    剩余架构问题的权威默认决策、延后方向和重评触发条件

execution.md
    process、thread、CPU context、调度、退出和 fault

entry-abi.md
    ring 3 entry、interrupt/exception、syscall ABI 和用户态 ABI

memory.md
    address space、mapping、memory object、用户内存访问和 TLB

capability.md
    kernel object、capability space、rights、transfer 和 revocation

ipc.md
    endpoint、message、call、completion、waitset 和 cancellation

device.md
    device ownership、MMIO、PIO、IRQ、DMA、IOMMU 和 driver death

services.md
    init、service registry、driver manager、服务生命周期和启动关系

vfs.md
    namespace、VFS、filesystem、fd 和 file-like compatibility

debugging.md
    debug boot authority、debug manager、target capability 和安全代码 patch

syscall-interception.md
    target-bound syscall拦截、frame重写、多ABI server和模拟i386边界

compatibility.md
    Linux/Windows用户态profile、loader/runtime、ABI server、prefix和专有应用边界

distribution.md
    Wine等第三方兼容组件、许可证域、发行版package、SBOM和专有文件分发边界

observability.md
    logging、debug ID、trace、panic 和故障诊断

testing.md
    单元测试、SMP 集成测试、故障注入、安全退出和阶段验收

phases.md
    实施顺序、阶段依赖、迁移边界和验收标准
```

阶段的历史精确 API/ABI 位于 `doc/abi/checkpoints/`，工程流程位于 `doc/engineering/`：

```text
doc/engineering/phase-workflow.md
    架构参考、API 文档、头文件、实现和 Gate 的固定推进流程

doc/abi/checkpoints/phase3-v1.md
    Phase 3 已确认语义、待 review 数值、事务和验收 checklist
```

Roadmap 专题负责长期语义；`doc/abi/checkpoints/` 保存阶段精确契约及当时的 `PROPOSED/CONFIRMED` 数值；
公共头文件只包含完成 ABI review 的编码；Gate 文档记录当前实现和验证事实。

实际文件可以根据讨论结果继续拆分；如果一个专题过大，应优先拆成更小的独立决策文档。

## 讨论与落盘流程

每个小议题按以下顺序推进：

1. 检查当前代码和已有文档中的约束。
2. 明确本次只决定什么，以及暂时不决定什么。
3. 给出候选方案、权衡和推荐方案。
4. 与项目维护者确认选择。
5. 将确认结果写入对应专题文档。
6. 检查该决策是否影响其他已确认文档。
7. 需要实现时，再拆成可验证的小步骤进入阶段计划。

涉及完整 Phase 推进时执行 `doc/engineering/phase-workflow.md`。进入参考实现对照阶段时，执行者必须
主动询问用户本机 Linux 内核源码绝对路径；路径在使用流程时询问，不在文档中假设固定位置。

## 与旧文档的关系

归档历史文档包括：

- `doc/archive/legacy/microkernel-plan.md`
- `doc/archive/legacy/vfs-service-plan.md`

处理原则：

- 归档文件保留历史上下文，不从中推导当前阶段、默认值或 ABI 兼容义务。
- 旧文档中的内容不自动视为本目录的最终决策。
- 已确认内容可以逐步提炼到新的专题文档。
- 发生冲突时，以本目录中最新的 `CONFIRMED` 决策为准。
- 专题文档中仍保留的旧“未决问题”由 `defaults.md` 统一回答；若文字冲突，以 `defaults.md` 的明确默认值为准。
- 标为 `DEFERRED` 的项目不阻塞当前阶段，并按 `defaults.md` 记录的真实需求或性能证据触发重评。
- 旧文档是否归档，等主要专题迁移完成后再单独确认。

## 当前状态

已确认：

- Roadmap 使用专题文档为主、阶段计划为辅的组织方式。
- 并发正确性是所有后续设施的前置 Gate；Gate 关闭前冻结 IPC、服务、驱动、VFS、
  DMA 和性能设施扩建，详见 `concurrency.md`。
- 未经确认的内容不写成既定方案。
- 每确认一个小议题，再更新对应 Markdown 文档。
- 长期采用统一 Ring 3 执行模型，详见 `principles.md`。
- 长期采用一 process 一 address space 的基本模型，详见 `execution.md`。
- process 和 thread 是 capability 可见的独立 kobject；address space 仅为 process 内部拥有对象，详见 `execution.md`。
- process/thread 使用分步构造和显式首次启动，不隐式创建主线程，详见 `execution.md`。
- thread 使用 `INERT/READY/RUNNING/BLOCKED/SUSPENDED/DYING/DEAD` 调度状态，user/kernel 仅为 RUNNING 下的执行模式，详见 `execution.md`。
- process 使用 `INERT/ACTIVE/DYING/DEAD` 生命周期，首个 thread start 原子激活 process，详见 `execution.md`。
- 最后一个 thread 退出会自动结束 process；process exit/terminate 会请求全部 thread 退出，详见 `execution.md`。
- 用户同步异常先尝试合法恢复；最终未处理的 `#PF/#UD/#GP` 等默认终止整个 process，详见 `entry-abi.md`。
- 每个 thread 独占可迁移的 kernel entry stack，dispatch 时更新目标 CPU 的 `TSS.rsp0`；idle 使用 per-CPU stack，详见 `entry-abi.md`。
- 每 CPU 为 `#DF`、NMI、`#MC` 分别提供独立 IST stack；普通异常和 maskable IRQ 暂用当前 thread/idle stack，详见 `entry-abi.md`。
- Phase 1 使用专用 DPL3 interrupt gate 进入统一 syscall dispatcher，以 `IRETQ` 返回；后续再增加语义等价的 `SYSCALL/SYSRET` fast path，详见 `entry-abi.md`。
- x86_64 syscall 使用 `RAX` 编号、`RDI/RSI/RDX/R10/R8/R9` 六参数，并以 `RAX` 返回非负结果或负 errno，详见 `entry-abi.md`。
- 用户 ABI 固定使用低半 48-bit canonical 地址，高半全部 supervisor-only；LA57 不自动扩大用户范围，详见 `memory.md`。
- 用户 mapping 从 Phase 1 起严格 W^X 且默认 NX；code RX，data/heap/stack/shared memory RW/R+NX，普通接口拒绝 RWX，详见 `memory.md`。
- executable image 由 loader 显式 seal；seal 对普通权限不可逆，debugging 通过正交 authority 完成，详见 `memory.md`。
- debug mode 仅向 ring 3 debug manager 提供 `DEBUG_ROOT`；PID/TID 只用于发现，实际操作依赖目标绑定的受限 debug capability，内核负责安全修改，详见 `debugging.md`。
- target debug capability 依附 debug-manager authorization lease，并可附加只能缩短授权的 absolute monotonic expiry；manager death/revoke 会立即安全 detach，详见 `debugging.md`。
- syscall interception使用独立target-bound session capability及可撤销authorization lease；lease可由
  debug attach或spawn-time child binding派生。session可按rights观察、过滤、改写或模拟entry/exit
  frame；内核只投递versioned architectural snapshot，不暴露原始trap frame，详见
  `syscall-interception.md`。
- production ABI server可由loader/supervisor在child首次启动前绑定，不依赖`DEBUG_ROOT`；调试式
  attach任意既有target仍要求独立授权，native hostcall逃生路径必须由内核验证，不能依赖秘密vector
  或trampoline地址，详见`syscall-interception.md`。
- Zero保持64位内核和64位用户执行环境；多ABI能力允许64位server/runtime翻译Linux x86-64或模拟
  i386 syscall/ILP32数据模型，但不承诺compatibility mode、ELF32、`SYSENTER`或直接执行32位程序，
  详见 `syscall-interception.md`。
- 长期以版本化profile提供Linux x86-64、Windows x64 console/desktop及可选x86 DBT用户态兼容；
  外部ABI语义、fd/HANDLE、loader、runtime和quirk位于可替换ring 3 provider，不进入Zero内核ABI，
  详见`compatibility.md`。
- compatibility provider作为独立package由发行版聚合；允许合规维护明确标记的Wine衍生用户态组件，
  但独立仓库/process不消除上游许可证义务。Zero core、第三方来源、SBOM和专有文件边界见
  `distribution.md`。
- 基础 memory object 只承载普通受管 RAM pages；MMIO、DMA 和 file-backed memory 使用专用对象或后续明确扩展，详见 `memory.md`。
- memory object 的 logical size 与 physical commitment 分离；显式 commit 原子分配并 zero-fill，Phase 1 不自动 lazy commit，详见 `memory.md`。
- 普通 mapping 支持 `ANYWHERE` 和 `FIXED_NOREPLACE`，永不隐式覆盖已有 mapping；替换使用后续专用原子机制，详见 `memory.md`。
- ring 3 driver 可通过 capability 授权的 TSS IOPB 直接执行传统 port I/O；PIO policy 属于 process，scheduler 按 process/generation 安装 per-CPU bitmap，撤销需同步 active CPUs，详见 `device.md`。
- device tree/descriptor 只负责发现和描述，device claim 建立所有权，resource capability 提供实际授权，IOPB/page table/IRQ/IOMMU 落实硬件访问；driver 默认只获得自己的设备和派生资源，详见 `device.md`。
- device claim 请求可指向单节点，但内核计算 IOMMU/reset/shared-resource 约束下的最小安全 group；扩大范围必须显式呈现并整体 claim/revoke，详见 `device.md`。
- 每 process 拥有独立 capability table；64-bit handle 只编码 slot+generation，object/type/rights/flags 全由内核 entry 保存并在每次操作时验证，详见 `capability.md`。
- capability handle 固定为高32位 generation、低32位 slot；零值保留，有效 generation
  不超过 `INT32_MAX` 以保持 syscall 成功值非负，达到上限时永久 retire slot，详见
  `capability.md`。
- capability 支持事务化 `duplicate/derive/move/close/revoke`；rights/scope/expiry 只能衰减，跨 table move 失败时源保持有效，详见 `capability.md`。
- duplicate/derive 建立显式 capability derivation tree；close 只关闭当前 entry，revoke 原子失效当前节点及全部 descendants，物理清理可有界延迟，详见 `capability.md`。
- capability-visible kobject 使用 `LIVE/CLOSING/DEAD` 公共生命周期和 strong operation references；DEAD object 可由 capability 保留 final record，最后引用与清理完成后再析构，详见 `capability.md`。
- 通用 kernel weak reference 作为远期统一机制确认但暂缓实现；使用独立 control block、generation 和原子 try-upgrade，debug ID/PID/TID/裸指针不得替代，详见 `capability.md`。
- thread start 只验证并提交手动配置完成的 context；用户 TLS 使用 FS base；IRQ 期间 thread 仍保持 RUNNING ownership；kernel SIMD 通过受控 section 使用 eager per-thread xstate，详见 `execution.md`。
- ring0 可直接寻址 current process 用户 mapping，但所有访问必须经过 fault-safe user-copy；memory object 用于长期共享而不替代短 syscall copy，详见 `memory.md`。
- IPC queue 默认 nonblocking，可用 WAIT+deadline 阻塞当前 thread；wait/wake 原子登记且不持有半完成 capability/message transaction 睡眠，详见 `ipc.md`。
- Active Experimental Endpoint/Memory Slice/Wait epoch 1使用单mailbox、强制范围slice和一次性wait token；
  精确当前契约见`doc/abi/experimental/ipc.md`与`doc/abi/experimental/wait.md`。Phase 3 V1 checkpoint只描述
  历史commit。
- 普通用户锁采用 futex 快慢路径：无竞争 CAS 不进内核，竞争时 compare-and-sleep 阻塞当前 thread，wake 只使 waiter READY 并由用户态重新争锁，详见 `ipc.md`。
- 剩余未决项已按用户易用、单人维护、正确性和合理性能的优先级统一拍板；高级机制均记录默认方向和重评条件，详见 `defaults.md`。
- 首版系统服务允许 init/supervisor/loader/registry/device-manager 以单一可信 binary 内模块部署，协议稳定后再拆 process，详见 `services.md`。
- 实施顺序和自动验收 gate 已固定，详见 `phases.md` 与 `testing.md`。
- 日志、audit、panic 和不可授权 debug identity 的默认架构见 `observability.md`。
- VFS 默认采用中央路径解析、open 后直连 backend、runtime fd table，详见 `vfs.md`。

Phase 0/1 已完成，Phase 2 的软件/QEMU Gate 已通过。Phase 3 V1 已在clean commit
`f58ca021186dadab535547077a1c2e1b4e395d56`完成aggregate Gate，并归档对应milestone snapshot；
正式硬件矩阵仍是独立边界。Phase 4.0 clean commit
`88d9a93d346bc8ddbdd04d3658ddbad586214a96`已实现resource domain、production init bootstrap、
registry状态机/codec/worker core、restart-backoff policy、watch/overflow和immutable result slice，并归档
对应milestone snapshot。Phase 4.1 clean commit
  `3fd9aca32dc7d19fbc4c8654fce2c9d959df52f2`已完成shared freestanding runtime、native image/spawn、
  production registry actor和supervisor lifecycle，并归档对应milestone snapshot；host表为`28/28`，QEMU
  integration表为`52 tests`。该历史milestone没有waitset；当前production init已使用Phase 6 waitset event loop，
  但ready smoke仍未执行真实watch/rescan。该milestone不宣称真机硬件验证。外部ABI兼容仍等待VFS等后续机制。

旧Phase 5 Device V1 checkpoint已标为`SUPERSEDED`，其COM2、IRQ3、MMIO revoke与cleanup证据只作为
显式隔离的机制回归基线。Active状态是Experimental Device epoch 1，已实现Catalog/Scan/View、
Proposal/Receipt、atomic claim commit、bundle和typed PIO/MMIO/IRQ。当前GCC/Clang active host均为`39/39`，
Device V1 supplementary host为独立`4/4`；退役`wqueue`专属suite后的默认active QEMU integration表为`54/54`
并包含3项Experimental Device epoch 1测试。此前56项表的100轮`5600/5600`只保留为历史证据；Device V1使用
独立`5/5` regression profile，不再混入active Gate。
production ready smoke验证Experimental Catalog、
COM2 PIO/IRQ claim与VGA MMIO claim lifecycle。以上均不构成stable promotion或真机硬件证明。详见
`doc/abi/lifecycle.md`、`doc/status/current.md`、`doc/abi/experimental/device.md`与
`doc/abi/checkpoints/phase5-device-v1-superseded.md`。

Phase 6的Experimental Waitset和Call/Completion software/QEMU acceptance已关闭。Phase 7设计/复审准备可以开始，
但implementation entry仍等待clean milestone snapshot。Integration harness按模块suite/profile拆分，并定义
backend-neutral contract；当前唯一具体completion backend是x86-64 QEMU `isa-debug-exit`。Release focused证据为
waitset `60/60`和call/completion `20/20`，pages均`133/133`。clean milestone snapshot仍待dirty tree提交后生成。
