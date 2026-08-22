# PCI 实现备忘

这不是正式设计文档，只记录整理 PCI 代码时已经想清楚的边界，以及以后做 rescan、hotplug、BAR remap 时容易踩的坑。

## 基本单位是 function

PCI 核心当前以一个完整 BDF 对应的 function 为基本单位：

```text
segment:bus:device.function
```

不要为了名字直观再引入一个泛化的 `pci_device_t`。多功能设备本来就会暴露多个独立 function，它们可能有不同的 class、BAR、command、IRQ 和驱动。

如果某个驱动需要把同一 `segment:bus:device` 下的多个 function 当成整体，应由驱动自行收集和组合。只有出现明确的共享 reset、power domain 或其他跨 function 资源需求时，才考虑引入专门的 group 元数据。

## Location 和 occupant 要分开理解

`pci_function_location_t` 表示逻辑 PCI 位置，fact 表示某一代枚举在该位置观察到的 occupant。

例如同一位置可能经历：

```text
generation 1: 0000:03:00.0 -> device A
generation 2: 0000:03:00.0 -> absent
generation 3: 0000:03:00.0 -> device B
```

BDF 相同不代表还是原来的设备。驱动或资源状态不能只用 BDF 判断引用是否仍然有效。

也不要为完整 PCI 地址空间预分配所有可能的位置。一个 segment 就可能有 65536 个 function location，大部分不会存在。继续使用固定容量的稀疏集合，只物化实际观察到、曾经存在或固件明确描述的位置。

另外，BDF 是逻辑路由位置，不等于物理 PCIe slot。真正的物理插槽身份可能来自 PCIe Slot Capability、ACPI `_SUN` 或平台描述，应作为另一类实体或关系建模。

## Fact 应该冻结并只读

枚举完成后，`pci_function_fact_t` 应作为不可变观察结果暴露。外部查询接口优先接收或返回 `const pci_function_fact_t *`。

适合放在 fact 中的是：

- location
- generation 和 incarnation
- vendor/device ID
- revision
- class/subclass/prog-if
- header type
- 不随资源重新分配变化的 capability 描述

不适合放在 fact 中的是：

- BAR probe cache
- BAR 当前映射和 claim 状态
- command/decode 当前状态
- IRQ 当前路由和启用状态
- registry 链表节点
- 指向其他 fact 的裸指针

枚举时读取的 BAR 原值和探测缓存保存在 occupant runtime state 中。以后如果支持 BAR remap，需要进一步区分 BAR 的静态能力和当前分配地址，避免把可变地址长期当成稳定 fact。

## Runtime state 必须绑定 occupant

可变状态放在 `pci_function_runtime_state_t`，并绑定：

```text
location + generation + incarnation
```

不能允许 function A 的 fact 与 function B 的 runtime state 任意组合。所有可能访问硬件的入口都应先验证绑定信息。

仅验证 runtime 与传入 fact 一致还不够。执行配置空间读写前，还应确认该 fact 仍是 location registry 中的当前 occupant。否则旧驱动可能在设备被替换后误操作同一 BDF 上的新设备。

未来长期操作还需要 pin/reference 或生命周期锁，避免以下竞态：

```text
CPU 0 验证旧设备仍存在
CPU 1 移除并替换设备
CPU 0 继续访问配置空间
```

generation 检查不能替代并发同步。

## Generation 和 incarnation 的职责

建议同时保留两种版本：

```text
topology generation
    整个 PCI topology snapshot 的版本

location incarnation
    某个 location 上 occupant 的生命周期版本
```

全局 generation 用于 snapshot、DMAR、VT-d 和 device graph 的一致性。局部 incarnation 用于防止无关设备变化导致所有引用失效，也用于识别同一 BDF 上的新 occupant。

BAR remap或IRQ路由变化通常不表示 occupant 被替换，不应增加 incarnation。此类变化如果需要版本，应使用单独的 runtime/resource generation。

## Rescan 不应原地修改旧 fact

以后支持 rescan 时，不要边扫描边修改当前可见 topology，也不要覆盖已经发布的 fact。

更安全的流程是：

```text
构建候选 generation
重新枚举 function
校验 location 唯一性和 bridge 关系
与旧 generation 对照
完整成功后原子发布
旧 generation 进入 stale
```

同一位置的处理规则大致是：

- occupant未变化：可以延续稳定身份和incarnation
- function消失：旧引用立即失效
- 新location出现：创建新fact
- 同一location出现新occupant：增加incarnation

如果没有hotplug事件且替换设备的配置身份完全相同，软件不一定能检测到物理替换。PCIe Device Serial Number可以增强判断，但不能作为普遍前提。

当前启动流程可以继续定义为一次性枚举并冻结。现在的重点是不要设计出未来只能原地修改旧fact的接口。

## Topology 关系不要保存裸 fact 指针

