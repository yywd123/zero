# 当前并发架构

本文描述 Zero 当前已经实现的并发协议。重点不是逐行解释代码，而是说明各模块如何
共同维持正确性，以及修改调度、进程退出、页表或回收代码时必须保留哪些不变量。

## 一条主线

当前架构把一次资源生命周期拆成三个阶段：

```text
publish/attach          retire/drain                 reclaim
允许新使用       ->     禁止新使用、等待旧使用结束  ->  物理释放
```

这个模型分别用于 thread、process、address space、mapping 和 kobject。状态变化只说明
对象在逻辑上不可再使用；物理释放还必须等待 CPU、内核栈、CR3 和短期引用全部静默。

## 事实源和所有者

| 资源 | 唯一事实源 | 主要保护机制 |
|---|---|---|
| 可运行 thread | scheduler ready queue | `sched_lock` |
| thread CPU owner | `thread->running_cpu` | `sched_lock` |
| CPU 当前执行上下文 | `cpu->current_thread` | 汇编 switch commit |
| CPU 当前地址空间 | `address_space_state` + `active_address_space` | 汇编 switch commit、acquire/release |
| 用户 mapping | `address_space->mappings` | `page_table_lock` |
| process 状态和线程集合 | `process->state`、`threads` | `state_lock` |
| thread/process 待回收对象 | 各自 reaper queue | 各自 IRQ-safe queue lock |

不要从相邻状态推导事实。例如 `thread_count == 0` 不代表 CR3 已经切走，process 进入
DYING 也不代表页表可以释放。必须查询对应事实源。

## Root main-thread终态最小切片

普通 process exit 的 construction token 引用交接已局部修复：成功 claim 只把现有
引用交给同一 `exit_completion_node` 对应的 nullable owned 槽，completion 在所有
ranked lock 外先清槽再 put，之后才 publication/wake。失败 claim 不触碰槽；owner
publication 已赢时不接管。详见 `lifetime-anchor.md`；此改动不改变下述 main/cause 仲裁。

状态：`IMPLEMENTED IN DIRTY TREE; TARGETED FRESH REVIEW REQUIRED`

本节固定本片的绑定、提交与锁外交接，不改变本文其余协议，不建立通用状态框架。
KARCH-012与`../roadmap/boot-environment.md`已确认main thread终止触发全局终态；精确编码已确认并接线。
实现入口为`root_main_start()`、`root_main_event_unlocked()`与`root_main_exit_unlocked()`；旧行号表只保留危险窗口依据，
不是当前逐行位置。Host真实producer和focused target覆盖见`current_todo.md`本片登记，未覆盖窗口不据此宣称完成。

### 当前源码依据（只读，不是运行证据）

- `src/kernel/production_init.c:163-185`在首次`thread_start()`前完成映射交接；
  `src/arch/x86_64/kernel/sched.c:443-516`在`sched_lock → process->state_lock`下提交首次READY，解锁后才发IPI并返回。
  远端可能在调用返回前运行乃至退出，因此不能在`thread_start()`成功返回后补绑定。
- `sched.c:172-195`的`thread_mark_exited_unlocked()`提交实际`THREAD_EXITED`；`sched.c:128-169`只有live count归零才尝试LAST_THREAD。
  `src/kernel/process/process.c:489-542`的process退出winner只取得首次DYING，且当前root分支仍在这里完成acceptance或panic，
  不能作为main死亡的替代。`process.c:547-567`的单一`exit_completion_node`还承担普通锁外cleanup。
- `sched.c:704-731`请求全部线程终止，内部会再次调用`thread_terminate()`并取`sched_lock`。
  `include/kernel/sched.h:68-99`的thread状态/请求受scheduler保护；`process.c:128-135`允许后来的退出事件补可变flags。

### 最小固定ownership与提交合同（本片已实现）

推荐由boot拥有一个固定binding/pending记录，scheduler独占修改权；不是callback registry、每process新状态机或第二份authority表。
记录仅含强引用的初始process/main、`armed/committed/claimed`、claimant CPU标量和冻结事实。初始为空，不可重绑第二个root。

- Arm在start全部可拒绝校验之后、首次READY之前的同一`sched_lock`内检查实际INERT main并取得`+1 process/+1 thread`。
  Bootstrap creator、capability、scheduler/reaper引用保持原账，不把其中任一份冒充binding引用。
  引用取得失败立即撤销已取得部分；arm成功后无失败分支，首次READY同时设`committed`，本片不支持首次SUSPENDED。
