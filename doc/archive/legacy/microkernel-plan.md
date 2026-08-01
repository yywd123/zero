# Zero 长期架构规划

本文记录 Zero 的长期目标、核心设计原则、建议对象模型、驱动与服务架构、硬件隔离边界，以及从当前实现迁移到目标架构的阶段性路线。

这是一份长期参照和活文档，不是当前 ABI，也不要求保留现有 `task_t`、`wqueue`、`ipcbuf`、内核驱动接口或其他原型的兼容性。实现过程中可以根据验证结果修改具体结构、命名和协议，但应尽量保持本文描述的责任边界与安全原则。

本文原有 Phase 编号已废弃；当前实施阶段的唯一编号以 `doc/roadmap/phases.md` 为准。

VFS、service registry、file descriptor、命名 queue 和设备节点的历史专题设计见
`doc/archive/legacy/vfs-service-plan.md`。

## 1. 总体愿景

Zero 的目标是一个以消息传递和 capability 为核心的微内核式系统：

- 所有普通可调度线程都运行在 ring 3。
- 驱动运行在独立的 ring 3 进程中，并向其他进程提供服务。
- 普通用户进程是文件、网络、显示、音频等服务的消费者。
- 系统服务可以消费更低层服务，并向上层发布新的服务。
- ring 0 内核只提供执行、内存、IPC、权限、中断和硬件隔离等基础机制。
- 设备状态由对应驱动执行域拥有，其他组件不能直接调用驱动内部函数。
- 服务之间通过明确、可追踪、可取消、可失败的请求传递工作。
- 驱动或服务崩溃不应直接破坏内核，也不应永久阻塞整个系统。
- 系统尽可能支持驱动撤销、设备复位和服务重启。

目标结构：

```text
ring 3 普通进程
  消费文件、网络、显示、音频等服务

ring 3 系统服务
  服务注册、进程管理策略、VFS、文件系统、分区、网络栈、窗口系统

ring 3 驱动服务
  AHCI、NVMe、GPU、网卡、USB、串口、输入设备等

ring 0 微内核
  thread 调度、address space、capability、IPC、IRQ、DMA/IOMMU、资源授权
```

## 2. 核心设计原则

### 2.1 内核提供机制，用户态提供策略

内核应理解：

- thread 和 process
- address space 和 memory object
- capability 和权限
- endpoint、notification、waitset 和 completion
- timer 和 deadline
- IRQ、MMIO、PIO、DMA 和 IOMMU domain
- device resource 的所有权、撤销和复位

内核不应理解：

- 文件和目录
- 磁盘分区
- 网络连接
- 窗口和图形界面
- 音频流
- 驱动匹配策略
- 服务名称选择策略
- 自动重试策略

这些高级概念应由 ring 3 服务定义和实现。

### 2.2 用户态只能通过 syscall 使用内核机制

普通 ring 3 代码不能直接修改：

- 页表
- 调度器状态
- capability table
- IRQ 路由
- PCI 配置空间
- IOMMU 映射
- 物理内存所有权

这些操作只能通过 syscall 请求内核执行。

syscall 是进入内核的普通入口，但并非每个 syscall 都应变成后台 work。创建 endpoint、关闭 capability、映射 memory object 等内核对象操作通常应同步完成；文件读取、块设备访问等服务操作则应通过 IPC 异步提交。

### 2.3 内核内部不模拟用户态 syscall

内核代码不需要执行 `syscall` 指令调用自身。用户 syscall 入口完成参数、权限和用户地址验证后，应调用内部可信实现：

```text
ring3 caller
  -> syscall entry
  -> validate arguments and capabilities
  -> kernel mechanism implementation

kernel internal path
  -> trusted arguments
  -> same mechanism implementation
```

### 2.4 所有权优先于共享锁

设备或服务状态应尽量由单一执行域拥有：

- 一个简单设备可以由一个 worker/event loop 拥有。
- 一个 AHCI controller 可以由一个 controller worker 拥有。
- NVMe 可以按 hardware queue 划分执行域。
- GPU 可以按 engine 划分执行域。
- 网络设备可以按 RX/TX queue 划分执行域。

跨执行域交互通过消息完成，而不是让多个线程任意访问同一驱动对象。

### 2.5 异步是基础，同步是封装

底层 IPC 和服务协议以异步请求/完成为基础：

```text
submit request
  -> return request handle or id
  -> receive completion later
```

同步接口可以实现为：

```text
submit
  + wait completion
```

服务的唯一 dispatcher thread 不应同步等待下游服务，否则容易造成分层服务死锁。

### 2.6 全局整数不是权限

以下值不能作为用户态授权凭据：

- PID
- IRQ number
- PCI BDF
- physical address
- 全局 queue ID
- 全局 IPC buffer ID
- 内核对象地址

用户态只能通过本进程 capability table 中的 handle 获得权限。

### 2.7 失败是正常协议状态

任何跨进程请求都可能因为以下原因终止：

- 服务进程崩溃
- endpoint 被关闭
- deadline 到期
- 请求被取消
- 设备被移除
- 设备被复位
- capability 被撤销
- 资源配额耗尽

协议必须把这些结果作为正常状态处理，而不是假设每个调用最终成功。

## 3. Ring 0 与 Ring 3 的边界

### 3.1 Ring 0 保留的职责

#### CPU 与执行

- BSP/AP 启动
- GDT、TSS、IDT
- syscall、exception、IRQ entry/return
- thread 调度和抢占
- address space 切换
- 每线程内核入口栈
- FPU/XSAVE 状态切换
- per-CPU idle context
- timer、deadline 和 reschedule IPI

#### 内存

- 物理 frame 所有权
- address space 创建和销毁
- map、unmap、protect
- memory object
- shared memory
- user/kernel 地址范围验证
- W^X 和 supervisor/user 权限
- remote TLB shootdown
- DMA page pinning
- IOMMU map/unmap

#### 权限与对象

- kernel object 生命周期
- capability table
- capability 权限检查
- capability transfer 和 rights attenuation
- generation 检查
- process 退出时自动清理
- resource quota

#### IPC 与等待

- endpoint
- notification/event
- waitset
- completion queue
- async call object
- reply capability
- deadline 和 cancellation
- peer-death 通知
- 必要的 priority donation

#### 硬件隔离

