# Managarm 架构对照与学习记录

本文从 Zero 当前目标和实现约束出发，对 Managarm 的架构与若干核心机制做主观比较。本文属于
学习材料，不是 Zero 当前实现事实、已确认 roadmap 决策或 ABI 承诺。后续若采用其中某项机制，仍需按
`../engineering/phase-workflow.md`完成独立设计、审查、实现和 Gate。

## 对照范围

- Zero 对照版本：`6b915c42cffec114a2ffef252901f0a7d14e86a6`。
- Managarm 对照版本：`5233750fcf6bb8360654102f30babc00e16b1c78`。
- Managarm 上游仓库：<https://github.com/managarm/managarm>。
- 重点范围：Eir/Thor、Hel/Helix、IPC、descriptor、memory view、IRQ、PCI、VT-d、mbus、用户态
  POSIX/driver以及CI。
- 未完整审查Managarm外部依赖的内部实现，例如`libasync`、`frigg`、`smarter`、`bragi`和`mlibc`。

Managarm仓库根`LICENSE`为MIT License。Linux及其他GPL项目仍受各自许可证约束。无论许可证是否允许，
Zero都不把参考项目的代码、注释、测试或可识别实现片段直接复制或近似改写进本仓库；参考过程仅用于
理解问题、机制、状态机和工程取舍，最终设计必须由Zero自身不变量独立推导和表达。

## 总体判断

Managarm目前是比Zero完整得多的操作系统。它已经把微内核机制、异步IPC、用户态驱动、DMA/IOMMU、
文件系统、网络、POSIX环境和图形桌面连接成可运行的系统。它的优势不是单纯代码量大，而是各层机制已经
形成真实consumer链路。

Zero目前的优势不在功能覆盖，而在部分基础契约更明确：slot加generation handle、capability derivation、
revocation、稳定authority incarnation、有界transfer、transactional spawn/device claim、失败补偿和terminal
ownership。这些约束应当保留，不应为了追求Managarm式异步组合而弱化。

简化结论：

> 学习Managarm如何把机制连接成系统，同时保留Zero对authority、transaction、rollback和bounded work的
> 更严格约束。

## 架构轮廓

Managarm主要由以下层次组成：

- `Eir`：隔离boot protocol和早期firmware差异，规范化内存与启动信息后进入Thor。
- `Thor`：microkernel-oriented kernel，提供调度、地址空间、memory object、IPC、IRQ、PCI和IOMMU机制。
- `Hel`：机制导向的底层C ABI，不直接固化POSIX进程、文件或signal语义。
- `Helix`：Hel之上的C++ RAII和异步封装。
- `mbus`：基于属性的service/device discovery和连接broker。
- 用户态server/driver：承担POSIX、VFS、network、filesystem和功能性device driver policy。

Thor并非追求最小代码量的学术微内核。PCI枚举、interrupt routing和IOMMU等需要可信全局拓扑的机制仍由
kernel掌握，功能性驱动则可以在用户态运行。这与Zero当前“kernel保留可信发现和硬件隔离，逐步迁移驱动
policy到ring 3”的方向兼容。

## 主观评分

评分只反映本次版本和可见实现，不按功能数量机械计算，也不表示项目质量排名。

| 维度 | Managarm | Zero | 主观判断 |
|---|---:|---:|---|
| 当前系统完整度 | 9.5 | 5.5 | Managarm已有完整用户态和多类真实consumer |
| 架构一致性 | 9.0 | 8.0 | Managarm的机制已端到端连接，Zero仍在迁移 |
| authority与陈旧引用安全 | 7.0 | 9.0 | Zero的generation、derivation和revocation更明确 |
| 生命周期可审计性 | 6.5 | 8.5 | Managarm异步执行强大，但ownership分散在更多抽象中 |
| IPC成熟度 | 8.5 | 8.0 | Managarm吞吐路径更成熟，Zero更强调硬上限和terminal owner |
| 内存对象设计 | 9.0 | 7.0 | Managarm的memory view、COW和reclaim值得重点研究 |
| 用户态驱动与DMA | 9.0 | 6.5 | Managarm已有VT-d与真实用户态driver链路 |
| device authority | 7.5 | 9.0 | Zero的atomic claim和commit-time revalidation方向更严格 |
| 调度与SMP | 8.0 | 7.5 | Managarm更成熟，Zero当前模型更容易局部推理 |
| ABI成熟度纪律 | 7.0 | 9.0 | Zero显式区分experimental、checkpoint与stable promotion |
| 测试与系统证据 | 8.5 | 8.0 | Managarm有多架构image CI，Zero有聚焦生命周期和artifact Gate |

