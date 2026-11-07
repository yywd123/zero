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

`include/zero/abi.h`中的low-core原本是实验命名空间建立前遗留的已实现分配例外。该例外已按本节要求处置：低端段承载的全部已实现系统调用编号迁入
`include/zero/experimental/`下按职责划分的区域头文件（`capability.h`、`memory_object.h`、`execution.h`、`clock.h`、`debug.h`），
低端编号不再分配给任何系统调用。`abi.h`现在只保留通用错误码、对象描述符上限、对象类型与对象局部权限位，不再拥有任何系统调用编号。
对象类型和权限位的路径归位仍登记在`doc/status/current_todo.md`。

规则：

- 头文件使用职责名，例如`device.h`、`device_runtime.h`，不使用`device_v1.h`、`device_v2.h`。
- 公开宏使用`ZERO_EXPERIMENTAL_<AREA>_*`。
- C符号使用`zero_experimental_<area>_*`。
- 每个原生ABI区域定义`ZERO_EXPERIMENTAL_<AREA>_ABI_EPOCH`；独立服务API和协议分别定义类型化`API_EPOCH`和`PROTOCOL_EPOCH`；线格式
  使用自己的格式身份/版本。它们用于检测对应生产方/消费方不匹配，不能相互替代或由一项变化自动推进另一项。
- 接口纪元改变表示消费方必须一起迁移，不要求旧、新接口纪元共存。递增前必须获维护者确认，
  并在同一变更里更新本文件对应行、schema/checkpoint 和全部仓库内消费者；说不出具体不兼容点
  不得递增。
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

