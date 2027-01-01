# Endpoint API 速查

本页是 `experimental epoch 1` 的调用速查和最小示例，不建立新契约。规范语义以
`doc/abi/experimental/ipc.md` 为准，字段布局以 `include/zero/experimental/endpoint.h` 为准，
实现核对入口是 `src/kernel/endpoint/endpoint_capability.c`。

## API 一览

| 用户态函数 | syscall | 需要的 endpoint 权限 | 返回 |
|---|---:|---|---|
| `zero_experimental_endpoint_create(descriptor)` | `0x7f000500` | 无（需要 quota domain 的 `CREATE_ENDPOINT`） | endpoint handle，或负 errno |
| `zero_experimental_endpoint_send(endpoint, descriptor)` | `0x7f000501` | `SEND` | `0`，或负 errno |
| `zero_experimental_endpoint_receive(endpoint, descriptor)` | `0x7f000502` | `RECEIVE` | `0`，或负 errno；`-EMSGSIZE` 表示容量不足 |
| `zero_experimental_endpoint_shutdown(endpoint, flags)` | `0x7f000503` | `SHUTDOWN` | `0`，或负 errno |
| `zero_experimental_endpoint_inspect(endpoint, descriptor)` | `0x7f000504` | `INSPECT` | `0`，或负 errno |

wrapper 头文件是 `include/zero/experimental/endpoint_syscall.h`。原生寄存器和返回值约定见
`doc/roadmap/entry-abi.md`：`rax=编号`，`rdi/rsi/rdx/r10/r8/r9=arg0..arg5`，返回在 `rax`；
`rax >= 0` 成功，`rax < 0` 为负 errno（头文件里是 `SYSCALL_E*` 常量，例如 `-SYSCALL_EMSGSIZE`）。

## 通用 descriptor 规则

- descriptor 指针必须 8 字节对齐。
- `size` 填包含可变区在内的总字节数，通常直接填 `sizeof` 变量；固定前缀尺寸是 create 80、send 80、
  receive 88、inspect 64，上限是 `SYSCALL_DESCRIPTOR_MAX_SIZE`（4096）。
- `version` 填 `ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH`（当前为 1）；错误 epoch 返回 `-EABIEPOCH`。
- `flags`、reserved 字段、不认识的字段/标志/operation/type 都返回 `-EINVAL`。
- 变长区（inline bytes、attachment 数组）的 offset 必须 8 字节对齐，且不小于固定前缀；长度非零时
  offset 必须落在 descriptor 总大小内，变长区之间不得重叠。长度为零时 offset 必须为 0。
- 能力句柄只在本进程 capability table 中有意义；子进程拿到的句柄是子进程自己的本地句柄。

## zero_experimental_endpoint_create

```c
int64_t zero_experimental_endpoint_create(
    const zero_experimental_endpoint_create_descriptor_t *descriptor);
```

创建 endpoint 并在当前进程安装一个 capability；成功后返回值就是该 capability handle。

| 字段 | 填写 | 说明 |
|---|---|---|
| `size` | `sizeof(descriptor)` | 至少 80 字节 |
| `version` | `ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH` | 当前为 1 |
| `flags` | `0` | 固定为 0 |
| `reserved0`、`reserved1`、`reserved2` | `0` | 必须为 0 |
| `queue_depth` | `1..64` | 队列深度，不能为 0 |
| `maximum_inline_bytes` | `0..256` | 单条消息最大 inline 字节数 |
| `maximum_attachments` | `0..8` | 单条消息最大 attachment 数 |
| `maximum_queued_inline_bytes` | `0..16384` | 队列中 inline 字节总量上限；非零时不得小于 `maximum_inline_bytes` |
| `maximum_slice_bytes_per_message` | `0..4 MiB` | 单条消息 attachment 的 slice 字节上限；`maximum_attachments == 0` 时必须为 0 |
| `maximum_queued_slice_bytes` | `0..256 MiB` | 队列中 slice 字节总量上限；有 attachment 时必须不小于单条上限 |
| `rights` | 非零，属于 `ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_MASK` | 常用 `SEND | RECEIVE | SHUTDOWN | INSPECT`；要 `CAP_DERIVE` 给子进程时加 `CAP_RIGHT_DUPLICATE`；要关闭句柄时加 `CAP_RIGHT_CLOSE` |
| `capability_flags` | `0` 或 `CAP_ENTRY_FLAGS_MASK` 子集 | 要 `CAP_DERIVE` 时设 `CAP_ENTRY_DELEGATABLE` |
| `quota_domain` | 非零 quota domain handle | 该句柄必须有 `ZERO_EXPERIMENTAL_CONSTRUCTION_QUOTA_DOMAIN_RIGHT_CREATE_ENDPOINT` |
| `lifetime_owner_process` | `0` 或 process handle | 非零时需要 `BIND_LIFETIME` 权限；owner death 会触发 receive 侧 shutdown，handle 转移不改变 owner |