- LAPIC、IOAPIC 和 vector 分配
- MSI/MSI-X 配置
- IRQ ownership 和 delivery
- PCI 配置空间代理
- MMIO resource 授权和映射
- PIO 授权或代理访问
- DMA object 和 IOVA
- IOMMU domain
- PCI bus-master gating
- 设备 reset、quiesce 和撤销

#### 最小启动

- 加载初始用户程序
- 传递 boot archive 和初始 capability
- 保留最小 panic/early serial 调试通道
- 在用户态基础设施可用前完成必要的 CPU、中断和 IOMMU 初始化

### 3.2 Ring 3 承担的职责

- init/service manager
- process manager 的高级策略
- service registry/name service
- driver manager
- 完整设备发现和驱动匹配策略
- ACPI namespace 与电源管理策略
- PCI 枚举策略和设备命名
- block、partition、filesystem、VFS
- network stack
- console、terminal、display server
- audio stack
- USB stack
- 日志聚合
- shutdown 和 suspend 策略

### 3.3 临时保留在内核中的功能

迁移初期可以暂时保留：

- ACPI/uACPI
- PCI enumeration
- HPET 或其他 scheduler clocksource
- early serial
- 简单 framebuffer 输出

这些是启动和调试过渡，不代表长期边界。

## 4. CPU 状态与 Idle

长期设计中，不存在普通 ring 0 kernel task。

CPU 可处于：

```text
CPU_RUNNING_THREAD
CPU_IN_KERNEL
CPU_IDLE
```

### 4.1 用户线程运行

```text
current_thread = user_thread
CPL = 3
```

### 4.2 用户线程进入内核

```text
current_thread = user_thread
CPL = 0
```

此时仍然是该 thread 的执行上下文。不能因为进入 syscall 或 interrupt 就把 thread 标记为“不在运行”，否则另一个 CPU 可能同时调度同一个 thread。

可以单独记录执行模式：

```text
THREAD_MODE_USER
THREAD_MODE_KERNEL
```

但两者在调度所有权上都属于 RUNNING。

### 4.3 CPU Idle

```text
current_thread = NULL
CPL = 0
```

CPU 使用 per-CPU idle context 执行：

```asm
sti
hlt
```

idle context：

- 不属于 process
- 不拥有 capability
- 不进入 ready queue
- 不迁移
- 不作为普通 thread 暴露

近期实现可以让 idle 复用 thread context 初始化 helper，但长期应将其视为调度器的 per-CPU context。

## 5. Process 与 Thread 模型

当前类似 `task_t` 的单体结构不适合作为长期模型，应拆分 process、thread、address space 和 scheduling entity。

### 5.1 Process

建议职责：

```c
typedef struct process {
    kobject_t object;
    process_state_t state;

    address_space_t *address_space;
    cap_space_t capabilities;

    list_node_t threads;
    list_node_t mappings;
    list_node_t outstanding_calls;
    list_node_t service_leases;
    list_node_t device_claims;

    uint64_t pid;
    quota_t quota;
    exit_status_t exit_status;
} process_t;
```

`pid` 只用于观察、日志和管理，不用于授权。

### 5.2 Thread

```c
typedef struct thread {
    kobject_t object;
    process_t *process;

    thread_state_t state;
    sched_entity_t sched;
    arch_thread_state_t arch;

    cpu_id_t running_cpu;
    wait_registration_t *active_wait;

    uintptr_t kernel_stack_bottom;
    uintptr_t kernel_stack_top;

    uint8_t base_priority;
    uint8_t effective_priority;
} thread_t;
```

关键不变量：

- 一个 thread 同时最多在一个 CPU 上运行。
- `running_cpu == CPU_NONE` 才能进入 ready queue。
- thread 不能同时处于 RUNNING 和 WAITING。
- saved architectural state 同时只有一个所有者。
- process 销毁前必须停止或分离全部 thread。

### 5.3 Address Space

address space 应独立于 thread：

```c
typedef struct address_space {
    kobject_t object;
    pgd_t *root;
    spinlock_t lock;

    cpu_mask_t active_cpus;
    list_node_t mappings;
    uint64_t tlb_generation;
} address_space_t;
```

多个 thread 可以共享一个 address space。

### 5.4 组合式创建

基础创建操作不应隐式完成所有资源配置：

```c
process_t *process_create(void);
address_space_t *address_space_create(void);

thread_t *thread_alloc(process_t *process);
int thread_alloc_kernel_stack(thread_t *thread);
int thread_set_user_entry(thread_t *thread,
                          uintptr_t entry,
                          uintptr_t user_stack,
                          uintptr_t argument);
```

上层可以提供便利封装：

```c
process_t *process_load_elf(memory_object_t *image);
thread_t *process_create_initial_thread(process_t *process);
```

## 6. Ring 3 基础机制

### 6.1 TSS 与内核入口栈

每个 CPU 必须有有效 TSS。每次切换到新的用户 thread 时：

```text
tss.rsp0 = thread->kernel_stack_top
```

从 CPL3 进入 interrupt、exception 或 syscall 后，CPU 使用该栈进入 ring 0。

TSS I/O bitmap 必须显式 deny by default。没有 bitmap 时，应把 `iopb` 设置为 TSS limit 之外，而不是保留为零。

### 6.2 用户 Context

用户 context 至少包含：

- RIP、RSP、RFLAGS
- GPR
- CS、SS
- FS base / TLS 状态
- FPU/XSAVE state
- address space
- signal/exception delivery state，若以后支持

返回用户态前必须验证：

- RIP/RSP canonical
- RIP/RSP 在用户地址范围
- CS/SS 为允许的用户 selector
- RFLAGS 中危险位被清理
- 返回映射具有正确权限

### 6.3 Syscall ABI

最初 syscall ABI 应尽量只接受：

- scalar
- capability handle
- 固定大小 descriptor
- 明确长度的用户 buffer

避免直接接受复杂嵌套用户指针。

最小 syscall 集可以包括：

```text
debug_write
thread_yield
thread_exit
process_exit
cap_close
cap_duplicate
memory_create
memory_map
memory_unmap
endpoint_create
ipc_send
ipc_receive
waitset_wait
```

### 6.4 User Fault

ring 3 page fault、invalid opcode、general protection fault 等异常不得停止整个系统。

建议流程：

```text
user exception
  -> mark thread/process faulted
  -> optionally deliver exception message
  -> stop process
  -> revoke services/resources
  -> notify supervisor
  -> reap later
```

