# 并发、生命周期与SMP安全路线

状态：`CONFIRMED`

本文只记录长期并发模型、退出条件和扩展约束。当前状态机、锁序和实现owner由`doc/implementation/concurrency.md`维护；当前偏差、
测试结果和下一工作包由`doc/status/`及Scaffold result维护。

## Gate含义

Concurrency Gate不是“长时间没有崩溃”。它要求共享状态、ownership、发布、终止和回收具有可审查的线性化点、资源上限及负向证明。

- QEMU、KVM和真实硬件只证明各自环境，不能互相替代。
- 固定测试数量、轮数、seed、page baseline和日期化PASS不属于roadmap事实。
- Timeout只终止等待或进入冻结/隔离终态，不能伪造ACK、释放未知owner资源或恢复不安全执行。

## 执行上下文

Zero至少区分task、hard IRQ、NMI/IST fatal和boot early context。每类context必须明确：

- 是否可sleep、分配、获取普通锁或调用scheduler；
- 当前CPU/thread/address-space identity何时发布；
- 哪些per-CPU状态可被NMI或远端CPU观察；
- 进入fatal终态后哪些普通机制永久不可再用。

Hard IRQ和NMI不得依赖可睡眠锁、普通allocator、对象遍历或无界日志。Fatal path使用预分配per-CPU capture和唯一terminal owner。
依赖特定context的API必须在接口契约、类型或debug assertion中可检查地声明要求；不能依据“当前调用者通常来自哪里”推断。

## Publication与Ownership

- 每项共享事实只有一个canonical owner；mirror、cache、diagnostic record和receipt不成为第二份authority。
- 发布顺序必须是“完整初始化 -> release publication -> acquire use”；失败分支不得发布半初始化对象。
- Borrowed pointer只在明确read-side section、锁或operation reference保护下使用；地址或对象指针本身不证明当前occupant identity。
- Last-reference路径必须明确谁取得finalization权、何时关闭新引用、何时等待读者/CPU/handler，以及何时才能归还allocator。
- Cleanup、result、tombstone、retry和quarantine共同消费关系准入时预留的唯一settlement root，不能各自重置预算。

## 锁与原子规则

- Lock class、IRQ状态、允许嵌套和rank由implementation事实源登记；发现反向边、递归或atomic-context sleep时fail closed。
- `raw_spinlock_t`不改变本地IF，只能在调用方已经满足中断上下文约束时使用；需要与本CPU IRQ共享状态时使用保存并关闭本地中断的
  `irq_spinlock_t`。两者都只用于确需的leaf状态，不得扩散为通用同步原语。
- CAS只裁决一个明确状态轴。多个独立原子位置不能凭普通release/acquire假设形成全序。
- `volatile`不提供跨CPU同步；原子变量只能用于有文档的状态机或publication协议。
- 可阻塞操作必须进入scheduler-aware wait，不能用spin loop模拟等待。
- 持锁路径不执行未知长度cleanup、跨模块callback、last-reference free、QMP/serial I/O或可阻塞操作。
- 需要锁外处理时，锁内只发布owned work item和不可变输入；worker幂等消费并记录terminal结果。

## Scheduler与Thread

- Dispatch是单一transaction：选择next、保存prev、提交CPU/thread/address-space关系、切栈/CR3并完成prev deferred finish。
- 同一thread不得同时处于两个CPU的running/current状态；迁移只发生在明确scheduler point。
- Blocking operation独立于syscall stack并持有稳定storage lifetime；source、deadline、cancel、revoke和thread death竞争同一terminal。
- Thread kernel stack只能在该thread已经完成最终context switch、所有CPU不再引用且对应switch generation越过后释放。
- Process `EXITED` publication与资源`REAPED` completion必须机械区分；等待或supervision接口不能把两者压成一个结果。

## Address Space与TLB

- Address-space attach和TLB target snapshot必须共享串行化域，或使用经内存模型证明的全序握手；双方不能各读不同原子位置的旧值后都认为无需处理。
- Target集合覆盖resident、正在切换及仍可保留旧context tag的CPU。未知generation不能跳过，缺代执行覆盖旧代的刷新。
- TLB ACK只证明对应CPU的translation失效；页表读者、page-table structure cache、fixed page、IOMMU、device translation和handler分别需要专用证明。
- Address-space teardown先关闭新attach、user return、fault和mapping participant，再结算prepared attach、等待CPU脱离及active operation归零，
  最后完成全地址空间flush、reader grace和root释放。
- 普通range unmap不要求所有CPU脱离，但被退役page-table page只能在对应flush generation完成后归还allocator。
- PCID或其他context tag复用前完成全context invalidation，或分配不可与旧实例混淆的新identity。

## Grace Period与Reclaim

- 通用grace period只证明已声明的有限短期读者集合越过临界区，不替代对象refcount、TLB ACK、thread switch generation或device quiesce；
  精确算法按KARCH-005保持实现选择，不强制retire epoch、retire record或CPU reader集合。
- 无法界定reader集合、membership或进度上限时不得使用裸指针grace scheme，改持稳定operation reference或进入隔离。
- Reclaimer只处理已取得明确ownership且全部前置证明完成的对象；不能扫描全系统猜测谁可能仍在使用。

