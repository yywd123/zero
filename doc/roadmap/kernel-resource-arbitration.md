# 内核只做资源仲裁，设备描述归用户态注册表

状态：`PROPOSED`（方向裁决 2026-11-15 已由维护者确认；resource grant 机制形状仍为候选）

上级候选：`doc/roadmap/device-authority.md`（当前 `CONFIRMED` 的 authority 形状）与
`doc/roadmap/device-publication.md`。本文只提出裁决候选与承重问题，不替代它们；
确认后由新条目 `SUPERSEDED` 旧条目并注明替代。

## 已确认的方向（2026-11-15，维护者）

1. 内核只做资源仲裁；设备身份与匹配归用户态注册表；普通进程拿到的"设备标识"只是让驱动干活的凭据。
2. root 的权利与信任分开：root 权利至高无上，boot 把全部资源范围交给它；除硬性安全约束外，
   范围怎么分发由 root 自己决定。
3. **全迁移**，不保留 `PUBLISH`/claim 与 resource grant 的双模型。
4. 注册表归 `registry`，不按类别拆成多个服务（记录带 kind，键与字段按 kind 分派）。
5. `system_manager`、`module_manager`、`device_manager` 三个名字都弃用。匹配不设集中方：
   驱动自己按注册表里"已发现但未绑定"的表项判断是不是自己的设备；resource grant 由 root 分发；
   进程与驱动生命周期由 `init` 监督。
6. 注册表的表项由**拥有枚举 authority 的一方**在驱动启动前创建（平台/`firmware_service` 对
   ACPI/PCI root，总线 driver 对它的下游总线）。驱动起来后只**完善**已有表项，不新建：
   事实段（id、位置、资源范围）由枚举方写，绑定段（probe 结果、能力、endpoint、代际）由驱动写，
   两段各自有 owner，消费者能分辨"这是事实"还是"这是声称"。
   好处：没驱动的设备仍然是表里的一行（`UNBOUND` 是一等状态），驱动无法凭空造出设备，
   两个驱动抢同一台设备时第二个绑定失败而不是各建一行。

机制形状（resource grant 记录、派生链、撤销后置条件的复用边界）仍是候选，见下文承重问题。

## 问题

两条既存事实互相矛盾，且第二条把设备知识留在了 ring 0：

1. `doc/roadmap/device-publication.md` 与 `device-authority.md` 都写明
   "`class_identity` 是匹配提示；Kernel 不用它建立 authority"。
2. `src/kernel/device/claim_profile_backend.c` 的 `device_claim_profile_select()`
   **正是**用 `class_identity` 选 backend，再由 backend 决定允许租出哪些资源：
   `ps2_keyboard_publication_valid()` 认可 keyboard 身份时只放 0x60/0x64 + IRQ1，
   认不出的形状直接 `-ENOTSUP`。

后果有三个，都不是"文档笔误"级别：

- 内核持有一份"可认领设备目录"，每多一类设备就多一份 ring 0 设备知识（`PS2_MOUSE`
  backend 就是这么加上去的，它把矛盾复制了第二份）。
- 闭世界：新设备必须先改内核才能被 claim，与"驱动在 ring 3"的方向相反。
- claim 的 cap 检查不构成约束：`device_discovery_scan_capability_next_publish()`
  给新视图装的是 `VIEW_RIGHT_MASK`（含 `PROPOSE`），拿到 catalog `SCAN` 的进程
  扫到哪台就能 claim 哪台。真正在挡的只有 class 形状表。

## 裁决候选

四层职责，内核完全不参与"设备是什么"：

    内核      资源仲裁：PIO/MMIO 范围与 IRQ 的所有权、重叠拒绝、route 形状、撤销后置条件、
              进程间 cap 派发（"拿标识找驱动"在机制上成立所需）
    驱动      说明"我在这些资源上发现了什么设备"：身份来自探测（复位、读 ID、协议握手），
              不是内核记账；驱动向注册表报告
    注册表    用户态：收驱动报告，向普通进程提供 name / 类别 / 代际 / 到驱动的 endpoint；
              驱动死亡即作废。归 `registry`（与 service discovery 同一 owner，
              publication/generation 语义共用），不新开组件
    普通进程  拿设备标识（到驱动的 endpoint cap + 注册表的名字/代际）让驱动干活

关键变化：**资源授权用 cap 表达**。平台服务从固件发现范围后持有 resource grant，按需派生给驱动；
claim 就是出示 resource grant。于是"0x60 归谁"是 authority 问题，"0x60 上是什么设备"是描述问题，
两者不再由同一张 class 表承担。