常见错误：`-EINVAL`（字段/限制不合法）、`-EABIEPOCH`、`-EPERM`（quota/owner 权限不足）、
`-ERANGE`（超过上限）、`-EDQUOT`/`-ENOSPC`/`-ENOMEM`、`-EFAULT`。

## zero_experimental_endpoint_send

```c
int64_t zero_experimental_endpoint_send(
    uint64_t endpoint,
    const zero_experimental_endpoint_send_descriptor_t *descriptor);
```

需要 endpoint 的 `SEND` 权利。`endpoint` 是 create 或 `CAP_DERIVE` 安装到本进程的 handle。

| 字段 | 填写 | 说明 |
|---|---|---|
| `size`、`version`、`flags` | 同上 | `flags` 只能是 `0` 或 `ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT` |
| `reserved0`、`reserved1`、`reserved2` | `0` | 必须为 0 |
| `deadline_ns`、`wait_token` | 非阻塞时都填 `0` | 仅 `OP_WAIT` 时可用；`deadline_ns=UINT64_MAX` 表示不设 deadline，否则是绝对 monotonic 时间；`wait_token=0` 表示不绑定 token |
| `transaction_tag`、`user_cookie`、`opcode` | 任意 | 随消息带到 receive 端 |
| `message_flags` | `0` | 当前必须为 0 |
| `inline_length`、`attachment_count` | 消息形状 | 必须不超过 endpoint 创建时设置的上限 |
| `inline_offset`、`attachments_offset` | 0 或 8 字节对齐 offset | 分别指向 inline 字节和 `attachment` 数组；长度为 0 时填 0；不得重叠 |

`attachment` 的字段是：`source`（本进程能力句柄）、`rights`、`capability_flags`（都只能衰减于 source）、
`operation`（`COPY=1` 或 `MOVE=2`）、`expected_object_type`（`0` 或 `4`，当前只接受 memory slice `4`）、
`reserved=0`。`COPY` 创建衰减后的子 authority，`MOVE` 转移已有对象。

返回 `0` 表示消息已经入队；常见失败包括 `-EINVAL`（形状/字段不合法）、`-EMSGSIZE`（超过单条上限）、
`-EAGAIN`（非阻塞时队列/容量不足）、`-ETIMEDOUT`、`-ECANCELED`、`-EOBJCLOSED`、`-EPERM`、`-EFAULT`。

`flags = ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT` 时，队列满会等待；被唤醒只表示可以重试，返回前仍会重新检查
队列。等待结果竞争和 token 取消规则见 `doc/abi/experimental/wait.md` 与 `ipc.md`。

## zero_experimental_endpoint_receive

```c
int64_t zero_experimental_endpoint_receive(
    uint64_t endpoint,
    zero_experimental_endpoint_receive_descriptor_t *descriptor);
```

需要 endpoint 的 `RECEIVE` 权利。descriptor 同时是输入（容量）和输出（收到内容）。

输入字段：`size`、`version`、`flags`（`0` 或 `OP_WAIT`）、`deadline_ns`/`wait_token`（规则与 send 相同）、
`inline_offset`、`inline_capacity`、`attachments_offset`、`attachment_capacity`，reserved 必须为 0。
`attachment_capacity` 最多 8；`attachments` 输出数组每项 24 字节。

成功返回 `0` 时，kernel 回写：

- `inline_length`、`attachment_count`、`required_size`；
- `transaction_tag`、`user_cookie`、`opcode`、`message_flags`；
- inline bytes 写入 `inline_offset` 指向的用户内存；
- attachment 结果数组写入 `attachments_offset`，每项是 `handle`、`rights`、`object_type`、`flags`。