## IPI与中断

- IPI request绑定source、target、operation identity、generation和deadline；ACK只能完成精确匹配的request，迟到ACK不得命中新epoch。
- Sender完整初始化payload后release publish；receiver acquire后读取并处理，完成后release ACK。Sender只等待精确generation，且不得持有
  receiver完成request所需的锁。CPU offline、terminal或未启动状态必须通过显式membership转换处理，timeout不能伪造确认。
- xAPIC ICR transaction在本CPU IRQ-disable边界内覆盖旧pending等待、目标/data写入和本次completion。
- 外部IRQ的业务handler无论成功、拒绝或失败，都不能绕过对应controller的mask/ack/EOI completion协议。
- IRQ unregister先停止source、mask/ack/drain并等待handler退出，再撤销route/authority。无法证明旧delivery消失时vector和entry保持quarantine。
- 单成员释放不能绕过共享line、reset、route或isolation group的共同关闭条件。

## 可观测性

- 日志和watchdog不是同步机制，不能建立happens-before或通过改变时序让测试通过。
- Normal path写bounded record ring；userspace reader负责发布。Fatal path不依赖普通日志锁、allocator、device stack或userspace存活。
- 每个长等待记录reason、owner、identity/generation、deadline和last progress；首个failure signal与根因必须区分。
- Ring 3 fault是process lifecycle事件；未处理CPL0 exception才进入kernel fatal owner，避免诊断I/O主导并发时序。

## Gate退出条件

1. 锁清单、context规则和静态lock-order检查闭合。
2. Dispatch、thread ownership、address-space attach/detach和user-return publication具有确定性竞态测试。
3. TLB shootdown覆盖适用APIC模式、SMP拓扑、generation、mailbox/queue容量、迟到ACK和timeout终态。
4. Process、thread、address space、mapping、capability及wait operation沿retire/grace/reclaim全链路验证资源基线。
5. Fatal、NMI、UART failure和partial CPU stop有界终止，不把host cleanup当guest PASS。
6. Stress按`doc/roadmap/testing.md`的长期证据契约消费Scaffold resolved catalog，记录seed/topology/backend/artifact identity，并验证每轮
   资源与pending work归零。

## 扩展前置

- 新formal wait source必须复用独立operation和统一settlement root，scheduler不得重新理解source-specific cleanup。
- 新attachment/transport必须复用capability-owned escrow，不保存指向caller或transport私有storage的反向裸指针。
- 新owner-bound object必须复用通用lifetime anchor/death subscription，不增加object-specific process owner list。
- Rich supervision前必须提供明确的`EXITED`/`REAPED`接口语义和有界descendant lifecycle。
- Integration case复用production transaction，一模块一suite并保持backend-neutral；test seam不得成为production算法owner。

## KARCH-005清理与宽限规则

状态：`CONFIRMED; EFFECTIVE`

- 架构只要求等待操作独立于thread stack、具有稳定storage lifetime和有界参与关系，不冻结必须使用refcount这一具体算法。
- 每个不可丢结果或cleanup关系在准入时建立唯一settlement root；非终态重新排队必须降低有限单调剩余量或消费有限retry credit。
- Credit耗尽时不可逆进入预留的隔离、domain failure或system terminal；外部条件恢复不能补充credit。
- 逻辑退役先关闭新强引用、callback和grace reader入口，再冻结有限成员集合；timeout不能替代静默证明。

## KARCH-006转换与复用规则

状态：`CONFIRMED; EFFECTIVE`

- Attach与flush snapshot共享串行化域或经证明的全序握手；不同原子位置的release/acquire不足以排除双方读旧值。
- TLB target覆盖resident、switching和旧context tag持有者；tag复用前执行全context invalidation或使用新identity。
- Teardown关闭新participant并等待CPU、active operation、reader grace和flush完成后才释放root。
- Collection batch、target snapshot、flush record、terminal和isolation retention共同消费唯一settlement root；容量不足时有界中间flush，不能丢retire item。

## KARCH-009 IPC公平与Root Credit规则

状态：`CONFIRMED; EFFECTIVE`

- IPC公平、bounded wake、同Endpoint/费用分片内的大请求防无限跨越、根信用守恒、关系转换和各类满载终态的精确规则由
  `doc/architecture/kernel-architecture.md`的KARCH-009裁决拥有。本文不以缩略摘要重解释其健康前提、公平范围、credit分类或terminal结果。

## 参考资料

- [Linux kernel lock types](https://docs.kernel.org/locking/locktypes.html)
- [Linux kernel memory barriers](https://docs.kernel.org/core-api/wrappers/memory-barriers.html)
- [Linux RCU concepts](https://docs.kernel.org/RCU/whatisRCU.html)
- [FreeBSD SMP architecture](https://docs.freebsd.org/en/books/arch-handbook/smp/)
- [seL4 whitepaper and verification overview](https://sel4.systems/About/seL4-whitepaper.pdf)

本地外部源码对照版本为Linux 6.14.0；外部实现只作为概念对照，不复制其代码、注释或测试表达。
