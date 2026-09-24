# Zero ABI、协议与数据格式生命周期规则

本文是Zero原生系统调用、能力、公开描述符、用户态运行时API、服务协议、线格式和持久格式成熟状态的事实源。
它直接记录当前实验纪元、兼容义务和稳定分叉事实；验证结果、公开header或实现完成不能替代该职责。

## 1. 当前项目状态

状态：`CONFIRMED`

Zero当前处于正式生产前的基础建设阶段，尚未承诺正式生产部署、第三方二进制兼容或长期原生ABI稳定性。当前优先级是：

1. 安全不变量和失败语义正确。
2. 所有权、事务、撤销和清理边界清楚。
3. 用户API能直接表达语义，不把内核实现细节和手工回退转嫁给调用者。
4. 在上述条件满足后，才考虑兼容成本。

因此，Phase 3、Phase 4和尚未归档的Phase 5原生ABI都可以在完成兼容承诺审计、旧构建拒绝证明、编号占位处置和复审后做破坏性换代，
包括系统调用编号、权限位、对象类型、描述符布局、句柄流程和运行时API。已有干净里程碑继续作为对应提交的可复现实现与验证证据，
但不构成对未来提交的兼容承诺。

不得仅因为某个编号进入公开头文件、某个验证关卡通过或某个里程碑快照已归档，就把它描述为正式发布ABI。只有从精确实验修订建立
并登记独立稳定分叉，才形成兼容义务。

项目距离正式生产投入预计仍有较长周期，因此默认决策是**不急于建立稳定ABI基线**。即使某个接口区域
已实现完整、通过全部当前验证关卡、拥有多个真实消费方并形成干净里程碑，也应继续保留在
实验主线，除非同时出现真实的跨版本或第三方兼容需求、维护者愿意承担长期兼容成本，并由项目负责人显式批准建立稳定分叉。技术
完成度只是提出稳定分叉的必要条件，不是触发条件；“暂时看起来稳定”不是建立稳定基线的理由。

## 2. 四个独立边界

以下边界必须分别记录，不得互相代替：

| 边界 | 证明内容 | 不证明内容 |
|---|---|---|
| 实现检查点 | 当前工作树或提交上存在可运行实现 | 已建立稳定基线 |
| 验证关卡 | 指定构建工件、平台和测试矩阵通过 | 未来ABI必须兼容 |
| 里程碑快照 | 干净提交的构建工件、清单和证据可复现 | 正式发布或真机支持 |
| 稳定分叉 | 从指定实验契约修订建立独立稳定身份和带不可变目录版本标签的基线 | 所有硬件平台均已发布 |

正式硬件发布仍是第五个独立边界，由各硬件验证关卡管理。

## 3. 成熟度命名空间

### 3.1 实验主线

尚在迭代的原生 ABI 放在：

```text
include/zero/experimental/
```

当前`include/zero/abi.h`中的low-core是实验命名空间建立前遗留的已实现分配例外；它已在第9节逐项登记为实验主线且禁止复用或重解释，
不会因路径成为稳定基线。下一次相关破坏性换代必须迁入实验目录或从精确修订建立独立稳定分叉，不能继续扩大该例外。

规则：

- 头文件使用职责名，例如`device.h`、`device_runtime.h`，不使用`device_v1.h`、`device_v2.h`。
- 公开宏使用`ZERO_EXPERIMENTAL_<AREA>_*`。
- C符号使用`zero_experimental_<area>_*`。
- 每个原生ABI区域定义`ZERO_EXPERIMENTAL_<AREA>_ABI_EPOCH`；独立服务API和协议分别定义类型化`API_EPOCH`和`PROTOCOL_EPOCH`；线格式
  使用自己的格式身份/版本。它们用于检测对应生产方/消费方不匹配，不能相互替代或由一项变化自动推进另一项。