容量不足返回 `-SYSCALL_EMSGSIZE`（`-90`）时，消息不会出队，descriptor 的固定前缀会回写；
读取 `inline_length`、`attachment_count`、`required_size`，按需要的容量扩大 buffer 后重试同一个 receive。

容量足够时的其它非零返回都必须保持 descriptor 不变。`-EAGAIN` 是非阻塞空队列；`-EOBJCLOSED` 是 shutdown/dead；
`-EFAULT` 是用户内存 copy/输出事务失败。

## zero_experimental_endpoint_shutdown

```c
int64_t zero_experimental_endpoint_shutdown(uint64_t endpoint, uint32_t flags);
```

需要 endpoint 的 `SHUTDOWN` 权利。`flags` 必须非零，且只能是：

- `ZERO_EXPERIMENTAL_ENDPOINT_SHUTDOWN_SEND`：禁止新的 send，队列中已有消息仍可被 receive drain；
- `ZERO_EXPERIMENTAL_ENDPOINT_SHUTDOWN_RECEIVE`：禁止新的 send/receive，丢弃队列并关闭所有 escrow authority。

两者可同时传；被阻塞的 sender/receiver 会以 closed 语义被唤醒。

## zero_experimental_endpoint_inspect

```c
int64_t zero_experimental_endpoint_inspect(
    uint64_t endpoint,
    zero_experimental_endpoint_inspect_descriptor_t *descriptor);
```

需要 endpoint 的 `INSPECT` 权利。输入设置 `size = sizeof(...)`、`version = 1`、`flags = 0`，reserved 为 0。
成功返回 `0` 并写入 `lifecycle`（`LIVE=1`、`CLOSING=2`、`DEAD=3`）、`state_flags`、`queue_count`、
`queue_depth`、`queued_inline_bytes`、`queued_slice_bytes`、`send_waiter_count`、`receive_waiter_count`、
`state_sequence`。`state_flags` 包括 `SEND_CLOSED`、`RECEIVE_CLOSED`、`DRAIN_PENDING`、
`DISCARD_COMPLETED`、`OWNER_DEATH_TRIGGERED`。

## 最小单进程调用

下面只演示 create、send、receive、shutdown；`quota_domain` 来自当前进程可用的 quota domain handle。

```c
#include <string.h>
#include <zero/abi.h>
#include <zero/experimental/endpoint.h>
#include <zero/experimental/endpoint_syscall.h>

typedef struct {
    zero_experimental_endpoint_send_descriptor_t descriptor;
    uint8_t inline_data[16];
} send_packet_t;

typedef struct {
    zero_experimental_endpoint_receive_descriptor_t descriptor;
    uint8_t inline_data[16];
} receive_packet_t;

int send_and_receive(uint64_t quota_domain) {
    zero_experimental_endpoint_create_descriptor_t create = {0};
    create.size = sizeof(create);
    create.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH;
    create.queue_depth = 1;
    create.maximum_inline_bytes = 16;
    create.maximum_queued_inline_bytes = 16;
    create.rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND
        | ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE
        | ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SHUTDOWN
        | CAP_RIGHT_CLOSE;
    create.quota_domain = quota_domain;

    int64_t endpoint = zero_experimental_endpoint_create(&create);
    if (endpoint < 0) return (int)endpoint;

    send_packet_t packet = {0};
    packet.descriptor.size = sizeof(packet);
    packet.descriptor.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH;
    packet.descriptor.inline_offset = sizeof(packet.descriptor);
    packet.descriptor.inline_length = 2;
    memcpy(packet.inline_data, "hi", 2);
    int64_t ret = zero_experimental_endpoint_send((uint64_t)endpoint,
        (const zero_experimental_endpoint_send_descriptor_t *)&packet);
    if (ret != 0) return (int)ret;

    receive_packet_t reply = {0};
    reply.descriptor.size = sizeof(reply);
    reply.descriptor.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH;
    reply.descriptor.inline_offset = sizeof(reply.descriptor);
    reply.descriptor.inline_capacity = sizeof(reply.inline_data);
    ret = zero_experimental_endpoint_receive((uint64_t)endpoint,
        (zero_experimental_endpoint_receive_descriptor_t *)&reply);
    if (ret != 0) return (int)ret;

    ret = zero_experimental_endpoint_shutdown((uint64_t)endpoint,
        ZERO_EXPERIMENTAL_ENDPOINT_SHUTDOWN_SEND
        | ZERO_EXPERIMENTAL_ENDPOINT_SHUTDOWN_RECEIVE);
    zero_cap_close((uint64_t)endpoint);
    return (int)ret;
}
```