epoch 2 已落地：新增 `DEVICE_LOCATOR`（type 19）、identity 由内核从 locator 派生、generation/incarnation 由内核分配、
claim 绑定并排他于 `(locator, incarnation)`。epoch 1 的记录与 identity 语义不再复用。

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
| `native.device` | 实验纪元2 | `ZERO_EXPERIMENTAL_DEVICE_*`、`ZERO_ABI_OBJECT_DEVICE_*` | 系统调用`0x7f000100..118`；对象`15..26`；记录`1..19`（19 = `DEVICE_LOCATOR`）；属性命名空间`1/2`及属性键`1..5`；平台实例`2`；类身份`LEGACY_UART_16550`/`QEMU_BOCHS_VGA`；Catalog权限`0..4`、Scan权限`0`、View权限`0/1`、Proposal权限`0/1`、Receipt权限`0..2`、Control权限`0..2`、Bundle权限`0`、PIO权限`0/1`、MMIO及其Mapping权限`0`、IRQ权限`0..4` | 对象`8..14`永久占位。epoch 1 的 identity/记录语义不可复用；其余换代前不可复用 | `experimental/device.md`、`device-schema.md`、`include/zero/experimental/device.h`、`include/zero/abi.h` |
| `native.construction` | 实验纪元4；原生ABI身份`1` | `ZERO_EXPERIMENTAL_CONSTRUCTION_*`、`ZERO_ABI_OBJECT_PROCESS/THREAD/RESOURCE_DOMAIN/FIRMWARE_WINDOW` | 系统调用`0x7f000200..20a`；对象`2/3/7/29`；启动块 attachment_list（magic`0x5a414c54`、header 24、entry 16、BASE 112、FWMW 40、CRC32；旧144-byte布局删除）；`Process`权限`16/17/19..21/38/42`、`Thread`权限`24..27`、资源域权限`18/39..41`；固件窗口 syscall `0x7f000c00..c02` | `Process`权限位18及历史启动操作永久占位 | `experimental/construction.md`、`experimental/firmware_window.h`、`include/zero/experimental/construction.h`、`include/zero/abi.h` |
| `native.pci-window` | 实验纪元1 | `ZERO_EXPERIMENTAL_PCI_WINDOW_*`、`ZERO_ABI_OBJECT_PCI_WINDOW` | 系统调用`0x7f000d00..d03`；对象`30`；窗口权限`DESCRIBE/MAP/UNMAP`及公共`CLOSE`；descriptor 32 B；OPEN 只接受 catalog `DESCRIBE_HARDWARE`；MAP 4K/2M、UC/RO/NX | 换代前不可复用；authority 吊销和 alias/close 负例未完成 | `experimental/pci-window.md`、`include/zero/experimental/pci_window.h`、`include/zero/abi.h` |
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
| `native.core-abi` | 当前实验分配 | `SYSCALL_DESCRIPTOR_MAX_SIZE`、`SYSCALL_E*`、`ZERO_ABI_OBJECT_*`、`CAP_RIGHT_*`、`MEMORY_PROT_*`、`MEMORY_SEAL_*` | descriptor上限`4096`；errno见`include/zero/abi.h`的`syscall_error_number`，本表不重复列举（唯一owner是该enum，语义归属见第10节）；对象`1..28`；对象局部权限位`0..6`及`36/37`；内存保护与封装标志 | 当前有效但没有稳定分叉；改变、复用或重解释前必须按当前生命周期审计 | `include/zero/abi.h`、`include/zero/errno.h`（内核侧别名，不定义数值） |
| `native.capability` | 实验纪元1 | `SYSCALL_CAP_*` | 系统调用`0x7f000700..704` | 换代前不可复用 | `include/zero/experimental/capability.h` |
| `native.memory-object` | 实验纪元1 | `SYSCALL_MEMORY_*` | 系统调用`0x7f000800..804` | 换代前不可复用 | `include/zero/experimental/memory_object.h` |
| `native.execution` | 实验纪元1 | `SYSCALL_THREAD_*`、`SYSCALL_PROCESS_EXIT` | 系统调用`0x7f000900..902` | 换代前不可复用 | `include/zero/experimental/execution.h` |
| `native.clock` | 实验纪元1 | `SYSCALL_CLOCK_MONOTONIC` | 系统调用`0x7f000a00` | 换代前不可复用 | `include/zero/experimental/clock.h` |
| `native.debug` | 实验纪元1 | `SYSCALL_DEBUG_WRITE` | 系统调用`0x7f000b00` | 换代前不可复用；入口删除时整区回收（见`doc/status/current_todo.md`） | `include/zero/experimental/debug.h` |
| `native.low-core-history` | 历史实验分配（仅追溯） | 历史`SYSCALL_*` | 系统调用`9..14`、`20..37`、`39` | 不再构成占位、墓碑或复用限制 | `checkpoints/phase3-v1.md`、`phase4-v1.md` |

低端编号段（`0x00000000..0x7effffff`）当前不分配给任何系统调用：已实现的原生入口全部位于`0x7f...`实验bands。低端的历史分配只作为
checkpoint追溯事实保留，不再约束编号复用；调用低端任何编号都由dispatcher的unknown-syscall路径返回`-ENOSYS`。

当前没有stable identity，因此没有deprecation或withdrawal状态。未来出现真实stable fork、弃用或撤回需求时，按其精确identity、现实consumer、
已分发工件、持久数据和安全作用单独确认契约与证据；本文不预建常驻运行治理状态机。

## 10. errno 分配与语义审计

状态：`PROPOSED`

errno的名字和数值由`include/zero/abi.h`的`syscall_error_number`唯一拥有，内核侧别名由`include/zero/errno.h`提供。
本节记录当前32个分配在实现中的实际语义、语义借用和缺口；它不改变任何数值或名字，只把"每个码在Zero里表示什么"变成可查事实。

每个分配都有真实使用点，无死码。本节按码声明不可从代码直接读出的判断——语义归属、语义借用、决策依据和迁移候选——
不重复记录数值与用点计数：数值的唯一owner是`include/zero/abi.h`的`syscall_error_number`，用点可从源码检索，
重复记录只会制造需要反复同步的第二份事实。