- 接口纪元改变表示消费方必须一起迁移，不要求旧、新接口纪元共存。
- 实验公开头文件可以依赖稳定公开头文件；稳定公开头文件禁止间接包含实验公开头文件。
- 实验符号、对象类型、权限位和系统调用分配必须能被静态搜索和构建工件验证关卡识别。
- 不为被替换的实验API保留转发包装、类型别名、兼容系统调用或旧名称。
- 实验ABI可以进入专用的类生产验证映像，但发布清单必须标明实验范围。

“实验”表示兼容性尚未承诺，不表示可以降低安全、事务、拆除、配额或测试要求。

### 3.2 稳定分叉

稳定分叉为指定实验契约修订分配新的稳定身份，并在版本化目录保存职责与接口契约、公开声明、符合性测试和发布清单。目录版本是该
独立身份的不可变归档/工具标签，不表示同一身份可原地演进；新增可观察语义建立新的稳定身份。原实验声明和分配不迁移、不删除，继续
在实验主线演进。稳定公开声明不得依赖实验公开声明；具体实现可以共享、复制、独立维护或重写。

稳定基线建立向后兼容义务：编号、字段含义、成功提交点、错误和终止结果不能被静默复用或重解释。同一基线只允许保持可观察行为不变
的澄清、修复、测试加强和实现替换；新增编号、字段、功能或结果必须建立新的稳定基线。

## 4. 稳定分叉准入条件

一个实验区域只有同时满足以下条件，才可以从其精确契约修订建立独立稳定分叉：

- 问题范围、非目标、对象模型、权限、状态机和所有权已标为`CONFIRMED`。
- 成功线性化点、准备/提交/中止、结果交付和未知提交防护已明确。
- 关闭、撤销、超时、取消、进程死亡、硬件失败和清理债务均有终止语义。
- 线格式封装、长度、偏移、对齐、保留位、溢出和非法输入矩阵有宿主ABI测试。
- 配额、容量和延后工作有硬上限或明确预算。
- 至少有两个行为不同的真实仓库内消费方，避免从单一测试夹具反推通用ABI。
- 故障注入、回退、过期句柄、世代/ABA和拆除竞态有自动证据。
- API复审证明没有把内核索引、对象布局、清理顺序或裸硬件标识泄漏给用户。
- 文档、公开头文件、运行时包装、实现和验证关卡使用同一契约。
- 维护者在ABI文档中显式记录稳定分叉决策、来源实验提交和兼容范围。

以上清单只定义“允许被考虑”的最低门槛，不形成倒计时或默认下一步。没有明确外部兼容需求时，即使全部满足也维持实验状态；不得为了
完成阶段、减少实验接口数量、获得整洁命名或展示项目成熟度而建立稳定分叉。稳定分叉必须作为独立提案审查并获得明确人工批准。

里程碑快照可以保存实验进展，但必须明确其ABI仍属于实验主线；它不能自动触发稳定分叉。

## 5. 持久化与长期线格式

实验数据禁止写入需要跨版本读取的磁盘、固件变量或其他持久介质。测试产生的临时数据必须与构建工件一起销毁，或由接口纪元严格
拒绝不匹配输入。

只有确实需要长期共存、跨升级读取或独立生产方/消费方演进的线格式或持久数据格式，才使用`V1/V2`格式版本。格式版本用于兼容多个
已发布数据格式，不用于掩盖尚未成熟的内部API迭代。

当前Registry Wire V1和Native Image Wire V1只标识序列化字节格式。两者当前使用的原生API均为实验纪元1，没有稳定分叉提案、兼容
承诺或负责人批准。Native Image解析API与Registry参与者/运行时API不使用`V1`表示成熟度。不得从线格式版本名、生产环境使用或测试
通过推导稳定状态。

## 6. 当前重置范围

状态：`CONFIRMED`

本轮允许统一审查并换代Phase 3、Phase 4和Phase 5原生ABI，而不是只修补Device API。实施时仍应
按依赖分批推进，避免一次无边界重写：

