# resource grant：硬件范围的授权契约

状态：`PROPOSED`（含公共 ABI 影响；三处形状已按理由定下并写在"已决"，实现前仍需确认）

方向 owner 是 `kernel-resource-arbitration.md`。本文定 resource grant 的记录、派生与撤销语义。
**本文件不含实现**；实现顺序见文末。

## 已落地与证据（2026-11-21）

A1/A2 已实现并通过 guest 验证，两条真实消费者：

```
COM2（device_claim_probe）   PIO 0x2F8 + IRQ 3   真实 UART THRE 中断驱动一次 WAIT
PS/2（ps2_probe）            两个 PIO leaf（0x60/0x64，各长 1）+ IRQ 1 一条 leaf
                             press+release 由真实键盘边沿产生，驱动/客户端都以 0 退出
```

撤销面的三条后置条件都有 guest 观测：撤根连带 leaf（DESCRIBE 得 `-EKEYREVOKED`）、
撤销唤醒正在阻塞的持有者（红证人：不撤则 `-ETIMEDOUT`，`main_status=0x16e`）、
撤销时有未确认投递则 `-EBUSY`（host）。

**等待判据（实现时定下的一条重要细节）**：投递序号是单调递增的，只作 DELIVERY_READ 的
水位与合并计数，**不归零**；WAIT 的"有新事件"必须用"存在未确认投递"（`outstanding`）
判定。若用序号判，ACK 之后再等待会立即返回，把旧投递当成新事件（PS/2 的第二条边沿
永远读不到——这是实际踩到的 bug）。

**mask 与 outstanding 是两件事**：ISR 里必须先 mask（电平设备不 mask 就是风暴），
但 mask 不改"有一次未确认投递"这个事实；只有撤销才清 outstanding 并唤醒 `REVOKED`。


## IRQ 迁到 grant 的落法（A2 的形状与落地顺序）

现状的运行时状态挂在 `device_claim_irq_resource_object_t` 上：`gsi/vector/registered/state/
delivery_sequence/delivery_identity/delivery_timestamp_ns/outstanding/wait_operation`，
每一步再验 claim 的 owner_identity。

读代码后的结论：**WAIT 的挂接点不需要重新设计。** 等待走的是通用机制
`wait_operation_create` + `wait_operation_participant_attach(..., 源端 detach 回调)`，
它只要求有一个"源对象"能记住 `wait_operation`。claim 的 IRQ resource 只是恰好充当这个宿主。

因此 A2 是三小步，每步都能独立验证：

```text
A2-a  resource_grant_irq.c：按 grant slot 维护上面那张状态表（一把 per-slot irq 锁），
      提供 arm/mask/deliver/ack 的纯状态迁移，host 覆盖所有迁移与非法迁移
A2-b  把等待挂到 slot 上。用到的就是现有 API，不需要新机制：

        wait_operation_create(account, sizeof(entry), release_cb, &base)
        wait_operation_participant_attach(&base->operation, &w->participant, detach)
        wait_operation_complete(&base->operation, result, detail)   ← 投递时唤醒

      detach 回调负责把 entry->wait 清空（撤销/超时/关闭三条路径都会走它）；
      投递与撤销都要在 per-slot 锁内判定 wait 是否还在，避免"唤醒已经撤掉的等待者"。
      host 覆盖需要先构造 quota account（参考 unittests/wait_operation_test.c 的搭法），
      必须先写"撤销时有等待者"这一例，它才是这一步存在的理由。
A2-c  接线五个 syscall（ARM/WAIT/DELIVERY_READ/ACK/MASK），句柄从 claim 资源换成 grant。

      读 claim_irq_wait_once 后发现：真正的 WAIT 不止"挂到源对象"这一件事，
      它还要四件今天 A2-b 没做的事：

        wait_operation_create(process->quota_account, ...)        按进程配额计费
        sched_wait_operation_install_current(&operation)          让当前线程可被这个操作唤醒
        capability_dependency_attach(..., claim_irq_dependency_wake)  撤 cap/关 cap 也要唤醒
        quota_account_charge(QUOTA_DEADLINES, 1) + deadline_node  带超时的等待

      所以 A2-b 现在这版是 host 上的近似（只有 source participant），A2-c 要把它换成
      完整形状；API（wait_attach / wait_signal）不用改，改的是 body 与唤醒来源。
      撤销后置条件：OUTSTANDING 时撤根 → 先 mask 并清 outstanding，否则 -EBUSY

### A2-c 的落地顺序（每步独立可验，不许跨步合并）

```text
**IRQ kind 的 base 是 ISA irq，不是 GSI**（已定）。理由：`device_irq_route_isa()` 的入参是
ISA irq，平台可能把 ISA irq N 路由到 GSI M≠N；而 `device_irq_route_isa_typed()` 会**清掉**
MADT 覆写后的 LEVEL/ACTIVE_LOW 位再按调用者给的值重写——所以 c1 用不带 typed 的版本，
原样保留平台路由。trigger/polarity 不给 grant 加字段：字段一存在，总会有人填出与 MADT/_CRS
不一致的值，少一个可写的坏值比多一个可信来源更可靠。等 PCI INTx/MSI 真有消费者时再谈。

