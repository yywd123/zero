# 设备子系统职责边界

Active Experimental Device 实现将通用权威机制与具体硬件策略分离。本文只记录epoch 1过渡实现事实，
不定义替代Device ABI或长期微内核边界；该替代边界以`microkernel-boundary-audit.md`和`device-graph.md`为准。

该文只描述待迁移的当前实现。Epoch 1 Catalog、profile backend、专用IRQ syscall和bootstrap publication
已经批准不兼容重置；长期provider/device graph/userspace uACPI/interrupt-event边界以
`doc/roadmap/device-graph.md`为准。不得为了维持本文目录结构新增builtin driver或兼容wrapper。

## 通用核心

以下通用模块不得识别 COM2、UART、VGA、Bochs 或具体 PCI identity：

- epoch 1的`discovery.c`、`discovery_object.c`和`discovery_capability.c`暂存过渡拓扑记录与权威；替代实现必须
  迁移为kernel operational graph facts和userspace Catalog projection。
- epoch 1的`claim_profile.c`解析过userspace profile records；替代contract必须让userspace解析rich profile，
  kernel只验证bounded selector、generation、range、rights和hardware safety constraints。
- epoch 1的`claim.c`包含proposal、commit transaction和原子capability publication；替代ABI不得把proposal/review
  workflow作为kernel public object，保留的claim transaction只负责不可绕过的authority validation和effect commit。
- `src/kernel/device/claim_authority.c`负责 claim生命周期、resource objects、revoke顺序和cleanup debt。
- epoch 1的`claim_manifest.c`解析过privileged view、资源子集并记录backend；替代实现不得由kernel解释manifest、
  matching或backend selection。
- `src/kernel/device/claim_pio.c`、`claim_mmio.c`和`claim_irq.c`实现typed resource authority，不识别具体设备。
- epoch 1的`catalog_bootstrap.c`曾收集publication并交付catalog root；替代实现中Catalog只能是graph的受权projection，
  不形成独立canonical root或manager singleton authority。
- `src/kernel/device/irq_route.c`把调用者提供的ISA IRQ适配到架构路由。

commit必须使用校验immutable view时选出的backend，不得通过resource count、顺序或类型形状推断设备。

## 具体配置（Profile）

`src/kernel/device/claim_profile_backend.c`是epoch 1的具体策略边界，可以了解：

- COM2的16550 identity、PIO区间、ISA IRQ和safe-unowned quiesce顺序。
- QEMU Bochs VGA已验证的PCI identity和已quarantine的scratch-page profile。

每个backend负责校验完整的discovery publication，并提供窄接口`prepare`和`quiesce`。通用authority代码仍
拥有状态转换，只在规定的commit和revoke阶段调用这些操作。

即使新设备拥有相同resource shape，也必须增加显式backend，绝不能回落到已有profile。

具体publication constructor和完整publication validator必须归属于同一个profile owner，并共享identity与
resource常量。platform和driver调用者只提供运行时来源数据，例如已quarantine的physical base；不得复制
profile identity或validation policy。

## 发布（Publication）所有权

platform和driver provider必须在catalog root交付前构造并提交具体publication：

- x86 platform setup发布当前COM2 profile。
- 已绑定的Bochs VGA driver在完成quarantine和physical-resource registration后发布已审计的framebuffer资源。

bootstrap只接受通用publication records。root交付后，它必须拒绝继续publication和重新初始化，并释放creator
reference，使catalog生命周期由capability及其子对象拥有。

driver probe若保留quarantine、registry或catalog状态，必须返回绑定成功。返回未绑定成功的diagnostic probe
不得留下任何持久状态。

## Boot Framebuffer 与显示驱动

未来boot framebuffer不应由Device discovery根据地址形状直接伪装成已绑定显卡资源。`boot_env`交接的
provider-neutral framebuffer descriptor可以由后续consumer包装成`raw_fb`或其他fallback对象；具体显示对象
模型不在这里固定。运行期继续使用时必须由正常physical resource与mapping机制保护其物理extent、cache
alias和active users。该artifact本身不授予PCI config、BAR重编程、mode setting或其他device authority。