ring 0 fault 才进入 kernel panic 路径。

## 7. Kernel Object 与 Capability

### 7.1 通用 Kernel Object

```c
typedef struct kobject {
    object_type_t type;
    atomic_uint refcount;
    atomic_uint state;
    uint64_t debug_id;
    spinlock_t lock;
} kobject_t;
```

`debug_id` 只能用于日志，不能作为权限凭据。

### 7.2 Capability Table

每个 process 有独立 capability table：

```c
typedef uint64_t cap_handle_t;

typedef struct cap_entry {
    kobject_t *object;
    uint64_t rights;
    uint32_t generation;
    uint32_t flags;
} cap_entry_t;
```

handle 可以编码 slot 和 generation，但 rights 必须保存在内核 table 中，不能相信用户提供的 rights 位。

### 7.3 Capability 操作

```text
cap_close
cap_duplicate
cap_replace
cap_transfer
cap_query
```

转移或复制 capability 时：

```text
new_rights subset_of source_rights
```

### 7.4 示例权限

Endpoint：

```text
ENDPOINT_SEND
ENDPOINT_RECEIVE
ENDPOINT_TRANSFER
ENDPOINT_CLOSE
```

Memory：

```text
MEMORY_MAP_READ
MEMORY_MAP_WRITE
MEMORY_RESIZE
MEMORY_SEAL
MEMORY_TRANSFER
```

Device：

```text
DEVICE_INSPECT
DEVICE_CLAIM
DEVICE_RESET
```

IRQ：

```text
IRQ_WAIT
IRQ_ACK
IRQ_MASK
IRQ_UNMASK
```

DMA：

```text
DMA_PIN
DMA_MAP_DEVICE
DMA_UNMAP_DEVICE
```

### 7.5 生命周期

- capability table 持有 object reference。
- queued message 中的 capability attachment 持有 reference。
- process 退出时关闭全部 capability。
- slot 重用必须递增 generation。
- stale handle 必须稳定返回错误，不能命中新对象。

## 8. Memory Object

现有单全局映射状态的 IPC buffer 模型应被通用 memory object 代替。

```c
typedef struct memory_object {
    kobject_t object;

    uint64_t size;
    page_t **pages;
    memory_policy_t policy;

    list_node_t mappings;
    list_node_t dma_pins;

    bool sealed_size;
    bool sealed_write;
} memory_object_t;
```

每个 mapping 独立记录：

```c
typedef struct memory_mapping {
    memory_object_t *memory;
    address_space_t *address_space;

    uintptr_t user_vaddr;
    uint64_t offset;
    uint64_t length;
    uint32_t protection;
} memory_mapping_t;
```

支持：

- 多进程同时映射
- 每个映射不同权限
- read-only transfer
- process death cleanup
- 大块 IPC payload
- DMA pinning
- sealed memory
- 后续 copy-on-write

IPC 中传递大块数据时使用：

```text
memory capability
offset
length
delegated rights
```

不能传递一个只在发送者地址空间有效的裸用户指针。

## 9. IPC 对象模型

### 9.1 Endpoint

endpoint 是有界消息邮箱：

```c
typedef struct endpoint {
    kobject_t object;

    endpoint_state_t state;
    process_t *receiver;

    message_queue_t ingress;
    queue_limits_t limits;
    queue_usage_t usage;

    list_node_t receive_waiters;
    list_node_t send_waiters;
} endpoint_t;
```

通常一个 endpoint 有一个接收 process，可以有多个发送 capability。

服务 listener 接收连接请求，并为每个客户端创建独立 session channel，以便：

- 独立流控
- 独立权限
- 独立 peer-death
- 独立请求配额

### 9.2 Notification

notification 适合表达：

- IRQ pending
- timer expired
- process exited
- endpoint closed
- service registry changed
- reschedule event

notification 可以是 counted 或 sequence-based，不能简单使用可能丢事件的 Boolean。

### 9.3 Completion Queue

completion queue 用于异步请求终止通知：

```c
typedef struct completion_record {
    uint64_t user_cookie;
    cap_handle_t call_handle;
    int32_t status;
    uint32_t flags;
    uint32_t inline_length;
    uint32_t attachment_count;
} completion_record_t;
```

重要规则：

> 请求在被系统接受时必须预留一个 terminal completion slot。

这样 reply、timeout、cancellation 和 peer death 都不会因为 completion queue 已满而阻塞。

### 9.4 Waitset

waitset 允许一个 event loop 同时等待：

- endpoint readable/writable
- completion available
- notification
- timer
- IRQ
- peer closed
- process exited
- service change

每个 wait registration 必须有独立状态，不能复用 thread 内唯一链表节点：

```text
WAIT_ARMED
WAIT_FIRING
WAIT_READY
WAIT_CANCELLED
WAIT_DETACHED
```

timeout、取消和对象事件之间通过原子状态转换决定唯一获胜者。

### 9.5 Async Call

```c
typedef struct ipc_call {
    kobject_t object;
    call_state_t state;

    process_t *caller;
    endpoint_t *destination;
    completion_queue_t *completion_queue;

    uint64_t caller_cookie;
    uint64_t deadline_ns;

    message_t request;
    message_t reply;

    process_t *servicing_process;
    thread_t *servicing_thread;
    struct ipc_call *parent_call;
} ipc_call_t;
```

server dequeue 请求时得到一个受限 reply capability。该 capability 只能：

- reply
- reject
- acknowledge cancellation
- 在允许时转移给同服务的其他 worker

它不能控制 caller。

## 10. IPC Message ABI

内核只理解协议无关的通用消息格式：

```c
typedef struct ipc_message_header {
    uint32_t abi_version;
    uint32_t flags;

    uint32_t opcode;
    uint32_t inline_length;

    uint32_t attachment_count;
    uint32_t reserved;

    uint64_t transaction_tag;
    uint64_t user_cookie;
} ipc_message_header_t;
```

消息可包含：

- 小型 inline payload
- capability attachment
- memory slice attachment
- reply capability

公共协议中不应包含：

- 裸用户指针
- 内核地址
- compiler-dependent padding
- 未指定字节序的跨架构字段

### 10.1 Transactional Send

send 应是全有或全无：

1. 验证 endpoint capability。
2. 验证发送权限。
3. 验证所有 capability attachment。
4. 验证 memory slice。
5. 检查 endpoint 和 process quota。
6. 保留 object reference。
7. 原子安装或移动 capability。
8. enqueue 完整消息。
9. 唤醒一个 receiver。

