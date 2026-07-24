# 面向学习者的可读性改进清单

> 状态说明：README、首批 learning 文档、复杂 C 文件头、公共 process/thread/memory
> 契约和空 `src/kernel/sched.c` 清理已经完成。本文同时保留原始问题与验收标准，
> 后续重点转向 Phase 2 capability/kobject、汇编入口、allocator 契约和持续防止文档腐化。

## 目标

Zero 不仅要实现安全、清晰且性能合理的内核机制，也应适合作为作者自己的学习项目。

预期读者了解基本裸机编程，例如寄存器、中断、物理地址和简单设备访问，但不默认读者已经掌握以下内容：

- UEFI protocol 和 ELF 动态重定位。
- 多级页表、higher half 和大页拆分。
- SMP、IPI 和 TLB shootdown。
- process、thread、address space 和 memory object 等系统抽象。
- buddy、SLUB、per-CPU、deferred reaper 等内核实现方式。

项目应尽量满足以下阅读体验：

> 在不依靠外部辅助的情况下，读者打开任意一份项目自有代码，能够在几分钟内了解该文件的大概职责、调用时机、主要状态、重要规则和相关代码位置。

这不要求逐行解释代码，也不要求隐藏硬件细节。目标是先让读者建立正确的整体认识，再按需要深入具体实现。

## 当前反馈

外部学习者阅读项目后，主要遇到了以下困难：

- 仓库根目录没有面向新读者的入口文档。
- 已有设计文档集中在 `doc/roadmap/`，但没有说明第一次应该从哪里开始读。
- UEFI 启动、早期页表、TLB shootdown 和 scheduler 的实现复杂度远高于其就地说明量。
- 物理内存的 `pmem -> buddy -> SLUB -> kmalloc` 层次不容易从代码中直接看出。
- `page_t` 使用 union 保存不同用途的私有状态，但没有明确说明同一时间只有哪一部分有效。
- `include_next`、`container_of`、higher-half relocation 等做法对只有裸机基础的读者不直观。
- Scheduler 有状态、CPU ownership、等待队列和 deferred reaper 等规则，但缺少状态图。
- 一些特殊处理只能从表达式中猜测原因。
- 部分变量名过度缩写，例如 `n4kpages`、`ngb`、`npmd`。
- 注释数量、语言和风格不统一。
- `src/kernel/sched.c` 是空文件，而实际 scheduler 位于架构目录，容易误导读者。
- 通用 allocator 的失败策略与调用者的检查方式不完全一致。

反馈者将项目理解为“x86_64 单体内核”，没有发现统一 ring3 微内核的长期目标。这说明当前状态和迁移方向没有在仓库入口清楚呈现。

部分反馈已经因近期整理而有所改善，例如 process、thread、memory object 和 user-copy API 已增加少量契约说明。但整体阅读入口和复杂模块说明仍然不足。

## 总体原则

### 解释行为和原因

注释优先回答：

- 这段代码在完成什么任务？
- 为什么需要这个特殊处理？
- 不这样处理会发生什么？

不为明显赋值或普通循环添加重复注释。

推荐：

```c
/*
 * ring3 thread 可能在 syscall 中阻塞。此时保存的是它继续执行
 * syscall 所需的 ring0 context，并不表示系统创建了 kernel thread。
 */
```

不推荐：

```c
/* 设置 frame 的 cs。 */
frame->cs = GDT_USER_CS_SELECTOR;
```

### 中文为主，保留标准名称

项目自有代码的说明以中文为主。以下标准名称可以保留英文，便于查阅硬件或 ABI 文档：

- page fault
- TLB
- CR3
- IPI
- UEFI
- ELF
- syscall
- process/thread

第一次出现较难概念时，可以使用“中文说明 + 标准名称”的形式：

```text
TLB shootdown（通知其他 CPU 清除旧的地址转换缓存）
```

第三方代码不做语言风格改写。

代码标识符仍统一使用英文。中文主要用于注释、学习文档和面向人的错误说明，
不把同一个内部概念同时实现为中英文两套名称，也不为了中文表达修改标准 ABI、
寄存器或硬件结构名称。

### 显式优先于推断

API 和实现不应要求读者通过 `NULL`、`0`、两个裸 bool 或参数组合推断模式。

优先使用：

