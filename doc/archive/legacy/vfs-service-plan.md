# Zero VFS 与服务命名架构

本文描述 Zero 长期架构中 VFS、service registry、capability、file descriptor、IPC endpoint 和 waitset 之间的关系。

本文是 `doc/archive/legacy/microkernel-plan.md` 的专题补充。它描述长期目标，不是当前 ABI，也不要求兼容现有 `wqueue`、`ipcbuf`、driver 或文件接口原型。

## 1. 核心定位

VFS 是 Zero 中非常重要的抽象，但不应成为所有系统对象的底层实现，也不应成为所有 I/O 请求的中央代理。

推荐定位：

> VFS 提供层级名称空间、路径解析、mount、目录和 file-like 兼容层；capability 提供实际权限和对象生命周期；endpoint/call 提供实际服务请求传输。

因此：

- VFS path 是对象的可选名字。
- capability 是访问对象的实际授权。
- 一个对象可以没有任何 VFS path。
- 知道路径不等于拥有访问权限。
- `open()` 通过 VFS 找到对象并取得 capability。
- 打开后应尽量直接访问对象所属服务，不再让每次 I/O 都经过中央 VFS。

可以把 VFS 看成控制平面，把已经打开的对象 capability 看成数据平面。

## 2. 总体关系

推荐组合：

```text
Capability
  权限、引用和生命周期基础

Service Registry
  按接口、版本和属性发现服务

VFS
  按层级路径发现对象，管理 mount 和目录语义

FD Table
  用户 runtime 对 capability 的进程本地整数映射

Endpoint / Async Call
  实际服务请求传输

Waitset
  readiness、poll/select/epoll 的底层机制
```

典型关系：

```text
                         Service Registry
                         interface + properties
                                  |
                                  v
Application -> VFS path lookup -> service/session capability
     |                                  |
     |                                  v
     +--------------------------> direct service IPC
```

## 3. VFS 的长期职责

VFS service 主要负责：

- path lookup
- root directory
- current working directory
- mount namespace
- mount point routing
- directory traversal
- symbolic link resolution
- create、remove、rename、link
- namespace 权限和可见性策略
- 将路径解析成后端对象或服务 session capability
- 为 pseudo filesystem 提供统一入口

VFS 不必负责：

- 保存所有文件数据
- 代理所有 read/write
- 直接访问磁盘
- 直接控制设备
- 理解每一种复杂服务协议
- 持有所有进程的底层 I/O 状态

## 4. 示例名称空间

```text
/
|-- bin/             initfs/filesystem service
|-- home/            disk filesystem service
|-- tmp/             tmpfs service
|-- dev/             devfs service
|   |-- console
|   |-- disk0
|   |-- framebuffer0
|   `-- net0
|-- proc/            procfs/process manager
|-- sys/             sysfs/device manager
|-- ipc/             ipcfs/named IPC objects
|-- run/             runtime names and local service sockets
`-- services/        optional registry inspection view
```

不同 mount point 可以由不同的 ring 3 服务实现。

## 5. 命名与权限分离

路径：

```text
/dev/disk0
```

只是名字。真正允许进程操作设备的是打开后取得的 capability，例如：

```text
object: block.device session
rights: READ | QUERY
```

VFS 或对应 pseudo filesystem 在打开时至少需要检查：

- caller 的 namespace 是否能看到该 node
- caller 是否有目录 search 权限
- 请求的 open mode
- node policy 是否允许该 caller
- 后端服务是否接受连接
- 返回 capability 应包含哪些 rights

最终授权结果必须存储在 capability table，而不是依赖路径字符串。

## 6. 用户进程如何获得 VFS

### 6.1 Bootstrap Capability

普通应用通常不需要主动全局查找 VFS。init、loader 或 process manager 在创建进程时直接传入初始 capability：

```c
typedef struct process_bootstrap {
    cap_handle_t vfs_namespace;
    cap_handle_t root_directory;
    cap_handle_t cwd_directory;

    cap_handle_t stdin_object;
    cap_handle_t stdout_object;
    cap_handle_t stderr_object;

    cap_handle_t default_completion_queue;
    cap_handle_t process_self;
} process_bootstrap_t;
```

这组 capability 可以通过初始用户栈、固定 bootstrap page 或专门的启动消息传递。

### 6.2 Service Registry Lookup

系统服务或需要重连的 runtime 可以通过 registry 查找 VFS：

```text
locate(interface_uuid = VFS_INTERFACE)
  -> VFS listener/session capability
```

该操作主要发生在：

