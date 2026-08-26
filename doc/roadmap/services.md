# Init、Service Registry 与系统服务

本文记录 ring 3 系统服务的启动、发现、监督、重启和 driver bootstrap 默认架构。

KARCH-004同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-007同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-008同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-009同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-010同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-011同步修订状态：`CONFIRMED; EFFECTIVE`

生效边界：KARCH-004/007/008/009/010已确认服务、Registry和监督规则继续有效；“KARCH-011 Registry与服务协议演进同步规则”已经
原子采用。精确采用/取代集合见`doc/architecture/kernel-architecture.md`第11节矩阵。

## 服务边界

状态：`CONFIRMED`

当前已运行服务和实现边界见`doc/status/current.md`。`CONFIRMED`只表示本节责任边界已确认，不表示所有列出的service已经实现、
建立稳定分叉或形成硬件发布。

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
module_manager       已验证system component选择、依赖编排、版本和启用策略
firmware_service     ACPI/DT等firmware解释、事件和provider attachment publication
device_manager       已验证driver选择、匹配、claim和driver lifecycle
registry              service discovery、publication和generation
provider              block/filesystem等具体数据服务
vfs                   namespace、mount、path和open控制平面
observability         事件、日志、receipt和诊断数据收集
ordinary application  普通用户程序
```

`module_manager`负责从内核签发的已验证启动授权中选择system component，并在验证器给出的dependency/configuration result上编排版本、启用与
恢复策略，而不是通用应用包管理。首验证器只验证并请求授权，不自行签发。
Signature、key domain、generation floor及candidate真实性由受权验证器解释；manager不得成为第二信任根。其内部可以包含负责staging、
current/previous generation、atomic activation和rollback policy的`ver_controller`，但anti-rollback事实仍来自认证policy owner。
`module_manager`不直接持有hardware authority，driver匹配和claim仍由`device_manager`完成。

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

## Service组合投影与生命周期

不存在统一Service state或service generation。诊断、UI或manager可以组合只读projection，但每个字段必须携带或继承自己的canonical owner、
issuer和incarnation：

```text
desired lifecycle / Deployment       -> Supervisor
process exit                          -> kernel Process domain
provider READY/FAILED                 -> Provider protocol owner
Registry visibility / Publication     -> Registry namespace domain
client/server terminal                -> Session protocol owner
claim/effect/resource disposition     -> corresponding kernel/device owner
```

`DISCOVERED/PREPARING/STARTING/READY/PUBLISHED/STOPPING`只能作为非权威展示或Deployment plan phase，不能统一重解释上述事实或创建第二状态机。
Provider READY incarnation、Publication incarnation和Session incarnation即使数值相同也不得比较或继承。重启必须分别创建新Deployment、Process、
Provider READY、Publication及Session实例；旧session按自己的terminal contract关闭，不被新实例静默接管。

权限层次固定为：

```text
system_manager -> device_manager/service lifecycle authority
device_manager -> driver claim requests
kernel         -> actual capability/resource issuer and revoke enforcer
```

manager不能凭自身policy铸造硬件权限；driver、provider和普通service都必须通过kernel验证精确operational-graph source/entity
incarnation、bounded resource/relation dependency或owner-issued validation token、resource bound和claim/effect incarnation。
manager负责控制面，provider和filesystem负责数据面；成功取得session后client直连数据面，不经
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

KARCH-012同步规则：`CONFIRMED; EFFECTIVE SINCE 2026-08-26 KARCH-012 FINAL CONFIRMATION`。Production与测试均把`init`/`system_manager`、Registry、
Supervisor、driver/provider和test dispatcher作为Root Bundle中的userspace component；它们不得embedded进Kernel或反向成为Kernel build/link输入。
Root Bundle只统一封装、transport和首验证器后launch路径，不统一production/test authority或artifact identity。
按KARCH-012，首验证器固定映像可以包含由已认证launch description精确绑定的small、typed、bounded bootstrap loader surface；这取代
下文“不得链接loader”的KARCH-007部署选择，但仍禁止普通loader、Registry、Supervisor、manager、driver或provider进入首映像。确认后的启动顺序
为：验证member后由该固定surface构造并seal首批最终映像，验证器再请求绑定source member/最终映像的Kernel授权，最后授权consumer向精确target
process消费授权。普通后继loader必须先取得自身authorization，不能参与首次自举；固定surface不解释dependency、mode、capability或service policy。
首验证器与该surface可以同进程或由外层固定描述拆分，拆分进程也必须由该description预先授权。下文当前启动顺序中的简写由该顺序取代。

首个可执行映像只包含首验证器及其固定launch surface，不得链接Registry、loader/supervisor、firmware/device manager、driver或storage
provider代码。首验证器完成candidate verification并取得已验证启动授权后，后继system component可以按故障域和部署需求暂时合并为一个
普通userspace process，但每项code range仍须来自授权绑定的sealed executable image，协议和capability边界不因合并而消失：

```text
post-verification system process
    supervisor
    loader/spawn manager
    service registry
    device_manager
