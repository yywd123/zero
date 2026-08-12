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

- `system_manager`（init/supervisor）、loader/spawn manager、service registry、`device_manager`、debug manager、observability service、VFS、
  block/filesystem provider和外部ABI compatibility provider都是普通 ring 3 process。
- 内核只提供 process/thread、memory、capability、IPC、wait、device resource 和安全 revoke mechanism。
- 服务名称、PID、路径和 descriptor 只用于发现；实际访问必须取得 capability/session。
- service process death 不能依赖服务主动清理；owner-bound publication、lease、device claim 和 debug authorization 由内核机制撤销。
- 内核不实现 service restart、dependency selection、driver matching、package verification和crash-loop policy；但内核仍是
  manager authority以及具体device/DMA/VT-d claim authority的唯一issuer和enforcer。

`system_manager`与Linux systemd只在职责上相似：二者都编排服务启动、依赖、重启和降级；Zero的`system_manager`是普通
Ring 3 process，依赖spawn transaction、capability、Endpoint、Registry和Waitset工作，不是kernel特殊PID 1，不实现cgroup、
Linux namespace、socket activation、journald、udev或POSIX service-unit兼容层，也不代理所有服务数据面。

长期服务分类固定为：

```text
system_manager       系统服务生命周期、依赖、restart和degraded mode
module_manager       system component验证、依赖、版本和启用策略
firmware_service     ACPI/DT等firmware解释、事件和provider attachment publication
device_manager       driver验证、匹配、claim和driver lifecycle
registry              service discovery、publication和generation
provider              block/filesystem等具体数据服务
vfs                   namespace、mount、path和open控制平面
observability         事件、日志、receipt和诊断数据收集
ordinary application  普通用户程序
```

`module_manager`负责受系统信任的system component，而不是通用应用包管理。它统一处理component manifest、签名/key domain、
generation、依赖解析、启用策略和module set选择；其内部可以包含`ver_controller`，负责staging、current/previous generation、
原子激活、回滚和anti-rollback状态。`module_manager`不直接持有硬件authority，driver的设备匹配和claim仍由`device_manager`完成。

`observability service`负责日志、事件、receipt、metrics和crash evidence收集，不决定restart、不持有driver authority，也不能
阻塞kernel fault path。它只取得attenuated kernel-log-read capability，按sequence读取kernel diagnostic ring；普通用户态日志
通过IPC直接进入该服务。串口发布依赖用户态UART driver发布的serial service，并由配置选择COM1、其他UART、file、network或无
发布后端。内核不为observability保留普通console或UART ownership。`module_manager`和observability在出现独立权限、生命周期或
故障隔离需求前，可以先作为受限模块或普通service实现，不预先扩大manager数量。普通应用包不自动进入system module namespace，
除非被明确纳入system component policy。

`firmware_service`是独立受root policy认证的system component，不并入`device_manager`。完整uACPI/AML、
namespace、GPE/Notify worker和firmware语义事件在该服务运行；kernel只提供immutable table snapshots、
boot-critical typed facts、scoped OpRegion broker、SCI/interrupt-event和最终power transition authority。
Firmware service可以提出device graph attachment、relation和resource candidate，但不能自报裸physical、PIO、
GSI、PCI config或DMA authority。其死亡使SCI/GPE source保持masked并停止新firmware publication；是否restart、
degraded或reboot由`system_manager` policy决定。

## 命名约定

正式概念使用完整名称；代码、目录和内部symbol可以只缩写领域词，职责词保持完整。约定如下：

```text
module_manager       -> mod_manager
system_manager       -> sys_manager
device_manager       -> dev_manager
version_controller   -> ver_controller
service_registry     -> svc_registry
block_provider       -> blk_provider
filesystem_provider  -> fs_provider
```

不把`manager`、`provider`、`controller`或`registry`进一步压缩为`mgr`、`prov`、`ctl`或`reg`。`trusted_components`原则上
保持完整；需要代码短名时最多使用`trusted_comps`。缩写不得改变正式概念的职责边界，也不得因为缩写引入同名硬件或协议歧义。

## Service Record与生命周期

所有长期service、driver和provider共享最小lifecycle envelope，只绑定service identity、process/domain identity、
generation、dependency references和current state。Manager authority identity、payload identity、selected profile、
claim/session handles、publication lease、restart policy、cleanup debt及service-specific状态属于typed extension或
owner-local record，不能强迫普通service、driver、VFS和provider进入大而全的公共framework。

共享envelope用于统一terminal state和generation，不要求所有service复制同一业务状态机。只有两个行为不同的真实
consumer证明字段具有相同authority、lifetime和failure语义后，字段才可提升为公共部分。

通用状态为：

```text
DISCOVERED -> PREPARING -> STARTING -> READY -> PUBLISHED
                              \-> FAILED
PUBLISHED -> STOPPING -> REVOKED/DEAD
```

`READY`只表示服务内部完成初始化；`PUBLISHED`后才允许Registry发现。死亡、撤销或manager authority失效后，旧session不能
静默接管，新实例必须使用新的generation并重新完成依赖和authority验证。

权限层次固定为：

```text
system_manager -> device_manager/service lifecycle authority
device_manager -> driver claim requests
kernel         -> actual capability/resource issuer and revoke enforcer
```

manager不能凭自身policy铸造硬件权限；driver、provider和普通service都必须通过kernel的device-graph generation、resource
policy、resource bound和claim generation检查。manager负责控制面，provider和filesystem负责数据面；成功取得session后client直连数据面，不经
`system_manager`、`device_manager`或VFS逐请求代理。

这里的kernel `resource policy`仅指不可绕过的graph facts、ownership/isolation、range、generation和revoke safety
constraints，不包括driver选择、profile匹配、restart、publication或用户可见resource preference。后续文档统一使用
`kernel-enforced safety constraints`，避免策略回流ring 0。

