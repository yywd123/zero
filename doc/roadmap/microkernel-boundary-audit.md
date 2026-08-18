# 微内核边界全局审计

状态：`ARCHITECTURE REVIEW FINDINGS; BLOCKERS TRACKED`

KARCH-004同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

KARCH-007同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

本文只审查Zero文档定义的长期体系，不以当前实现限制为架构理由。它记录会让ring 0承担系统策略、
协议解释、服务编排或重复事实源的机制风险，并为后续专题重置提供统一入口。精确替代ABI仍须在对应
roadmap/ABI contract中冻结；本文不为尚未review的syscall、object或wire layout直接分配数值。

## 判定标准

一项能力只有满足以下条件，才应进入kernel：

- 它必须不可绕过地执行CPU、内存、capability、interrupt、DMA/IOMMU或硬件ownership安全约束；
- userspace不能在不扩大TCB或失去隔离的前提下实现同等机制；
- 输入是小型、typed、bounded的安全事实或authority selector，而不是rich policy language；
- success、revoke、owner death和cleanup debt具有可验证的kernel postcondition；
- 不要求kernel选择driver、service、package、ABI语义、restart策略、地址布局或用户可见行为；
- 不建立与userspace manager/service并行的第二份canonical state。

文档中的`policy`默认属于ring 3。Kernel职责必须使用更精确的词：`safety invariant`、`hardware fact`、
`authority validation`、`ownership arbitration`、`generation check`或`revoke postcondition`。

## 唯一信任链

Zero只允许一个boot-established root policy domain：

```text
boot root policy
    -> authenticated system-component identity
        -> bounded manager/service authority
            -> userspace policy decision
                -> kernel safety/fact/authority validation
                    -> kernel-issued capability or hardware authority
```

- 签名、manifest、profile、firmware evidence或package来源只证明identity/provenance，不授予硬件authority。
- `firmware_service`、`module_manager`、`device_manager`和compatibility server都是受限委托，不是新的root。
- Kernel不解释system-component业务策略；只验证root绑定、generation、rights、resource bounds和不可绕过的
  safety predicate。
- Debug boot的`DEBUG_ROOT`是显式独立authority，不得因普通boot、package签名或compatibility profile隐式出现。

## 唯一事实源

| 事实 | Canonical owner | 允许的副本 |
|---|---|---|
| process/thread/object typed identity/incarnation | kernel object model | capability-bound snapshot/cache |
| mapping与address-space effect | kernel VM state | source address-space identity/incarnation和mapping revision-bound inspect view |
| device identity/topology/resource safety facts | kernel operational graph/resource arbiter | 带source identity/incarnation和相关revision的Catalog projection/cache |
| firmware native namespace与语义解释 | userspace firmware provider | kernel只保留boot-critical typed facts |
| driver匹配、package/profile选择 | userspace manager | audit record |
| logical service/deployment identity、desired lifecycle与restart policy | owning userspace supervisor | Service Record projection |
| provider READY/FAILED | provider instance bound to exact deployment/process incarnation | supervisor与Registry引用 |
| service name/interface/publication incarnation与namespace visibility | Registry namespace domain | watch/cache projection |
| actual process existence/death | kernel process model | supervisor/Service Record projection |
| capability/resource authority | kernel capability/claim object | userspace receipt，不可重新解释authority |
| package、ABI、namespace和兼容语义 | userspace module/ABI service | opaque identity token |

Catalog、Registry、manager mirror、Service Record、receipt和diagnostic tree都不能独立修改canonical硬件或
lifecycle事实。用于canonical revalidation的projection/cache必须携带或不可歧义继承typed source identity/incarnation和相关fact
revision，并在stale时fail closed或rescan；aggregate/redacted diagnostic projection可以按rights省略不需要的canonical entity identity。

## Blocker 1：Policy Workflow进入Kernel ABI

### Device workflow

Experimental Device epoch 1把Catalog、Scan、View、Proposal、Receipt、Control、Bundle、profile parsing和
manager workflow编码为大量kernel object。该模型已经批准不兼容重置；替代ABI必须遵守
`device-graph.md`：kernel保留graph事实、claim safety validation、typed resource authority和revoke，
userspace保留scan/cache、matching、proposal presentation、manifest、retry和service bootstrap policy。

禁止恢复：

- kernel-owned driver matching/profile registry；
- manager install-tag或future-handle布局成为authority输入；
- Catalog/manager mirror成为第二份device database；
- 为工作流阶段而非独立authority/lifetime建立public kobject。

### Syscall interception

当前确认文本允许kernel按ABI identity建立同步interception session、阻塞target thread并接受
`CONTINUE/REWRITE/RETURN/DENY/EMULATE`。在替代contract冻结前，该workflow不得进入实现或ABI promotion。