**c1 开工前必须先定的一件事**：`device_irq_route_isa_typed()` 要求调用者给出
trigger/polarity，并在组合不受支持时返回 -ENOTSUP、明令"不得降级"；
而当前 IRQ grant 的 CREATE 请求里**没有任何 trigger/polarity 字段**，只有 base/length/rights。
所以 c1 不是纯接线，它要先回答"IRQ grant 怎么表达边沿/电平与极性"：

    甲  给 grant 记录加 trigger/polarity（并把它们纳入 DESCRIBE 回读）
    乙  规定 IRQ grant 的 base 是 ISA irq、由平台事实（ACPI _CRS）决定 trigger/polarity，
        驱动不能自己声明——这与"资源值来自平台事实"一致，但要求 grant 携带来源凭证
    丙  只支持 level/high，其余 -ENOTSUP（等于把"不得降级"变成"不支持"）

我倾乙，因为 trigger/polarity 是平台事实而不是驱动偏好；但它需要 registry 事实段
把该字段交给 root，属于跨仓改动，不再是一次小切片。**这属于要你裁决的类型**，不是我能自己定的。

A2-c1  路由与向量归属
   grant CREATE(kind=IRQ) 时：从 grant 的 base 取 GSI（一律单条），分配 vector，
   ioapic 路由到该 vector，然后 resource_grant_irq_attach(slot, generation, gsi, vector)。
   冲突：同一 GSI 已被别的活跃 grant 路由 → -EBUSY（不共享中断，与 claim 时代一致）。
   gate：host 覆盖 attach 冲突/向量 0 拒绝；guest 侧 CREATE(IRQ) 成功且 DESCRIBE 回读一致。
   不做：MSI/MSI-X（PCI 驱动切片才有消费者）。

A2-c2  ARM / MASK / DELIVERY_READ / ACK 接线
   ARM  → resource_grant_irq_arm(slot, ops{device_irq_unmask/mask})
   MASK → resource_grant_irq_mask(...)（OUTSTANDING 时先清再 mask）
   DELIVERY_READ → 读 (sequence, gsi, timestamp)，无投递时 -EAGAIN
   ACK  → REARM | KEEP，rearm 的 unmask 失败落到 MASKED 而不是假装成功
   gate：ps2 探针在 A2-c2 后不再需要 claim 的 IRQ（PIO 已走 grant），
         键盘注入能拿到 press+release；负例：未 ARM 就 DELIVERY_READ → -EAGAIN。
   不做：一次投递多次 ACK 的语义（ACK 幂等，二次 ACK → -EINVAL）。

