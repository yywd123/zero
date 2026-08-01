# Init、Service Registry 与系统服务

本文记录 ring 3 系统服务的启动、发现、监督、重启和 driver bootstrap 默认架构。

## 服务边界

状态：`CONFIRMED`

历史实现状态：Phase 4.1 clean commit `3fd9aca32dc7d19fbc4c8654fce2c9d959df52f2`及对应milestone曾在
production init内运行共享native image/spawn、registry actor和supervisor runtime，完成provider/client
publish/connect、provider death、generation 2 restart闭环。Active Native Image、Registry actor/runtime和
Spawn接口现均为experimental epoch 1；`Wire V1`只标识Registry/Native Image serialized byte format，不是
native API promotion。
device/debug/observability/VFS等后续服务仍未因此变成已运行服务；`CONFIRMED`表示责任边界已确认。

- init、loader/spawn manager、service registry、device manager、driver manager、debug manager、observability service、VFS 和外部ABI compatibility provider 都是普通 ring 3 process。
- 内核只提供 process/thread、memory、capability、IPC、wait、device resource 和安全 revoke mechanism。
- 服务名称、PID、路径和 descriptor 只用于发现；实际访问必须取得 capability/session。
- service process death 不能依赖服务主动清理；owner-bound publication、lease、device claim 和 debug authorization 由内核机制撤销。
- 内核不实现 service restart、dependency selection、driver matching 和 crash-loop policy。

## 初始部署形态

状态：`CONFIRMED`

为了降低单人开发和 bootstrapping 难度，首版允许以下职责作为一个可信 init binary 内的模块运行：

```text
init
    supervisor
    loader/spawn manager
    service registry
    early device/driver manager
```

协议和 capability 边界仍按独立服务设计，稳定后可以拆成多个 process，而不修改内核 ABI。

debug manager 只在 debug boot mode 启动并单独接收 `DEBUG_ROOT`。observability service 可以独立启动；其死亡不得阻塞 kernel logging。

## 启动顺序

```text
kernel initializes CPU/memory/interrupt/scheduler
    -> constructs init process
    -> installs minimal bootstrap capabilities
    -> starts init first thread

init
    -> starts registry module/service
    -> starts loader/spawn path
    -> starts observability service
    -> starts device manager
    -> starts debug manager when DEBUG_ROOT exists
    -> starts console/filesystem/VFS services
    -> starts ordinary services/applications
```

- dependency 使用显式 session capability 和 ready event，不使用固定 sleep 猜测服务启动完成。
- init 获得启动系统所需 root authorities，但不会因为普通 boot 自动获得 `DEBUG_ROOT`。
- root authorities 应尽早派生最小权限并关闭不再需要的临时全权 entry。

## Spawn/Loader Transaction

状态：`CONFIRMED`

标准 spawn 由 ring 3 loader组合已确认的内核机制：

```text
process_create
    -> memory_create/commit
    -> map image/stack/bootstrap
    -> relocate under RW+NX
    -> final protect + executable seal
    -> install process-self/thread-self/service capabilities
    -> configure initial thread context and FS base
    -> thread_start as the single commit point
```

- start 前任一步失败必须回滚未运行 process。
- `thread_start` 成功后不承诺透明回滚；失败处理是 terminate 新 process。
- argv、environment、service handles 和 runtime metadata 使用 versioned bootstrap descriptor，不固化到内核 spawn syscall。
- Historical Phase 4 V1新增resource-domain/process-wait、clock syscall 38和当时的process inspect接口；
  精确历史边界见`doc/abi/checkpoints/phase4-v1.md`。Active construction/wait已迁入experimental epoch 1，
  Native Image/Spawn也未promotion。Phase 4.1 production init和integration复用freestanding runtime、受限
  native image loader及`spawn_transaction`这一实现事实仍成立。
- caller 默认得到 process wait/inspect capability；是否得到 terminate/debug authority由 spawn policy决定。
- 未来非native ABI process只能在首次启动前由loader/supervisor通过受限spawn authority绑定ABI
  identity、ABI-server authorization lease和内核可验证的native hostcall class；该authority仅作用于
  本次构造的child，不能attach任意既有process。精确descriptor字段等interception实现阶段再review。