1. 先建立实验命名空间和分配规则，并由owner header、编译断言、dispatcher或Codec、定向行为测试和review按变化范围形成证据。
2. 以 Device ABI 作为第一项完整重设计，验证新生命周期流程。
3. 再审查Phase 3 IPC/等待和Phase 4 Construction/Spawn/Registry的系统调用、描述符与运行时API。
4. 对每一项明确选择在实验主线保留、破坏性换代，或从指定实验修订建立独立稳定分叉；不能因历史里程碑默认保留。

该决策不要求删除历史快照，也不否定其中的正确性证据。旧快照描述旧提交；新提交
可以使用不兼容但更稳固的接口。

## 7. Device ABI 教训

Phase 5检查点暴露出以下可复用教训：

- 固定容量的嵌套快照、提案和资源描述符把内核发现、策略复审和权限安装混成一个用户态复制协议。
- 让管理器按快照索引、裸句柄和逐资源派生驱动流程，会把过期重验、安装顺序和回退责任转嫁给每个消费方。
- `size/version/reserved/flags`只能解决封装，不能替代清晰的对象和事务模型。
- 提案、责任主体、世代、权限衰减、撤销和物理资源登记是必要安全语义；设备索引、资源索引、引导偏移和清理顺序是实现细节，不应成为
  公开ABI。
- 一组不可分割的权限应由内核原子提交和安装；调用者不应靠接纳后逐项派生、修补启动参数和反向关闭猜测补偿顺序。
- 撤销是内核负责的不可逆事务。停止新操作、等待在途操作、硬件中和、解除映射、TLB确认、释放租约和提交新世代必须由内核持有清理
  债务并最终推进。
- IRQ就绪应通过绑定责任主体的IRQ能力和类型化投递状态表达，不应把裸序列计数器当作授权凭据或独立生命周期协议；是否为每次投递创建
  事件对象由精确ABI复审决定。
- 描述符构造器不能修复错误流程；当调用顺序本身泄漏实现事务时，应替换对象模型。

Device重设计的目标方向是扫描句柄、只读检查设备句柄、不可变提案句柄、原子声明提交、资源包、类型化PIO/MMIO/IRQ能力和内核负责的
撤销。第一轮具体草案位于`experimental/device.md`；接口纪元1的精确系统调用、记录封装、权限和终止状态已完成当前
实验复审和实现，但仍未建立稳定分叉。

2026-08后续审计确认接口纪元1仍把扁平`Catalog`、固定属性允许表、PCI专用私有绑定和每IRQ专用等待/读取/确认接口固化为公开形状。
该ABI立即进入破坏性换代范围：替代设计以`doc/roadmap/device-graph.md`的提供者中立设备图投影和通用`INTERRUPT_EVENT`为准。实现迁移时
推进Device实验接口纪元并同步更新全部仓库内消费方，不保留旧系统调用、记录、类型别名、数值别名或转换适配层。接口纪元1文档在
替代实现落地前继续描述当前代码事实，不构成兼容义务。

首个稳定分叉候选至少使用两个行为不同的真实消费方：COM2 PIO+IRQ和QEMU VGA MMIO。单一合成夹具
不足以证明通用性。

## 8. Review Checklist

- [ ] 文档明确接口属于实验主线还是独立稳定基线。
- [ ] 验证关卡、快照、稳定分叉和硬件发布没有混写。
- [ ] 实验变更没有增加旧接口纪元兼容层。
- [ ] 稳定公开头文件没有包含实验公开头文件。
- [ ] 实验数据没有形成持久化兼容义务。
- [ ] `V1/V2`只用于确需共存的线格式或持久数据格式。
- [ ] 公共 ABI 保存安全语义，没有暴露 kernel 索引、布局和 cleanup 编排。
- [ ] 提交前已保证结果可交付，或使用内核负责的事务消除未知提交。
- [ ] 里程碑文档记录ABI状态，不从干净提交自动推导稳定性。
- [ ] 稳定分叉有真实外部兼容需求和项目负责人显式批准，不是由技术验证关卡或阶段完成自动触发。

