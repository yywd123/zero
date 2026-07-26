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

`src/kernel/syscall.c` 中的 `syscall_init()` 将 `syscall_handler` 注册到 `SYSCALL_VECTOR`（当前为 `0x80`）。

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

当前公共 ABI version 为 1。syscall number 本身不编码 version；复杂输入使用
`size/version/flags/reserved` descriptor。`THREAD_CREATE` V1 是固定 72-byte wire layout，
只使用固定宽度整数，不直接暴露内核 `thread_start_context_t`。V1 内核接受更大的兼容尾部，
但会拒绝过短/过大 descriptor、未知 version/flags 和非零 reserved 字段。

### 当前 syscall 列表

| Syscall 号 | 函数 | 说明 |
|------------|------|------|
| `SYSCALL_DEBUG_WRITE` | 有界诊断输出 | production 仅内核内部 bootstrap constructor 创建的 init process 可用；普通 child 返回 `-EPERM`。`QEMU_INTEGRATION_TEST` 通过编译期 syscall override 明确开放 |
| `SYSCALL_THREAD_YIELD` | 主动让出 CPU | 调用 sched_yield() |
| `SYSCALL_THREAD_EXIT` | 当前 thread 退出 | 如果 process 只剩一个 thread 则触发 process 退出 |
| `SYSCALL_PROCESS_EXIT` | 当前 process 退出 | 标记 PROCESS_DYING，当前 thread 退出 |
| `SYSCALL_CAP_CLOSE` | 关闭 capability | 移除当前 table entry |
| `SYSCALL_CAP_DUPLICATE` | 复制 capability | 在当前 process 中创建权限衰减后的 child |
| `SYSCALL_CAP_REVOKE` | 撤销 capability | 撤销目标及其全部 descendants |
| `SYSCALL_MEMORY_CREATE` | 创建 memory object | 返回 memory capability handle |
| `SYSCALL_MEMORY_MAP` | 映射 memory object | 映射到当前 process 地址空间 |
| `SYSCALL_PROCESS_CREATE` | 创建 process | 返回 inert process capability |
| `SYSCALL_PROCESS_START` | 保留编号 | 当前稳定返回 `-ENOTSUP`；首个 `THREAD_START` 原子激活 process |
| `SYSCALL_THREAD_CREATE` | 创建 thread | 在目标 process 中构造 inert thread |
| `SYSCALL_THREAD_START` | 启动 thread | 最终验证 RIP/RSP mapping；首个成功提交同时激活 inert process |
| `SYSCALL_THREAD_SUSPEND` | 暂停 thread | 返回独立的 suspend token |
| `SYSCALL_THREAD_RESUME` | 恢复 thread | 释放指定 suspend token |
| `SYSCALL_MEMORY_UNMAP` | 取消 memory mapping | 只取消当前 process 中该 object 的 mapping |
| `SYSCALL_MEMORY_PROTECT` | 修改 mapping 权限 | 只修改当前 process 中的 mapping |
| `SYSCALL_MEMORY_SEAL` | 永久收紧 memory object | 对指定页范围增加 seal |
| `SYSCALL_CAP_DERIVE` | 跨 process 派生 capability | 要求 source 可 duplicate/delegate，rights 只能衰减 |
| `SYSCALL_CAP_MOVE` | 跨 process 移动 capability | 要求 source transferable，成功后 source handle 失效 |
| `SYSCALL_MEMORY_MAP_PROCESS` | 向目标 process 映射 memory object | 目标 process capability 需具备 MAP_MEMORY right |
| `SYSCALL_PROCESS_TERMINATE` | 请求目标 process 退出 | 保存退出状态并停止其 thread |
| `SYSCALL_PROCESS_INSPECT` | 查询 process 状态 | 允许 DEAD record；返回稳定 ABI state，exit_status 尚未入 ABI |
| `SYSCALL_THREAD_TERMINATE` | 请求目标 thread 退出 | RUNNING thread 在调度安全点确认 |
| `SYSCALL_THREAD_INSPECT` | 查询 thread 状态 | 允许 DEAD record，返回稳定 ABI state |

inspect 状态不是内部 enum ordinal。process 返回 `INERT=1`、`ACTIVE=2`、
`TERMINATING=3`、`EXITED=4`；thread 返回 `INERT=1`、`RUNNABLE=2`、`RUNNING=3`、
`BLOCKED=4`、`SUSPENDED=5`、`EXITED=6`。因此重排内部状态机或增加清理中间态不会
静默改变用户 ABI。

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

内核态发生的 page fault、GP fault 等不会尝试继续执行。fatal path 先用 emergency serial
写入有界 first-fault record（vector、RIP、CR2、CPU、thread 和 scheduler stage），不调用
普通 `printk()`、allocator 或 `sched_dump()`，随后关闭中断并停机。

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
- Syscall：`src/kernel/syscall.c`
- User copy：`src/arch/x86_64/kernel/user_copy.S`、`src/kernel/user_copy.c`
- 调度器：`doc/learning/scheduler.md`