- process bootstrap
- VFS service 重启后重连
- namespace 管理工具启动
- 特殊服务动态创建 namespace

它不应发生在每次 `read()` 或 `write()` 上。

## 7. Service Registry 与 VFS 的区别

### 7.1 Service Registry

registry 按结构化条件查找服务：

```text
interface UUID
major/minor version
properties
instance identity
availability generation
```

适合：

- driver manager
- 系统服务依赖连接
- 服务版本协商
- 动态实例选择
- 服务 publish/withdraw/watch

### 7.2 VFS

VFS 按路径查找对象：

```text
/home/user/file.txt
/dev/disk0
/run/logger.sock
/ipc/events
```

适合：

- 人类可理解名称
- 层级目录
- 相对路径
- mount
- 文件权限
- POSIX 风格接口

### 7.3 配合方式

```text
driver publishes block.device to registry
  -> devfs watches registry
  -> devfs creates /dev/disk0
  -> application opens /dev/disk0 through VFS
  -> devfs returns block service session capability
```

可以把 registry 暴露为只读 `/services` 视图用于观察，但不建议用文件路径完全替代 registry 的结构化协议和 capability lease。

## 8. Open 的完整流程

应用执行：

```c
int fd = open("/home/user/file.txt", O_RDONLY);
```

### 8.1 Runtime 取得当前 Namespace

进程启动时已经获得：

```text
vfs_namespace_cap
root_directory_cap
cwd_directory_cap
```

### 8.2 发送 OPENAT 请求

```text
OPENAT {
    namespace = vfs_namespace_cap
    base_directory = root_directory_cap
    path = "/home/user/file.txt"
    flags = READ_ONLY
}
```

短路径可以放入 inline message，长路径可以通过 memory object slice 传递。

### 8.3 VFS 解析 Mount

假设 mount table 为：

```text
/       -> initfs service
/home   -> ext2 filesystem service
/dev    -> devfs service
/proc   -> procfs service
```

VFS 解析到 `/home` 后，把剩余路径交给 ext2 service：

```text
LOOKUP_OPEN {
    filesystem_root_cap
    relative_path = "user/file.txt"
    flags = READ_ONLY
}
```

### 8.4 返回 Open Object Capability

filesystem service 创建 open-file/session object，并返回：

```text
file capability
rights = READ | STAT | SEEK
```

### 8.5 Runtime 分配 FD

```text
fd 3 -> file capability
```

应用看到传统整数 `fd`，但真正权限由 capability 表达。

## 9. 后续 Read 不经过中央 VFS

应用执行：

```c
read(fd, buffer, size);
```

runtime 查本地 fd table：

```text
fd 3 -> ext2 open-file capability
```

随后直接请求 filesystem service：

```text
application
  -> filesystem service
  -> block volume service
  -> AHCI/NVMe service
```

VFS 通常只参与：

- path resolution
- open/create
- mount routing
- rename/link/unlink
- namespace operation

它不参与已打开文件的每次数据读写。

优点：

- 减少一次或多次 IPC 转发
- VFS 不成为系统 I/O 中心瓶颈
- VFS 崩溃时已打开对象仍可能继续工作
- 后端服务可以维护自己的 session 状态

## 10. File Descriptor 与 Capability

推荐关系：

```text
capability
  内核授权对象

file descriptor
  用户 runtime 对 capability 的便捷编号
```

示例：

```c
typedef struct fd_entry {
    cap_handle_t capability;
    uint32_t interface_type;
    uint32_t flags;
} fd_entry_t;
```

一个进程的 fd table 可能是：

```text
0 -> terminal input capability
1 -> terminal output capability
2 -> terminal output capability
3 -> filesystem file capability
4 -> queue send capability
5 -> network socket capability
6 -> timer capability
```

### 10.1 推荐由用户 Runtime 维护 FD Table

优点：

- fd lookup 是进程本地操作
- VFS 不维护每个 process 的全部 fd
- `read()` 不需要先请求 VFS 查 fd
- `dup()` 可转化为 capability duplicate
- `close()` 可转化为 capability close
- file、socket、pipe、queue、event 可以共享 fd 风格 API

### 10.2 不推荐中央 VFS 代理所有 FD 操作

若每次 `read(fd)` 都先发送到 VFS：

- VFS 成为性能瓶颈
- VFS 崩溃会中断全部 I/O
- 每次操作额外增加 IPC
- 所有服务都被迫依赖 VFS

因此不把 VFS 设计成全系统 fd server。

## 11. File-like 接口与 Typed Protocol