`-E<NAME>`与`-SYSCALL_E<NAME>`是同一套符号的两种拼写（`include/zero/errno.h`提供无前缀别名），迁移按符号进行、不区分拼写；
只检索无前缀拼写会漏掉userspace侧的大部分用点。

### 10.1 语义对齐

名字与POSIX语义一致，实现用法与之一致。

| 错误码 | 实际语义 |
|---|---|
| `EPERM` | 权限不足 |
| `ENOENT` | 目标不存在 |
| `EIO` | 底层I/O失败 |
| `EBADF` | 空/非法slot或handle |
| `EAGAIN` | 暂时无法满足，可重试 |
| `ENOMEM` | 内存不足 |
| `EFAULT` | 用户地址无效 |
| `EBUSY` | 对象被占用 |
| `EEXIST` | 已存在 |
| `ENODEV` | 无此设备 |
| `EINVAL` | 参数或对象状态非法（用量最大，形态见10.8.9） |
| `ENOSPC` | 容量/空间耗尽 |
| `ERANGE` | 结果超出范围 |
| `EDEADLK` | 检测到死锁 |
| `ENOSYS` | 未实现的系统调用 |
| `EOVERFLOW` | 计数/偏移溢出 |
| `EMSGSIZE` | 消息超出上限 |
| `ENOTSUP` | 操作不支持 |
| `ETIMEDOUT` | 等待超时 |
| `EALREADY` | 已在目标状态 |
| `EINPROGRESS` | 操作进行中 |
| `ECANCELED` | 操作被取消 |

### 10.2 受控借用（`defaults.md`第175行已规定，概念同构）

| 错误码 | 借用来源 | Zero语义 |
|---|---|---|
| `ESTALE` | POSIX NFS文件句柄过期 | handle的generation已落后 |
| `EKEYREVOKED` | Linux keyring密钥被撤销（POSIX无此码） | authority/receipt已被revoke |

两者的借用是语义同构而非编号复用：共同概念是"持有的引用已失效"。`defaults.md`第175行把它们写作capability lookup的默认结果。

### 10.3 借用但域不同

| 错误码 | POSIX语义 | Zero语义 |
|---|---|---|
| `EDQUOT` | 磁盘配额超限 | 资源域/发现配额超限 |
| `E2BIG` | 参数列表过长 | descriptor/记录超出静态上限 |
| `EADDRINUSE` | 地址已被占用 | 物理地址区间已被占用，与实现语义一致 |

`E2BIG`的Zero语义是"输入超出静态上限"，与POSIX方向一致但不指exec参数列表。触发点是`SYSCALL_DESCRIPTOR_MAX_SIZE`、
claim profile/manifest记录上限和buddy最大block；EFI `EFI_BUFFER_TOO_SMALL`是唯一的boot域转换点。

### 10.4 语义错配

| 错误码 | POSIX语义 | Zero实际语义 |
|---|---|---|
| `EPIPE` | 向读端已关闭的管道写入 | 三类语义混合，见10.5 |
| `ELOOP` | 符号链接循环 | 两种失败态共用 |
| `EPROTOTYPE` | 套接字协议类型错误 | 消息kind与期望不符 |
| `EPROTONOSUPPORT` | 协议族不支持 | descriptor的`version`与内核期望的ABI epoch不符 |

本表记录的是迁移前的借用状态。10.8实施后：`EPIPE`拆为`EOBJCLOSED`/`EPEERDEAD`后删除，`EPROTOTYPE`与
`EPROTONOSUPPORT`连同等别名一起删除，`ELOOP`保留但收窄为只表示遍历中的重复访问。

`EPROTONOSUPPORT`的全部生产用点都是同一个检查`header.version != expected_version`
（`syscall_descriptor.c`、`syscall.c`、`call_capability.c`、`endpoint_capability.c`、`memory_slice_capability.c`、
`wait_token_capability.c`）。这是`ZERO_EXPERIMENTAL_*_ABI_EPOCH`机制产生的失败态，与POSIX的套接字协议族没有共同概念。