```

该合并不属于kernel引导执行闭包。协议和capability边界仍按独立服务设计，稳定后可以拆成多个process，而不修改内核ABI。
`system_manager`只在已验证dependency result上决定service启动顺序、restart和degraded mode；`device_manager`负责选择已验证driver、匹配、
claim编排和READY，不负责签名解释或普通service策略。

debug manager 只在 debug boot mode 启动并单独接收 `DEBUG_ROOT`。observability service 可以独立启动；其死亡不得阻塞 kernel logging。

## 启动顺序

```text
kernel initializes CPU/memory/interrupt and activates VT-d deny-all
    -> starts scheduler only after isolation foundation is ready
    -> constructs first-verifier process from fixed launch description
    -> installs enumerated minimal verifier capabilities and sealed candidate views
    -> starts first-verifier thread

first verifier
    -> validates candidate envelope/member/signature/key domain/generation/dependency/configuration
    -> requests kernel-issued verified launch authorizations
    -> starts authorized system_manager/loader path

authorized system_manager
    -> starts registry module/service from verified authorization
    -> starts firmware_service with immutable firmware snapshots and attenuated controller authority
    -> waits for required reconciliation-domain snapshot/barrier and boot-critical reconciliation
    -> starts device_manager
    -> starts configured UART driver and publishes serial service
    -> starts observability service with attenuated kernel-log-read capability
    -> starts block/filesystem providers after device sessions are READY
    -> starts debug manager when DEBUG_ROOT exists
    -> starts terminal/filesystem/VFS services
    -> starts ordinary services/applications