简单对象可以实现通用操作：

```text
READ
WRITE
SEEK
STAT
POLL
CLOSE
```

适合：

- regular file
- byte stream
- pipe
- terminal
- 简单字符设备
- queue

复杂服务应使用版本化 typed protocol：

```text
GPU_CREATE_CONTEXT
GPU_MAP_BUFFER
GPU_SUBMIT_COMMAND

BLOCK_READ
BLOCK_WRITE
BLOCK_FLUSH

NET_BIND
NET_CONNECT
NET_SEND
```

不建议把所有复杂操作塞入无限扩张的 `ioctl()` 编号空间。

fd 仍然可以表示复杂对象，但 runtime 根据 interface type 使用对应协议。

## 12. Queue 通过 VFS 暴露

queue/endpoint 可以通过 `ipcfs` 获得稳定名字，但路径不是 queue 的唯一存在形式。

### 12.1 创建匿名 Endpoint

```text
endpoint_create()
  -> receive capability
  -> send capability
```

server 保留：

```text
RECEIVE | SEND | ADMIN
```

### 12.2 发布 Send Capability

```text
ipcfs_publish {
    path = "/ipc/logger"
    capability = send_cap
    delegated_rights = SEND
}
```

### 12.3 Client Open

```c
int fd = open("/ipc/logger", O_WRONLY);
```

流程：

```text
client
  -> VFS OPENAT
  -> ipcfs lookup
  -> returns SEND-only endpoint capability
```

### 12.4 后续 Write

```c
write(fd, message, size);
```

runtime 转换为：

```text
endpoint_send(send_cap, message)
```

### 12.5 Server Receive

```text
waitset receives endpoint readable
  -> endpoint_receive(receive_cap)
```

client 知道路径，但只得到 SEND 权限，不能读取 server queue。

## 13. Queue 的 Read/Write 语义

如果 queue 作为 fd 暴露，可以定义：

```text
write(fd)
  -> send one message

read(fd)
  -> receive one message

POLLIN
  -> at least one message available

POLLOUT
  -> queue has admission capacity/credit

POLLHUP
  -> peer or receive endpoint closed
```

但底层仍是 typed message endpoint。`read/write` 只是 libc/runtime 兼容封装。

对于带 capability attachment、memory slice 或 reply capability 的高级消息，应提供显式 IPC API，而不是强行压缩成纯字节流。

## 14. 匿名对象与命名对象

很多 kernel object 不需要 VFS 路径：

- anonymous endpoint
- completion queue
- waitset
- temporary reply capability
- memory object
- thread/process capability
- DMA object
- IRQ capability

它们通过以下方式传播：

- syscall 创建
- process bootstrap
- IPC capability transfer
- service connect 返回
- driver manager 授权

适合通过 VFS 命名的对象：

- `/dev/console`
- `/dev/disk0`
- `/run/service.sock`
- `/ipc/logger`
- `/proc/123`
- `/sys/devices/...`

原则：

> kobject/capability 是基础；VFS node 是可选名字和 lookup adapter。

不要求所有 kobject 都是 inode。

## 15. Devfs 示例

### 15.1 Driver 发布服务

AHCI driver 发布：

```text
interface = block.device
properties:
    device_id = pci:0000:00:1f.2/port0
    capacity = 528482304
    sector_size = 512
    model = QEMU HARDDISK
listener = block service capability
```

### 15.2 Devfs 监听 Registry

```text
WATCH interface = block.device
```

收到新实例后建立：

```text
/dev/disk0
/dev/disk/by-id/QEMU_HARDDISK_QM00001
```

这些 node 保存连接目标、属性和 policy，不包含内核设备指针。

### 15.3 Application Open

```c
int fd = open("/dev/disk0", O_RDONLY);
```

流程：

```text
application
  -> VFS
  -> devfs
  -> block service connect
  <- block session capability
```

后续 block read 直接请求 block service。

## 16. Procfs 与 Sysfs

### 16.1 Procfs

procfs 可以由 process manager 提供：

```text
/proc/self
/proc/123/status
/proc/123/maps
/proc/123/threads
```

读取这些 node 实际上是 process manager 查询和格式化结果。

路径可见不代表可读取其他 process 信息，仍需权限检查。

### 16.2 Sysfs

sysfs 可以由 device manager 提供：

```text
/sys/devices/pci/0000:00:1f.2
/sys/devices/pci/0000:00:1f.2/state
/sys/devices/pci/0000:00:1f.2/driver
/sys/services/block.device
```

写入管理节点可以转换为 typed management request：