任何一步失败都不能留下部分转移状态。

### 10.2 默认 Nonblocking

默认 send/call submit 应返回：

```text
0           accepted
-EAGAIN     queue/quota full
-EPIPE      peer closed
-ESTALE     stale capability
-EPERM      insufficient rights
-EMSGSIZE   message too large
```

需要阻塞时，通过 waitset 等待 writable/credit event 后重试，而不是在持有半完成消息时睡眠。

## 11. Request 状态机

建议状态：

```text
NEW
  |
  | submit succeeds
  v
QUEUED
  | \
  |  \ cancel/deadline
  |   -> CANCELLED / TIMED_OUT
  |
  | server dequeues
  v
DISPATCHED
  | \
  |  \ server dies
  |   -> SERVER_DIED
  |
  | cancel/deadline
  v
CANCEL_REQUESTED
  | \
  |  \ server completes first
  |   -> COMPLETED
  |
  -> CANCELLED / TIMED_OUT
```

终止状态至少包括：

```text
COMPLETED
REJECTED
CANCELLED
TIMED_OUT
SERVER_DIED
PEER_CLOSED
DEVICE_RESET
ABANDONED
```

同一个请求只能通过一次 terminal transition。reply、timeout、cancel 和 process death 之间必须用原子状态转换决定结果。

### 11.1 Cancellation 语义

- QUEUED 请求可以直接从队列移除。
- DISPATCHED 请求的取消通常是 advisory。
- 硬件请求可能已经产生不可逆副作用。
- timeout 只决定 caller 观察到的结果，不代表设备操作一定未发生。
- 非幂等协议需要 operation ID、query 或 commit 语义。

### 11.2 Deadline

使用 absolute monotonic deadline：

```text
UINT64_MAX    no deadline
deadline <= now    immediate timeout
```

分层调用时，下游 deadline 通常是：

```text
min(parent_deadline, local_deadline)
```

避免每经过一层重新计算相对 timeout 导致总时间不断膨胀。

## 12. 服务模型

### 12.1 Service Registry

service registry 应是 ring 3 服务。内核只提供支撑 registry 的 capability 和 IPC 机制。

服务描述建议包含：

```text
interface UUID
major version
supported minor version range
properties
listener endpoint capability
provider identity/capability
generation
```

publish 返回 lease capability。以下情况自动撤销：

- lease 被关闭
- provider process 退出
- listener endpoint 关闭

### 12.2 Connect

客户端按 interface 和属性连接服务，得到 session endpoint capability，而不是全局服务 ID。

旧服务崩溃并重启后：

- 原 session 收到 peer death。
- 客户端显式重新查询和连接。
- 内核不能静默把旧 session 指向新实例。

否则客户端无法判断旧请求是否已产生副作用。

### 12.3 Watch

driver manager、volume manager 等需要订阅服务变化：

```text
ADDED
REMOVED
REPLACED
PROPERTY_CHANGED
OVERFLOW
```

watch queue 溢出时应发送 OVERFLOW，要求客户端重新 snapshot/rescan，不能静默丢失事件。

## 13. 分层服务与 Event Loop

### 13.1 存储示例

```text
AHCI driver service
  publishes block.device

partition service
  consumes block.device
  publishes block.volume

filesystem service
  consumes block.volume
  publishes filesystem

VFS/name service
  consumes filesystem
  publishes unified file service

application
  consumes file service
```

读取流程：

```text
application READ
  -> VFS
  -> filesystem
  -> partition
  -> AHCI
  -> IRQ
  -> AHCI completion
  -> partition completion
  -> filesystem completion
  -> VFS completion
  -> application completion
```

### 13.2 Dispatcher 不阻塞下游 RPC

每层收到请求后：

1. 保存 operation state/continuation。
2. 向下游异步提交请求。
3. 返回 event loop。
4. 收到 completion 后恢复状态机。
5. 最终回复上游。

示例：

```c
for (;;) {
    event_t event = waitset_wait(waitset, DEADLINE_INFINITE);

    switch(event.type) {
    case EVENT_REQUEST:
        handle_request(event);
        break;
    case EVENT_COMPLETION:
        continue_request(event);
        break;
    case EVENT_IRQ:
        handle_irq(event);
        break;
    case EVENT_TIMER:
        handle_timeout(event);
        break;
    case EVENT_PEER_CLOSED:
        cleanup_session(event);
        break;
    }
}
```

### 13.3 Worker 拓扑由驱动决定

不强制每设备只有一个 worker。驱动可以按状态所有权划分多个执行域，但必须明确：

- 哪个 worker 拥有哪个硬件 queue/port/engine。
- 哪些状态只由单一 worker 修改。
- 跨 worker 如何发送消息。
- driver death 时如何统一撤销资源。

## 14. Backpressure 与配额

每个 endpoint 应限制：

- message count
- inline bytes
- attachment count
- attached memory bytes
- per-sender usage
- outstanding calls per session

每个 process 应限制：

- kernel object count
- capability count
- pinned pages
- queued message bytes
- outstanding calls
- endpoint count

设备服务还可暴露协议级 credit：

- AHCI command slots
- NVMe SQ entries
- network TX descriptors
- GPU submission slots

如果没有 backpressure，一个恶意或失控客户端可以耗尽服务和内核资源。

## 15. Deadlock 避免

### 15.1 内核 send 不做同步 rendezvous

send 只能：

- enqueue 成功
- 立即失败

不能要求 receiver 同时正在运行。

### 15.2 Reply 永不阻塞

通过提交时预留 completion slot，确保 server 总能结束请求。

### 15.3 不持有 spinlock 睡眠

内核等待协议应是：

1. 获取 object lock。
2. 检查条件。
3. 创建并 arm wait registration。
4. 释放 object lock。
5. 原子 block。
6. event/timeout/cancel 竞争完成 registration。

需要 scheduler 提供可靠的 prepare-wait/block 协议，不能简单地：

```text
mark blocked
unlock
yield later
```

### 15.4 Wake 在 object lock 外执行

建议：

1. 在 object lock 内改变状态并摘出 waiter。
2. 把 waiter 放入临时 wake list。
3. 释放 object lock。
4. 调用 scheduler wake。

避免 object lock 与 scheduler lock 形成锁顺序环。

### 15.5 服务锁规则

