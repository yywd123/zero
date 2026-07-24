# SMP 与 TLB Shootdown

本文解释 Zero 中的多核初始化和 TLB shootdown 机制。

## SMP 初始化

### BSP 启动路径

BSP（Boot Strap Processor）在 `kernel_main()` 中：

```text
cpu_init_self()          为 BSP 分配 per-CPU 区域（GS 段），设置 TSS、GDT
sched_init_cpu()         初始化 BSP 调度器状态
cpu_wakeup_all_ap()      逐个启动 AP（通过 INIT-SIPI-SIPI 序列）
```

### AP 启动路径

AP（Application Processor）被 INIT-SIPI-SIPI 唤醒后：

```text
ap_entry()               在 16-bit 实模式下启动
    → 设置 long mode
    → 加载临时 CR3 (BSP 的 early PGD)
    → 设置 GDT、LDT、TSS
    → cpu_init_self()    分配该 AP 的 per-CPU 独立区域
    → sched_init_cpu()   初始化该 AP 的调度器
    → apic_start_timer() 启动本地定时器
    → sti; hlt           进入 idle loop
```

AP 不再永久 busy-wait，而是进入 `hlt` idle loop，等待 timer/interrupt 触发 scheduler。

### Per-CPU 数据访问

每个 CPU 通过 GS 段基址（`swapgs` 切换）访问专属的 `cpu_t` 结构：

```c
typedef struct cpu {
    cpu_t *self;                     // 自指针
    uint32_t apic_id;                // LAPIC ID
    uintptr_t tlb_request_vaddr;     // TLB shootdown 请求地址
    // ...
    thread_t *current_thread;        // 当前运行 thread
    uintptr_t active_pgd_paddr;      // 当前活跃的 PGD 物理地址
} cpu_t;
```

`per_cpu` 宏通过 GS 段访问当前 CPU 的 `cpu_t`。

### 原子操作与 Memory Order

项目自有代码通过 `include/utils/atomic.h` 使用原子操作，不直接调用编译器
`__atomic_*` builtin。每个调用点显式写出 memory order：

- `ATOMIC_RELAXED`：只要求单次读写原子，不建立跨 CPU 的发布关系。
- `ATOMIC_RELEASE`：先前写入必须在本次发布之前对其他 CPU 可见。
- `ATOMIC_ACQUIRE`：读取到发布值后，可以安全观察发布者此前的写入。
- `ATOMIC_ACQ_REL`：read-modify-write 同时承担 acquire 和 release。

调度返回汇编在切换 CR3 前发布 `CPU_AS_SWITCHING`，随后提交 CR3、
`active_pgd_paddr`、`active_address_space` 和 `current_thread`，最后发布
`CPU_AS_KERNEL/CPU_AS_USER`。reaper 和 TLB target 通过 acquire load 观察正式三态；
`SWITCHING` 必须保守处理。这是 x86_64 调度入口协议，不是只靠 C
acquire/release 就能移植的架构无关协议。

`atomic_compare_exchange_weak()` 允许无原因失败，因此必须在循环中使用；失败时
会把实际观察到的值写回 `expected`。

## TLB Shootdown

### 为什么需要 shootdown

当某个 CPU 修改了页表，
其他 CPU 可能仍在 TLB 中缓存旧的虚拟地址 → 物理地址映射。

修改者必须通知所有正在使用目标 PGD 的其他 CPU 清除其 TLB 缓存。
仅靠 `invlpg` 本 CPU 是不够的。

### Shootdown 流程

```text
1. 调用者取得对应 page-table domain 的 mutation lock：受管理的用户低半使用
   `address_space_t::page_table_lock`，共享 kernel 高半和独立 PGD wrapper 使用
   `paging_lock`。
2. 本 CPU 执行 invlpg（清除自己的 TLB）。
3. 释放 mutation lock（避免持 IRQ-off 页表锁等待远端 ACK）。
4. 遍历 cpu_list，找出正在使用目标 PGD 的 CPU。
5. 为每个目标 CPU依次：
     a. 原子预留 mailbox（tlb_request_busy）。
     b. 将请求信息写入目标 CPU 的 per-CPU mailbox：
        tlb_request_pgd_paddr、tlb_request_vaddr。
     c. 递增全局 tlb_generation 并写入 tlb_request_generation。
     d. 发送定向 IPI（INTERRUPT_VECTOR_TLB_SHOOTDOWN）。
6. 目标 CPU 收到 IPI：
     a. 读取 mailbox 中的 request information。
     b. 根据 address_space_state 和 active_address_space 判断目标；SWITCHING 时
        保守刷新，USER 且地址空间匹配时执行 invlpg(vaddr)。kernel shootdown
        对所有目标执行刷新。
     c. 写入 tlb_ack_generation（表示已确认）。
7. 调用者等待该目标 CPU 的 ack_generation >= request generation，然后释放该
   mailbox，再处理下一个目标。
```

当前实现没有全局 shootdown transaction 串行器。sender 不同时占有多个目标 mailbox；
等待 mailbox 或 ACK 时会主动检查并服务本 CPU mailbox，因此即使进入等待前中断已经
关闭，也不会形成“双方各等对方 IPI”的环形死锁。IPI 稍后到达时只会再次确认同一
generation。

TLB 路径不能调用“等待 stable even”的 residency snapshot reader。IPI 可能正好打断目标 CPU
自己的 odd-generation CR3 commit；若 handler 等待本 CPU变回 even，就会等待被自己中断的
汇编继续执行。sender 之间也可能因此形成环等。因此 target selection 和 receiver 遇到 odd
generation 或前后变化时都直接保守选择/刷新，只在一次读取明确稳定且不匹配时跳过目标。

### Generation 机制

为什么不简单地等目标 CPU 清零一个 flag？

因为可能有多轮 shootdown 同时进行。使用单调递增的 `generation` 区分批次：

```text
Round N: caller sets gen = N, sends IPI.
Round N+1: another caller sets gen = N+1, sends IPI.
Target CPU: ack_gen should reach N, then N+1.
Caller N: wait until target_ack_gen >= N.
Caller N+1: wait until target_ack_gen >= N+1.
```

每个 CPU 有独立的 mailbox（request_busy / request data / ack），
避免多个 sender 覆盖同一全局请求。

当前全局 `tlb_generation` 只提供 request/ACK identity，防止旧 ACK 被误认为当前请求；不同
address space 和 kernel shootdown 共享该计数不会要求 full flush。roadmap 中用于检测 attach
缺代的 per-address-space coherence generation 是另一种语义，当前尚未实现。

### 当前限制

1. **逐 target 串行同步**，CPU 数增加时 shootdown 延迟线性增长。
2. **按每个 virtual page 同步 shootdown**，未做批量 unmap 优化。
3. unmap 会摘除空中间表，但当前仍按每个 virtual page 逐页 shootdown，尚未合并为 range transaction。
4. target selection 当前扫描只读 `cpu_list` 和每 CPU address-space snapshot；mailbox/ACK
   wait 使用 1 秒 monotonic deadline，并保留时钟不可用时的固定自旋兜底。精确
   resident CPU mask、per-address-space generation、range batching 和 CPU hotplug 协议是
   后续架构工作，不是当前实现。

## 继续阅读

- 页表操作实现：`src/arch/x86_64/kernel/paging.c`
- CPU 初始化：`src/arch/x86_64/kernel/cpu.c`
- APIC 操作：`src/arch/x86_64/kernel/apic.c`
- 中断向量定义：`include/arch/x86_64/kernel/intr.h`
- 调度与地址空间提交协议：`doc/dev/concurrency-architecture.md`