```text
echo reset > control
  -> device manager DEVICE_RESET request
```

底层权限仍来自 device management capability，不是文件系统路径本身。

## 17. Socket 与本地服务

socket 可以表现为 fd，但不一定需要 VFS path。

```c
int fd = socket(AF_INET, SOCK_STREAM, 0);
```

runtime 向 network service 创建 socket session，得到 capability，并放入 fd table。

本地命名服务可以通过：

```text
/run/my-service.sock
```

该路径最终解析到 listener endpoint 或 session factory capability。

因此：

- socket 可使用 fd API
- 本地 socket 可选使用 VFS 命名
- 网络协议实现仍属于 network service
- VFS 不代理网络数据流

## 18. Poll、Select 与 Epoll

用户层 file-like API 可以统一：

- file
- socket
- pipe
- queue
- event
- timer
- completion queue
- device session

底层使用 waitset，而不是 VFS 主动轮询每个后端。

```text
poll(fds, count, timeout)
  -> fd lookup
  -> attach object readiness to waitset
  -> waitset_wait(deadline)
  -> translate events back to fd events
```

统一 readiness：

```text
READABLE
WRITABLE
HANGUP
ERROR
PEER_CLOSED
```

示例映射：

```text
regular file        data/cache ready or operation accepted
queue               message available / queue capacity
socket              RX available / TX credit / disconnected
timer               expired
completion queue    completion available
IRQ                 pending
```

`epoll` 风格持久注册可以直接映射为长期 waitset registration。

## 19. Mount Namespace

每个 process 可以持有独立 VFS namespace capability：

```text
namespace
  root
  cwd
  mount table
  visible pseudo filesystems
```

普通应用可能看到：

```text
/
/home
/tmp
/dev/null
/dev/console
```

但看不到：

```text
raw PCI devices
driver management endpoints
kernel-internal diagnostics
unassigned block devices
```

driver process 可以只获得：

```text
/log
/config
/services
```

以及通过 bootstrap 直接传入的 device/resource capability。

VFS namespace 本身因此也是隔离和 sandbox policy 的一部分。

## 20. VFS Service 故障

如果 VFS 是 ring 3 服务，它可能崩溃或重启。

采用 open 后直接持有后端 capability 的模型时：

- 已打开 file capability 仍指向 filesystem service。
- 已打开 socket capability 仍指向 network service。
- 已打开 queue capability 仍然有效。
- 新的 path lookup/open 暂时失败。
- mount、rename、chdir 等 namespace 操作暂时失败。

VFS 重启后：

- 从 mount manager 或持久配置恢复 mount table。
- 从 registry 重连 filesystem/devfs/procfs 服务。
- 建立新的 client namespace session。
- 不透明接管旧 VFS session。

这种控制平面/数据平面分离可以降低 VFS 单点故障影响。

## 21. Filesystem Service 与 VFS

VFS 不需要理解 ext2、FAT、tmpfs 等内部格式。

filesystem service 可以提供统一 namespace protocol：

```text
LOOKUP
OPEN
CREATE
READDIR
UNLINK
RENAME
LINK
SYMLINK
STAT
```

open 后返回 filesystem 自己拥有的 file/directory session capability。

VFS 主要负责跨 mount point 和全局 path 语义；filesystem service 负责 mount 内部 inode/directory 语义。

## 22. 完整文件读取示例

```text
Process bootstrap:
  vfs_namespace_cap
  cwd_cap
  root_cap
  default_completion_queue_cap

open("/home/a.txt"):
  libc -> VFS OPENAT(root_cap, "/home/a.txt")
  VFS -> mount table says /home belongs to ext2 service
  VFS -> ext2 LOOKUP_OPEN("a.txt")
  ext2 -> returns open-file capability
  libc -> stores fd 3 => open-file capability

read(fd=3, buffer, 4096):
  libc -> create/reuse output memory object
  libc -> ext2 READ(file_cap, memory_slice, offset, 4096)
  ext2 -> block service READ(block_cap, memory_slice, LBA...)
  block -> AHCI service request
  AHCI -> hardware DMA
  IRQ -> AHCI completion
  completion propagates upward
  libc returns bytes read
```

VFS 只参与 path resolution 和 open，不参与后续 read 数据路径。

## 23. 完整命名 Queue 示例