- 持有服务全局锁时不能调用下游服务。
- 先记录 operation state，再释放锁，然后 submit。
- completion 到达后重新加锁并检查 generation/state。
- cancellation 必须容忍 operation 已终止。
- 不在持锁状态调用未知客户端代码。

### 15.6 Priority Donation

高优先级 client 等待低优先级 server 时，可以沿 call dependency 做有限深度 priority donation：

```text
client thread
  -> call
  -> servicing server thread
  -> downstream call
  -> downstream servicing thread
```

要求：

- donation depth 有上限
- cycle 会终止传播
- completion 后恢复到剩余 donor 的最大优先级或 base priority

异步 event-loop 可以减少优先级反转，但不能完全消除。

## 16. IRQ 模型

### 16.1 Kernel Top Half

硬中断内核路径只做最少工作：

1. 识别 IRQ object。
2. 检查 binding generation。
3. 必要时 mask source。
4. 增加 pending count/sequence。
5. signal notification/waitset。
6. LAPIC EOI。
7. 返回。

不能直接切换到用户驱动并在硬中断栈上执行驱动代码。

### 16.2 Ring 3 Driver

```text
waitset receives IRQ
  -> read device status
  -> drain completions/events
  -> clear device interrupt source
  -> irq_ack_and_unmask syscall
```

### 16.3 Level-triggered IRQ

建议流程：

1. 内核收到中断后 mask。
2. 通知驱动。
3. 驱动清除设备源。
4. 驱动调用 ack/unmask。

### 16.4 MSI/MSI-X

- vector 和 MSI address/data 由内核配置。
- 驱动不能写任意 MSI destination。
- event 必须 counted。
- driver death 后内核必须 disable MSI/MSI-X。
- MSI-X table 位于 BAR 内时，内核必须防止驱动绕过受控配置。
- 长期安全模式应同时支持 IOMMU DMA remapping 和 interrupt remapping。

### 16.5 Storm Handling

内核应能：

- 检测过高 IRQ 速率
- 临时 mask source
- 通知 device manager
- 在 driver 无响应时撤销设备

## 17. MMIO 与 Port I/O

### 17.1 MMIO Capability

驱动得到 resource capability，而不是物理地址：

```text
device resource capability
  -> map_mmio(offset, length, protection)
```

内核验证：

- capability 是否属于当前 process
- resource 是否属于已 claim 的 device
- offset/length 是否越界
- 是否允许写
- cache type 是否正确
- 映射是否 NX
- 是否存在冲突 cache alias

默认 PCI register BAR 使用 UC。prefetchable framebuffer/aperture 可以在 PAT 支持后使用 WC。

### 17.2 Revocation

撤销 MMIO 映射需要：

- 阻止新操作
- 更新页表
- 对执行过该 address space 的所有 CPU 做 TLB shootdown
- 等待 shootdown 完成后再重用资源

### 17.3 Port I/O

初期使用 mediated syscall：

```text
pio_read8(cap, offset)
pio_read16(cap, offset)
pio_read32(cap, offset)
pio_write8(cap, offset, value)
...
```

后续如有性能需要，可以实现 per-thread TSS I/O bitmap。

不能给 driver IOPL 3，也不能直接开放：

- PCI CF8/CFC
- LAPIC/IOAPIC
- 系统复位端口
- 平台全局控制端口

## 18. PCI 与 Device Ownership

### 18.1 PCI Config Broker

用户态驱动不直接映射整个 ECAM，也不获得 CF8/CFC 权限。

内核提供受控操作：

```text
pci_read_config
pci_enable_mmio
pci_enable_pio
pci_enable_bus_master
pci_allocate_msi
pci_set_power_state
pci_function_reset
```

内核必须控制或过滤：

- command register
- BAR/ROM BAR
- bridge windows 和 bus number
- MSI/MSI-X
- power management
- ACS、ATS、PASID、PRI
- SR-IOV
- FLR/reset

### 18.2 Device Object

```c
typedef struct device_object {
    kobject_t object;

    device_state_t state;
    device_identity_t identity;

    struct device_object *parent;
    list_node_t children;
    list_node_t resources;

    process_t *claim_owner;
    uint64_t claim_generation;
    isolation_group_t *isolation_group;
} device_object_t;
```

### 18.3 Device 状态机

```text
DISCOVERED
  -> UNBOUND
  -> BINDING
  -> ACTIVE
  -> QUIESCING
  -> RESETTING
  -> UNBOUND / FAILED / REMOVED
```

device reset、重新分配或热拔出后必须递增 generation，使旧 capability 失效。

### 18.4 Claim 流程

1. 验证 device 未被占用。
2. 确定 isolation/reset group。
3. mask interrupts。
4. disable bus mastering。
5. reset/quiesce device。
6. attach blocked/new IOMMU domain。
7. 创建 resource capability。
8. 启动 driver process。
9. driver 建立 MMIO、IRQ、DMA。
10. 最后 enable decode/bus mastering。
11. 标记 ACTIVE。

## 19. DMA 与 IOMMU

### 19.1 CPU 隔离不等于 DMA 隔离

ring 3 页表只能限制 CPU load/store，不能限制设备 DMA。

如果 AHCI driver 能自由填写 PRDT 物理地址并拥有完整 ABAR 权限，它可以让控制器读写：

- kernel page table
- capability table
- 其他 process 内存
- kernel text/data

因此没有 IOMMU 时，DMA driver 不能被视为完整隔离。

### 19.2 DMA Object

```c
typedef struct dma_object {
    kobject_t object;

    device_object_t *device;
    iommu_domain_t *domain;
    process_t *owner;

    page_t **pages;
    size_t nr_pages;
    size_t length;

    dma_direction_t direction;
    dma_segment_t *segments;
    size_t nr_segments;

    uint64_t generation;
} dma_object_t;
```

建议操作：

```text
dma_alloc
dma_map_user
dma_get_segments
dma_sync_for_device
dma_sync_for_cpu
dma_unmap
dma_free
```

用户态不能获得通用 virtual-to-physical syscall。

### 19.3 Pinning

页面至少需要跟踪：

- allocation reference
- CPU mapping reference
- DMA pin reference
- IOMMU mapping reference

只要设备仍可能访问页面，就不能把页面返回 buddy allocator。

### 19.4 有 IOMMU

内核负责：