- loader依据版本化personality选择Linux/Windows runtime、ABI server、prefix和service namespace；
  compatibility provider是可选package，不进入init或内核的固定trusted computing base，详见
  `compatibility.md`和`distribution.md`。

## Service Registry

状态：`CONFIRMED`

- provider 使用 publication lease 发布 listener/session-factory capability、interface identity、version 和 bounded properties。
- client 按名称/interface发现，registry执行 caller policy 后返回 attenuated connect/session capability。
- 知道名称不等于有权 connect。
- provider death自动撤销publication；Registry Wire V1 provider通过显式`UNPUBLISH`释放publication lease，
  普通capability close不改变endpoint语义。未来close-detectable lease若有需要使用独立object设计。
- 同名服务重启产生新 generation；旧 session 不得静默指向新实例。
- watch 使用 bounded event queue；overflow 必须发送 OVERFLOW，要求 client rescan。
- Registry Wire V1名称使用受限ASCII hierarchical names；UTF-8 normalization和复杂查询以后扩展。
- Registry Wire V1消息只使用bounded inline control record，不增加endpoint attachment类型；capability
  交付使用已有construction期跨表derive/move，publication lease由owner-bound endpoint表达。
- Phase 4.1 production registry为每个enrollment建立request/reply两个单向endpoint；request只传
  descriptor token，actor把预安装只读slice映射成私有descriptor snapshot后dispatch。production闭环已
  验证publish/connect、provider death withdrawal、restart generation 2和旧session不重定向。
- watch/overflow/rescan core、host worker transaction和immutable result-slice已完成；当前production ready
  smoke没有实际发送`WATCH_CREATE`/`RESCAN`，不能写成production watch/rescan端到端已跑。

## Supervisor 与 Restart

状态：`CONFIRMED`

- supervisor 持有 process wait/inspect/terminate authority，并依据 exit record决定 restart。
- restart 创建新 process、新 publication generation 和新 sessions，不继承旧 authority。
- crash loop 使用 bounded restart budget和 exponential backoff；超限进入 FAILED/degraded状态并记录。
- graceful shutdown通过服务协议请求并给出 absolute deadline；超时后 supervisor 使用 kernel terminate。
- registry/loader/device manager 等 critical component失败时，由 init 决定 restart或 degraded mode，内核不硬编码策略。
- 当前supervisor runtime以nonblocking `PROCESS_WAIT` poll推进lifecycle；terminate、provider-dead、unenroll
  和handle close失败进入有界可重试cleanup debt，不撤销已经确认的publish/connect状态。
- 当前无waitset，production ready前采用固定同步调度，runtime poll和worker容量固定有界。增加并发
  enrollment、watch或lease multiplex前必须先完成Phase 6 waitset gate，不能用无界thread或busy poll替代。

## Driver Manager

状态：`CONFIRMED`

```text
read device snapshot/mirror
    -> match driver manifest
    -> query minimum safe claim group proposal
    -> explicitly accept token/generation
    -> create driver process
    -> install aggregate claim + minimum resource capabilities
    -> start driver
    -> wait for driver ready/publication
```

- driver death立即触发 kernel group quiesce/revoke，之后 manager决定 restart。
- `TRUSTED_UNISOLATED` no-IOMMU group默认不分配给普通不可信 driver，并在 UI/audit中明确标记。
- shared controller默认由专用代理 service拥有，避免把全局 controller authority分散到多个 driver。

## 实现不变量

- service policy不能成为绕过 capability/resource validation的第二授权系统。
- provider restart不接管旧 session。
- publication/connect/watch资源必须有界。
- init模块合并只是部署选择，不允许通过进程内裸指针形成未来无法拆分的公共协议。
- bootstrap root authority、publication lease和driver claim都必须可审计和撤销。

## Deferred

- 多 init/service namespace、分布式 registry和持久服务配置等真实需求出现后再设计。
- init各模块何时拆 process由故障隔离收益和协议稳定性决定，不为形式纯粹提前拆分。