Kernel最多保留：

- target-bound、generation-bound的suspend/event/resume mechanism；
- 固定架构register snapshot与safe user-return validation；
- deadline、cancel、server death和revoke的唯一terminal result；
- opaque personality/session token与必要的target memory authority检查。

Kernel不得保留Linux/NT/i386 syscall table、foreign argument schema、errno/signal/SEH/fd/HANDLE语义、
compatibility-specific dispatch或profile registry。ABI server在userspace解释opaque frame并通过普通capability
IPC调用Zero service。同步runtime API可以由userspace组合，不能要求kernel成为foreign syscall policy broker。

### Native hostcall

`native hostcall class`是高风险逃生口。在独立contract证明前，默认选择独立runtime/ABI-server process和
普通capability IPC。若未来需要fast gate，kernel只能验证sealed gate identity、session generation、
unforgeable authority和固定最小operation allowlist；不得根据地址、cookie、manifest字符串或foreign ABI
identity授予ambient Zero syscall入口。

## Blocker 2：Bootstrap与格式解释扩大TCB

Kernel boot路径只处理immutable enforcement metadata：physical ownership/range、firmware-exit lifecycle、
exact bootstrap artifact identity、root key/generation floor、sealed read-only handoff和bounded launch authority。

以下内容属于userspace bootstrap verifier、module manager或loader：

- bundle/member/package manifest语法与依赖；
- application/driver/provider签名策略；
- EFI/FAT/GPT/path选择；
- ELF、PE、Native Image语义解析、relocation、TLS和runtime选择；
- service composition、restart、profile和compatibility policy。

`boot_env`的early-policy schema不得演化成kernel配置语言。Production schema默认保持空；新增key必须证明它是
不可由userspace执行的enforcement metadata，并经过独立TCB review。Integration manifest/parser不得进入
production authority path。

## Blocker 3：Wait、Exit与Cleanup生命周期分裂

所有formal wait必须收敛到同一个refcounted `wait_operation + participant`模型。Scheduler只认识blocked
thread、operation和唯一terminal result，不认识endpoint、process、futex、deadline、interrupt或capability-specific
destructor。不得继续新增thread kernel-stack transaction或source-specific wait lifecycle。

Process lifecycle必须区分：

```text
PROCESS_EXITED
    immutable winning death record可观察，不能等待资源回收

PROCESS_REAPED
    threads/address space/capability charges与被动metadata完成回收
```

现有`PROCESS_WAIT == REAPED`可以作为旧experimental事实保留，但丰富supervision、compatibility wait语义和
stable review必须以分离模型为前置。最后thread退出是否自动终止process仍需专题review；不能只因service
restart方便就把supervisor policy当作微内核必然机制。

## Blocker 4：Effect与Authority撤销语义不完整

文档必须区分：

```text
creation authority
ongoing effect/lifetime authority
observable effect
```

普通RAM mapping可以明确选择“source capability revoke不追溯撤销mapping”，但必须说明mapping effect由
address space所有，并提供显式unmap/terminate语义。Owner-bound shared mapping、MMIO、debug overlay、IRQ、DMA
及其他安全敏感effect必须有独立mapping/lease/claim lifetime和可验证revoke postcondition。不得用“关闭原
capability”含糊代替effect撤销。

Process teardown只发布owner death、停止新操作并推进generic cleanup participants。Process core不得持续增加
service、device、timer、IPC、debug等subsystem-specific policy顺序；typed object自己持有cleanup debt并完成
revoke barrier。

## Blocker 5：Privileged Parser Surface过宽

Kernel可以解析固定、small、bounded的primitive descriptor，但不得解析rich policy stream。特别禁止把以下
内容作为长期kernel ABI：

- driver profile、manifest、dependency和matching records；
- package/compatibility schema；
- restart/publication policy；
- userspace install layout、future handle和service bootstrap plan；
- extensible boot command policy。

Userspace先解析rich schema，再向kernel提交由capability selector、identity/generation、range、rights、resource
type、target binding和quota组成的小型claim/launch plan。Kernel仍必须独立验证全部安全属性，不能信任userspace
“已经验证”的裸地址、BDF、GSI、IOVA或pointer。

## Blocker 6：Manager、Registry与Service Framework过度中心化

- `device_manager`是每个授权管理域中的逻辑role，不是不可替代的全局singleton process。
- Kernel graph、object identity和resource authority不依赖任何manager实例存活。
- Registry只负责name/interface/publication incarnation/namespace visibility和返回已授权、可attenuate的connect authority；
  它不能铸造硬件authority，也不能成为第二套service admission root。