A2-c3  WAIT 的完整形状——分三小步，每步一个 gate

  c3-1 进程配额与操作创建
    wait_operation_create(process->quota_account, ...) 取代 A2-b 里的“随便一个 account”。
    gate：同一进程建两个 WAIT，第二个在配额不足时 -ENOMEM/-EAGAIN，而不是 OOM。
    这一小步不动调度，先把“谁付费”钉死。

  c3-2 调度安装与唤醒
    sched_wait_operation_install_current(&operation)：当前线程可被该操作唤醒；
    投递/撤销/关闭三条路径都通过 wait_operation_complete 结束它。
    gate：host 里模拟“投递先到、等待后到”与“等待先到、投递后到”两个顺序都要正确完成；
    撤销时等待者必须观察 REVOKED（这条在 A2-b 已有，需在新形状下复跑）。
    风险点：install_current 在 syscall 路径里带调度语义，锁序必须与 grant_lock 分离——
    先 install 再取 grant_lock，或反过来，二者只能有一个顺序，写进注释并加注释断言。

  c3-3 cap 依赖与 deadline
    capability_dependency_attach(cap, wake)：关 cap / 撤 cap 也唤醒等待者；
    deadline_ns != 0 时 charge(QUOTA_DEADLINES) 并挂 deadline_node（超时观察 TIMEOUT）。
    gate：三条唤醒来源各一个用例（投递 CONDITION / 撤销 REVOKED / 关 cap CLOSED），
    外加超时 TIMEOUT；撤销那条要有红证人。
    观测：撤销 REVOKED 与超时 TIMEOUT 在 device_claim_probe 第二阶段都拿到了 guest 证据
    （撤 IRQ 根 → child 以 -EKEYREVOKED 醒来；去掉撤销 → -ETIMEDOUT）。关 cap CLOSED
    与 TD 的 case 仍只有 host。

  不做：多个等待者共享同一路 IRQ（第二个等待者 -EBUSY 已定死）；
        等待期间迁移到另一路 IRQ（要重新 route，没有消费者）。

   在 A2-b 的 wait_attach 上补三件（A2-b 那版只是 host 近似）：
     wait_operation_create(process->quota_account, ...)         按进程配额
     sched_wait_operation_install_current(&operation)           当前线程可被唤醒
     capability_dependency_attach(..., wake)                    关 cap / 撤 cap 也唤醒
     deadline：deadline_ns != 0 时 charge(QUOTA_DEADLINES) 并挂 deadline_node
   gate：撤销时有等待者必须观察 REVOKED；超时观察 TIMEOUT；关 cap 观察 CLOSED。
         这三条都要有 host 用例，并且"撤销唤醒"要有红证人。
   不做：等待者共享 token（PIO/IRQ 一次一个等待者，第二个 -EBUSY 已经定死）。
```

顺序理由：c1 与 c2 不碰调度与 cap 依赖，风险低且能被 guest 观察；c3 才动
`sched_wait_operation_install_current` 与 capability dependency，这两处属于核心纪律，
必须在 c1/c2 已经稳定之后再改，否则出问题分不清是状态机还是调度。
```

判据与证据：ps2_probe 迁完后仍能拿到 press+release（thread-exit），
并且"撤销时有等待者"必须能观察到终止而不是静默丢唤醒。

## 一句话

资源授权用 cap 表达：持有父 resource grant 的一方可以派生子范围，内核只验"子集、未占用、形状良构、
撤销已收回"。内核不知道端口/地址上是什么设备。

## resource grant 不描述设备

resource grant 的对象是**范围**（PIO 端口、GSI、物理 MMIO），不是设备。内核不知道也不应该知道
"这段端口上是键盘还是鼠标"。写成"用户态报告设备 → 内核给这台设备生成一份权限"会让内核
重新需要设备概念，等于把已删除的 class 形状表请回来。

分工是：

```text
平台/firmware_service   读 _CRS / PCI BAR，写 registry 事实段（不经过内核）
驱动                     自匹配未绑定表项并 bind（不经过内核）
root                     按事实段派生 resource grant：从根 resource grant 切出这些范围给该驱动
内核                     只验子集、权利衰减、同父不重叠、形状良构、撤销后置条件
```

两个推论：

- 一台设备的范围可以拆成多份 resource grant，多台设备的范围也可以合给一个进程；
  **没有"一设备一 resource grant"的不变量**——那会让设备身份重新进入内核。
- 驱动从不向内核报告设备，只跟内核谈范围。审计判据是"派生出的 resource grant ⊆ 该表项的事实段"，
  超出部分就是 root 的 policy 越界。

## 记录

按 `tagged record + 按 kind 分派`，不用 union（与现有记录风格一致）：