注意：`descriptor` 指针必须指向包含后续 inline/attachment 数据的完整 buffer；只对固定 prefix 单独做栈对象
时，内核不会看到变长区。上面用 `send_packet_t`/`receive_packet_t` 让 descriptor 位于结构体开头。

## 发送内存页：用 memory slice attachment

endpoint 传的不是裸物理页，而是一个 `MEMORY_SLICE` capability：先用 memory object 分配并
commit 页，再在页范围上创建不可变 memory slice，最后把 slice 放进 send descriptor 的 attachment 数组。
接收端收到的是 receiver-local 的新 slice handle，之后用 `zero_memory_map` 映射它，不能直接访问发送方的地址。

要让 send 接受 attachment，创建 endpoint 时要把 `maximum_attachments` 设为至少 1，并把
`maximum_slice_bytes_per_message`、`maximum_queued_slice_bytes` 设得足够大；同时 slice 必须来自已 committed
的页，offset/length 页对齐且不为空。

下面的例子假设 endpoint 已经用 `maximum_attachments >= 1` 创建好，演示 `COPY` 一个 slice（1 页）：

```c
#include <zero/abi.h>
#include <zero/experimental/endpoint.h>
#include <zero/experimental/endpoint_syscall.h>
#include <zero/experimental/memory_slice.h>
#include <zero/experimental/memory_slice_syscall.h>

typedef struct {
    zero_experimental_endpoint_send_descriptor_t descriptor;
    zero_experimental_endpoint_attachment_t attachment;
} slice_send_packet_t;

typedef struct {
    zero_experimental_endpoint_receive_descriptor_t descriptor;
    zero_experimental_endpoint_attachment_result_t attachment;
} slice_receive_packet_t;

int send_slice_example(uint64_t endpoint) {
    /* 当前 memory create 路径会 commit 整个 object；父 capability 必须带 create-slice right。 */
    uint64_t memory_rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE
        | CAP_RIGHT_CLOSE
        | ZERO_EXPERIMENTAL_MEMORY_SLICE_MEMORY_RIGHT_CREATE_SLICE;
    int64_t memory = zero_memory_create(ZERO_PAGE_SIZE, memory_rights,
        CAP_ENTRY_DELEGATABLE);
    if (memory < 0) return (int)memory;

    zero_experimental_memory_slice_create_descriptor_t slice_desc = {0};
    slice_desc.size = sizeof(slice_desc);
    slice_desc.version = ZERO_EXPERIMENTAL_MEMORY_SLICE_ABI_EPOCH;
    slice_desc.parent_memory = (uint64_t)memory;
    slice_desc.offset = 0;
    slice_desc.length = ZERO_PAGE_SIZE;
    slice_desc.maximum_protections = MEMORY_PROT_READ | MEMORY_PROT_WRITE;
    slice_desc.rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE
        | CAP_RIGHT_CLOSE;
    slice_desc.capability_flags = CAP_ENTRY_DELEGATABLE;
    int64_t slice = zero_experimental_memory_slice_create(&slice_desc);
    if (slice < 0) {
        zero_cap_close((uint64_t)memory);
        return (int)slice;
    }

    slice_send_packet_t packet = {0};
    packet.descriptor.size = sizeof(packet);
    packet.descriptor.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH;
    packet.descriptor.attachments_offset = sizeof(packet.descriptor);
    packet.descriptor.attachment_count = 1;
    packet.attachment.source = (uint64_t)slice;
    packet.attachment.rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE;
    packet.attachment.capability_flags = 0;
    packet.attachment.operation = ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_COPY;
    packet.attachment.expected_object_type = ZERO_ABI_OBJECT_MEMORY_SLICE;

    int64_t ret = zero_experimental_endpoint_send(endpoint,
        (const zero_experimental_endpoint_send_descriptor_t *)&packet);
    zero_cap_close((uint64_t)slice);
    zero_cap_close((uint64_t)memory);
    return (int)ret;
}

int recv_slice_example(uint64_t endpoint) {
    slice_receive_packet_t packet = {0};
    packet.descriptor.size = sizeof(packet);
    packet.descriptor.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH;
    packet.descriptor.attachments_offset = sizeof(packet.descriptor);
    packet.descriptor.attachment_capacity = 1;

    int64_t ret = zero_experimental_endpoint_receive(endpoint,
        (zero_experimental_endpoint_receive_descriptor_t *)&packet);
    if (ret != 0 || packet.descriptor.attachment_count != 1)
        return (int)ret;
    /* packet.attachment.handle 是本进程新装的 slice handle；rights 见 attachment.rights。 */
    uint64_t slice_handle = packet.attachment.handle;
    uint64_t slice_rights = packet.attachment.rights;
    (void)slice_handle;
    (void)slice_rights;
    /* 例如映射到本进程地址：zero_memory_map(slice_handle, addr, prot)。 */
    return 0;
}
```