`ELOOP`的两个语义是：遍历中重复访问同一节点（`src/drv/bus/pci.c`的枚举路径，同一bus被到达两次）与派生/嵌套深度超限
（`capability.c`、`resource_account.c`）。`pci_topology_validate`里的两处`ELOOP`在当前路由规则下不可达：
`pci_function_bridge_routing_valid`要求bridge的`secondary > primary == location.bus`，祖先链的bus严格递增，
既不会回到起点也不会超过view内的function数，因此它们目前是防御分支。

### 10.5 `EPIPE`不是单一失败态

`EPIPE`承载三类不同语义，这是它必须拆分而不是换名的理由：

| 类别 | 触发条件 | 代表位置 | 相对规模 |
|---|---|---|---|
| 目标对象/入口已不可用 | kobject已离开`LIVE`；capability table `accepting`已关闭；address space非`ACTIVE`；记账对象已释放；wait token/operation已关闭；bootstrap已交付；endpoint方向已关闭 | `capability.c`、`sched.c`、`address_space.c`、`wait_operation.c`、`wait.c`、`waitset_private.c`、`catalog_bootstrap.c`、`endpoint.c`、`memory_object.h`契约注释 | 绝大多数 |
| 对端或持有者已死亡 | call completion的`SERVER_DEAD`/`SERVER_DROPPED`；endpoint owner死亡；被start的process的creator已死亡 | `call_completion.c`、`endpoint.c`、`sched.c` | 少数 |
| 内部不变量哨兵 | `!transaction->target_process`等"按设计不该发生"的路径 | `claim_authority.c`、`claim.c` | 个别 |

第三类按10.8.3对`syscall.c`的同一逻辑应改为fail-stop，不应换成新码。前两类必须分为两个码：
`defaults.md`第175行已经预留了这个出口（"peer/object dead使用`-EPIPE`或专用peer-dead error"）。

endpoint方向关闭算第一类而不是第二类：SEND shutdown只置`ENDPOINT_STATE_SEND_CLOSED`且对象保持`LIVE`，
失败的是"这个入口不再接受提交"，不是"对端死了"。

同一失败条件还存在两个码的冲突，本次未裁决：进程状态非`INERT`/`ACTIVE`时`sched.c`返回`-EPERM`、
`endpoint.c`返回`-EPIPE`。

### 10.6 Zero独有失败态与专用码

这些失败态由Zero的对象与消息模型产生，POSIX没有对应概念；10.8已为它们分配专用码：

| 失败态 | 迁移前的借用 | 专用码 |
|---|---|---|
| 目标对象或操作入口已不可用 | `EPIPE` | `EOBJCLOSED` |
| 对端或持有者已死亡 | `EPIPE` | `EPEERDEAD` |
| 派生或嵌套深度超限 | `ELOOP` | `EDEPTH` |
| 消息kind不匹配 | `EPROTOTYPE` | `EBADKIND` |
| descriptor ABI epoch不匹配 | `EPROTONOSUPPORT` | `EABIEPOCH` |

迁移前这族语义已有公开契约文字（`include/kernel/kobject.h`、`include/mm/memory_object.h`、
`include/kernel/capability.h`都写着"object已开始销毁/closing返回`-EPIPE`"），迁移时已同步改为`-EOBJCLOSED`。

### 10.7 数值分配原则（维护者已确认）

- Zero不对任何外部ABI的errno数值空间做避让。查询"某个值是否被POSIX、Linux或其他系统占用"不作为分配依据；
  与外部系统数值重合既不是兼容承诺，也不是需要修正的缺陷。
- 不追求与任何外部errno表逐项对齐。外部表服务于POSIX的文件/进程/网络对象模型，Zero是capability与消息模型，
  逐项兼顾必然引入语义错位，而Zero不需要这类互操作。