- 有名称的 enum。
- 有名称的 bit mask。
- 能表达完整语义的 descriptor。
- `int + out parameter` 的错误返回。
- 单独的 `validate` helper。
- 明确的 ownership 和生命周期操作。

### 复杂条件集中验证

参数验证超过少量简单条件时，抽成有名字的 validator：

```c
static int thread_start_context_validate(...);
static int memory_object_map_validate(...);
```

Validator 应按类别排列检查：

1. 对象和输出参数。
2. 对象状态。
3. 数值格式和对齐。
4. 溢出与范围。
5. mapping 和权限。
6. ownership 或并发规则。

主流程应容易看出“验证、分配、初始化、发布”的顺序。

### 不伪装未完成的抽象

当前代码仍处于迁移阶段。对于尚未完成的机制，应明确写出当前限制，而不是添加看似通用但无法保证完整语义的兼容层。

例如：

- Phase 1 只支持单线程 process。
- memory object 当前只支持单 mapping。
- `address_space_t` 仍暴露当前架构页表根。
- `ipcbuf/wqueue` 尚未迁移为 capability-backed object。

### 保持代码与文档单一事实来源

文档负责解释整体模型、调用关系和设计原因，代码负责表达当前可执行行为。
两者之间应建立入口链接，但不要在多个位置复制同一份容易变化的细节。

建议：

- 复杂文件头只概述职责、关键规则并链接到对应学习文档。
- 状态值、位定义、参数约束和错误码以公共头文件为准。
- 学习文档引用符号名和文件路径，尽量不引用容易变化的精确行号。
- 行为改变时，同一个提交中更新相关契约注释和学习文档。
- roadmap 只描述目标和迁移方向，不应被读者误认为当前实现说明。

这样可以减少“代码已经变化，但教程仍描述旧实现”的文档腐化问题。

### 控制改进范围

可读性整理不应演变为一次大规模架构重写。每项修改应优先选择能解决明确阅读问题的
最小改动，并尽量保持行为不变。

除非当前 API 契约本身矛盾，例如 allocator 隐藏 panic，否则本轮优先：

1. 增加阅读入口和契约说明。
2. 补充复杂机制的原因与限制。
3. 删除明确误导读者的文件或表象。
4. 最后再做跨文件重命名和接口调整。

注释、文档和纯重命名应尽量与行为修改分开提交，使 review 时可以区分“解释现有行为”
和“改变系统行为”。

## 改进一：根目录入口

### 新增根目录 README

新增 `README.md`，至少包含：

- Zero 当前是什么。
- Zero 的长期目标是什么。
- 为什么当前仍能看到 ring0 驱动和单体内核遗留代码。
- 当前迁移完成到哪个阶段。
- 如何构建普通镜像。
- 如何运行单元测试。
- 如何运行 QEMU integration test。
- 仓库目录结构。
- 推荐阅读顺序。
- 常见概念和术语入口。
- `doc/learning/` 与 `doc/roadmap/` 的区别。

### 推荐阅读顺序

初始阅读顺序建议为：

```text
README.md
    -> src/arch/x86_64/main.c
    -> include/kernel/process.h
    -> include/kernel/sched.h
    -> src/arch/x86_64/bin/ring3_smoke.nasm
    -> src/kernel/syscall.c
    -> src/arch/x86_64/kernel/intr.c
    -> src/mm/memory_object.c
    -> src/arch/x86_64/kernel/sched.c
    -> src/mm/pmem.c / buddy.c / slub.c / kmalloc.c
    -> src/arch/x86_64/kernel/paging.c
    -> src/arch/x86_64/boot/efi_entry.c
    -> src/arch/x86_64/boot/early_pagetable.c
```

不要让第一次阅读从 UEFI protocol、LA57 或 TLB shootdown 开始。

### 验收标准

- 新读者从仓库根目录可以找到构建、运行和阅读入口。
- README 明确说明当前实现与长期目标的差异。
- README 不要求先阅读 roadmap 才能知道项目在做什么。

## 改进二：学习文档层次

新增 `doc/learning/`，用于解释当前代码如何工作。

文档分层：

```text
README.md
    项目入口、运行方法、推荐阅读顺序

doc/learning/
    面向只有基本裸机知识的读者
    解释当前实现和代码之间的关系

doc/roadmap/
    记录长期设计、架构决策和未来迁移顺序
```