- 公共Service Record是带per-field source identity/incarnation的projection envelope：supervisor拥有logical service/deployment和desired
  dependency/lifecycle，provider拥有READY/FAILED，Registry拥有publication，kernel拥有process existence/death，session owner拥有
  session incarnation。它不拥有这些事实，也不把它们压成一个可独立裁决的统一generation/lifecycle state。
  Profile、claim/session handles、restart policy、cleanup debt及service-specific payload使用typed extension或owner-local
  state，不能强迫所有service进入大而全framework。
- `system_manager`、`module_manager`、`device_manager`和registry死亡只撤销其自身authority和publication；不能
  破坏kernel canonical facts或静默接管旧session。

## Required Review：不自动判错但必须收口的边界

### Address placement

Kernel必须验证range、collision、alignment、W^X、guard和mapping authority。Loader/runtime应选择image、stack、
heap和ASLR布局。`ANYWHERE`可以作为kernel convenience mechanism，但placement结果不得形成稳定策略承诺，kernel
也不应承担ELF/runtime-specific region policy。

### Scheduler与wait fairness

Wake-one是机制；FIFO、公平性、same-priority顺序和worker选择是policy。若某对象冻结FIFO，只能描述该对象的
queue admission/selection，不得成为全局scheduler ABI。

### Fault disposition

Kernel必须捕获可信fault state并保证安全停止。长期应允许投递到受权fault endpoint；无handler时terminate可作为
安全默认值，但不能把signal、pager、language exception或restart policy固化进kernel。

### Diagnostic ingress

Kernel diagnostic ring主要记录kernel-owned event。普通userspace日志走observability IPC；任何
`DEBUG_WRITE`类syscall必须限制到debug/test authority，不能成为第二个通用logging bus。

### Test seams

Integration authority、fault injection和test parser不得通过普通production identity、cookie或factory bit隐式获得。
若production source保留compile-time seam，必须有独立artifact Gate证明normal production不存在authority-bearing
branch、test manifest consumer或可运行test hook。

### Deferred kernel work

只允许typed、bounded、nonblocking的kernel-internal cleanup。每种work必须记录producer、owner、最大queue/work、
blocking prohibition、failure mode和recursive enqueue规则。不得执行用户callback、普通IPC、driver matching、
filesystem/network或service policy，也不得演化成一般kernel worker/service线程。

## 已足够干净并应保留

- per-process capability handles、rights attenuation、generation、copy/move lineage和recursive revoke；
- process/thread/address-space分离，且kernel不解析ELF/PE或提供kernel spawn loader；
- 普通driver、VFS、Registry、observability、firmware interpreter和compatibility server全部在ring 3；
- fault-safe user copy、descriptor snapshot、W^X/NX、sealed executable mapping和safe user return；
- bounded endpoint、deadline、cancel、lost-wake-free formal wait及nonblocking event-loop默认；
- kernel-enforced MMIO/PIO/IRQ/DMA/IOMMU ownership、mask/quiesce/revoke barrier；
- bounded kernel diagnostic ring、userspace日志发布和fatal-only terminal transport；
- restart产生新process、generation和session，不透明继承旧authority；
- VFS只做namespace/open控制面，client取得session后直连provider数据面。

## 文档迁移Gate

1. `principles.md`冻结policy/safety词汇、唯一信任链、唯一事实源和deferred work边界。
2. `device-graph.md`与替代Device ABI删除policy workflow kobject和duplicate Catalog authority。
3. `ipc.md`/Wait ABI统一`wait_operation`，`execution.md`分离EXITED/REAPED。
4. `syscall-interception.md`重置为opaque event/suspend/resume mechanism，另审native hostcall。
5. `boot-environment.md`、storage/bootstrap文档冻结kernel bootstrap authentication与userspace manifest/loader边界。
6. `services.md`收窄Service Record、registry policy和manager-domain语义。
7. `memory.md`明确mapping effect lifetime与address placement责任。
8. `testing.md`证明production artifact不存在test authority和policy parser。
9. `phases.md`只记录长期依赖/Gate；当前commit、测试数字和实现流水留在status/gates。

在上述blocker对应contract完成前，不得promotion相关ABI，也不得以“已有consumer”“当前实现方便”或“减少
userspace round trip”为理由扩大kernel policy surface。

## KARCH-007引导边界同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- Kernel bootstrap authentication收窄为根策略描述、首验证器精确字节和固定启动描述、封印候选范围及初始能力计划身份；kernel不解析
  包清单、签名策略、依赖、镜像格式或恢复工作流。
- 首验证器运行后，由其受限授权请求内核签发绑定精确候选和能力计划的已验证启动授权；module/device/service manager只能选择并
  消费该授权，不能形成第二信任解释入口或自行铸造能力。
- 引导执行闭包只覆盖首验证器开始自管理所需代码、只读根描述、候选视图和枚举能力；固件服务、设备管理器、驱动、存储/VFS和
  普通服务依赖图均在交接后由用户态组合。