- Commit后禁止unregister/disarm，即使start尚未返回；两份binding引用保留到boot全局终态，不在stop后做末次析构。
- Actual main首次EXITED在`sched_lock`内冻结scalar并设置`claimed`与claimant CPU；记录不挂任何list，尤其不复用
  `exit_completion_node`。普通completion list及其process引用仍归原调用栈，终态不消费/回收它们也不宣称已结算。
  每个producer只向该固定记录提交；重复producer在同锁下见`claimed`即不覆盖、不重新消费。
- 锁外consumer只收冻结scalar，不借用thread/process指针，不重读exit flags；只有登记claimant的执行尾有权进入terminal。
  不以别的CPU看见pending就擅自抢走消费权。锁释放提供同域可见性；若日后需要无锁读取，必须另定release/acquire，不能靠`volatile`。

### EXITED生产入口与对应解锁尾（源码只读）

| 实际producer | 本片必须携带的事件输入；锁外尾位置 |
|---|---|
| `sched_finish_pending_unlocked():74`、`sched_pick_next_unlocked():1109` | 已冻结terminate请求来源，或仅`process-dying`来源未知；均返回`sched_irq_handler`，两条tail为`:1209-1215/:1248-1254` |
| `thread_terminate():675/:678`（READY/SUSPENDED） | 消费已冻结process请求来源；仅独立thread terminate输入为`thread-terminate`、无status，内部通用调用无来源则unknown；`:690`解锁后、`:691`普通completion前 |
| `sched_wait_operation_wake():972`（BLOCKED） | 请求来源或`process-dying/unknown`；专用短路释放本入口锁且保持IF=0后立即terminal，不返回外层callback结算 |
| `sched_irq_handler():1198`（AS active reservation失败） | `address-space-unavailable`，status unknown，不能猜fault/terminate；同上两条scheduler tail |
| `sched_abort_user_commit():1284` | 请求来源或`process-dying/unknown`；`:1299`解锁后、`:1300`completion前 |
| `thread_exit_current():1418`、`thread_exit_current_from_interrupt():1447` | 必须增加typed输入，不能保留所有调用者共用无参原因；`:1419/:1448`解锁后、普通completion/yield前 |
| `thread_terminate():666`与`thread_account_exit_unlocked():164`直接写EXITED的INERT分支 | 仍检查binding，但未commit的main无终结资格；不能凭INERT死亡生成root终态。已commit main不可能回到INERT |

表中行号只定位现有producer/普通尾，不表示claim后允许走完这些尾；每个入口须在专用短路中释放其明确持锁，
保持IF=0直接terminal，尤其不能先走scheduler finish/pick的普通工作再检查pending。精确解锁位置待复审。

入口输入来自真实调用者：`syscall.c:335-336`为主动`thread-exit`且status not-applicable；`:337-347`为
`process-exit`及调用者status；`:407-420`分别为process/thread terminate，线程terminate本身没有status。
`intr.c:343-358/:360`附近为user-return invalid/dying，`:578-589`为user fault及实际vector/status。
Kernel内部裸`thread_exit_current`若无可验证来源只能unknown；entry返回不凭名称推导normal/status=0，当前没有独立entry-return producer。

推荐只为这个boot binding保存main事件来源scalar：直接退出输入与针对main的terminate/fault请求在同一`sched_lock`下仲裁，
首次有效终止输入冻结、不被晚到事件覆盖；请求不等于EXITED，实际EXITED才claim。主动THREAD_EXIT若先有有效请求，报告请求来源；
否则报告thread-exit/status not-applicable。Process primary winner继续按`state_lock`仲裁，绝不由main来源反推。
针对root的process-exit/terminate/fault路径须按`sched_lock → state_lock`发布请求来源并提交process事实，随后解锁；
现有仅`state_lock`的`process_begin_exit_info*`不提供这个次序，不能拿后写flags补齐。未能接入同域的producer显式unknown。
这是本片接线合同，不授权重写普通process退出或猜测来源。Process-wide exit/terminate/fault针对已绑定root时，
不依赖caller是不是main；首次user-return COMMIT的`sched_next_thread` fault也走同一冻结入口。
普通非main thread exit不提交process-wide来源；有效来源首次冻结后不被晚到请求或fallback覆盖。