```

- Manager只在verifier-authenticated candidate集合及已验证dependency/configuration result上执行选择、启动顺序和恢复策略，不解析raw
  member dependency、profile或configuration字段。Dependency readiness使用显式session capability和ready event，不使用fixed sleep。
- 首验证器只获得boot root policy明确派生的、逐项可审计的bootstrap capabilities；不定义可携带任意创建/硬件权力的
  general-purpose root domain，也不会因为普通 boot 自动获得`DEBUG_ROOT`。
- bootstrap capabilities应尽早派生最小权限并关闭不再需要的临时entry；签名、manager identity或boot来源不能单独
  产生硬件authority。
- 启动期与运行期candidate必须进入同一受权验证接口，再由manager消费已验证启动授权并进入claim路径；不得用ESP路径或boot来源绕过
  package、driver或profile policy。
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
- Historical Phase 4 V1的精确边界见`doc/abi/checkpoints/phase4-v1.md`；当前接口身份和实现状态分别由ABI与status文档维护。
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
- 同名service重启产生新Deployment、Process和Provider READY incarnation；Registry重新发布使用新Publication incarnation，client连接产生新
  Session incarnation。旧Session不得静默指向新实例。
- watch 使用 bounded event queue；overflow 必须发送 OVERFLOW，要求 client rescan。
- Registry Wire V1名称使用受限ASCII hierarchical names；UTF-8 normalization和复杂查询以后扩展。
- Registry Wire V1消息只使用bounded inline control record，不增加endpoint attachment类型；capability
  交付使用已有construction期跨表derive/move，publication lease由owner-bound endpoint表达。
- 当前Registry实现与production验证缺口见`doc/status/current.md`；历史Phase 4证据见对应ABI checkpoint。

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
- Device IRQ和未来`INTERRUPT_EVENT`成为waitset source前，必须完成通用interrupt-event adapter、overflow和ACK/rearm Gate，不能用
  无界thread、busy poll或每event capability替代。

## Driver Manager

状态：`CONFIRMED`

```text
read graph Catalog projection with operational-graph source identity/incarnation and snapshot anchor
    -> select verifier-authenticated driver candidate and policy result
    -> consume verified launch authorization bound to exact bytes/dependency/configuration result
    -> build bounded claim request with exact dependencies or owner-issued validation token
    -> kernel validates graph source/entity/resource/relation incarnations and safety group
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

## KARCH-004服务事实同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- KARCH-004最终确认时，取代上文由单一Service Record统一裁决identity、generation和current state的规则。Record只能作为投影；
  每个字段携带或继承自己的规范所有者、issuer和incarnation，组合workflow不成为第二规范状态机。
- Supervisor拥有期望生命周期/Deployment，Provider拥有精确READY/FAILED，Registry namespace domain拥有Publication/可见性，内核
  Process域拥有退出记录，Session协议所有者拥有Session终态。不同事实的incarnation不能仅因数值相同而互换。

## KARCH-007可信启动与管理同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- 首验证器解释component/driver信任策略并请求内核签发不可扩权启动授权；manager只在已验证candidate和dependency/configuration result上
  处理版本选择、匹配、启动顺序、启用和恢复策略。
- 首验证器负责丰富信任判断并请求内核签发不可扩权的已验证启动授权；`module_manager`负责选择已验证系统构件，`device_manager`
  负责选择已验证驱动，二者不再各自成为签名/世代策略的独立准入根。
- 首线程提交前的闭包只包含首验证器及其固定启动描述、根策略描述、候选只读视图和枚举能力。Registry、firmware/device manager、
  普通服务、驱动和storage依赖均在交接后按KARCH-009服务协议启动。
- 根验证器/管理器自动恢复需要故障前委托给独立故障域的受限监督者。若init模块合并在一个进程且无外部恢复主体，根进程死亡后
  自动恢复不受支持，系统进入安全不可用或终态。
- 管理器替换必须原子关闭旧管理租约和提交入口，再发布新实例；旧发布、会话、作用和未声明跨管理器存活的委托不能透明继承。

KARCH-012同步规则：`CONFIRMED; EFFECTIVE SINCE 2026-08-26 KARCH-012 FINAL CONFIRMATION`。Atomic launch commit对首验证器、`init`/`system_manager`、system
process和ordinary process使用同一Kernel机制；差异只来自逐项typed、bounded、attenuated initial capability plan，不来自名称、PID或隐式process类别。
`init`不持有`CAP_ALL`或任意target install authority；后续capability只能通过正式derive/move、service session/broker或独立typed Kernel transaction
取得。`init`死亡首先形成Process terminal并分别结算descendant/session/claim/effect；只有root policy预授权的独立fail-stop transaction才能提交
KARCH-010 system terminal，不能由“根进程死亡”自动推导全部effect已结束。

## KARCH-008驱动生命周期同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- KARCH-008最终确认时，本候选取代上文manager死亡无条件撤销全部claim/owner-bound资源的规则。每个claim在准入时显式选择
  manager租约绑定，或原子预安装故障域外监督/接管授权；后者的共享查询锚同时覆盖claim和`READY/FAILED`结果。