- 数值按Zero自己的语义分区组织：与POSIX概念同构的通用错误类别占低位连续区；Zero对象模型独有、外部无对应概念的
  失败态使用独立的高位段，使数值本身承载"通用类别还是Zero独有语义"这一信息。分区的理由是Zero自己的可读性与
  扩展空间，不是因为该段未被外部占用。具体数值以`include/zero/abi.h`为准，本节不重复记录。
- 名字沿用Unix惯例的`E`前缀。这是通用命名惯例，不是对某个具体内核的复制。
- 现有分配不因"与POSIX/Linux重合"而修改。它们保留原值是历史选择的延续，不构成稳定承诺。

### 10.8 迁移方案

状态：`PROPOSED`；两批均已实施并验证（已经一轮独立复审，findings处置见10.8.8）

目标：把10.4/10.6中"POSIX无对应概念"的失败态从借用改为Zero自有码，并修正一处内部不可达状态被当作errno返回的缺陷。

#### 10.8.1 新增错误码

| 新码 | 替换 | Zero语义 |
|---|---|---|
| `EOBJCLOSED` | `EPIPE`第一类 | 目标对象或操作入口已离开可用状态，不再接受新的提交：kobject离开`LIVE`、capability table `accepting`关闭、address space非`ACTIVE`、记账对象已释放、wait token/operation已关闭、bootstrap已交付、endpoint方向已关闭 |
| `EPEERDEAD` | `EPIPE`第二类 | 操作的对端或持有者已死亡，结果不会到达：call server死亡或绑定被丢弃、endpoint owner死亡、process creator死亡 |
| `EABIEPOCH` | `EPROTONOSUPPORT` | descriptor的`version`与内核期望的ABI epoch不符 |
| `EBADKIND` | `EPROTOTYPE` | 消息kind与操作期望不符 |
| `EDEPTH` | `ELOOP`的深度部分 | 派生或嵌套深度达到实现推进上限 |

命名说明：`EOBJCLOSED`取全条件的含义（多数触发是"离开LIVE"或"入口关闭"，含`CLOSING`，故不用`DEAD`）；
`EPEERDEAD`沿用`defaults.md`第175行已有的"专用peer-dead error"措辞；`EABIEPOCH`与常量名`*_ABI_EPOCH`对齐。

实施分两批，数值取10.7所述独立段内的连续区间、按实施顺序分配（具体数值的唯一owner是`include/zero/abi.h`，
本节不记录）：

- 第一批（已实施）：分配并迁移`EABIEPOCH`/`EBADKIND`/`EDEPTH`，以及10.8.3的fail-stop和随之失去消费者的`ESRCH`。
- 第二批（已实施）：分配并迁移`EOBJCLOSED`/`EPEERDEAD`。实施前对全部`EPIPE`用点做了逐点归类：**产生点**按语义择一，
  **判别点**（读该值做分类的地方，如`sched.c`的panic条件、`endpoint_capability.c`的wait-result映射、userspace的
  terminal错误集合）同时接受两个码，以保持行为等价。

#### 10.8.2 `ELOOP`收窄

`ELOOP`保留，但只表示遍历中重复访问同一节点（`src/drv/bus/pci.c`的PCI bridge父子链）。深度超限改用`EDEPTH`，
`ELOOP`因此从"两个失败态共用一个码"恢复为单一语义。`resource_account.c`的一行两义需要拆开。

#### 10.8.3 内部不可达状态改 fail-stop

`src/kernel/syscall/syscall.c`中`syscall_current_process()`返回`NULL`表示"进入syscall的线程不属于任何进程"。
这与返回路径的user-return校验（`src/arch/x86_64/kernel/intr.c`判`USER_RETURN_INVALID`并要求`thread && thread->process`，
否则panic）重复；该条件下的frame本来就不能合法返回用户态，所以`-ESRCH`不会真的到达userspace。