## 9. 当前兼容承诺与分配登记

架构决策、实现检查点、验证关卡、里程碑快照、原生ABI/服务协议稳定基线、线格式/持久数据格式基线、外部兼容配置档基线和硬件发布是
八个独立状态轴，任何一轴都不能推导另一轴。当前兼容承诺登记如下：

| 类别 | 当前记录 | 结论 |
|---|---|---|
| 原生ABI/服务协议稳定基线 | `NONE` | 当前没有任何已建立稳定分叉的原生ABI或服务协议 |
| 线格式/持久数据格式稳定基线 | `NONE` | Registry Wire V1、Native Image Wire V1和Serial TX V1只是当前实验字节格式 |
| 外部兼容配置档稳定基线 | `NONE` | `linux-*`/`windows-*`名称均为长期规划，不是已发布支持契约 |
| 已公告后继、停止新分发或安全撤回的稳定基线 | `NONE` | 当前没有历史稳定契约 |

编号的canonical事实仍由对应public header、contract source和dispatcher拥有；线格式转换由显式Codec拥有。本表只是审计索引，不是第二份
authority数据库。连续范围仅用于紧凑展示，不能代替owner来源中的逐符号定义；表中未明确允许复用的分配一律不得复用。

当前没有`check-abi-namespace` replacement。现有证据由compiler/`static_assert`、显式Codec、定向行为测试和review按各自声明范围提供；任一项
都不能声称覆盖其他证据边界或单独证明完整ABI兼容性。

错误码的名字与数值只在`include/zero/abi.h`的`syscall_error_number`定义；`include/zero/errno.h`只提供内核代码使用的无前缀别名，不重复
定义数值。因此内核返回的负值与userspace观察到的`-SYSCALL_E*`是同一组符号，不存在需要转换或逐项对照的第二张错误码表。