粗略综合可理解为Managarm约`8.2/10`、Zero约`7.3/10`。该数字的意义有限：前者是已经高度集成的
通用OS，后者仍在以严格契约重建基础机制。

## 值得学习的机制

### Eir启动依赖图

`kernel/eir/generic/main-function.cpp`将memory discovery、reserved region、allocation readiness、kernel
mapping、kernel loading和framebuffer等启动条件表达为显式依赖，而不是只依靠一条不断增长的隐式调用序列。

Zero不必复制其框架，但可以采用相同原则：每个启动阶段声明输入事实、输出事实和失败边界，使firmware
evidence、allocator、paging、AP rendezvous、interrupt routing及initial userspace publication之间的顺序可审查。

### 统一memory view

Managarm围绕memory view组织slice、mapping、copy-on-write、managed memory、hardware memory和DMA相关
地址空间。`kernel/thor/generic/address-space.cpp`还把逻辑移除、page-table unmap、TLB shootdown、grace period
和最终回收分开处理。

Zero中长期可把slice、mapping、pinning、COW和DMA eligibility收敛到统一memory object语义，但不应立即
引入完整reclaim、RCU和coroutine体系。先冻结对象identity、mapping ownership和revoke顺序更重要。

### Sequenced IRQ ACK/NACK

`kernel/thor/generic/irq.cpp`让用户态ACK/NACK指向具体IRQ sequence，避免陈旧ACK错误确认后续interrupt，
同时支持buffered raise、mask-while-in-service和stuck interrupt诊断。

Zero后续IRQ consumer可组合：

```text
device_generation
irq_attachment_generation
irq_sequence
```

只有三者仍匹配时，ACK、NACK、mask或unmask才有效。该规则适合在AHCI由polling升级到IRQ前先冻结。

### Discovery plane与data plane分离

`mbus/src/main.cpp`以属性过滤发现service/device，并在连接后交付直接Hel lane；正常数据不继续通过mbus代理。
Zero Registry也应只负责publication、generation、death observation和endpoint capability交付，不承担普通服务
请求的数据面转发。

Managarm当前代码仍有management lane关闭后移除entity的TODO。Zero不应复制这一缺口，应保留现有
provider-dead、Supervisor cleanup、unenroll和restart generation语义。

### Shared SQ/CQ与backpressure

`kernel/thor/generic/ipc-queue.cpp`使用共享submission/completion queue，并校验chunk identity、边界、progress
和链接状态。completion空间不足时产生显式backpressure，而不是覆盖或静默丢弃结果。

该设计适合作为Zero未来IPC fast path参考，但前置条件是已经存在in-flight operation、pinned memory、descriptor
和deferred completion的硬配额，以及process death/cancel的唯一terminal路径。

### VT-d invalidation与退化策略

`kernel/thor/arch/x86/vt_d.cpp`覆盖domain、context-cache invalidation、IOTLB invalidation、queued invalidation、
fault record和DMA space。尤其值得学习的是：page-selective invalidation过多时退化为domain invalidation，避免
精细操作本身填满invalidation ring并形成拒绝服务风险。

Zero可以研究其寄存器顺序、descriptor格式、completion等待、domain ID和IOVA管理，但必须继续独立证明：

```text
translation disabled
-> capability discovery
-> deny-all tables ready
-> every covered requester has a safe context
-> invalidation completion proven
-> fault handling ready
-> global activation publication
-> translation enabled
```

Managarm本身仍有ACS检查和个别invalidation路径的未完成项，因此不能把它视为无需复核的安全规范。

### Kernel-controlled DMA与用户态driver

`kernel/thor/system/pci/pci_discover.cpp`和`drivers/block/nvme/src/controller.cpp`展示了kernel控制PCI资源和DMA
space、用户态driver获取IOVA并编程device queue的完整方向。

Zero应借鉴最终形态，但用更强的device claim transaction把以下对象原子绑定：

- device identity与generation；
- topology/singleton proof；
- MMIO/PIO和受控PCI config；
- IRQ authority；
- DMA domain和DMA object；
- reset/revoke authority；
- owner process与Supervisor cleanup obligation。

### 用户态POSIX与ELF policy

`posix/subsystem/src/process.cpp`和`posix/subsystem/src/exec.cpp`把ELF解析、segment mapping、interpreter、动态
链接和POSIX process policy留在用户态。Thor只提供address space、memory、thread和descriptor等机制。