建议首批文档：

- `doc/learning/boot-flow.md`
- `doc/learning/memory-layers.md`
- `doc/learning/virtual-memory.md`
- `doc/learning/interrupt-and-syscall.md`
- `doc/learning/process-and-thread.md`
- `doc/learning/scheduler.md`
- `doc/learning/smp-and-tlb.md`
- `doc/learning/architecture-headers.md`
- `doc/learning/glossary.md`

每份学习文档应链接到主要头文件和实现文件，代码中的复杂文件也应反向链接到对应学习文档。

反向链接应保持简短，例如只在文件头写出一份主要学习文档。不要把同一套状态机、
流程图或约束完整复制到代码注释中。

### 学习文档的最小结构

为了让不同主题的文档具有可预测的阅读方式，每份文档至少回答：

1. 这个机制解决什么问题。
2. 它在系统启动或运行流程中的位置。
3. 当前实现包含哪些主要对象和状态。
4. 一条典型执行路径如何经过这些对象。
5. 哪些不变量、ownership 或并发规则最重要。
6. 当前阶段有哪些明确限制。
7. 应继续阅读哪些头文件、实现文件或实验。

不要求机械使用完全相同的标题，但不要只有概念说明而缺少与当前代码的对应关系。

## 改进三：复杂文件的入口说明

以下文件应在开头添加简短中文说明：

- `src/arch/x86_64/boot/efi_entry.c`
- `src/arch/x86_64/boot/early_pagetable.c`
- `src/arch/x86_64/kernel/intr.S`
- `src/arch/x86_64/kernel/intr.c`
- `src/arch/x86_64/kernel/sched.c`
- `src/arch/x86_64/kernel/paging.c`
- `src/mm/pmem.c`
- `src/mm/buddy.c`
- `src/mm/slub.c`
- `src/mm/memory_object.c`
- `src/kernel/process.c`

文件头建议回答：

```text
这个文件负责什么
什么时候被调用
维护哪些主要状态
最重要的安全或并发规则
继续阅读哪个文件或文档
```

不要机械使用固定模板。如果文件职责简单，可以只写两三句。

### TLB shootdown 说明示例

```c
/*
 * CPU 修改页表后，其他 CPU 可能仍缓存旧的地址转换结果。
 * 这里通过 IPI 通知正在使用目标页表的 CPU 清除缓存，并等待它们确认。
 * generation 用来区分不同批次，避免把较早的确认当成当前操作的确认。
 */
```

### 早期页表说明重点

- 当前代码为什么先读取 UEFI 留下的页表。
- 为什么需要保留已有 mapping。
- 什么时候建立 higher-half mapping。
- 4 级和 5 级页表分别是什么状态。
- 1 GiB、2 MiB 和 4 KiB mapping 为什么需要分开处理。

### 验收标准

- 打开复杂文件时，不读完整实现也能知道它在启动或运行流程中的位置。
- 文件头不堆砌专有名词，不重复 roadmap 的完整设计论证。

## 改进四：公共头文件作为学习入口

公共头文件应说明结构和 API 的契约，而不是只列字段与函数。

### Process

`include/kernel/process.h` 应说明：

- Process 是资源和 address space 的容器。
- Process 本身不等于 thread。
- `PROCESS_INERT`、`PROCESS_ACTIVE`、`PROCESS_DYING`、`PROCESS_DEAD` 的含义。
- 哪个锁保护状态，哪个锁保护 owned objects。
- DEAD record 为什么暂时保留。

建议状态说明：

```text
PROCESS_INERT
    地址空间和初始资源正在构造，thread 尚不可运行。

PROCESS_ACTIVE
    process 已启动，thread 可以被调度。

PROCESS_DYING
    退出原因已经确定，不再接受新的构造操作。

PROCESS_DEAD
    地址空间和 owned objects 已释放，但退出结果仍可读取。
```

### Thread

`include/kernel/sched.h` 应说明：

- `task_t` 当前表示普通 ring3 thread 的内核记录。
- 它不是 ring0 kernel thread。
- `saved_context` 可能是用户返回点，也可能是 syscall 中阻塞时的 ring0 恢复点。
- `kernel_stack` 只在进入内核后使用。
- `running_cpu` 的 ownership 规则。
- 每个 list node 分别属于哪个队列。