```text
header.type        RESOURCE_GRANT_CREATE | RESOURCE_GRANT_DESCRIBE | RESOURCE_GRANT_RELEASE
header.size        记录字节数
kind               PIO | MMIO | IRQ
flags              kind 相关的修饰位
rights             按 kind 分派的权利位（见下）
base               端口号 / 物理地址 / GSI
length             端口长度 / 映射字节数 / 1
parent             父 resource grant identity（根 resource grant 为 0）
generation         派生或撤销时递增，用于失效判定
```

rights 按 kind 各自定义，不共用一个位空间：

```text
PIO   READ | WRITE
MMIO  MAP | UNMAP        （映射粒度与对齐由 length 与页大小决定）
IRQ   ROUTE | ARM | WAIT | READ_DELIVERY | ACK | MASK
```

## 派生规则（内核只做这四件事）

1. **子集**：`child.base >= parent.base` 且 `child.base + child.length <= parent.base + parent.length`。
2. **权利衰减**：`child.rights ⊆ parent.rights`；派生不能扩大。
3. **不重叠**：同一父下同时活跃的兄弟不得重叠；重叠返回 `-EBUSY`，不静默裁剪。
4. **形状良构**：PIO 必须落在 ISA 端口空间；IRQ 的 GSI 在合法范围且 trigger/polarity 有值；
   MMIO 必须页对齐。这些是"形状"，不是"设备语义"。

只有 root 能从根空间创建 leaf；创建不需要额外的权位（root 自己就是授权来源）。
分成哪几块、给谁，是 policy，归 root。

## 撤销后置条件

撤 resource grant（无论撤父还是撤子）是一次**带前置条件的转移**，不是 flag 翻转：

| kind | 后置条件 |
|---|---|
| PIO | 该范围不再有任何有效租约；已登记的租约转 `TERMINAL_RELEASED`；不能留下"无主但有效"的状态 |
| IRQ | 已 mask、route 拆除、pending 投递收回或丢弃；之后 `ARM` 返回引用失效而不是静默成功 |
| MMIO | 映射已撤销；访问按缺页/故障处理，不留半映射 |

撤父必须连带所有子 resource grant；**子 resource grant 的持有者必须能观察到自己的 resource grant 终止**，否则
"撤销"只是账面上的。

## 与现有零件的映射（迁移参考，不是并行保留）

```text
pio_lease_acquire(base,length,claim)        → 对 PIO resource grant 的占用登记（claim 退化成 owner tag）
device_claim_authority_prepare_isa_irq()    → IRQ resource grant 派生 + route 形状校验
quota_domain                             → 只有配额（进程/线程/页/cap），不承载硬件范围；不复用
device.h 的 claim/PUBLISH/catalog 记录       → 删除；这个头瘦成资源与 IRQ 操作
```

## epoch

这次是公共 ABI 的破坏性变化（删 claim/PUBLISH/catalog 记录，加 resource grant 记录）。按
`doc/abi/lifecycle.md`：只在旧、新消费者可能混跑时才递增 epoch。仓库内所有消费者在同一
变更里迁移，因此**不递增**，但要在同一次提交里删除旧记录与旧 syscall，不保留兼容层。

## 实现顺序（等确认后）

```text
G1  根 resource grant：boot 把范围集合交给 root（先只 PIO + IRQ，MMIO 跟随 P2b 现状）
G2  派生与撤销：子集/衰减/不重叠/后置条件，host 全覆盖
G3  把 PS/2 键盘改成"驱动自匹配 + root 派生 resource grant"，旧 claim 路径在同一次变更删除
G4  删除 claim/catalog/PUBLISH 记录与 backend 形状表（含 class_identity 的 authority 用法），
    并收掉同一模型留在别处的手尾：
      - `physical_resource_registry` 的 `device_identity` / `device_generation`：唯一消费者是
        `claim_authority.c`（同批删除），改成 grant/owner identity 或删除；
      - 内核里任何还能回答"这台设备是什么"的字段，都必须在这次变更里消失。
```

## 已决（按理由定，维护者可推翻）

### 根 resource grant 是什么

根空间：启动时内核交给 root 的那份"这些硬件范围归你"的授权，root 从它里面创建 leaf。
没有它，派生就无从开始，"谁先来谁得"会成为唯一仲裁规则。它只描述**空间**，不描述设备。

