# 设备表项：事实段与绑定段

状态：`PROPOSED`

方向 owner 是 `kernel-resource-arbitration.md`（内核只做资源仲裁、设备描述归用户态注册表）。
本文只定**表项的形状**；这张表不产生任何 authority，resource grant 见 `resource-grant-contract.md`。

参考实现：ones `registry/src/entry.{h,c}`（host 已覆盖状态机，见 `ones:tests/test_registry_entry.py`）。

## 为什么是两段

设备存在与否是**枚举事实**，谁在服务它是**驱动声称**。两者混在一起时，驱动就能凭空造设备，
"这台没人驱动"也看不出来。分段的直接收益：

- 没有驱动的设备仍然是一行（`DISCOVERED` 是一等状态），诊断能看见"有硬件、没人管"。
- 驱动只能绑定已存在的行；两个驱动抢同一台设备时，第二个得到 `EBUSY`，不会各建一行。
- 消费者能分辨"这是枚举方读到的"与"这是驱动报告的"。

## 事实段（owner：拥有该总线枚举权的一方）

```text
class_low / class_high   设备类别 identity（枚举方从固件 `_HID` 或 PCI class 读出）
locator                  位置：ACPI 命名空间路径或 PCI BDF，枚举方定义
source                   ACPI | PCI | BUS
generation               每次（重新）发现递增，从 1 开始
enumerator               建这条表项的枚举 authority identity
ranges[]                 kind（pio|mmio|irq）+ base + length + kind 相关 flags
```

`BUS` 来源对应"总线驱动枚举自己的下游总线"（例如 USB 控制器驱动），它是那条总线的枚举
authority，不是"任意驱动"。这是本文与"驱动建表项"的分界线。

## 绑定段（owner：绑定成功的驱动）

```text
driver                 驱动成员 identity
session                到驱动的 endpoint handle
capabilities           驱动报告的能力位（不是设备事实，消费者必须区分）
state                  READY | FAULT
seen_generation        绑定时看到的事实代际
```

## 状态机

```text
FREE --publish(gen>=1)--> DISCOVERED --bind(seen==gen)--> BOUND
                              ^                             |
                              +--unbind(session 匹配)--------+
                              |
                            retire(gen 匹配) --> DEAD --publish(gen 更高)--> DISCOVERED

DISCOVERED/BOUND --publish(gen 更高)--> DISCOVERED（绑定失效，必须通知上层撤会话）
```

每个转移都有唯一的 owner 与前置条件，违反时返回明确错误而不是静默降级：

| 转移 | owner | 前置 | 失败 |
|---|---|---|---|
| publish 新建 | 枚举方 | `generation >= 1`、class 非零、范围合法 | `EINVAL`；表满 `ENOENT` |
| publish 更新 | 枚举方 | `generation >` 当前 | 否则 `ESTALE` |
| bind | 驱动 | 状态 `DISCOVERED`、`seen_generation ==` 当前 | `EBUSY` / `ESTALE` / `ENOENT` |
| unbind | 绑定它的驱动 | session 匹配 | `EPERM` |
| retire | 枚举方 | 代际匹配 | `ESTALE` |

## 查询语义

驱动自匹配只查 `DISCOVERED` 且 class 相同的行。它不需要任何 authority 就能查；
查到之后要资源仍要走 root 的 resource grant 分发——查询不产生权限。

## 撤销面

- 设备消失：枚举方 `retire` → `DEAD`，绑定被清。绑定方必须能观察到"我的会话失效"，
  这条通知的载体还没定（见未定项）。
- 驱动退出：会话关闭由它的 endpoint/进程死亡表达，注册表按 session 失效 `unbind`。
- 重新发现：更高代际让表项回到 `DISCOVERED`，旧绑定失效并通知，旧驱动不能静默接管新实例。

## 未定项

1. 绑定失效的通知载体：注册表推事件（endpoint），还是消费者查代际？影响消费者是否需要
   常驻监听。
2. `capabilities` 位的词汇表：现在只是"驱动报告"，没有任何消费者。没有真实消费者前不冻结。
3. 表项容量与淘汰：固定容量 + `ENOENT` 是当前选择；是否需要按枚举方分区的表（每域一份）
   等出现第二个枚举方再定。

## 不做

- 不做设备类别到驱动的映射表（匹配归驱动）。
- 不把 `capabilities` 变成 authority。
- 不在本文件冻结 syscall 编号或 record 字节布局；那些归 ABI 契约。