EXITED顺序候选改为专用短路：在`sched_lock`内确认绑定的main已commit且本次实际进入EXITED，冻结main输入，
按`sched_lock → state_lock`复制**此刻已有**primary存在性及immutable reason/status并claim；不新增admission封口。
短路必须在`wait_operation_complete`、association put、`thread_account_exit_unlocked`、INERT walk、reaper enqueue及普通completion前分流；
不能只在现`:194-195`之间插hook，因为`:175-185`已经执行普通wait结算。非main及未commit分支保留普通协议。
不为快照执行accounting或合成LAST_THREAD；primary原本不存在就真实absent，LAST_THREAD默认`exit_status`不证明main status。
同步撤去旧process winner的root acceptance/panic，不能让旧路径先于actual main EXITED截断新合同。
Secondary flags不披露、更不锁外追读。维护者已认可停止传播期间远端可继续构造、安装、取得AS reservation、返回用户态或提交effect；
因此本片不新增capability、AS或user-return admission gate，不调用`capability_table_stop_accepting()`或drain来准备terminal。
现有普通process退出自身的封口协议不在本片删除范围，但不作为main终态的前置条件。
不得调用完整`process_begin_exit_info_deferred`、reader drain或effect遍历，也不冻结假的process primary或新建普通退出事务。
冻结快照候选锁序仅为`sched(10) → state(20)`；stop不足时不声称远端没有后续执行或effect。

### 直接fail-stop执行尾（本片已实现）

`ranked_spinlock_release()`（`src/utils/lock.c:88-90`）恢复IF，先恢复再`cli`已有抢占窗口。
Claimant只释放**本入口明确持有**的锁，按既有LIFO/lockdep账解锁并始终保持IF=0，随后立即进入`noreturn` terminal；
非claimant按普通路径恢复原flags。不是返回外层再消费pending，不yield、不completion、不普通cleanup，不传播跨栈claim token。
Claim同锁exactly-once，重复事件不得覆盖冻结事实、换claimant或重入consumer；CPU号只是冻结事实，不是异步消费授权。
NMI仍可嵌套，服从现APIC fatal owner election；其他fatal/diagnostic先占owner时不造第二信封，本地有界停止，报告可能缺失。

`wait/wait.c:56-61`的reader与`endpoint/endpoint.c:162-176`的settle/put可尚在外层调用栈。
直接fail-stop允许截断这些普通债务，不要求返回原栈解锁/settle；外层可能遗留普通锁，也不增加全栈scope/unwind框架。
Terminal只能依赖既有不取普通锁的fatal owner、stop和serial有界路径，不等待被冻结的callback/readers。
Claimant当前栈沿既有`running_cpu/current_thread/sched_prev_thread/sched_next_thread`及quiescent回收保护；
main若不是claimant，不借读main stack、saved frame或锁外thread/process指针，因此不增加stack reference框架。
Binding的`+1 process/+1 thread`与当前栈保护是不同账，不把对象引用当成栈静默证明。
允许遗留债务不等于所有债务永久保留：stop不足时未停止CPU可能继续结算/清理，必须避免terminal借读其可变对象。

### 已确认的有界停止策略与候选接线

本片不新增bounded thread walk、逐record EXITED、cascade或reap。现`sched_terminate_process_threads():704-731`
重复扫线程并递归terminate，可重入completion/callback，不是terminal前有界事务；资源quota也不是terminal延迟证明。
维护者已认可：actual main EXITED → 本地保持IF=0直接fail-stop → 现NMI IPI有界attempt stop → 最小事实输出 → 本地halt。
这不是瞬间原子停止：传播期间允许远端继续操作，不要求admission封口、普通cleanup或所有thread record进入EXITED。
已运行远端只有stop成功且coverage成立才可支持停止声明；stop不足仅保证claimant不返回，不能称全部CPU/后代已停止。
KARCH-012及boot roadmap同步的是上述已确认职责；本节binding、typed输入与精确执行尾已接线，编码由silent-boot owner拥有。

### 不变的最小边界

Claim不依赖process winner、live count归零或completion pending；CPU A非main取得process winner、CPU B main EXITED仍由B提交main事实。
非main单独退出不能claim。Terminal不取scheduler/process/外层普通锁，不cleanup、不末次析构；允许外层未settle债务。
仅用冻结scalar、固定Kernel metadata与本地stop result输出，复用`apic_fatal_stop_others()`与唯一terminal owner，
有界尝试后本地halt，不重造硬件协议，不声称reap、DMA/effect回收或关机。
Stop target仅是CPU_DIAG_READY快照，availability/delivery/ACK/started CPU coverage分别验证；unknown coverage为ERROR，已知不足为INCOMPLETE。

最低红证人与证据边界由`../roadmap/testing.md`的root终态候选拥有；这里只给机制owner，不登记验证通过。

## 调度切换事务

### 为什么不能在 C 调度器中立即重新入队旧线程

调度器 C 代码返回新 frame 时，CPU 仍在旧 thread 的内核栈上。若此时把旧 thread
改为 READY 并加入全局队列，另一个 CPU 可以先选中它，两个 CPU 随即同时使用同一
内核栈。`sched_lock` 只能保护队列操作，不能把锁保护范围延伸到后续汇编恢复路径。