- 解析 DMAR
- 建立 root/context table
- 为 unowned device 配置 blocked domain
- 为 driver/isolation group 建立 domain
- 分配 IOVA
- map pinned pages
- IOTLB invalidation
- fault reporting
- 必要时 interrupt remapping

driver 只获得 IOVA，不获得任意物理地址。

### 19.5 无 IOMMU

允许三种策略：

1. DMA driver 标记为 trusted，ring3 只提供 CPU 崩溃隔离。
2. 内核保留 DMA descriptor 和关键 MMIO transport，ring3 只实现上层服务。
3. 禁止该设备作为用户态 driver 启动。

建议默认策略：

> 无 IOMMU 时可以运行 trusted ring3 DMA driver，但必须明确它具有接近内核的硬件破坏能力，不能宣称完整安全隔离。

### 19.6 Isolation Group

IOMMU domain 不能简单假设每个 PCI function 独立。必须考虑：

- multifunction device
- 无 ACS bridge
- peer-to-peer forwarding
- shared requester behavior
- RMRR
- shared reset dependency

无法安全隔离的设备应分配到同一 group，并由同一 trusted driver domain 管理。

## 20. Driver Death 与设备恢复

driver process 退出或 fault 后：

1. 标记 claim 正在撤销。
2. 阻止新的 resource 操作。
3. mask IRQ。
4. disable MSI/MSI-X/INTx。
5. detach/block IOMMU domain。
6. clear PCI bus master。
7. reset/quiesce device。
8. flush IOMMU state。
9. revoke MMIO/PIO mapping。
10. CPU TLB shootdown。
11. release DMA pins。
12. 完成所有 client request，状态为 `SERVER_DIED` 或 `DEVICE_RESET`。
13. device 返回 UNBOUND 或 FAILED。
14. driver manager 决定是否重启。

不能依赖已崩溃 driver 主动清理硬件。

### 20.1 Reset 层级

按影响范围从小到大选择：

1. PCIe FLR
2. device-specific reset
3. D3hot -> D0
4. secondary bus reset
5. platform ACPI reset
6. system reset

reset 后所有旧 resource/IRQ/DMA capability 都必须因 generation 改变而失效。

## 21. Process Death 与清理

建议状态：

```text
CREATED -> RUNNING -> DYING -> DEAD -> REAPED
```

进入 DYING 后：

1. 禁止新 publication、call、claim 和 mapping。
2. 停止或分离所有 thread。
3. 取消 active wait registration。
4. 撤销 service lease。
5. 关闭 receive endpoint。
6. server side call 完成 `SERVER_DIED`。
7. caller side call 进入 cancel/abandon。
8. 释放 queued message attachment。
9. 撤销 device claim。
10. mask IRQ 和停止事件投递。
11. unmap MMIO/memory object。
12. unpin DMA。
13. 关闭全部 capability。
14. 销毁 address space。
15. 释放 thread kernel stack。
16. 通知 process waiter/supervisor。

复杂销毁工作应由安全的 deferred reaper 执行，不能在持有 scheduler、endpoint 或 capability table spinlock 时直接递归析构。

## 22. Boot 与服务启动

### 22.1 Boot Archive

不能依靠磁盘 driver 加载磁盘 driver 自身。内核镜像或 UEFI 应提供 boot archive/initramfs：

```text
init/service-manager
service registry
device manager
基础 runtime
console service
基础 driver ELF
```

### 22.2 建议启动顺序

```text
1. 内核初始化物理内存、CPU、APIC、最小 clocksource
2. 初始化 IOMMU（若存在）
3. 初始化 scheduler、ring3 entry 和 syscall
4. 加载 init/service-manager
5. init 启动 registry 和 device-manager
6. device-manager 获取 device/resource 描述
7. 启动匹配的 driver process
8. driver publish service
9. 启动依赖这些 service 的上层服务
10. 启动普通应用
```

### 22.3 Initial Process Capability

初始 process 可以获得：

- boot archive memory object
- root service namespace capability
- process creation authority
- 初始 device discovery endpoint
- log/debug endpoint
- 有限的 root resource authority

init 再把降权后的 capability 分发给子服务。

## 23. ACPI 与设备发现迁移

### 23.1 初期

保留 ACPI 和 PCI enumeration 在 ring 0，以降低启动复杂度。

### 23.2 中期

内核把 serializable device descriptor 和 resource capability 提供给 ring3 device manager。

### 23.3 长期

ring 3 承担：

- 完整 ACPI namespace
- `_CRS`、`_PRT`
- power policy
- driver matching
- device naming
- hotplug
- suspend/resume

ring 0 仍保留：

- CPU/APIC 启动所需 MADT 信息
- DMAR/IOMMU
- 中断控制器
- PCI config 的受控 mechanism
- device reset 和 bus-master gating

## 24. Scheduler 长期要求

### 24.1 Per-CPU 状态

每个 CPU 至少维护：

- current thread
- idle context
- run queue 或 run queue access
- timer queue
- reschedule flag
- active address space
- interrupt nesting state

### 24.2 SMP 不变量

- thread 只能被一个 CPU 拥有。
- enqueue/dequeue 必须改变 `running_cpu` 和 state。
- remote wake 需要 reschedule IPI。
- address space 记录 active CPU mask。
- unmap/protect 需要 remote TLB shootdown。
- process exit 不能释放仍被 CPU 使用的 page table。

### 24.3 Wait/Wake

需要正式实现：

- prepare wait
- atomic block
- wake one/all
- timeout
- cancel
- process death detach

当前“先标记 BLOCKED，再解锁，之后才 yield”的模式不应成为长期基础。

### 24.4 Timer

初期可以使用 per-CPU min-heap。以后如规模需要再换 timing wheel。

timer event 应支持：

- absolute deadline
- cancel
- remote insert
- timeout 与 object wake 竞争

## 25. 页表与地址空间要求

### 25.1 映射策略

- kernel text RX
- kernel rodata R/NX
- kernel data RW/NX
- direct map RW/NX supervisor-only
- user text RX
- user rodata R/NX
- user data/stack RW/NX
- MMIO user/NX/正确 cache type
- guard page

### 25.2 API

建议区分：

```text
map_user_memory
map_shared_memory
map_mmio
map_kernel_internal
protect_mapping
unmap_mapping
destroy_address_space
```

避免一个接受任意 flags 的通用 API 被错误用于映射特权物理页。

### 25.3 TLB Shootdown

address space 需要 active CPU mask 和 generation：