显示驱动绑定后，可以用自己的已验证memory resource是否完整包含`raw_fb` exact extent来建立候选关系，
但containment不是ownership证明。接管必须拒绝多设备/多BAR歧义、stale resource generation、cache class
冲突、未受控alias和其他active lease。设备与显示子系统必须提供一条受控关联/接管途径，协调既有writer并
转移或重建resource/mapping ownership；Driver不能直接重复注册或映射同一framebuffer范围。具体transaction
形状和最终display provider模型留待首个真实consumer决定。详细future边界见
`doc/roadmap/boot-environment.md`的“Future Raw Framebuffer 交接”。

## 测试边界

对于Active Experimental Device，`device_test_backend`只替换host环境最底层的PIO、MMIO和IRQ platform
operations。它不选择profile，也不得绕过claim state、capability publication、physical lease、owner lifetime或
cleanup debt。

共享backend类型只保留Active Device host coverage使用的PIO、MMIO、IRQ platform operations与claim prepare观察点；
已退役Device V1 lane的allocator、lock、cleanup-stage和interleave transaction-replacement hooks均已删除。

具体fixture值属于profile模块和profile-focused tests。即使unsupported identity拥有与受支持设备相同的
resource shape，generic core tests也必须验证它会被拒绝。

## 目录归属

Epoch 1 active Device discovery、profile parsing和manifest construction位于kernel components，作为迁移事实记录在
`src/kernel/device/`及对应头文件；这不是长期目录归属决策。替代实现必须把rich profile、manifest、matching和Catalog
construction迁到受权userspace service，kernel只保留graph facts、resource safety和claim/revoke mechanism。

Kernel operational graph的目标实现按模块目录收拢，而不是继续使用单个平铺`device_graph.c`承载core、PCI、
firmware和Catalog职责。目录与文件分离已按下列形状完成；core尚未与PCI解耦（`core.c`仍经`device_graph.h`
持有`pci_function_fact_t`并做PCI专用投影），因此迁移尚未越过第一步。名称可以在implementation contract冻结时微调，但所有权方向不得反转：

```text
src/kernel/device_graph/
    core.c          entity/relation storage、lifecycle和通用不变量
    pci.c           PCI snapshot到typed facet/entity/relation的graph侧适配
    firmware.c      provider evidence attachment与occupant identity核对
    catalog.c       operational graph到受权Catalog projection的适配
    validate.c      组合core及各typed adapter validator
    internal.h      仅该模块实现可见的builder和私有声明

include/kernel/device_graph.h
include/kernel/device_graph_pci.h
include/kernel/device_graph_firmware.h
include/kernel/device_graph_catalog.h
```

`device_graph/core.c`不得包含`drv/pci.h`、ACPI/provider-native类型或Catalog property规则。`pci.c`属于device graph，
因为entity identity、facet复制和`BUS_PARENT`生成策略由graph拥有；不得在PCI scanner目录建立反向
`device_graph`入口。`firmware.c`与`catalog.c`遵循同一消费者所有权规则。

该迁移不采用一次性大搬迁。先移动现有PCI/firmware/Catalog入口并保持行为不变，再让core API只接收通用
entity/relation spec或等价builder输入，随后拆出owned typed fact storage，最后删除平铺旧文件和无关include。
中间阶段不得增加forwarding wrapper作为长期兼容层，也不得因尚未完成数据结构拆分而宣称core已经与PCI解耦。

### core与PCI解耦的具体形态

状态：步骤1与步骤2已实施。`device_graph_facet_t`取代了内嵌的`pci_function_fact_t`；
原先挂在`device_graph_projection_t`上的PCI字段已迁为`device_graph_pci_projection_t` + `device_graph_pci_project`；
PCI与firmware的入口已从`device_graph.h`迁入`device_graph_pci.h`/`device_graph_firmware.h`，
core头不再传递依赖任何provider头。步骤3仍待实施。

**现状的三个耦合点**

1. `include/kernel/device_graph.h:3-4` include `kernel/firmware/relation.h`与`arch/x86_64/drv/pci.h`，
   于是core头传递依赖PCI驱动头。
2. `device_graph_entity_t`内嵌`pci_function_fact_t pci`（:25），因此`device_graph_t`的大小依赖PCI类型，
   而`src/arch/x86_64/acpi/acpi.c:32`用静态变量持有该类型。
