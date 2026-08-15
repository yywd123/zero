# VFS、Namespace 与 FD 默认架构

本文提炼旧 VFS 规划中适合直接采用的默认决策。

## 核心边界

状态：`CONFIRMED`

- capability是权限和生命周期基础；path只是可选名称。
- VFS是 ring 3控制平面，负责path resolution、mount、directory和namespace policy。
- `open`成功后返回backend session/object capability；后续 read/write默认直接访问backend，不经过中央VFS。
- service registry按interface/version/property发现服务；VFS按层级路径发现对象，二者不互相替代。
- fd table由用户runtime维护，是process-local整数到capability/interface metadata的映射。
- queue、socket、timer、completion等可以包装成fd，但复杂操作使用typed protocol，不依赖无限扩张的ioctl。

## 默认 Path Resolution

- 首版采用中央 VFS service解析完整path并跨mount路由，优先降低runtime和filesystem实现复杂度。
- directory capability支持相对 `openat/lookup`，减少cwd和重复全路径处理。
- path、component count、symlink depth和request size全部有界。
- 跨mount rename/hard-link稳定返回不支持/跨设备错误，不实现分布式事务。
- mount table由VFS namespace object拥有；mount manager通过namespace management capability修改。

## Bootstrap 与 Namespace

标准 process bootstrap安装：

```text
vfs namespace capability
root directory capability
cwd directory capability
stdin/stdout/stderr object capabilities
default completion/wait capability when available
```

- namespace capability决定可见mount和pseudo filesystems。
- driver process默认不看到raw device tree管理接口，只接收bootstrap resource capabilities。
- `/dev`、`/proc`、`/sys`是ring 3 adapter/service，不存kernel pointer。

## Filesystem 与 Open Object

- filesystem service负责mount内部lookup/inode/directory语义。
- VFS负责跨mount和全局path语义。
- open-file/session默认每次open独立创建，便于offset、flags、peer death和quota管理。
- regular file I/O底层以async request/completion为基础；runtime可提供同步read/write包装。
- page cache初期放在filesystem service内，避免过早拆独立cache service。
- file-backed mmap/pager为DEFERRED，等VFS/filesystem/page cache稳定后设计。

## 测试与Boot Payload

状态：`CONFIRMED; MINIMAL VERTICAL SLICE REQUIRED`

VFS和loader也负责终止测试参数进入kernel build matrix的趋势。测试迁移的最小目标不是完整POSIX filesystem，而是：

```text
read-only block/filesystem path
    -> bounded experimental boot/test manifest
    -> userspace test payload
    -> loader/supervisor spawn
```

manifest提供seed、iterations、named injection selection、suite选择和测试数据引用。它们是runtime input，不得继续通过
`OBJ_VARIANT`或C预处理宏制造新的kernel artifact。Scaffold运行矩阵绑定canonical kernel hash，同时单独绑定manifest
和userspace payload hash。

首个实现可以限制为启动所需的只读路径和有界文件读取，不提前实现完整mount、namespace或fd语义；但manifest版本、
文件长度、读取预算、payload身份和失败行为必须明确。production boot默认不能加载integration fault-injection payload
或test capability。

## FD 与继承

- fd table主要在runtime/libc中维护。
- `dup`映射为capability duplicate和runtime entry copy。
- `close`先从runtime table移除，再close capability；并发语义由runtime锁/futex管理。
- spawn时由parent/runtime显式选择要传递的fd/capabilities，不提供隐式全表继承。
- POSIX UID/GID/credential作为未来兼容层，不进入基础capability授权模型。

## 故障语义

- VFS death只影响新的path操作；已经打开的backend capabilities可继续工作。
- filesystem/backend death使对应sessions收到peer-death/error。
- VFS重启创建新namespace/session generation，不接管旧session。
- registry/devfs watch overflow触发rescan，不静默丢设备节点变化。

## Deferred

- client逐component delegation、distributed namespace、file-backed pager、POSIX credentials和跨服务事务在真实需求出现后重评。