### 当前三阶段协议

```text
1. prepare（C，持 sched_lock）
   - 保存 prev frame
   - prev 保留 running_cpu，不进入 ready queue
   - prev 写入 cpu->sched_prev_thread
   - 为 next address space 取得 active reference
   - next 设为 RUNNING，写入 sched_next_thread/address_space

2. commit（汇编）
   - switch_generation++，发布 odd/in-progress sequence
   - address_space_state = SWITCHING
   - 写 CR3
   - 提交 current_thread、active_address_space
   - address_space_state = KERNEL 或 USER
   - switch_generation++，发布 even/stable sequence
   - sched_transition_stage = OUTSIDE

3. finish（该 CPU 下一次调度入口，持 sched_lock）
   - 先处理 cpu->sched_prev_thread，禁止覆盖未完成槽
   - 清除 prev 的 running_cpu
   - 发布 suspend ACK
   - 根据最终状态入 ready queue、保持 BLOCKED/SUSPENDED，或进入 reaper
   - 释放已经切离的 address-space active reference
```

这里的 `sched_prev_thread` 是每 CPU 单槽提交记录。它不要求在 restore stack 上调用 C，
同时保证旧 thread 只有在硬件切换已经完成后才重新对其他 CPU 可见。下一次调度入口
必须先 finish，再允许产生新的 pending prev，因此单槽不会被覆盖。

### 短暂状态如何理解

在 prepare 和 finish 之间，旧 thread 可能已经是 BLOCKED 或 EXITED，但仍保留
`running_cpu`。这表示 CPU 仍可能使用它的内核栈，或者尚未发布切离结果；它不会在
ready queue 中。因而更准确的不变量是：

```text
在 ready queue 中  => state == READY && running_cpu == NONE
running_cpu != NONE => thread 不在 ready queue，且其栈仍由该 CPU 保守占有
```

远端 suspend 以 `running_cpu` 找到 owner、发送 reschedule IPI，并等待 finish 阶段
清除 owner 和发布 generation ACK，所以成功返回意味着目标确实已经停止。

## 等待队列协议

等待条件锁和 scheduler lock 的固定顺序是：

```text
condition/wait lock（rank 5） -> sched_lock（rank 10）
```

waiter 持条件锁重新检查条件，然后调用 `sched_block_current_on_locked()`，该函数在内部
取得 `sched_lock`、修改状态并加入 wait list。waker 必须持同一个条件锁修改条件并
唤醒。这样“检查条件”和“登记等待”之间没有丢失 wake 的窗口。

若 wake 发生在硬件 switch commit 之前，状态可以先变为 READY，但由于 `running_cpu`
仍存在，waker 不会入队；finish 阶段清除 owner 后完成入队。

## Address space 生命周期

```text
ACTIVE -> DRAINING -> QUIESCENT -> DEAD
```

- scheduler 只能通过 `address_space_try_reserve_active()` 为 ACTIVE 地址空间取得 CPU
  使用引用；DRAINING 后拒绝新的 attach。
- `thread_create()` 和 memory object map/protect/unmap 等会遍历或修改用户页表的有界操作通过
  `address_space_try_reserve_operation()` 取得同一类 PGD 稳定引用，并在验证前
  取得，在最后一次 TLB flush 或失败回滚完成后释放。
- 引用必须在选择 next 时取得，不能等写 CR3 后补记。
- CPU 切离后由 finish 阶段调用 `address_space_release_active()`。
- `active_refs == 0` 且状态为 DRAINING 时才能进入 QUIESCENT。
- 只有 QUIESCENT 地址空间允许 finalizer 拆 mapping 和释放用户页表根。
- 最后一个 active reference 在 `lifecycle_lock` 下先向 process reaper 交接 strong
  ownership，再发布计数为 0；finalizer 用 `state_lock -> lifecycle_lock` 取得唯一清理权。
- return-to-user validation 取得 reader 并由汇编在 residency 发布后释放；process exit 和
  live protect/unmap 取得 writer，阻止已验证 frame 跨过 destructive 页表事务。

每 CPU 的 residency 使用 `KERNEL/SWITCHING/USER` 三态。页表回收和 TLB 路径看到
SWITCHING 时必须保守处理，不能因为 `active_address_space` 的某一瞬间取值就假定安全。

当前 `active_refs` 是 PGD 安全引用而不是精确 CPU mask：除 CPU residency
外还包含短期构造/检查操作。它可能比实际 CR3 使用时间保持得更久，
但不能更短。这选择了安全优先，代价是 quiescence 可能延迟到相关
CPU 的下一次调度入口或最后一个有界操作结束。