### 根 resource grant 从哪来：三条架构事实，不放固件范围表

```text
PIO    0 .. 0xFFFF 减去内核保留端口：
       0xCF8-0xCFF  PCI config（ECAM 缺失时的 legacy 回退路径，运行期内核在用）
       COM1 0x3F8-0x3FF **不保留**：内核只在 terminal state（fatal/panic/dump）抢占它，
       正常启动不配置、不写入，seize 之前所有写入返回失败。运行期这个端口不属于内核，
       用户态可以持有（见 `src/arch/x86_64/drv/emergency_serial.c` 的文件头）
IRQ    0 .. GSI_MAX-1（GSI_MAX 来自内核已消费的 MADT 事实）减去内核保留
MMIO   整个物理地址空间；派生时内核拒绝与 physical_resource_registry 里
       RAM / BUDDY / KERNEL / FIRMWARE 重叠的范围
       （2026-11-28 才真正实现：`resource_grant_create()` 调
       `physical_resource_registry_check_protected()`，红证人=关掉比较后
       `mmio_protected_range_test` 变红、`host-unittest` 1/4 FAIL）
       刻意**不查** DIRECT_MAP_ALIAS（2026-12-05）：那条区间是
       [0, direct_map_phys_limit) 的整段别名窗口，连 PCI MMIO hole 一起盖住，
       而 hole 正是要派发给设备 BAR 的部分（framebuffer 在 0xfd000000）。
       查它会挡住全部设备 MMIO；RAM/BUDDY/KERNEL/FIRMWARE 逐条登记已覆盖
       "同一段内存不得有两个可写持有者" 这个目的。
       红证人=`mmio_direct_map_alias_test`（别名窗口内的非 RAM 窗口放行、
       RAM 上的重叠仍 -EPERM），把它加回 mask 后该用例变红。
```

理由：把固件 `_CRS` 的范围表放进 boot，等于把设备事实重新塞回 ring0——uACPI 已经移出
ring0，内核读不了它。而"root 拥有全部、自己分发"正是已确认的权利模型。副作用是
"发布者谎报设备"这个攻击面消失了：没有发布者，只有 resource grant 持有者。

ones 的串口驱动现在用 COM2，那是测试编排的选择（把驱动输出与内核 dump 的证据分开），
不是 authority 限制；COM1 与 COM2 在运行期都可用。

残余风险：root 若把 0xCF9（reset）派给某个驱动，机器会重启。这是 root 的 policy 责任；
内核只保留自己真正在用的那几段，并把这层关系写成实现常量而不是 ABI。

### 只有根能创建 leaf：不做任意深度转授

两级权限模型：

```text
根空间（PIO 0..0xFFFF、GSI 空间、物理地址空间）  由 root 持有，不能再被别人细分
leaf（一段具体范围）                            由 root 创建并交给某一个持有者
```

理由：真实需求只有"root 把某段范围交给某个驱动"。剩下的两个候选场景——总线驱动给下游设备
窗口、服务给客户端共享窗口——一个消费者都没有；而支持它们要付出：任意深度转授、级联撤销、
"别的进程的 lease 挡住撤销"这一类终态。按"不为假想消费者留机制"，这些先不要。

**这不是永久禁止，而是暂时不做（DEFERRED）。** 判断依据是"现在没有消费者"，不是"设计上不该有"。
将来看到这里，不要因为这一句就绕开拆分去实现变通方案（比如让 root 猜设备内部布局、
或者把整块窗口给出去再靠软件裁剪）——那两种都比恢复拆分更差。

重开的触发条件（两条同时成立）：

1. 出现"**持有者比 root 更懂内部布局**"的真实设备或服务：一个 BAR 里多个可隔离的功能域
   （显卡引擎、NIC 队列、多通道控制器），需要不同进程各自直连自己那段；
2. 数据面直通有实际收益：持有者代写（走 endpoint 由它复制）已经没有性能余量。

重开时的收窄形状（避免把整套复杂度请回来）：

- **只对 MMIO 恢复拆分**：页粒度天然可分、可审计；PIO 的子范围通常只有一两字节，拆了没意义；
  IRQ 本来就是一条 GSI 一项，需要多条就给多份 leaf。