改为fail-stop时必须用`panic()`或`always_assert()`（`include/kernel/panic.h`）：`assert()`在非`DEBUG`构建被展开为
`((void)0)`，用它会让`rax`保留syscall号当正整数结果返回。该panic不是KARCH-010的system terminal语义，需在注释中写明。

同一"无current process"条件在内核里还有三种处置（走正常退出、返回`-EFAULT`、判无效），本次只处理这一处，
其余作为独立登记项。

#### 10.8.4 删除项与数值占位

`EPROTOTYPE`、`EPROTONOSUPPORT`、`ESRCH`已在第一批连同`include/zero/errno.h`的别名一起迁空，并从
`syscall_error_number`删除；`EPIPE`已在第二批迁空并删除（它被拆成两个码，没有直接继任者）。
一律不保留别名、数值占位或双版本分派。

这些码腾出的数值记为**未分配、可复用**，复用前必须在本节登记。这条裁定补上§9"表中未明确允许复用的分配
一律不得复用"对这些数值的空缺；依据是Zero没有已发布二进制、持久数据或第三方消费者引用它们，与§9对历史
syscall编号的处理原则一致。

`ESRCH`的处置（已实施）：supervisor/registry/init把`-ESRCH`作为"terminal process error"接受集合的成员之一
（`user/service/core/supervisor/supervisor_runtime.c`、`user/service/registry_actor.c`、
`user/integration/registry_broker.c`、`user/integration/smoke_supervisor.c`、
`user/init/production_init.c`，以及`unittests/supervisor_runtime_test.c`）。核算确认kernel侧不再有任何`ESRCH`
生产者（`syscall_process_terminate()`只返回`-EALREADY`、`0`或capability lookup错误；`wait_process_wait`只返回
`0`/`-ETIMEDOUT`/`-ECANCELED`或wait结果错误），这些分支均不可达，因此按不可达分支删除，没有用别的值顶替。

#### 10.8.5 明确不迁移的分配

`ESTALE`、`EKEYREVOKED`、`EDQUOT`（概念同构，且`defaults.md`第175行的capability lookup默认值依赖它们）、
`E2BIG`（Zero语义是descriptor/记录超出静态上限）、`EADDRINUSE`（表示物理地址区间被占用，语义准确），
以及10.1中其余通用类别。

#### 10.8.6 迁移面清单

源码（除用点本身）：`include/kernel/kobject.h`、`include/mm/memory_object.h`、`include/kernel/capability.h`的契约注释，
`include/zero/experimental/device.h`的receipt字段注释，`include/zero/experimental/call.h`的`error`字段。
userspace消费点：`user/service/registry_backend.c`（用`-SYSCALL_EPIPE`判别`CLOSED`）、10.8.4列出的supervisor/registry/init
各文件，以及`user/init/production_init.c`中少数用无前缀`-EAGAIN`的位置（同一文件其余处用带前缀拼写，顺手统一；
`include/zero/errno.h`自称"只提供内核代码使用的无前缀别名"却被`-include include/base.h`带进userspace的泄漏问题
另立登记项，不在本次范围）。

文档：`doc/roadmap/defaults.md`第175行的lookup默认值、`doc/roadmap/entry-abi.md`（其"Linux-compatible数值子集"
表述与10.7的分区原则冲突，必须改写）、`doc/roadmap/ipc.md`、`doc/abi/experimental/`中列出这些错误码的各文件、
`doc/learning/glossary.md`、`doc/implementation/user-output-transaction.md`。`doc/abi/checkpoints/`下的历史checkpoint
不重写，在10.8中标注这四个码已从当前集合删除。新码还需要按`doc/roadmap/entry-abi.md`的规则登记进
"当前实验错误号精确集合"。

数值载体：`device` receipt的`commit_errno`/`cleanup_errno`是`uint32_t`**正数**errno，与syscall出口的负数表示方向相反，
需要在文档中写明其编码是errno magnitude。

#### 10.8.7 测试补充

本轮补上的定向测试：