- 驱动流程固定为已验证启动授权、未运行进程、声明评估/提交、首线程启动、硬件作用、READY结果、Registry发布。KARCH-008最终
  确认时取代任何把ready/publication合并为同一步的描述。
- 声明提交预安装一次性、精确进程和声明绑定的READY发布授权及管理器查询授权。`READY/FAILED`是不可变、幂等可查询结果；通知
  或回复丢失不能产生第二结果。Registry发布失败不回滚READY或声明。
- Manager死亡只关闭新管理入口；既有声明按准入时选择的管理租约撤销，或由预安装故障域外监督/接管授权继续控制，不能成为无人
  管理的长期声明。
- Driver restart创建新进程、声明、作用、READY和发布实例；`RETAINED/QUARANTINED`资源不能普通重绑，客户端会话由KARCH-009处理。

## KARCH-009服务发布与会话同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- KARCH-009最终确认时，Publication、Connect授权和Session不再混写为Registry一次返回的同一capability。Registry返回绑定精确
  Publication/Provider/Service-scope的Connect租约，Provider接受后由内核原子安装fresh Session结果包。
- Publication提交验证精确READY、Process未退出、Service-scope/manager lease及接口约束；Process生命周期锚自动关闭入口，
  不依赖Supervisor存活后主动清理。READY、Publication和Session没有统一service generation。
- Registry namespace在准入时选择fail-stop或故障域外监督模式。外部模式由稳定namespace domain唯一拥有规范状态和commit sink，
  Registry executor持有可fence写入租约；替换保留domain incarnation但创建新executor/issuer。Fail-stop重启创建全新domain。
- Publication撤销阻止新Connect，默认不终止既有Session。Provider/Registry/Manager replacement创建新issuer或实例，旧Session
  不redirect；Client通过故障域外discovery authority显式重连。
- Watch有显式close/query、粘性overflow和rescan；成功重扫覆盖全部可见记录并以`COMPLETE`结束。快照创建前预留完整容量，授权撤销、
  policy替换、owner death或schema退役立即过期，后续读取/回放返回稳定`SNAPSHOT_EXPIRED`。
- Connect final commit同时竞争Client取消/death、unpublish、Provider exit和manager cutover；Client/Provider各有查询授权，Provider prepared
  state按同一结果锚幂等激活或结算。Supervisor replacement也必须预装故障域外Deployment commit sink和旧执行租约fencing。

## KARCH-010服务证据身份同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- 服务证据分别记录带issuer/type的逻辑服务、Deployment、Process/Provider、READY、Publication、Session和Registry namespace incarnation。
  旧`service_generation`只作为legacy composite projection保留，不证明任一新实例相等、新鲜或可接管。
- Observability保存的服务重启/降级摘要不是Supervisor、Registry或Session规范状态；日志丢失、服务重启和持久化失败不能改变原结果。

## KARCH-011 Registry与服务协议演进同步规则

状态：`CONFIRMED; EFFECTIVE`

- Registry原生应用编程接口（API）、Registry Wire数据格式、服务协议和外部兼容配置档具有独立状态。Wire V1只是实验格式，不会为参与者/运行时建立稳定
  分叉，生产环境使用也不自动建立跨版本承诺。