```text
Server:
  endpoint_create()
    -> receive_cap, send_cap

  ipcfs_publish(
      path = "/ipc/log",
      capability = send_cap,
      delegated_rights = SEND
  )

Client:
  open("/ipc/log", O_WRONLY)
    -> VFS
    -> ipcfs
    -> SEND capability

  write(fd, message, size)
    -> endpoint_send(send_cap, message)

Server:
  waitset_wait()
    -> endpoint readable
    -> endpoint_receive(receive_cap)
```

## 24. 完整设备节点示例

```text
AHCI driver:
  publishes block.device to registry

devfs:
  watches block.device
  creates /dev/disk0

Application:
  open("/dev/disk0", O_RDONLY)
    -> VFS
    -> devfs
    -> connect block service
    -> block session capability

  read(fd, ...)
    -> direct block service request
```

`/dev/disk0` 是名字和连接入口，不是内核中的 `device_t *`。

## 25. Kobject 是否通过 VFS 暴露

可以通过 VFS 暴露部分 kobject，但推荐使用 adapter/export 模型：

```text
kobject
  -> capability with rights
  -> optional VFS publication
  -> opening path returns attenuated capability
```

不建议：

```text
all kobjects are inodes
all operations must use read/write/ioctl
```

原因：

- reply capability 没有稳定路径意义
- waitset 是进程私有组合对象
- DMA/IRQ object 不适合默认全局命名
- capability transfer 比路径查找更安全直接
- typed protocol 比通用 ioctl 更可维护

适合 VFS export 的 kobject 通常具有：

- 稳定名字需求
- 人工管理需求
- 跨进程发现需求
- file-like operation

## 26. 安全原则

- 路径可见性不能绕过 capability rights。
- VFS node 不保存可被用户伪造的内核指针。
- open 返回的 capability rights 必须经过 attenuation。
- mount service death 必须产生明确 peer-death/error。
- VFS 不相信 filesystem 返回的裸地址。
- path length、component count 和 symlink depth 必须有界。
- rename/mount 等跨服务操作需要明确事务或失败语义。
- `/proc`、`/sys` 和 `/dev` 必须执行调用方权限检查。
- 命名 queue 的 publish authority 必须受 namespace capability 控制。
- driver resource capability 不应仅因 `/dev` node 存在而直接转移给普通应用。

## 27. Backpressure

VFS 和 filesystem 协议同样需要有界资源：

- 每 session outstanding lookup/open 数量
- path inline/memory 大小
- directory enumeration buffer
- completion reservation
- per-process open capability quota
- mount service queue limit

VFS 不能因为一个客户端不断提交 path lookup 而耗尽系统 kernel object 或 message memory。

## 28. 待决定问题

以下内容可以在原型验证后确定：

- VFS path resolution 是中央服务完成还是客户端逐 component delegation
- mount table 归 VFS、mount manager 还是 namespace object 所有
- directory capability 是否直接支持相对 lookup
- filesystem open-file session 是否一 fd 一 object
- regular file read 是否始终异步
- page cache 位于 filesystem service、独立 cache service 还是可配置
- mmap file 的 pager/page-fault 协议
- POSIX credential/UID/GID 是否作为兼容层存在
- hard link、rename 的跨 mount 失败语义
- distributed service 是否需要统一到 VFS namespace
- fd table 是否完全在 libc，或由 runtime service 协助继承/传递

## 29. 推荐默认决策

除非实验结果推翻，默认采用：

1. VFS 是 ring 3 service。
2. capability 是权限和生命周期基础。
3. VFS path 是可选名字，不是权限。
4. process bootstrap 直接获得 namespace/root/cwd capability。
5. service registry 用于接口发现，VFS 用于路径发现。
6. `open()` 返回后端对象 capability。
7. 后续 I/O 直接访问后端 service，不经过中央 VFS。
8. fd table 主要由用户 runtime 维护。
9. queue、socket、event 等可表现为 fd。
10. waitset 是 poll/select/epoll 的底层机制。
11. 复杂对象使用 typed protocol，不依赖无限扩张的 ioctl。
12. 只有需要稳定名字的 kobject 才通过 VFS export。

## 30. 最终概括

Zero 的 VFS 应形成以下体验：

```text
loader starts process
  -> transfers VFS namespace/root/cwd capabilities

application opens path
  -> VFS resolves namespace and mount
  -> backend service creates/open object
  -> application receives capability
  -> runtime assigns fd

application reads/writes/polls fd
  -> runtime resolves fd to capability
  -> direct service IPC or waitset operation
```

这保留了 VFS 最重要的统一命名和 file-like 抽象，同时避免 VFS 成为所有系统 I/O 的中央瓶颈，并保持 capability 微内核架构中的权限隔离、服务分层和故障恢复能力。