- `EBADKIND`：`unittests/call_completion_test.c`的`test_datagram_receive_rejects_call_message`——先用
  `endpoint_call_submit_prepared`放一条CALL消息进ring，再用DATAGRAM接收路径（`endpoint_receive`）去取，
  断言返回`-EBADKIND`而不是把call消息当datagram交付。
- `EDEPTH`：`unittests/capability_derivation_test.c`——每层derive用一个独立table（derive要求
  `source_table != target_table`），逐层派到`CAP_DERIVATION_MAX_DEPTH`，再深一层断言`-EDEPTH`。

两处都做过反向验证：把期望值改成`-EINVAL`确认测试确实会失败，排除"跑绿只因为没测到"。

仍未覆盖：

- `ELOOP`：`pci_topology_validate`的两处在当前路由规则下不可达（见10.4），写不出回归断言；可达的是
  `pci_enumerate_bus_inner`的"同一bus被到达两次"，需要PCI拓扑fixture。`ELOOP`本次没有改变语义归属
  （只有`capability`/`resource_account`的深度部分改用`EDEPTH`），所以这一项属于加固而非回归防线。

验证入口：`make`（`-Werror`覆盖遗漏）、`./scaffold debug-matrix host-unittest`（`unittests/`含errno断言）、
`./scaffold check repository`、`make all QEMU_INTEGRATION_TEST=1`（覆盖`user/integration/`，它不在host测试里），
以及`capability_batch_test`、`call_completion_test`、`device_discovery_test`、`physical_resource_registry_test`、
`endpoint_test`、`resource_account_test`定向。

#### 10.8.8 复审处置

一轮fresh-context独立复审的findings处置：

| 复审发现 | 处置 |
|---|---|
| `EPIPE`语义不单一（对象终态/对端死亡/内部哨兵），且与`EPERM`存在同条件两码 | `ACCEPTED`，改为拆两个码，见10.5/10.8.1 |
| `ESRCH`在userspace有多个消费者，"失去唯一消费者"的论断错误 | `ACCEPTED`，见10.8.4 |
| 统计口径漏掉`-SYSCALL_E*`拼写，"userspace service不使用errno"失真 | `ACCEPTED`，见本节开头 |
| `-ESRCH`不会到达userspace（user-return校验会panic），原理由错误 | `ACCEPTED`，见10.8.3 |
| fail-stop形式未定义，`assert()`在Release被编译掉 | `ACCEPTED`，见10.8.3 |
| 未裁决被替换码的数值占位与复用 | `ACCEPTED`，见10.8.4 |
| 文档更新面漏device receipt、`call.h`、`entry-abi.md`等 | `ACCEPTED`，见10.8.6 |
| 新码未登记进`entry-abi.md`显式集合 | `ACCEPTED`，见10.8.6 |
| `EBADKIND`/`EDEPTH`/`ELOOP`收窄零测试覆盖 | `ACCEPTED`，`EBADKIND`/`EDEPTH`已补测试并做反向验证，`ELOOP`见10.8.7 |
| `EOBJECTDEAD`比实际条件窄、`EABIVERSION`与`*_ABI_EPOCH`不统一 | `ACCEPTED`，已定为`EOBJCLOSED`/`EABIEPOCH` |
| `resource_account.c`一行两义 | `ACCEPTED`，见10.8.2 |
| `pci.c`的成环判据是鸽笼上界而非深度上限 | `ACCEPTED`，措辞已改 |

#### 10.8.9 尚未覆盖

`EINVAL`的用点形态（null-check、状态/类型、内部解析失败混在一起）说明内核内部错误域与ABI错误域共用了一个
`int`命名空间。把这层分开是独立的内核内部改动，不改变userspace观察到的任何值，不在本次迁移范围。

本节只记录事实与候选方案。10.8处于`PROPOSED`，在维护者确认前，10.4的错配保持现状，
不得据本节把任何错误码描述为已冻结、已弃用或已迁移。