```text
modify mapping
  -> increment generation
  -> send shootdown IPI to active CPUs
  -> remote invalidate
  -> acknowledge
  -> only then reclaim page table/frame if required
```

## 26. 安全加固

在 ring3 基础稳定后逐步启用：

- NXE
- SMEP
- SMAP
- UMIP
- strict W^X
- user pointer copy fault recovery
- syscall argument sanitization
- canonical address checks
- stack guard pages
- kernel stack overflow detection
- PCID，如有性能需求
- speculation mitigations，根据目标 CPU 决定

开启这些特性前必须保证 entry/exit 路径正确，否则会把普通 bug 变成难以诊断的启动故障。

## 27. 日志、诊断与可观察性

建议所有 object 有仅用于诊断的稳定 debug ID。

重要事件应可追踪：

- process/thread create/exit
- capability transfer/revoke
- endpoint close
- call submit/dispatch/complete/cancel/timeout
- service publish/withdraw
- device claim/reset/release
- IRQ bind/storm
- DMA map/fault
- IOMMU fault
- scheduler migration
- TLB shootdown timeout

长期可以提供 ring3 tracing service，但 kernel panic、early boot 和 IOMMU fault 应保留最小直接日志能力。

## 28. 对现有原型的处理

### 28.1 可以复用的思路

- buddy 和 page metadata
- per-task/page-table-root 的方向
- interrupt frame context switch 思路
- APIC/IOAPIC 基础代码
- PCI/ACPI 枚举获取的信息
- bounded ring 的实现思路
- page-backed IPC buffer 的思路
- AHCI register/FIS 定义
- clocksource monotonic 时间接口

### 28.2 建议替换的公共模型

```text
task_t
  -> process_t + thread_t + address_space_t

wq_id_t
  -> endpoint capability / waitset / completion queue

ipcbuf_handle_t
  -> memory object capability

driver_t + direct probe callback
  -> driver manifest + ring3 driver manager + device claim

direct IRQ callback
  -> IRQ object + notification

physical MMIO address
  -> MMIO resource capability

physical DMA address
  -> DMA object + IOVA

task_exit spin/yield
  -> process teardown + deferred reaper
```

### 28.3 不要求兼容

现有 API 可在迁移中直接删除或重写。不要为了保留原型兼容性引入长期复杂度。

## 29. 已知近期基础问题

在进入 ring3 前，以下问题应被视为基础阻塞项：

- SMP scheduler 的 thread 单 CPU 所有权
- 正确的 spinlock/interrupt state 语义
- 原子的 block/wake
- per-CPU idle 和 AP scheduler 初始化
- address space 生命周期
- remote TLB shootdown
- TSS `rsp0`
- TSS I/O bitmap deny-by-default
- interrupt return 路径安全
- ring3 fault 只终止当前 process
- PCI config 访问串行化
- BAR probing 与 header type 正确性
- IRQ vector allocator
- user memory copy/validation

## 30. 分阶段迁移路线

本节仅保留已废弃的历史分解，不再定义当前 Phase 编号；所有当前阶段名称、编号和 Gate 均以
`doc/roadmap/phases.md` 为唯一依据。

### Phase 0：稳定当前 SMP 基础

- 修正 spinlock interrupt-state 设计
- 明确 per-CPU 或全局 run queue 模型
- thread `running_cpu`
- per-CPU idle context
- AP 正式进入 scheduler/idle
- remote wake 和 reschedule IPI
- 原子 wait/block/wake
- thread/process reaper 基础
- remote TLB shootdown

验收：

- 多核 stress 下同一 thread 不会同时运行于两个 CPU。
- queue/block/wake 不丢唤醒。
- address space unmap 不产生 stale TLB。

### Phase 1：最小 Ring 3

- process/thread/address space 拆分
- user CS/SS
- TSS `rsp0`
- 每线程 kernel entry stack
- syscall entry/return
- ELF loader
- user stack
- fault isolation
- `yield/exit/debug_write` syscall

验收：

- ring3 test process 可运行和 syscall。
- 不能读写 kernel memory。
- 不能直接执行未授权 PIO。
- user page fault 只终止该 process。
- 其他 process 和 CPU 继续运行。

### Phase 2：Kernel Object 与 Capability

- kobject refcount
- per-process cap table
- generation
- rights
- close/duplicate/transfer
- process exit 自动关闭
- object quota

验收：

- 猜测 handle 不能访问其他 process 对象。
- stale handle 不能命中重用 slot。
- capability transfer 是原子的。

### Phase 3：Memory Object

- page-backed memory object
- 多 address space mapping
- mapping rights
- mapping cleanup
- seal
- address space virtual range allocator
- 替换原 ipcbuf benchmark

验收：

- sender/receiver 可同时映射同一对象。
- process death 不留下 stale mapping。
- read-only transfer 无法被接收者写入。

### Phase 4：Endpoint、Notification 与 Waitset

- bounded endpoint
- transactional message send
- capability attachment
- memory slice attachment
- notification
- waitset
- peer death
- backpressure

验收：

- endpoint close 释放全部 queued references。
- timeout 和 wake 不会重复 enqueue thread。
- queue 满时行为稳定且不会内核内存失控。

### Phase 5：Async Call 与 Completion

- call object
- reply capability
- completion queue
- completion reservation
- deadline
- cancellation
- server/caller death
- parent dependency metadata

验收：

- 每个 accepted call 恰好一个 terminal state。
- reply/cancel/timeout race 不会双重完成。
- server death 会完成全部 client request。

### Phase 6：Service Manager

- ring3 registry
- publish/connect/watch
- service lease
- process supervisor
- driver manifest
- boot dependency graph

验收：

- 服务退出后注册自动消失。
- client 收到 peer death。
- 新实例不会接管旧 session。

### Phase 7：Device Resource

- device object/state machine
- resource interval ownership
- device claim
- MMIO capability
- mediated PIO
- PCI config broker
- reset/revocation
- resource generation

验收：

- driver 只能访问自己的 BAR/PIO。
- kill driver 后映射和权限被撤销。
- overlapping resource claim 被拒绝。

### Phase 8：IRQ 与 MSI

- vector allocator
- multiple IOAPIC/GSI support
- trigger/polarity
- IRQ object
- counted notification
- level ack/unmask
- MSI/MSI-X
- storm handling

验收：

- ring3 test driver 可接收 IRQ event。
- kill driver 后 IRQ 被 mask/disable。
- event burst 不丢失 pending count。