### Memory Object

`include/mm/memory_object.h` 应说明：

- logical size、committed pages、mapping 和 process ownership 是不同概念。
- 同一 object 可映射到多个 address space，但每个 address space 最多一个 mapping。
- adopt 成功后由 process finalization 销毁。
- seal 只能增加，不能撤销。
- W+X 始终不允许。

### API 注释内容

重要 API 至少说明：

- 参数含义。
- 成功后的 ownership 变化。
- 允许调用的对象状态。
- 主要错误码。
- 是否可以阻塞。
- 调用时需要持有哪些锁。

不需要为每个简单 getter 写大段注释。

## 改进五：Scheduler 状态与并发说明

新增 `doc/learning/scheduler.md`。

### Thread 状态图

```text
thread_create
    -> THREAD_READY

THREAD_READY
    -> THREAD_RUNNING      scheduler dispatch

THREAD_RUNNING
    -> THREAD_READY        timer / yield
    -> THREAD_BLOCKED      等待条件
    -> THREAD_EXITED       thread_exit_current

THREAD_BLOCKED
    -> THREAD_READY        sched_wake / sched_wake_all

THREAD_EXITED
    -> reaper queue
    -> 释放 guarded kernel stack
    -> 释放 task metadata
```

### CPU ownership

明确说明：

```text
THREAD_READY / THREAD_BLOCKED / THREAD_EXITED
    running_cpu == THREAD_CPU_NONE

THREAD_RUNNING
    running_cpu == 实际执行该 thread 的 CPU
```

Thread 进入 syscall 或 fault 的 ring0 路径时仍然是 `THREAD_RUNNING`，不会因此失去 CPU ownership。

### 阻塞顺序

说明 `sched_block_current_on_locked()`：

```text
持有条件对象的锁
    -> 再次检查条件
    -> 把当前 thread 放入等待队列
    -> 释放条件锁
    -> sched_yield
    -> 醒来后重新检查条件
```

### Reaper

说明：

- 为什么退出 thread 不能释放自己的 kernel stack。
- 为什么必须等所有 CPU 切离目标 stack 和 address space。
- 为什么未满足安全条件时要重新排队。
- Queue 为什么有固定上限和处理 budget。

## 改进六：内存管理层次

新增 `doc/learning/memory-layers.md`。

用简单层次说明：

```text
UEFI memory map
    -> pmem
       为每个物理页建立 page_t metadata

pmem pages
    -> buddy
       分配连续的 2^order 个物理页

buddy pages
    -> SLUB
       把物理页切成多个相同大小的小对象

SLUB caches
    -> kmalloc
       根据请求大小选择 cache
```

### page_t union

需要明确：

```text
一个物理页在同一时刻只有一种主要用途。

作为 SLUB page 时：
    slub_priv 有效。

作为 buddy block 头页时：
    buddy_priv 有效。

flags 决定当前应该如何解释 union。
```

说明以下 flags 的用途：

- `PG_USED`
- `PG_SLUB`
- `PG_BUDDY`
- `PG_PAGETABLE`

### 验收标准

- 读者知道 `kmalloc()` 最终从哪里获得物理页。
- 读者知道 buddy order 表示什么。
- 读者不会误认为 `slub_priv` 与 `buddy_priv` 同时有效。

## 改进七：Panic 与错误返回策略

统一原则：

```text
外部输入错误
    -> 返回错误

资源不足
    -> 返回 -ENOMEM 或 NULL，由知道上下文的调用者决定

内部状态违反不变量
    -> panic

启动必需资源缺失且无法继续
    -> 在知道原因的调用点 panic，并说明为什么不能降级
```

### buddy allocator

当前 `buddy_alloc()` 失败时直接 panic，但部分调用者仍检查 NULL，API 契约不一致。

优先改进方向：

```c
page_t *page = buddy_alloc(...);
if(!page)
	panic("初始化页表需要一个物理页，无法继续启动");
```

即：

- 通用 allocator 返回失败。
- 是否 panic 由知道操作目的的调用者决定。
- Panic 信息描述无法继续的具体原因。

如果后续确实需要不可失败的 convenience API，应使用明显名称，例如：

```c
buddy_alloc_or_panic(...)
```