- Registry API换代只封锁绑定旧API纪元的软件包和进程准入；Registry协议换代另行封锁旧发布、连接、观察、重新扫描和会话准入及协议签发者。
  `Publication`、`Connect`、`Watch`和`Session`固定协议纪元及签发者实例，不能由API或Wire格式变化透明重绑。两类审计分别绑定兼容承诺索引、
  身份/编号清单和旧/新契约摘要；各自在既有进程或协议关系按原语义终止或隔离。KARCH-003业务authority的唯一canonical owner在准入时验证
  Client/Provider source incarnation、目标协议操作、允许字段和恢复委托，并把query issuance authorization、操作、序列、槽、query capability安装槽和`PENDING`写入
  同一事务；类型化query issuer只能按该授权在不可逆commit前把凭据写入caller-owned事务槽，capability/authority domain唯一owner按业务授权建立prepared branch并安装衰减后的query capability；业务operation canonical owner作为唯一协调/恢复记录owner，最终commit原子消费两者并发布业务准入和稳定query locator/
  凭据/能力到独立、期限/费用有界的query revoke domain；签名凭据/locator不是authority或query capability；这不是capability derive/reparent，旧
  执行/协议authority或签发者撤销不删除已承诺查询路径；凭据、结果和有界
  防重放摘要转交只具提交/保管/按凭据披露权的故障域外纪元中立责任主体后，才删除对应旧API执行面或旧服务端。
  新纪元不能接管旧能力、`Cursor`或`Session`，客户端通过迁移记录中的类型化入口和自身查询凭据恢复或显式重新发现。
- Spawn API换代先封锁旧软件包和新事务准入。已受理但未启动首线程的事务按原纪元提交或回滚；已启动子进程保持其已验证启动清单绑定，
  不因Spawn API换代被重绑定。KARCH-003业务authority的唯一canonical owner在准入时验证source incarnation、目标Spawn操作、允许字段和恢复
  委托，并把query issuance authorization、操作、序列、槽、query capability安装槽和`PENDING`写入同一事务；类型化query issuer只能按该授权在不可逆commit前把凭据
  写入caller-owned事务槽，capability/authority domain唯一owner按业务授权建立prepared branch并安装衰减后的query capability；业务operation canonical owner作为唯一协调/恢复记录owner，最终commit原子消费两者并发布业务准入和稳定query locator/凭据/能力到独立、期限/费用有界的
  query revoke domain；这不是capability derive/reparent，原执行authority或签发者撤销不删除已承诺查询路径。事务终止结果、回滚/清理债务和查询凭据
  转交仅有提交/保管/按凭据披露权的故障域外
  纪元中立责任主体，且准入时预留在途事务、子进程终止或隔离、结果查询和清理容量后，才删除旧Spawn执行面。
- Registry子进程启动包格式独立绑定魔数、格式版本、角色、软件包摘要和目标子进程。格式换代先封锁旧包签发和新子进程准入；已启动子进程
  固定旧格式生成的启动事实直到终止，未启动事务按原格式提交或中止。KARCH-003业务authority的唯一canonical owner在准入时验证source
  incarnation、目标子进程/启动操作、允许字段和恢复委托，并把query issuance authorization、操作、序列、槽、query capability安装槽和`PENDING`写入同一事务；类型化
  query issuer只能按该授权在不可逆commit前把凭据写入caller-owned事务槽，capability/authority domain唯一owner按业务授权建立prepared branch并安装衰减后的query capability；业务operation canonical owner作为唯一协调/恢复记录owner，最终commit原子消费两者并发布业务准入和稳定query locator/凭据/能力到
  独立、期限/费用有界query revoke domain；这不是capability derive/reparent，原执行authority或包签发者撤销不
  删除已承诺查询路径。查询凭据转交仅有提交/保管/按凭据
  披露权的故障域外责任主体后，才停止接受旧包；
  API、协议或Wire格式换代都不能静默重解释旧启动块。
- 若Registry Wire需要独立升级消费方或跨版本持久状态，从指定实验格式建立稳定基线和读写兼容矩阵。迁移由唯一可封锁迁移域持有持久
  决策/查询记录和命名空间/路由唯一提交点，准入预留复制/验证、写入者封锁、提交前回退、提交后前滚和清理信用；责任主体死亡由故障域外
  恢复主体继续同一结果。若仅同一构建工件使用，按精确软件包与契约清单拒绝不匹配输入且不保留旧适配层。