`parent_bridge` 这类关系使用location关系，而不是 `pci_function_fact_t *`：

```text
child location -> parent bridge location
```

裸指针的问题包括：

- fact复制后仍指向旧registry对象
- rescan后可能悬空
- 无法自然表达generation
- snapshot校验依赖对象地址
- device graph复制fact时需要额外清理指针

当前表示为：

```c
bool has_parent_bridge;
pci_function_location_t parent_bridge_location;
```

解析关系时必须在同一个经过验证的 topology view 中按 location 查找parent，并检查：

- parent存在且属于同一generation
- parent确实是bridge function
- child和parent不是同一location
- parent链没有环

更完整的方案是把关系完全移出fact，使用独立的固定容量relation数组。这样fact描述观察，topology relation描述连接方式，runtime state描述可变状态。

## Device graph entity identity

当前device graph只物化PCI function entity。entity ID是PCI location的规范编码，并带有PCI namespace标志；它必须满足：

```text
entity_id == encode_pci_namespace(segment:bus:device.function)
```

namespace保证合法的`0000:00:00.0`不会编码成保留的无效ID `0`，也为未来其他entity类型保留独立编码空间。validator必须比较完整规范编码，不能只检查namespace位或非零。

entity ID表示location，不表示该位置上的occupant生命周期。同一个BDF被替换后entity ID可以相同，安全引用仍必须同时验证generation和incarnation。未来引入非PCI entity时，应给每种entity类型分配独立namespace/tag，并使用对应fact验证其完整编码。

## 查重只在边界做

正常枚举循环不会自己生成重复BDF。重复通常意味着：

- ACPI重复描述同一个PCI root
- 不同root的bus范围重叠
- 同一segment/bus被重复枚举
- 枚举部分失败后直接重试
- 手工构造的topology view无效

bridge在同一次枚举中回到已访问bus，应由visited bus检测为环路。跨root重复仍需要location registry的唯一性检查。

重复检查适合放在：

- 插入全局location registry之前
- `pci_topology_validate()`处理外部或手工构造view时

已经通过validate的view，其内部exact lookup只需要返回唯一function或`NULL`。不要让普通lookup再次承担重复诊断，否则错误语义混乱，还会丢失首次匹配与冲突项。

如果以后需要详细诊断，让validate可选返回冲突双方，而不是扩张普通lookup接口。

## Snapshot 是固定代的只读view

`pci_topology_view_t` 当前保存固定容量的function指针集合和generation。它不是完整PCI地址空间，也不是物理slot表。

需要持续记住它目前仍是borrowed view：function对象的生命周期必须覆盖view使用期。真正支持rescan时，要么为旧generation保留对象直到读者退出，要么改成拥有内容的不可变snapshot。

DMAR、VT-d、device graph和boot dump应只消费经过validate的同代snapshot，不能混用不同generation的fact或parent关系。

DMAR requester proof同时记录DMAR proof generation、PCI topology generation和function incarnation。VT-d activation plan继承这些绑定；真正激活前必须再次按完整location、PCI generation和incarnation核对当前snapshot。只保存requester ID或BDF不足以证明目标仍是制定计划时的occupant。

DMAR固件scope提供的是从`start_bus`开始的一组`device/function`步骤，因此接口命名为`pci_topology_resolve_by_steps()`。中间step必须是有效bridge，最后一个step才是endpoint或bridge target；不要把step命名成device对象或假设每一步都是bridge。

## BAR 探测注意点

BAR size探测会临时修改硬件，必须：

- 在硬件交互前完成所有静态合法性判断
- 临时关闭I/O decode、memory decode和bus mastering
- 写全1读取size mask
- 恢复BAR原值
- 最后恢复command寄存器
- 64-bit BAR同时处理高低DWORD
- 普通32-bit MMIO BAR绝不能把下一个BAR当成高32位
- 校验size为非零、2的幂，并且地址按size对齐
- 校验size mask属性位与原BAR属性位一致

BAR探测结果属于runtime cache。cache必须与location、generation和incarnation绑定，旧occupant的结果不能复用于新occupant。

## 后续演进

可以逐步把当前实现拆成以下职责，但不要为拆分而引入过多抽象：

```text
配置空间访问
单个function fact读取
location registry插入和查重
bridge递归枚举
topology snapshot和validation
runtime操作和生命周期验证
```

枚举失败目前可能留下已插入的部分结果。启动失败后直接panic时影响有限，但真正支持重试或rescan前，必须改成候选集合构建、失败回滚或原子提交。

`list_node`等registry实现字段已经位于内部record/node，不属于对外只读fact。后续重构必须保持这一边界。

优先保持以下原则：

```text
fact回答“观察到了什么”
location state回答“这个位置现在是谁”
topology relation回答“这些function如何连接”
runtime state回答“这个occupant当前处于什么状态”
validated reference回答“调用者是否仍有权操作这一代occupant”
```