不能让普通 `alloc` 名称隐藏强制 panic。

### 验收标准

- 调用者的 NULL 检查不是不可达代码。
- 通用 API 的失败策略能从头文件看出。
- Panic 用于不变量或明确不可恢复的上下文，而不是替代普通错误传播。

## 改进八：架构头文件和 include_next

新增 `doc/learning/architecture-headers.md`。

说明以下搜索过程：

```text
#include <kernel/paging.h>
    |
    v
include/kernel/paging.h
    通用入口和通用定义
    |
    | #include_next
    v
include/arch/x86_64/kernel/paging.h
    x86_64 补充定义和底层操作
```

说明为什么普通调用者不直接写：

```c
#include <arch/x86_64/kernel/paging.h>
```

原因是调用者依赖 paging 功能，而不是自行选择当前 CPU 架构。

Facade header 中保留简短中文提示，并链接到学习文档。

### 空 scheduler 文件

`src/kernel/sched.c` 当前为空，应删除或移动到 `bak/`。

架构 scheduler 实现文件应说明：

- 通用头文件定义 thread 状态和 scheduler API。
- 当前 context switch 与 x86 interrupt frame 紧密相关。
- 因此现阶段实现位于 `src/arch/x86_64/kernel/sched.c`。
- 后续会继续分离通用调度策略与架构 context 操作。

## 改进九：少见 C 技巧

### container_of

在 `include/utils/list.h` 或学习文档中解释：

- 链表只保存 `list_node_t`。
- `container_of` 根据成员地址找回包含它的完整结构。
- 这是 intrusive list，不会额外分配链表节点。
- `typeof` 和语句表达式是 GCC 扩展。

可增加一个简单示例：

```c
task_t *task = container_of(node, task_t, run_queue_node);
```

解释为：已知 `node` 是某个 `task_t.run_queue_node`，反推出对应 `task_t`。

### 其他需要解释的工具

- `GLOBAL_LIST_HEAD`
- `per_cpu`
- `vmem_higher_half()`
- `incbin_extern()` / `incbin_sizeof()`
- `__packed`
- `__atomic_*`

这些内容集中写在学习文档或术语表中，不在每个调用点重复解释。

## 改进十：命名清理

逐步清理无必要的缩写。

建议改名：

```text
n             -> region_count
e             -> entry
r             -> region
ps            -> page_shift
n4kpages      -> page_count_4k（单位确实固定为 4 KiB 时）
ngb           -> mapped_gib_count
npmd          -> pmd_page_count
tbl           -> table
mentry        -> madt_entry
```

可以保留的标准缩写：

- `pte`、`pmd`、`pud`、`pgd`
- `rip`、`rsp`、`cr3`
- `vaddr`、`paddr`
- 很短局部循环中的 `i`

判断标准：

> 不读完整上下文，仅看变量名，能否知道它表示数量、地址、索引还是对象。

如果单位会影响正确性，名称也应保留单位。例如：

- `page_count_4k` 表示数量以 4 KiB page 为单位。
- `size_bytes` 表示字节数。
- `timeout_ns` 表示纳秒。

不要为了消除缩写而把 `n4kpages` 简化成语义更弱的 `page_count`。如果上下文已经由类型
或函数名明确限定单位，可以使用更短名称，但应保证同一函数中不会混用 page count、
byte size 和 order。

优先清理：

- `src/arch/x86_64/boot/early_pagetable.c`
- `src/arch/x86_64/mm/pmem.c`
- `src/mm/buddy.c`
- `src/mm/slub.c`
- `src/arch/x86_64/acpi/uacpi_binding.c`

## 改进十一：特殊规则的就地说明

以下类型的代码应在附近增加简短中文原因说明。

### 检查 RSP 下方地址

```c
/* RSP 可以正好等于栈 mapping 的末端；下方一个字节才属于实际栈页。 */
frame->rsp - 1
```

### 恢复 kernel CS frame

```c
/*
 * 这不是 kernel thread。ring3 thread 可能在 syscall 中阻塞，
 * 此时保存的是它继续执行 syscall 所需的 ring0 context。
 */
```

### Reaper 重新排队

```c
/*
 * 目标 CPU 可能仍在旧 stack 或 address space 上。
 * 未确认切走前不能释放，只能稍后重新检查。
 */
```

