# 中断、异常与 syscall

本文解释 Zero 中从硬件中断/异常到 C 处理函数的路径，以及 syscall 的注册、分发和返回验证。

## 中断入口路径

完整路径为：硬件事件 → 汇编入口 → C handler → 返回（可能包含 context switch）。

### 汇编入口

`src/arch/x86_64/kernel/intr.S` 为当前支持的异常和外部中断向量生成入口标号（`intr_entry_NN`）。历史保留向量 0x09/0x0f 不安装 gate，IDT backing page 初始化时整页清零。每个有效入口做三件事：

1. 压入错误码（无错误的向量压入 0）和向量号。
2. 保存 RAX 原始值。
3. 跳转到统一的 `_intr_handler`。

### _intr_handler 流程

```text
1. cli                   关中断
2. 判断 CS 的选择器 RPL：
     如果来自 ring 3 → swapgs（切换到内核 GS）
3. cld                   清除方向标志（用户态可能置 DF）
4. 压入全部通用寄存器    （与 regs_block_t 顺序一致）
5. 分配 FXSAVE 缓冲区    （16 字节对齐）
6. 保存 cr3 和 fxsave_ptr 在 RSP 前 16 字节
7. fxsave                保存浮点/SIMD 状态
8. 调用 intr_handler(frame, data)   → C handler
```

### intr_handler 返回后的恢复路径

`_intr_handler_restore_regs`:

```text
1. RAX 指向新的 intr_regs_frame（可能已被 scheduler 替换）
2. 从 frame 读取 cr3：如果不为 0 则 mov cr3（context switch）
3. 更新 per-CPU active_pgd_paddr
4. fxrstor                恢复浮点状态
5. 弹出通用寄存器         （逆序）
6. 如果来自 ring 3 → swapgs（恢复用户 GS）
7. iretq              原子恢复 CS/RIP/RFLAGS/RSP/SS，IF 也由保存的 RFLAGS 恢复
```

不能在 `iretq` 前单独执行 `sti`：那会在 frame 已部分拆除但返回尚未完成的窗口接受
嵌套中断，破坏当前恢复帧。

## C 层中断处理

`src/arch/x86_64/kernel/intr.c` 维护 `intr_entries[256]` 数组，每个条目包含：

- `handler`：中断处理函数
- `data`：传给 handler 的用户数据
- `controller`：IRQ 控制器（用于 ack/mask/unmask）
- `ctrl_data`：控制器私有数据

### 注册

```c
intr_register_handler(vector, handler, data)   // 通用注册
irq_register(vector, handler, data, controller, ctrl_data)  // IRQ 注册（带控制器）
```

handler 接口：

```c
struct intr_regs_frame *handler(struct intr_regs_frame *frame, void *data);
```

handler 返回新的 frame 指针。如果返回与传入不同的 frame，说明发生了 context switch（scheduler 替换了下一个 thread 的 frame）。

## Syscall 路径

### 注册

`src/kernel/syscall/syscall.c` 中的 `syscall_init()` 将 `syscall_handler` 注册到 `SYSCALL_VECTOR`（当前为 `0x80`）。

### 入口

`int 0x80` → `intr_entry_80` → `_intr_handler` → `intr_handler` → `syscall_handler`

`0x80` 当前使用 DPL3 interrupt gate，入口硬件会关闭中断，避免通用入口尚未保存完
frame 时发生嵌套。需要等待远端 CPU 的协议不能单纯依赖 IPI；例如 TLB shootdown
等待循环会主动服务本 CPU mailbox。

### 分发

```c
syscall_handler(frame, data) {
    验证来自 ring 3（否则返回 -EPERM）
    switch(frame->regs.rax) {  // syscall 号在 RAX
        case SYSCALL_DEBUG_WRITE: ...
        case SYSCALL_THREAD_YIELD: ...
        case SYSCALL_THREAD_EXIT: ...
        case SYSCALL_PROCESS_EXIT: ...
        default: frame->regs.rax = -ENOSYS;
    }
    返回 frame
}
```

参数按 `RDI, RSI, RDX, R10, R8, R9` 传递，返回值放在 RAX；失败返回负 errno。
这一布局同时适用于当前 `int 0x80` 入口和未来 `SYSCALL` 快速入口。

当前 active ABI 分为低位 stable core 和高位 experimental epoch bands。clean milestone 只保存历史证据，
不把当时的编号或 descriptor 自动提升为 stable；生命周期规则见
[`../abi/lifecycle.md`](../abi/lifecycle.md)。

### Stable low core

`include/zero/abi.h` 当前只保留以下低位 core：

- execution：`DEBUG_WRITE`、`THREAD_YIELD`、`THREAD_EXIT`、`PROCESS_EXIT`；
- capability：`CAP_CLOSE`、`CAP_DUPLICATE`、`CAP_REVOKE`、`CAP_DERIVE`、`CAP_MOVE`；
- memory object：`MEMORY_CREATE`、`MEMORY_MAP`、`MEMORY_UNMAP`、`MEMORY_PROTECT`、`MEMORY_SEAL`；
- time：`CLOCK_MONOTONIC`。

其中`DEBUG_WRITE`在production只对内核bootstrap创建的init开放；普通child返回`-EPERM`。
已确认并实现的目标语义是只写kernel diagnostic ring并标记用户来源，不直接或间接写COM1；
正常运行期间不存在kernel console发布路径，COM1仅由panic/fatal路径初始化并用于终态转储。
旧 construction、IPC/wait 和 Device V1 的低位编号现在是 tombstone，不是 active compatibility entry。