这支持Zero长期将Linux/POSIX兼容放在ABI server/runtime而非kernel中。实施顺序仍应是先稳定native
construction、VFS和service contract，再扩大兼容面。

### Image-level CI

`.github/workflows/ci.yml`包含x86_64、AArch64和RISC-V构建与系统镜像测试，并在x86_64运行更完整的测试和
KASAN。Zero已有production smoke和machine evidence，可继续扩展到完整consumer链路，而不只检查kernel ready：

```text
boot -> initial process -> Registry -> service discovery -> device claim
     -> DMA/VFS operation -> process death -> revoke and cleanup
```

## Zero应保留的差异

### Slot加generation handle

Managarm的Universe使用单调递增整数handle，通常可避免短期复用，但没有Zero显式的slot generation、
tombstone/retired状态和复用规则。Zero不应以简单descriptor ID替换现有模型。

### Capability derivation与revocation

Managarm descriptor具有type、rights和对象引用，但Zero进一步表达authority从何派生、如何attenuate、哪些
descendant受revoke影响，以及哪个incarnation仍然有效。这些契约应继续作为基础。

### Transactional spawn与device claim

Managarm擅长异步组合，但多资源建立也更容易形成分散cleanup。Zero应保留reserve/prepare/commit/abort、
commit-time generation revalidation，以及pre-start rollback与post-start Supervisor ownership。

### 明确terminal ownership

Managarm组合coroutine、work queue、fiber和对象特定引用策略，局部控制流简洁，但整体completion和final release
需要跨更多抽象理解。Zero的authority-changing path应继续显式规定谁可settle、谁持有引用、何时发布terminal
state，以及deferred cleanup的预算。

## 不建议照搬

- 不因代码风格而把C++ coroutine全面引入kernel，尤其不用于capability transfer、claim、revoke和DMA teardown。
- 不采用缺少显式generation和retirement规则的handle namespace。
- 不把atomic device claim退化成多步best-effort resource acquisition。
- 不允许Registry entity脱离publisher death和restart generation独立存活。
- 不以POSIX功能数量替代native authority、lifecycle和hardware isolation Gate。
- 不复制参考项目的实现片段；接口、命名、状态机表达和测试必须适配Zero并独立完成。

## 对Zero的采用优先级

### 近期

1. 参考VT-d实现完成只读`VER`、`CAP`、`ECAP` discovery，继续保持`translation=disabled`。
2. 提前冻结有界invalidation策略，包括range coalescing和domain fallback。
3. 在首个真实IRQ consumer前定义sequenced IRQ ACK/NACK。
4. 让DMA object成为受约束memory object派生，而不是完全独立的buffer体系。
5. 让device claim原子绑定DMA domain、owner generation和teardown obligation。

### 后续

1. 在quota和cancellation稳定后增加shared SQ/CQ fast path。
2. 在construction transaction稳定后实施用户态ELF loading。
3. 在driver death、reset、DMA teardown和Supervisor restart闭合后扩大用户态driver范围。
4. 在mapping invalidation和writeback ownership稳定后实现managed page cache与reclaim。
5. 增加带publisher generation和typed schema的property discovery。

## 建议源码阅读顺序

1. `kernel/thor/arch/x86/vt_d.cpp`：VT-d capability、table、invalidation、fault和domain。
2. `kernel/thor/system/pci/pci_discover.cpp`：PCI resource、IRQ/MSI和DMA space发布。
3. `drivers/block/nvme/src/controller.cpp`：用户态DMA、IOVA、queue和IRQ consumer。
4. `kernel/thor/generic/irq.cpp`：sequence、ACK/NACK和mask-while-in-service。
5. `kernel/thor/generic/address-space.cpp`：unmap、shootdown与retirement分阶段处理。
6. `kernel/thor/generic/memory-view.cpp`：memory view、COW和reclaim。
7. `kernel/thor/generic/ipc-queue.cpp`：共享队列验证与backpressure。
8. `mbus/src/main.cpp`：property discovery、direct lane handoff和lifecycle缺口。
9. `posix/subsystem/src/exec.cpp`：用户态ELF与process image policy。
10. `.github/workflows/ci.yml`：跨架构image CI与系统级验证。

## 最终评价

Managarm最值得学习的是如何把native ABI、IPC、service discovery、用户态driver、DMA/IOMMU、filesystem、
network和POSIX连接成真实系统。Zero最值得保留的是generation、authority、transaction、rollback、revocation、
cleanup ownership和machine evidence。

理想方向不是让Zero复制Managarm，而是追求Managarm级别的系统集成能力，同时保持Zero现有的authority和
lifecycle可审计性。