### CR0.WP

```c
/* 让 ring0 也遵守只读页权限，避免内核意外写入 RX/RO 页面。 */
```

### `cld`

说明用户态可以设置 DF，内核入口清除它，避免字符串操作反向执行。

### TSS IOPB

说明 IOPB offset 位于 limit 外表示 ring3 默认没有端口 IO 权限。

## 改进十二：可重复学习实验

在 README 或 `doc/learning/experiments.md` 中提供小实验，每个实验写明：

- 修改哪个文件。
- 执行哪个命令。
- 预期看到什么输出。
- 该实验说明哪个概念。

建议实验：

1. 修改 ring3 smoke 输出并运行 QEMU。
2. 调用未知 syscall，观察 `-ENOSYS`。
3. 从 ring3 访问 kernel address，观察 process-local page fault。
4. 写 sealed code，观察写保护 fault。
5. 从 NX stack 执行，观察 instruction-fetch fault。
6. 打印 thread 的 READY/RUNNING/EXITED 状态变化。
7. 观察 process 从 INERT 到 DEAD 的生命周期。
8. 打印 TLB shootdown generation 和目标 CPU 确认。
9. 临时减少可用物理页，观察 `-ENOMEM` 与 panic 的区别。

实验不应依赖手工终止 QEMU，应使用现有 integration runner。

## 改进十三：注释一致性

项目自有代码采用以下约定：

- 使用中文描述行为、原因和限制。
- 保留寄存器、指令、ABI 和硬件结构的标准英文名。
- 不使用同一概念的多种随意翻译。
- 单行特殊规则使用 `/* ... */`。
- 多行机制说明使用简短块注释。
- 文件头说明控制在读者建立上下文所需的长度。
- 不修改第三方代码注释风格。

术语表应统一以下概念：

- process
- thread
- task（当前代码中的内部 thread record）
- address space
- memory object
- mapping
- page table
- kernel entry stack
- idle context
- interrupt frame
- deferred reaper

## 明确不在本轮伪造的机制

以下项目需要后续架构阶段统一解决，不在可读性整理时添加不完整抽象：

- 完全 opaque 的 `address_space_t`。
- 完全通用且不暴露 `pgd_t/PAGE_*` 的 paging API。
- 多线程 create-vs-exit operation reference。
- Capability-backed IPC buffer ownership。
- Generation-tagged wait queue handle。
- 动态 interrupt unregister。
- 多 mapping memory object 和引用计数。
- 完整的用户态 loader、service manager 和 driver manager。

对于这些项目，当前代码和文档应明确说明限制，而不是让读者误以为已经支持。

## 实施顺序

### 优先级定义

为避免个人项目在大范围整理中停滞，任务分为三档：

```text
Must
    没有它就无法建立正确的项目入口或会误解当前行为。

Should
    显著降低核心模块的阅读成本，但不阻塞第一次阅读。

Nice to have
    提升一致性和教学体验，可在核心文档稳定后逐步完成。
```

当前建议：

- Must：根 README、当前实现与长期目标、推荐阅读顺序、process/thread/scheduler 契约、
  memory layers、allocator 失败策略、删除空 scheduler 文件。
- Should：boot、virtual memory、interrupt/syscall、SMP/TLB 文档，以及复杂文件入口说明。
- Nice to have：全仓库命名清理、完整术语统一、全部学习实验和非核心文件注释整理。

每个阶段都应产生一个可以独立合并、独立验证的结果，不要求等待六个阶段全部完成后
才对外提供文档。

### 第一阶段：建立阅读入口

- [ ] 新增根目录 `README.md`。
- [ ] 新增 `doc/learning/glossary.md`。
- [ ] 新增 `doc/learning/architecture-headers.md`。
- [ ] 明确当前实现状态与长期微内核目标。
- [ ] 提供推荐阅读顺序和常用命令。

### 第二阶段：解释核心运行模型

- [ ] 新增 `doc/learning/process-and-thread.md`。
- [ ] 新增 `doc/learning/scheduler.md`。
- [ ] 新增 `doc/learning/interrupt-and-syscall.md`。
- [ ] 为 process/thread/scheduler 公共头文件补充契约说明。
- [ ] 为 scheduler implementation 添加中文文件头和特殊规则说明。

### 第三阶段：解释内存模型