### Phase 9：第一个 Ring 3 Driver

优先选择：

- synthetic test device
- serial
- Bochs VGA control

暂不选择 AHCI，因为 AHCI 同时依赖 MMIO、IRQ、DMA、timeout、reset 和服务协议。

验收：

- driver publish service。
- client 使用 service。
- driver crash 后 client 收到失败。
- device 被回收并可重新启动 driver。

### Phase 10：DMA Object

- page pin accounting
- DMA buffer
- scatter/gather
- direction
- DMA32 constraints
- safe teardown ordering
- no user virtual-to-physical API

验收：

- pinned page 不会被 buddy 重用。
- driver/process death 可安全释放 DMA object。

### Phase 11：VT-d/IOMMU

- DMAR parser
- DRHD/device scope
- root/context tables
- domain
- blocked domain
- IOVA allocator
- RMRR
- IOTLB invalidation
- fault reporting
- isolation group
- interrupt remapping，若支持

验收：

- 非法 DMA 触发 IOMMU fault，而不是破坏内存。
- device 只能访问其 domain 映射的 IOVA。

### Phase 12：AHCI 与存储服务

- AHCI ring3 driver
- IRQ-driven command state machine
- multiple command slots
- DMA object/IOVA
- block.device service
- partition service
- filesystem service
- VFS service

无 IOMMU 时：

- 明确 AHCI driver 为 trusted；或
- 使用 ring0 DMA transport + ring3 block policy 的分割模式。

## 31. 关键实现不变量

### Capability

- stale generation 永远不能命中新对象。
- rights 只能在 delegation 时减少。
- transfer 全有或全无。
- object 在 queued message 持有 reference 时不能销毁。
- process exit 后不保留 capability。

### Thread/Scheduler

- thread 同时最多运行于一个 CPU。
- running thread 不在 ready/wait queue。
- wake 和 timeout 不能重复 enqueue。
- saved frame 只有一个 owner。
- process page table 在任何 CPU 使用期间不能释放。

### IPC

- message 最多投递一次。
- endpoint close 释放全部 attachment。
- accepted call 恰好一个 terminal state。
- accepted call 一定有 completion 容量。
- late reply 不改变 terminal result。
- peer death 不会永久阻塞 caller。

### Memory

- mapping 归属于明确 address space。
- unmap 后所有 active CPU 完成 TLB invalidation 才能回收相关页表。
- DMA pinned page 不会返回 allocator。
- MMIO 不出现冲突 cache alias。

### Device

- 一个 device/isolation group 同时只有一个 owner。
- driver death 后先停止 DMA/IRQ，再回收内存。
- reset 后旧 capability 失效。
- bus mastering 只在 DMA isolation 建立后启用。

## 32. Failure Injection 测试

需要主动测试以下时序：

- caller enqueue 前退出
- caller queued 时退出
- caller dispatch 后退出
- server dequeue 前退出
- server reply 中退出
- endpoint 满时关闭
- reply 与 timeout 同时发生
- cancellation 与 hardware completion 同时发生
- driver 在 DMA active 时退出
- IRQ storm 时 driver 无响应
- service registry 重启
- device reset 时 client 仍有 outstanding call
- capability table 接近 quota 时 transfer
- completion queue reservation 达到上限
- 多核并发 send/receive/close
- process exit 与 remote TLB shootdown 并发
- address space 正在另一 CPU 运行时 unmap

## 33. 文档与 ABI 管理

当实现逐步稳定后，文档应进一步拆分：

```text
doc/architecture/kernel_boundary.md
doc/architecture/process_thread.md
doc/architecture/capability.md
doc/architecture/ipc.md
doc/architecture/device_resource.md
doc/architecture/irq.md
doc/architecture/dma_iommu.md
doc/abi/syscall.md
doc/abi/ipc_message.md
doc/protocols/*.md
```

ABI 稳定前：

- 明确标记 experimental。
- 不为原型接口添加无必要兼容层。
- 每个 public object/protocol 带 version。
- 结构体明确大小、对齐和保留字段。

## 34. 当前默认决策

除非后续实验推翻，默认采用：

1. 所有普通可调度 thread 运行在 ring3。
2. 不保留普通 ring0 kernel worker thread。
3. per-CPU idle 是 scheduler context，不是普通 thread。
4. capability-based kernel object。
5. async endpoint + completion queue 为 IPC 基础。
6. 同步调用是 async submit + wait 的封装。
7. service registry 和 driver manager 在 ring3。
8. ring0 控制 resource、IRQ、PCI config、DMA 和 IOMMU。
9. 无 IOMMU 时 DMA driver 被视为 trusted，不宣称完整隔离。
10. 不保留现有 `wqueue`/`ipcbuf` 作为最终用户 ABI。

## 35. 仍待探索的问题

以下问题暂不需要立即定死：

- run queue 使用 per-CPU 还是全局模型
- synchronous call/reply 是否由内核直接优化
- capability table 使用多级 radix、array 还是其他结构
- endpoint 是单 receiver 还是支持 receiver group
- user pager/page fault service 是否引入
- physical memory policy 是否部分交给 ring3
- init 是否同时承担 process manager
- service protocol 使用手写 ABI、IDL 还是代码生成
- driver process 是否一设备一进程、一驱动一进程或可配置
- ACPI 最终迁移到 ring3 的具体边界
- 无 IOMMU 机器的默认安全策略
- 是否支持 POSIX compatibility layer
- 是否需要 signal，或完全使用 message-based exception/event
- 是否支持 fork/COW，还是以 spawn 为主要进程创建方式

这些选择应基于可运行原型、性能数据和故障测试，而不是过早固定。

## 36. 最终目标概括

Zero 的长期结构应满足：

```text
内核不提供磁盘读取函数。
内核提供 thread、capability、IPC、IRQ、DMA 和资源隔离。

AHCI driver 不被应用直接调用。
AHCI driver 发布 block service。

filesystem 不直接访问 AHCI。
filesystem 消费 block service，并发布 filesystem service。

应用不依赖驱动实现。
应用只持有被授权的 service capability。

服务失败时，请求获得明确失败结果。
驱动失败时，内核能够停止硬件、撤销资源并允许重启。
```

这个边界比具体 API 更重要。具体数据结构可以持续演化，但不应重新退回到“所有模块共享内核地址空间并直接互相调用”的模型。