- 恢复时必须有：转授链的深度/数量预算、级联撤销的后置条件、"撤销被 -EBUSY 挡住"的终态定义。
  这三样是当初砍掉它的全部代价，重开就得一起付。

推论：

- 没有 `DERIVE` 权位，也没有转授链；需要再分一块给别人时，由 root 再创建一份 leaf。
- 级联撤销只剩一种：撤根空间时连带它的 leaf，深度固定为 2。
- grant 进入另一个进程只有一条路：**spawner 把它装进去**（`INSTALL`，需要目标进程的
  `INSTALL_CAPABILITY` 权）。这不是转授，是父进程往自己创建、仍持有 authority 的进程里装能力，
  与 claim 时代把资源 cap 装进 child 是同一个机制、同一条 authority。

三条边界：

```text
可以    spawner（root/init）在任意时刻把 grant 装进它创建并仍持 install 权的进程
不可以  进程之间通过消息、endpoint 或派生互相传递 grant
不可以  驱动自己声称范围：请求只报"哪条表项是我的 + 代际"，
        范围由 root 从该表项的事实段取，越界或不属于该表项的一律拒绝
```

为什么必须在匹配之后安装：驱动自匹配，root 在启动时并不知道谁管什么，所以不能预先装。
请求的语法因此也定死为"entry + generation"，驱动永远不提交 base/length。

重开条件：出现真实的"已持有 grant 的进程要把其中一部分交给另一个进程"需求（例如总线驱动
给下游设备窗口）。那时讨论的是转授不是安装，要连预算、级联撤销、-EBUSY 终态一起设计。

### MMIO length

resource grant 的 `length` 是**物理范围长度**（BAR 或窗口的原始长度）；映射是另一件事，
`MAP` 的长度 ≤ resource grant 长度且页对齐。把两者分开，避免用"映射字节数"当授权上限。
同理：PIO `length` 是端口个数，IRQ `length` 是 1（将来 MSI 按向量数）。

### 根空间的交付方式：ROOT_OPEN，而不是改 bootstrap facts

原先写的是"构造期装 cap + bootstrap facts 交句柄"。实现时改成一条 syscall：

```text
ROOT_OPEN(kind) -> grant 句柄
闸门：process->production_init_root（内核自己认识的 root 身份，不是调用者声明）
语义：每种 kind 只成功一次，重复调用返回 -EEXIST
```

理由：facts 结构是公共记录，追加三个句柄字段会改字节数，`ones` 侧所有读 facts 的 probe
都要同批迁移——为了"启动时就有句柄"付出一次跨仓破坏性改动，不值得。ROOT_OPEN 的授权来源
仍然是内核（root 身份由内核维护），只是把"何时建立"从 boot 挪到 root 第一次调用。

代价：root 必须显式调用一次；如果它不调，之后创建 leaf 会因为没有空间而失败（fail closed，
不会静默降级）。

## 现状（2026-11-15）

- 规则引擎已落地：`include/kernel/resource_grant.h` + `src/kernel/resource/resource_grant.c`，
  host 覆盖子集/衰减/同父不重叠/形状/级联撤销/占用阻断撤销，并用"抽掉级联"的变异确认测试会红。
- capability 包装与四个 syscall 已接线：`include/kernel/resource_grant_object.h` +
  `src/kernel/resource/resource_grant_object.c`，dispatch 在 `syscall.c`；对象句柄带 generation，
  slot 复用后的陈旧句柄返回 -EKEYREVOKED。
- 并发：规则引擎本身无锁，串行化由对象层的 `grant_lock` 提供（所有变更来自 syscall 与对象
  释放回调）。
- 根 grant 的形状已按"根描述空间、派生描述资源"区分：IRQ 根可以是整段 GSI 空间，
  派生出来的每一项必须是单条 GSI。

## 不做

- 不做"按设备类别校验资源形状"（那是被本文取代的旧机制）。
- 不做 resource grant 的配额预算（属于 quota_domain 的职责，不是硬件范围）。
- 不把 resource grant 记录放进 registry（registry 只有描述，没有 authority）。