### Experimental epoch 1

Active construction、wait、memory-slice、endpoint 和 device 接口都位于 `include/zero/experimental/`，
各自使用独立 epoch 与 syscall band：

| 责任域 | Syscall band | 当前职责 |
|---|---|---|
| Construction epoch 1 | `0x7f000200..0x7f00020a` | process create/terminate/inspect、thread create/start/suspend/resume/terminate/inspect、resource-domain create、跨 process mapping |
| Wait epoch 1 | `0x7f000300..0x7f000308` | wait token、cancel、private futex wait/wake、process wait、Waitset create/add/delete/wait |
| Memory Slice epoch 1 | `0x7f000400` | immutable bounded slice create |
| Endpoint epoch 1 | `0x7f000500..0x7f000504` | bounded endpoint create/send/receive/shutdown/inspect |
| Call epoch 1 | `0x7f000600..0x7f000604` | call submit/receive/reply、completion read/cancel |
| Device epoch 1 | `0x7f000100..0x7f000117` | Catalog/Scan/View、Proposal/Receipt、claim commit、bundle、typed PIO/MMIO/IRQ |

Construction `THREAD_CREATE` 只接受当前 96-byte epoch-1 request；不存在 active 72-byte layout 或
compatibility tail。`PROCESS_INSPECT` 也是 Construction epoch 1 的 descriptor 接口，不是 stable low syscall。
Public inspect state 使用显式 ABI 编码而不是内部 enum ordinal，因此内部状态机可增加清理中间态而不静默
改变 record 含义。

历史 Phase 3、Phase 4 和 superseded Device V1 的精确编号、layout 与当时证据分别保存在
[`../abi/checkpoints/phase3-v1.md`](../abi/checkpoints/phase3-v1.md)、
[`../abi/checkpoints/phase4-v1.md`](../abi/checkpoints/phase4-v1.md) 和
[`../abi/checkpoints/phase5-device-v1-superseded.md`](../abi/checkpoints/phase5-device-v1-superseded.md)。

### 返回用户态前的验证

syscall 返回前由中断恢复路径集中验证：

1. CS 必须为 `GDT_USER_CS_SELECTOR`，SS 必须为 `GDT_USER_DS_SELECTOR`。
2. RIP / RSP 必须在 canonical 用户地址范围内。
3. 当前映射必须有正确权限。

如果 syscall 本身取消了当前 RIP 的可执行映射，或撤销了当前
RSP 的可写权限，返回校验会以 `-EFAULT` 终止该 process 并直接调度下一
thread，不会尝试执行会在 ring 0 触发 fault 的 `iretq`。对当前 process 执行
`SYSCALL_PROCESS_TERMINATE` 也是终结当前 thread 并直接调度，不返回 ring 3。
`THREAD_EXIT`、`PROCESS_EXIT` 以及对当前 thread 的 `THREAD_TERMINATE` 同样消费当前
syscall interrupt frame 并返回 scheduler 选出的 replacement frame；它们不会在已经处于
`int 0x80` handler 时再触发一层 ring-0 yield interrupt。

## 异常处理

### ring 3 异常（用户 fault）

```text
用户态 #PF / #UD / #GP / ...
    → intr_handler 识别来自 ring 3
    → 标记 process 为 dying
    → 终止 process
    → 其他 process 和 CPU 继续运行
```

当前不向用户态发送信号，直接终止 process。

### ring 0 异常（内核 fault）

内核态发生的page fault、GP fault等不会尝试继续执行。目标fatal path先保存本CPU primary
context并原子选出唯一owner，其他CPU通过NMI保存最小静态现场、ACK并停止。owner随后终态
接管并重新初始化COM1，优先输出format/build identity、exception、register和有界验证的
stack trace；完成基础信息后才best-effort尝试ring尾部或其他模块摘要，最后停机。

该路径不调用普通`printk()`、allocator、scheduler、设备栈或对象遍历。frame-pointer unwind
必须限制canonical/alignment、已知kernel/IST stack bounds、单调frame、跨度和最大深度；失败
只结束trace。当前实现仍只输出较小first-fault record，完整terminal dump尚待实现。

### 特殊异常栈

`#DF`（双重错误）、`NMI`（不可屏蔽中断）、`#MC`（机器检查）使用独立的 IST stack（各 16 KiB），避免常规栈溢出时无法处理。

## copy_from_user 的 fault 恢复

当内核代码从用户态地址复制数据时，用户可能提供无效指针。`copy_from_user` 使用特殊机制：

```text
copy_from_user 在当前 CPU 发布本次用户源地址范围
copy 指令区间内发生读 #PF，且 CR2 位于已发布的用户源范围
    → 被识别为 "user copy fault"
    → 设置 RAX = -EFAULT
    → 跳转到 fixup label
目标 kernel buffer 的写 fault、范围外 fault 和其他 kernel #PF 进入 fatal path
```

## 继续阅读

- 汇编入口：`src/arch/x86_64/kernel/intr.S`
- C 处理：`src/arch/x86_64/kernel/intr.c`
- Syscall：`src/kernel/syscall/syscall.c`
- User copy：`src/arch/x86_64/kernel/user_copy.S`、`src/kernel/user_copy.c`
- 调度器：`doc/learning/scheduler.md`