## 为什么这样更好（对上面三条的逐条回应）

- 内核不再需要"已知 class → 允许形状"：形状校验的职责被 resource grant 的父子关系取代
  （子范围必须是父范围的子集），这是纯算术，不含设备语义。
- 闭世界消失：新设备只要有驱动和一段被授权的范围即可，不需要内核变更。
- claim 的 cap 检查变得有意义：resource grant 不是扫描时"顺手发给所有人"，而是由持有者显式派生。
- 与 `AGENTS` 的身份规则一致：`class_identity` 回到"匹配提示"，只活在注册表和驱动之间。

## 承重问题（不回答就不能落地）

1. **范围所有权的表达**（待我自行收口）：resource grant 记录类别、base/length、rights、父 resource grant、
   代际与撤销状态；PIO/MMIO/IRQ 共用一种 tagged 记录、按类别分派，IRQ 的 route 形状仍是
   内核事实。不引入 union。
2. **从哪来**（已定）：root 的权利与信任分开——boot 把全部资源范围交给 root，**权利至高无上**；
   范围从哪来（固件发现）是 root 的信任与 policy 问题，不是内核问题。内核不验证"这段范围
   真的是固件声明的"，它只验证"子范围 ⊆ 父范围、未被他人占用、route 形状良构、撤销后
   已收回"。范围怎么分、分给谁，除硬性安全约束外全部由 root 自己决定。
3. **分发链**：持有 resource grant 且带了可派生权的可以派生，可继续转授；内核只算子集与剩余量，
   不解释用途。
4. **撤销与代际**：撤 resource grant 必须连带收回已经生效的 effect（`pio_lease` 现有
   "revoke 后 `TERMINAL_RELEASED`" 的后置条件，评估是否足够、不够补什么）；注册表侧的
   name 带代际，消费方拿到过期 name 必须失败，不能静默指向新 owner。
5. **旧路径的处置**（已定）：**全迁移**。`PUBLISH`/catalog/claim 的 class 形状表与
   "闭世界"一起删除，内核只留 resource grant + 只读描述；不保留双模型——保留两套就是以后无穷的
   麻烦。迁移过程中旧路径可以暂时存在，但在迁移完成的那次变更里删除。

## 不做什么

- 不把注册表放进内核，也不让内核参与"驱动匹配"。
- 不用 `class_identity` 建立 authority（现状违反，见问题节）。
- 不为鼠标单独扩一份 backend；鼠标只是新模型的第一个消费者。
- 不在本裁决里决定 dispatching/焦点/布局。
- 不保留 `PUBLISH`/claim 与 resource grant 的双模型：迁移完成后旧路径删除，不留兼容层。

## 现状

- ones 侧 PS/2 走的是旧模型（`PUBLISH → catalog → CLAIM`），在 ones 仓库有完整证据；
  它证明旧模型能工作，不代表要保留。
- 鼠标的 Kernel backend（`PS2_MOUSE`）在提出本裁决后回退，未提交；
  只读事实（`PNP0F13`、IRQ12 edge/high、无 PIO）已归 ones `doc/progress.md`。
- 已定：根 resource grant 由 boot 授予 root、分发是 root 的 policy；全迁移；注册表归 `registry`。
  `system_manager` 与 `module_manager` 两个名字已弃用（都无实现，后者连 module 对象都不存在，见
  `doc/roadmap/services.md` 的命名裁决）：启动谁归 root 的 boot policy，怎么启动归 `init`。
  `registry` 不按类别拆成多个服务，而是记录带 kind（service / device）、键与字段按 kind 分派。
- 仍待维护者确认的只有顺序问题：ones 侧现在走旧模型且已有完整证据，是"先建内核 resource grant
  机制再重写 ones"，还是"先写新模型的 registry 骨架再动内核"。推荐前者，因为 ones 的证据
  是迁移的对照基线，过早改写会失去比较对象。

## 参考

- `doc/roadmap/device-authority.md`：现有 claim/authority 形状与生命周期事实
- `doc/roadmap/device-publication.md`：PUBLISH 记录与 `class_identity` 的定位
- `src/kernel/device/claim_profile_backend.c`：现状矛盾所在
- `src/kernel/device/discovery_capability.c:154`：扫描视图连 `PROPOSE` 一起派发
- `include/kernel/resource_domain.h`：现有 domain 只有配额，不含硬件范围