- [ ] 新增 `doc/learning/memory-layers.md`。
- [ ] 新增 `doc/learning/virtual-memory.md`。
- [ ] 为 `page_t` union 和 flags 添加说明。
- [ ] 为 pmem、buddy、SLUB、kmalloc、memory object 添加文件入口说明。
- [ ] 统一 allocator 的失败与 panic 策略。

### 第四阶段：解释启动和 SMP

- [ ] 新增 `doc/learning/boot-flow.md`。
- [ ] 新增 `doc/learning/smp-and-tlb.md`。
- [ ] 为 EFI entry、early page table、paging 和 TLB shootdown 添加文件入口说明。
- [ ] 清理 early paging 中的过度缩写和裸常量。

### 第五阶段：清理误导和不一致

- [ ] 删除或移动空的 `src/kernel/sched.c`。
- [ ] 统一项目自有代码的中文注释风格。
- [ ] 清理无必要的缩写。
- [ ] 检查通用 API 中隐藏 panic、裸 bool 和 sentinel 错误值。
- [ ] 检查每个公开 API 的 ownership、状态、错误和锁契约。

### 第六阶段：增加学习实验

- [ ] 新增 `doc/learning/experiments.md`。
- [ ] 为每个实验提供命令、预期输出和概念说明。
- [ ] 保证实验可通过现有 QEMU integration runner 自动结束。

## 验证方法

可读性不能只通过文件数量和注释数量验收。除下方总体验收标准外，还应进行以下验证。

### 构建与行为验证

- 纯文档修改至少检查链接路径、命令和文件名仍然存在。
- 注释和重命名修改后运行已有 unit tests 与 QEMU integration test。
- allocator 错误策略等行为修改必须增加或更新对应测试。
- 不以“增加了注释”为理由跳过编译，避免注释附近的重排或重命名破坏构建。

### 新读者走查

邀请至少一位没有参与实现、具备基本裸机知识的读者，限制其只使用仓库内材料，按 README
推荐顺序进行一次短时间走查。建议在 60 至 120 分钟后让读者回答：

1. Zero 当前是什么，长期目标是什么。
2. 从 UEFI entry 到 `kernel_main()` 的大致路径是什么。
3. `pmem -> buddy -> SLUB -> kmalloc` 各自负责什么。
4. process 和 thread 有什么区别。
5. thread 的主要状态和 CPU ownership 规则是什么。
6. syscall、interrupt frame 和 scheduler 如何发生联系。
7. 修改页表后为什么可能需要 TLB shootdown。
8. 当前实现明确不支持哪些能力。

记录读者答错、停顿或必须全文搜索的位置，并优先修正文档入口或契约说明，而不是简单
增加更多篇幅。目标不是让读者记住全部硬件细节，而是确认其建立了正确的系统地图。

### 文档防腐检查

在修改以下内容时，将相关文档检查加入 review 清单：

- 启动阶段或初始化顺序。
- 公共对象状态和生命周期。
- ownership、锁顺序和阻塞规则。
- allocator 失败方式。
- 推荐命令、测试入口和目录结构。
- 当前阶段限制或长期迁移状态。

如果文档暂时无法同步，应明确标记未完成项，不保留已知错误的描述。

## 总体验收标准

完成本清单后，应满足：

- 新读者可以从根 README 找到构建、运行、测试和阅读路径。
- 打开复杂文件时，可以从文件头知道职责、调用时机和关键规则。
- 打开公共头文件时，可以知道对象状态、ownership、锁和失败方式。
- Scheduler 状态和 CPU ownership 不需要完全依赖阅读 panic 条件来推断。
- 内存分配的四层关系可以通过一份短文档理解。
- `include_next` 和 intrusive list 不再是没有解释的技巧。
- 特殊处理附近有简短中文原因说明。
- 通用 allocator 不隐藏与调用者预期冲突的 panic 行为。
- 项目明确区分“当前实现”和“长期设计”。
- 读者即使暂时不理解全部硬件细节，也能知道代码在系统中的位置和下一步应查阅的内容。
- 文档中的构建、测试、路径和符号引用与当前仓库一致。
- 至少一次新读者走查能够正确复述核心运行模型和当前限制。
- 可读性修改不会用大规模行为重构掩盖文档或命名调整。