| 类型化区域/数据格式身份 | 接口纪元/版本 | 唯一owner符号 | 当前分配 | 永久占位与复用规则 | 契约来源 |
|---|---|---|---|---|---|
| `native.device` | 实验纪元1 | `ZERO_EXPERIMENTAL_DEVICE_*`、`ZERO_ABI_OBJECT_DEVICE_*` | 系统调用`0x7f000100..117`；对象`15..26`；记录`1..18`；属性命名空间`1/2`及属性键`1..5`；平台实例`2`；类身份`LEGACY_UART_16550`/`QEMU_BOCHS_VGA`；Catalog权限`0..3`、Scan权限`0`、View权限`0/1`、Proposal权限`0/1`、Receipt权限`0..2`、Control权限`0..2`、Bundle权限`0`、PIO权限`0/1`、MMIO及其Mapping权限`0`、IRQ权限`0..4` | 对象`8..14`永久占位。其余换代前不可复用 | `experimental/device.md`、`device-schema.md`、`include/zero/experimental/device.h`、`include/zero/abi.h` |
| `native.construction` | 实验纪元1；原生ABI身份`1` | `ZERO_EXPERIMENTAL_CONSTRUCTION_*`、`ZERO_ABI_OBJECT_PROCESS/THREAD/RESOURCE_DOMAIN` | 系统调用`0x7f000200..20a`；既有对象`2/3/7`；启动块魔数`0x5a425354`；`Process`权限`16/17/19..21/38/42`、`Thread`权限`24..27`、资源域权限`18/39..41` | `Process`权限位18及历史启动操作永久占位 | `experimental/construction.md`、`include/zero/experimental/construction.h`、`include/zero/abi.h` |
| `native.wait`/`native.waitset` | 实验纪元1 | `ZERO_EXPERIMENTAL_WAIT_*`、`ZERO_ABI_OBJECT_WAIT_TOKEN/WAITSET` | 系统调用`0x7f000300..308`；对象`6/27`；等待令牌权限`36/37`；等待集权限`7/8`；`Process`等待权限`38`；资源域创建等待集权限`18` | 换代前不可复用 | `experimental/wait.md`、`waitset-design.md`、`include/zero/abi.h` |
| `native.memory-slice` | 实验纪元1 | `ZERO_EXPERIMENTAL_MEMORY_SLICE_*`、`ZERO_ABI_OBJECT_MEMORY_SLICE` | 系统调用`0x7f000400`；对象`4`；内存对象创建切片权限`7`；切片使用权限`0/1/3..6` | 换代前不可复用 | `experimental/ipc.md`、`include/zero/abi.h` |
| `native.endpoint` | 实验纪元1 | `ZERO_EXPERIMENTAL_ENDPOINT_*`、`ZERO_ABI_OBJECT_ENDPOINT` | 系统调用`0x7f000500..504`；对象`5`；权限`9/10`及`32..35` | 换代前不可复用 | `experimental/ipc.md`、`include/zero/abi.h` |
| `native.call-completion` | 实验纪元1 | `ZERO_EXPERIMENTAL_CALL_*`、`ZERO_ABI_OBJECT_CALL_COMPLETION` | 系统调用`0x7f000600..604`；对象`28`；`Completion`权限`7/8`；`Reply`权限`9` | 换代前不可复用 | `experimental/call-design.md`、`include/zero/abi.h` |
| `native.native-image` | 实验API纪元1 | `ZERO_EXPERIMENTAL_NATIVE_IMAGE_ABI_EPOCH` | 状态`0..7`；保护值`1/3/5`；解析策略、映像、段、结果类型及C入口 | 换代前不可复用 | `experimental/native-image.md`、`include/zero/experimental/native_image.h` |
| `service.spawn` | 实验API纪元1 | `ZERO_EXPERIMENTAL_SPAWN_API_EPOCH`、`SPAWN_*`；对象类型仅引用`ZERO_ABI_OBJECT_*` | 状态`0..8`、操作结果`0/1`、阶段`0..7`、资源类型`1..6`、能力操作`1/2`、能力来源`0..2`、对象类型别名`1..7`、内部事务状态`0..20` | 换代前不可复用 | `experimental/spawn.md`、`include/service/experimental/spawn.h`、`include/zero/abi.h` |
| `package.spawn-runtime-internal` | 无独立接口身份；绑定精确运行时/服务软件包摘要 | `supervisor*.h`、`device_claim_spawn.h`中的包内C辅助面 | Supervisor状态/退出记录和Device Claim-Spawn编排状态只供同一精确软件包内组件组合，不是独立进程协议、线格式或可单独升级API | 不能独立分发、协商或建立稳定分叉；若出现独立生产方/消费方，先分配新类型化身份并登记 | `experimental/spawn.md`、`include/service/experimental/supervisor*.h`、`device_claim_spawn.h` |
| `service.registry-api` | 实验API纪元1 | `ZERO_EXPERIMENTAL_REGISTRY_API_EPOCH` | 原生参与者和运行时入口 | 换代前不可复用 | `experimental/registry.md`、`include/service/experimental/registry_api.h`、`registry_runtime.h` |
| `package.registry-child-bootstrap` | 实验包格式1 | `ZERO_EXPERIMENTAL_REGISTRY_CHILD_*` | 子进程启动块魔数`0x5a524342`、版本`1`和角色`1..8` | 换代前不可复用；与精确软件包摘要共同绑定 | `include/service/experimental/registry_actor.h` |
| `protocol.registry` | 实验协议纪元1 | `ZERO_EXPERIMENTAL_REGISTRY_PROTOCOL_EPOCH`、`REGISTRY_OK..INTERNAL_ERROR`、`REGISTRY_PUBLICATION_*`、`REGISTRY_EVENT_*` | 结果`0..10`、发布状态`0..3`、事件`1..3`及发布/连接/观察/重新扫描/会话/监督语义；`REGISTRY_DISPATCH_*`是内部事务状态，不属于协议 | 换代前不可复用 | `experimental/registry.md`、`include/service/experimental/registry_protocol.h`、`registry.h` |
| `service.serial-tx-wire` | 实验Wire V1 | `ZERO_EXPERIMENTAL_SERIAL_TX_V1_*` | 魔数`0x5854535a`、版本`1`、操作码`1`、最大载荷`16`字节 | 无稳定基线；修改前仍须审计 | `include/service/experimental/serial.h` |
| `schema.native-image-wire` | 实验Wire V1 | `ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_*` | 魔数`0x56494e5a`、版本`1`、头/段记录大小`40/40`、最大段数`8`、保护值`1/3/5`及字段布局；解析器显式映射到API值 | 无稳定基线；修改前仍须审计 | `experimental/native-image.md`、`include/zero/experimental/native_image.h` |
| `schema.registry-wire` | 实验Wire V1 | `ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_*` | 魔数`0x5a524547`；协议/描述符版本`1`；操作码`1..11`；状态`0..10`；事件类型`1..3`；监视标志`1`；名称/属性/内联/描述符/结果上限`96/8/24/32/256/4096/5632`；快照记录步长`192`及公开布局 | 无稳定基线；修改前仍须审计 | `experimental/registry.md`、`include/zero/experimental/registry_wire.h` |
| `native.low-core-current` | 当前实验分配 | `SYSCALL_ABI_VERSION`、`SYSCALL_DESCRIPTOR_MAX_SIZE`、`SYSCALL_*`、`SYSCALL_E*`、`ZERO_ABI_OBJECT_MEMORY_OBJECT`、`CAP_RIGHT_*` | ABI版本`1`、descriptor上限`4096`；系统调用`0 DEBUG_WRITE`、`1 THREAD_YIELD`、`2 THREAD_EXIT`、`3 PROCESS_EXIT`、`4 CAP_CLOSE`、`5 CAP_DUPLICATE`、`6 CAP_REVOKE`、`7 MEMORY_CREATE`、`8 MEMORY_MAP`、`15 MEMORY_UNMAP`、`16 MEMORY_PROTECT`、`17 MEMORY_SEAL`、`18 CAP_DERIVE`、`19 CAP_MOVE`、`38 CLOCK_MONOTONIC`；errno `EPERM=1`、`ENOENT=2`、`ESRCH=3`、`EIO=5`、`E2BIG=7`、`EBADF=9`、`EAGAIN=11`、`ENOMEM=12`、`EFAULT=14`、`EBUSY=16`、`EEXIST=17`、`ENODEV=19`、`EINVAL=22`、`ENOSPC=28`、`EPIPE=32`、`ERANGE=34`、`EDEADLK=35`、`ENOSYS=38`、`ELOOP=40`、`EOVERFLOW=75`、`EMSGSIZE=90`、`EPROTOTYPE=91`、`EPROTONOSUPPORT=93`、`ENOTSUP=95`、`EADDRINUSE=98`、`ETIMEDOUT=110`、`EALREADY=114`、`EINPROGRESS=115`、`ESTALE=116`、`EDQUOT=122`、`ECANCELED=125`、`EKEYREVOKED=128`；对象`1 MEMORY_OBJECT`；对象局部权限位`0..6` | 当前有效但没有稳定分叉；改变、复用或重解释前必须按当前生命周期审计 | `include/zero/abi.h`、`include/zero/errno.h`（内核侧别名，不定义数值）、分派器 |
| `native.low-core-history` | 历史实验分配 | 历史`SYSCALL_*` | 系统调用`9..14`、`20..37`、`39` | 永久占位；当前分派器不得实现或复用 | `checkpoints/phase3-v1.md`、`phase4-v1.md` |

当前没有stable identity，因此没有deprecation或withdrawal状态。未来出现真实stable fork、弃用或撤回需求时，按其精确identity、现实consumer、
已分发工件、持久数据和安全作用单独确认契约与证据；本文不预建常驻运行治理状态机。