要点：

- `COPY` 要求源 slice 具备 `CAP_RIGHT_DUPLICATE` 且 entry 有 `CAP_ENTRY_DELEGATABLE`；新 slice 的
  `rights` 和 `capability_flags` 必须分别衰减于源 slice。
- `MOVE` 则要求源 slice 具备 `CAP_RIGHT_TRANSFER` 且 entry 有 `CAP_ENTRY_TRANSFERABLE`，发送成功后源
  handle 不再可用。
- 当前 endpoint attachment 只接受 `MEMORY_SLICE`（object type 4），不接受裸 memory object、物理地址或
  MMIO；`expected_object_type` 只能是 0 或 4。
- 发送成功后，消息只在完整 inline 和 attachment 全部提交后对 receive 可见；接收端拿到的 handle 不能拿到
  发送方地址空间里解释。
- 注意：public ABI 的 memory-slice attachment 逻辑在内核已有实现，但当前 `ones` 的 process probe 只用了
  inline 消息；可作为实现参照的是 `src/kernel/endpoint/endpoint_capability.c` 和
  `unittests/endpoint_test.c` 的 attachment transaction 测试。

## 跨进程使用

典型流程是“父进程创建，`CAP_DERIVE` 安装子进程的本地 handle，再通过子线程初始参数交给子进程”：

1. 父进程创建子进程时必须持有该子进程的 `ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY`。
2. 父进程用 create 创建 endpoint，`rights` 含 `CAP_RIGHT_DUPLICATE | CAP_RIGHT_CLOSE`，并设置
   `capability_flags = CAP_ENTRY_DELEGATABLE`。
3. 父进程用 `zero_cap_derive(source_handle, child_process, rights, flags, expected_object_type)`（syscall
   `SYSCALL_CAP_DERIVE 0x7f000703`）把衰减后的 capability 安装到子进程；返回的是子进程表里的 handle。
   例如请求 endpoint 给子进程 `RECEIVE | CAP_RIGHT_CLOSE`，reply endpoint 给
   `SEND | CAP_RIGHT_CLOSE`；`expected_object_type` 可传 0 或 `ZERO_ABI_OBJECT_ENDPOINT`（5）。
4. 父进程把两个返回 handle 写入创建子线程的 `initial_argument0/1`；子进程入口用这两个参数调用
   receive/send。handle 不能在两个进程之间混用。
5. 父进程启动子线程后发送请求并等待回复，最后 shutdown/close；子进程退出后其本地句柄随 capability
   table 回收。

真实可运行参照是 `~/Code/ones/tests/process_probe/src/parent.c`、`child.c`；同仓的
`src/integration/tests/endpoint.c` 也覆盖了内核侧调用路径。

## 相关文档

- 规范契约、linearization、错误和上限：`doc/abi/experimental/ipc.md`
- 访问控制和 handoff 细节：`doc/abi/experimental/call-design.md`、`doc/roadmap/capability.md`
- 阻塞、deadline 和 wait token：`doc/abi/experimental/wait.md`
- descriptor 字段的完整 C 定义：`include/zero/experimental/endpoint.h`