3. `device_graph_projection_t`的`segment/bus/device/function`在**生产**代码里没有消费者：唯一生产调用者
   `catalog.c`只使用`entity_id`与`generation`，其PCI属性直接读`graph->entities[index].pci`。
   但本节早期版本据此写成"没有消费者"，那是**错的**：`unittests/device_graph_test.c:96`在断言
   `projection.bus == 1 && projection.device == 3`。该断言只统计生产代码就会漏掉，而漏掉它会让
   "把projection的PCI字段搬走"看起来是零风险改动。这些字段属于PCI facet，搬迁时测试同步改用
   `device_graph_pci_project`。

**提议：opaque typed facet取代内嵌具体类型**

core不识别任何具体provider类型，只搬运字节；解释权归拥有该facet的adapter。

```c
/* include/kernel/device_graph.h — 零PCI/firmware依赖 */
#define DEVICE_GRAPH_FACET_MAX 64U   /* 由static_assert约束 >= 最大facet */

typedef struct device_graph_facet {
	uint16_t kind;   /* 由拥有它的adapter定义并解释；core不解释 */
	uint16_t size;
	uint8_t  bytes[DEVICE_GRAPH_FACET_MAX];
} device_graph_facet_t;

typedef struct device_graph_entity {
	uint64_t entity_id;
	uint64_t incarnation;
	uint64_t generation;
	device_graph_entity_state_t state;
	device_graph_facet_t facet;
} device_graph_entity_t;
```

`firmware_attachment_t`已经是provider-neutral的（`provider_id`/`provider_generation`/`provider_key`），可以留在core。

**为什么是内嵌字节区，而不是union或指针**

- 不用`union`：union必须列出所有成员类型，core就又要认识它们，等于没解耦。
- 不用`void *`：会引入facet的owner与释放时机问题，而当前PCI fact是值拷贝、没有外部生命周期；
  用一个指针等于凭空制造一个不存在的问题。AGENTS.md也明确禁止`void *` payload与callback registry这类预建抽象。
- 用内嵌定长值：entity被清零或释放时facet自然一起走，不需要第二条同步路径。代价是有一个容量上限，
  该上限由`static_assert(sizeof(pci_function_fact_t) <= DEVICE_GRAPH_FACET_MAX)`在编译期暴露，而不是运行期溢出。
- 曾考虑的替代：把facet存在adapter自己的按entity_id索引的表里。更彻底，但当前只有一个全局graph实例时
  索引表无法支持多实例，且facet生命周期需要手动跟随entity。该方案记入下方未决问题。

**这块字节提供什么、不提供什么**

提供：core在编译期无法书写任何具体provider类型；`device_graph_t`的大小不依赖provider结构体布局；
facet的写入与解释权唯一属于定义它的adapter。

不提供：运行期访问保护（facet就在结构体里，任何持有entity指针的代码都可读），
也不提供类型系统保证（kind写错编译期不报，只有取用时的kind/size校验能挡）。
这里的"private"是**语义私有**（core不解释），不是**访问私有**。不得据此宣称provider数据受保护。

**API归属**

| 符号 | 归属头 | 说明 |
|---|---|---|
| `device_graph_init`/`advance_generation` | `device_graph.h` | core |
| `device_graph_add_entity(graph, entity_id, incarnation, facet, out)` | `device_graph.h` | 通用入口，取代`device_graph_add_pci` |
| `device_graph_add_relation(graph, source, target, type)` | `device_graph.h` | 通用 |
| `device_graph_project_entity`/`_by_id` | `device_graph.h` | 只输出通用字段 |
| `device_graph_validate` | `device_graph.h` | 组合core与各adapter validator |
| `device_graph_pci_entity_id`/`add_pci`/`reconcile_pci` | `device_graph_pci.h` | pci.c |
| `device_graph_pci_project(graph, index, pci_view)` | `device_graph_pci.h` | 取代projection里的PCI字段 |
| `device_graph_pci_validate(graph)` | `device_graph_pci.h` | pci.c的facet校验 |
| `device_graph_attach_firmware`/`attach_acpi_fact` | `device_graph_firmware.h` | firmware.c |
| `device_graph_catalog_publication` | `device_graph_catalog.h` | 不变 |

**迁移步骤与状态**