## Mapping 和两级回收

mapping 的结构 owner 是 address space，而不是 process。`address_space->mappings` 与
页表修改由同一 `page_table_lock` 保护，避免 finalizer 跨 process/object 链表重新猜测
mapping 身份。

回收分为两层：

```text
thread reaper
  等待 switch_generation/CPU-AS 静默
  释放 thread kernel stack
  最后一个 thread 完成后把 process 提交给 process reaper

process reaper
  推进 DRAINING -> QUIESCENT
  等待 thread_count == 0 && active_refs == 0
  拆除 address-space mappings
  销毁 capability table
  释放用户页表根，发布 PROCESS_DEAD
```

调度中断只做有界的逻辑 retire，不在 IRQ 路径递归执行 process、mapping 和页表析构。

## 锁序

ranked lock 当前全局顺序如下，数字越大越晚获取：

```text
waitset core(4)
  -> wait queue / endpoint/process source(5)
  -> deadline(7)
  -> scheduler(10)
  -> resource domain(15)
  -> process.state(20)
  -> address_space.lifecycle(25)
  -> lifetime(27)
  -> device discovery(28)
  -> memory_object(30)
  -> address_space.page_table(40)
  -> futex range(45)
  -> capability.derivation(60)
  -> capability.table(70)
```

新增跨模块路径前先按此顺序画出获取链。IRQ-safe spinlock 持有期间不得等待需要本地
中断、timer 或 IPI handler 推进的事件。

锁类型的IF语义必须精确区分：

- `raw_spinlock_t`的acquire/release不保存或改变本地IF。调用方若与本CPU IRQ共享状态，必须已经在更外层关闭中断，或改用
  `irq_spinlock_t`；不能假设raw lock会阻止同CPU IRQ重入。
- `irq_spinlock_t`在acquire时保存并关闭本地中断，在release时恢复该调用方保存的IF状态。它仍是不可睡眠的leaf锁，持有期间不得等待
  timer、IPI或本地IRQ推进。
- 不得混用两类API释放同一lock，也不得在文档或review中用“raw IRQ-safe lock”合并其语义。

Phase 6内部同步边界：

- `waitset_core.lock`保护registration slots、active wait和cursor；scan持有rank 4时允许调用
  Endpoint `is_ready`并取得rank 5 source lock，反向顺序禁止。
- `wait_registration.cleanup_lock`、`wait_operation.participant_lock`和Call completion private lock
  是IRQ-safe leaf locks。后两者可由timer/device hard IRQ进入，不能退化为不关中断的整数CAS锁。
- Endpoint、Process和Futex source lock可以在attach/check/arm窗口内取得participant leaf lock；
  participant lock内不取得source、scheduler、deadline或capability lock，也不等待外部进度。
- capability publication callback当前可进入Call completion leaf lock，再进入participant leaf lock；
  这两把leaf lock不参与rank链。若未来需要在其临界区新增其他锁，必须先单独复审callback执行位置，
  不能靠分配高于capability table的临时rank固化现状。
- Device authority reaper queue只允许在其IRQ-safe queue lock内初始化。hard IRQ fault path不得进入
  可能等待同CPU初始化者的无锁lazy-init自旋协议。

## 修改代码时的审查清单

1. 是否新增了第二个事实源，或从错误的相邻状态推导生命周期？
2. thread 是否可能在 switch commit 前进入 ready queue？
3. 地址空间是否在取得 active reference 前就可能被装入 CR3？
4. logical retire 与 physical free 是否仍由 grace condition 分隔？
5. wake-before-switch、remote suspend、terminate 和 process exit 是否共用同一提交协议？
6. 新锁路径是否符合 rank，是否在 irq-off 状态等待外部进度？
7. 1/2/4/8 CPU、xAPIC/x2APIC 和注入点矩阵是否仍通过且页数平衡？

## 代码阅读顺序

1. `include/kernel/sched.h`：thread 状态和公共不变量。
2. `src/arch/x86_64/kernel/sched.c`：prepare、finish、ready queue 和 thread reaper。
3. `src/arch/x86_64/kernel/intr.S`：真正的 switch commit 线性化点。
4. `include/arch/x86_64/kernel/cpu.h`：per-CPU transaction 字段。
5. `include/kernel/process.h`、`src/kernel/process/process.c`：address-space 引用和 process reaper。
6. `src/mm/memory/memory_object.c`：mapping ownership 和 quiescent unmap。
7. `scaffold.toml`的`matrix.concurrency`：并发验收矩阵。