Manager名称描述逻辑role，不默认表示全系统唯一、不可替代的process。Root policy可以为不同隔离域授予不同manager
authority；kernel canonical facts不依赖任一manager实例存活，manager death只撤销其scan/propose/claim authority及
owner-bound资源。

所有异步service机制在进入implementation contract前必须声明bounded resource budget：最大worker数、pending
transaction数、queue/attachment bytes、cleanup debt、restart attempts、ownership/account domain、耗尽时的
backpressure/reject/degraded行为。该要求覆盖firmware GPE/Notify worker、Registry watch/request transaction、
Call completion、driver/provider restart和service-local cleanup；不得用无界thread、busy poll或隐式kernel worker
绕过预算。

## 初始部署形态

状态：`CONFIRMED`

为了降低单人开发和bootstrapping难度，过渡期允许以下职责作为一个可信init binary内的模块运行；长期目标是按下列边界拆为
独立userspace process，协议和capability边界不因过渡期合并而消失：

```text
init
    supervisor
    loader/spawn manager
    service registry
    device_manager
```

协议和capability边界仍按独立服务设计，稳定后可以拆成多个process，而不修改内核ABI。`system_manager`负责系统服务依赖、
restart和degraded mode；`device_manager`负责driver验证、匹配、claim编排和READY，不负责普通service策略。

debug manager 只在 debug boot mode 启动并单独接收 `DEBUG_ROOT`。observability service 可以独立启动；其死亡不得阻塞 kernel logging。

## 启动顺序

```text
kernel initializes CPU/memory/interrupt and activates VT-d deny-all
    -> starts scheduler only after isolation foundation is ready
    -> constructs init process
    -> installs minimal bootstrap capabilities
    -> starts init first thread

init
    -> starts registry module/service
    -> starts loader/spawn path
    -> starts firmware_service with immutable firmware snapshots and attenuated controller authority
    -> waits for required firmware graph generation and boot-critical reconciliation
    -> starts device_manager
    -> starts configured UART driver and publishes serial service
    -> starts observability service with attenuated kernel-log-read capability
    -> starts block/filesystem providers after device sessions are READY
    -> starts debug manager when DEBUG_ROOT exists
    -> starts terminal/filesystem/VFS services
    -> starts ordinary services/applications
```

- dependency 使用显式 session capability 和 ready event，不使用固定 sleep 猜测服务启动完成。
- init只获得boot root policy明确派生的、逐项可审计的bootstrap capabilities；不定义可携带任意创建/硬件权力的
  general-purpose root domain，也不会因为普通 boot 自动获得`DEBUG_ROOT`。
- bootstrap capabilities应尽早派生最小权限并关闭不再需要的临时entry；签名、manager identity或boot来源不能单独
  产生硬件authority。
- 启动期bundle加载与运行期手动加载必须进入同一manager验证和claim路径；不得用ESP路径或boot来源绕过package、driver或profile policy。
- observability service或UART driver死亡时，kernel继续写bounded ring；服务重启后通过sequence
  gap/overwrite信息恢复，不能要求kernel等待publisher。
- ACPI runtime GPE在firmware worker、SCI exact ACK/drain、EC/controller dependencies和service death policy
  全部ready前保持disabled；`uacpi_finalize_gpe_initialization()`不能作为namespace load的默认副作用提前调用。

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
- 未来非native ABI process只能在首次启动前由loader/supervisor通过受限spawn authority绑定opaque ABI
  identity和ABI-server authorization lease；该authority仅作用于本次构造的child，不能attach任意既有process。
  native control path和hostcall是否需要独立kernel mechanism另行contract review。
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

Registry policy边界固定为：

| 决策 | Owner |
|---|---|
| name/interface/generation与namespace visibility | registry |
| system component admission与启用 | module/system manager |
| driver matching与claim request | device manager |
| provider是否接受session及session-specific attenuation | provider/owning manager |
| capability operation、rights和resource safety | kernel |

Registry只能返回provider或授权manager已提供、且可进一步attenuate的connect authority；它不能凭名称、property或
自身policy铸造新硬件authority、扩大capability rights或成为第二个system admission root。Registry denial只表示当前
namespace不可发现/不可连接，不改变kernel object或provider authority事实。

## Supervisor 与 Restart

状态：`CONFIRMED`

- supervisor 持有 process wait/inspect/terminate authority，并依据 exit record决定 restart。
- restart 创建新 process、新 publication generation 和新 sessions，不继承旧 authority。
- crash loop 使用 bounded restart budget和 exponential backoff；超限进入 FAILED/degraded状态并记录。
- graceful shutdown通过服务协议请求并给出 absolute deadline；超时后 supervisor 使用 kernel terminate。
- registry/loader/device manager 等 critical component失败时，由 init 决定 restart或 degraded mode，内核不硬编码策略。
- 当前supervisor runtime以nonblocking `PROCESS_WAIT` poll推进lifecycle；terminate、provider-dead、unenroll
  和handle close失败进入有界可重试cleanup debt，不撤销已经确认的publish/connect状态。
- 当前production已接入基础waitset event loop；Device IRQ和未来`INTERRUPT_EVENT`仍未成为waitset source。
  增加firmware/driver并发事件前必须先完成通用interrupt-event adapter、overflow和ACK/rearm Gate，不能用
  无界thread、busy poll或每event capability替代。

## Driver Manager

状态：`CONFIRMED`

```text
read graph Catalog projection with source generation
    -> userspace matches signed driver policy
    -> build bounded claim request
    -> kernel validates graph facts, generation and safety group
    -> create driver process and install typed resource authority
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