1. **已完成**。引入`device_graph_facet_t`，把`device_graph_entity_t`内嵌的`pci_function_fact_t pci`换成facet，
   由`pci.c`提供`device_graph_pci_set_facet`/`device_graph_pci_facet`，并以
   `static_assert(sizeof(pci_function_fact_t) <= DEVICE_GRAPH_FACET_MAX)`把容量约束钉在编译期。
   同时把投影的PCI字段迁为`device_graph_pci_projection_t` + `device_graph_pci_project`，
   `catalog.c`与`unittests/device_graph_test.c`改用后者。
   这两件事**不能拆开做**：facet一旦对core不透明，core就填不出projection的PCI字段，所以"搬存储"与
   "搬视图"必须同时发生（原提案把它们放在步骤1与步骤3，那是把一组原子改动切成了两半）。
   `device_graph.h`此时仍include pci头，因为`add_pci`等签名还在。
2. **已完成**。`add_pci`/`reconcile_pci`/`pci_project`/`pci_entity_id`与`device_graph_pci_projection_t`
   迁入`device_graph_pci.h`，`attach_firmware`/`attach_acpi_fact`迁入`device_graph_firmware.h`，
   `device_graph.h`不再include任何provider头。
   实施中发现两件原提案没预见到的事：
   (a) 模块私有头`internal.h`原先同时承载core查找helper与PCI facet helper，而`core.c`包含它，
       于是core仍会经它看到PCI类型。"删掉device_graph.h的include"并不足以让core解耦，
       必须把私有头也拆成`internal.h`（core私有，零provider类型）与`pci_internal.h`
       （PCI facet存取，含`<drv/pci.h>`完整定义）。相应判据不是"头文件文本干净"，而是
       "`core.c`的依赖文件里没有任何provider头"，用编译器生成的`.d`验证。
   (b) `include/arch/x86_64/drv/pci.h`只是前置声明版，完整定义在`include/drv/pci.h`；原来
       `device_graph.h`经`kernel/firmware/relation.h`间接拉入完整定义。删掉那条链后，
       需要读`pci->location`或做`sizeof`的TU必须显式包含`<drv/pci.h>`。
       这类"靠传递包含偶然成立"的依赖正是本拆分的收益之一：它以前不会被任何人注意到。
3. **待实施**。core API收窄为通用entity/relation spec（由`device_graph_add_entity`取代`add_pci`）。

**验证**

- 每步后`make`、`./scaffold check repository`和`./scaffold debug-matrix host-unittest`必须全绿。
- 步骤1的完成判据：`src/kernel/device_graph/core.c`不出现`pci`字样；`device_graph_test.c`覆盖
  facet的kind或size被篡改时`device_graph_pci_project`返回`-ENODEV`，即校验不是走过场。
- 步骤2的完成判据（已满足）：`include/kernel/device_graph.h`不得匹配`arch/x86_64/drv/pci`、
  `kernel/firmware`、`pci_function_fact_t`或`pci_topology_snapshot_t`；
  **并且`core.c`的依赖文件（`*.d`）不含任何provider头** —— 只检查头文件文本会漏掉模块私有头的传递路径。
- attached firmware与PCI facet的一致性校验必须只有一个owner，不得在`device_graph_pci_validate`与
  `device_graph_validate`之间重复。

**未决问题**

- facet采用变长字节区还是按kind的定长联合。本提案选前者（core零provider知识），代价是类型安全由adapter自证。
- facet当前是值拷贝、无外部生命周期；若将来facet引用外部对象，需要独立的owner规则。
- 多graph实例时facet storage是否仍内嵌。当前只有一个全局实例。
- `pci_function_fact_validate`声明在`kernel/firmware/fact.h`（PCI事实的校验函数住在firmware侧），
  因此PCI facet的校验实现必须包含firmware头。这是既有布局，未在本次拆分中改动，归属值得单独处理。

## 静态约束

当前没有Device职责边界专用Repository checker。职责边界由模块公共API和依赖方向、正向build/source closure及
工程review共同验证；审查必须覆盖manifest/profile parsing、discovery、IRQ routing和typed resource adapters，
不能把目录名或编译成功当作边界证明。

新增generic Device源文件时，必须复审其模块owner、include方向、source group和production/integration artifact closure。
Makefile发现文件或现有Repository checker通过都不会自动证明上述架构边界。
