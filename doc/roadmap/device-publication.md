# 设备发布与 ACPI 快照（S2 候选）

状态：`PROPOSED`（待维护者裁决；未确认前不改公共 syscall、kobject 或 claim 契约）

范围：root 如何取得 immutable ACPI 表快照、如何把 firmware discovery 的结果发布进 Kernel catalog，
以及第一个真实设备（COM2）的发布与认领链路。本文只定义 root 与 Kernel 之间的新接口候选；
ACPI 表来源与 boot environment 的既有裁决仍由 `doc/roadmap/boot-environment.md` 拥有。

## 要解决的矛盾

现行 Kernel 在 `main.c` 里硬编码发布 COM2，`device_discovery_publication_t` 只被单测使用；
userspace 既没有表输入，也没有 publish 入口。root all-in-one 后，firmware discovery（uACPI）
与 device_manager 都在 root 内，root 同时持有 discovery authority 与 manager authority。
因此需要两个新接口，而不是新的 service 或 proposal IPC：

1. 一份 Kernel 校验并封存的 immutable ACPI 快照，只读交给 root；
2. 一个只有 root 能调用的 publish syscall，把 uACPI 得到的 locator/class/resource 写入 catalog。

## 输入：immutable ACPI 快照

### 内容与封存

- Kernel 在 `acpi_init` 已从 boot environment 取得 RSDP 并索引表；快照由 Kernel 从这份已接纳的表闭包
  复制，不再读固件物理地址。
- 包含：RSDP、XSDT/RSDT、FADT、DSDT、所有 SSDT，以及 MADT/MCFG/DMAR/HPET 等已被窄读取器索引的表。
  不包含 FACS（live state）、OpRegion backing、runtime method 数据或任何可写页面。
- 每张表校验 signature、长度、checksum 与总预算（候选上限：32 张表 / 1 MiB）；任一失败则快照不发布，
  root 得不到表输入，平台 fail closed，不回退到 Kernel 解析 AML。
- 快照是 WB、只读、Kernel 拥有的内存对象；root 只得到只读映射，不能写、不能把表映射改成 UC 别名。

### 快照头

```text
struct zero_acpi_snapshot_header {
    uint32_t magic;          // 'ZACP'
    uint16_t version;        // 1
    uint16_t table_count;
    uint32_t total_bytes;
    uint32_t reserved;
    struct {
        uint64_t orig_base;  // 固件报告的物理地址，仅作解析键
        uint32_t offset;     // 快照内偏移
        uint32_t length;
        uint8_t  signature[4];
        uint8_t  reserved[4];
    } tables[32];
};
```

`orig_base` 只用于 uACPI OSL 把固件地址换算成快照偏移；它不是用户指针、固定 VA，也不授予任何
physical-map 权限。OSL 的 `map(addr, len)` 必须命中某个记录且范围完整，否则返回失败；不允许 raw
physical fallback。`unmap` 是 no-op，快照生命周期与 root 相同。

### 交付

候选：新增 bootstrap syscall `ACPI_SNAPSHOT_MAP`（设备 syscall 范围下一个空闲号），只允许
catalog holder（production process）调用一次，返回 `{va, length}`，映射只读。理由：

- 不新增 kobject 类型，避开 public 编号 29 与 `INTERNAL_PROCESS_CONSTRUCTION` 的冲突；
- 不把 RSDP 物理地址暴露给 userspace；
- 与现有 `CATALOG_OPEN` 的 bootstrap 形态一致：一次交付、holder 终止即拆除。

替代（未选）：EFI 阶段直接构造快照并作为 root bundle 成员。它更接近 boot-environment 的措辞，
但需要 EFI 侧解析完整表闭包，且仍然需要 Kernel 再校验；本候选把“来源”与“封存”分开，
来源仍由 boot environment 拥有。

## 发布：syscall

### 调用者与权限

- 唯一调用者是持有 catalog capability 的 production process；其他进程一律 `-EPERM`。
- catalog 新增对象局部 right `CATALOG_RIGHT_PUBLISH`（下一个空闲 bit）。它是 **additive**：
  现有 epoch 2 消费者不使用该 bit，不改变已有记录形状，因此不递增 epoch；若后续发现旧消费者
  会拒绝未知 right，再按接口纪元规则处理。
- `identity`、`generation`、`incarnation`、`topology_generation`、`evidence` 都不由调用者提供；
  Kernel 从 locator 派生/分配并返回。

### 请求

候选固定布局（字段顺序待 schema 定稿）：

```text
struct zero_experimental_device_publish_request {
    uint32_t size;                 // sizeof，用于向后兼容地拒绝截断
    uint32_t flags;
    uint64_t abi_epoch;            // 必须等于 DEVICE_ABI_EPOCH
    uint64_t expected_generation;  // 0 = 首次发布；非 0 = 更新
    uint16_t locator_kind;         // LEGACY_IO | PCI_FUNCTION
    uint16_t property_count;
    uint16_t resource_count;
    uint16_t reserved;
    // locator 字段按 kind 展开：legacy_base 或 segment/bus/device/function
    zero_experimental_device_identity_t class_identity;  // 匹配提示，不是 evidence
    zero_experimental_device_property_t properties[16];
    zero_experimental_device_resource_t resources[16];
};
```

- `class_identity` 是匹配提示；Kernel 不用它建立 authority。
- `resources` 的 PIO/IRQ/MMIO 语义沿用 epoch 2 记录；`LEGACY_IO` 的 locator 范围必须恰好等于
  某一个 PIO resource 的 `[base, base+length)`，否则 `-EINVAL`。
- `PCI_FUNCTION` 在本切片仍 `-ENOTSUP`；P3b 的配置空间复核适配器接入后再打开。
- 请求内资源不得互相重叠；数量、大小、right/policy mask 全部有界。

### Kernel 检查与提交

```text
1. size/counts/epoch 有界；catalog cap 含 PUBLISH right
2. locator 合法；LEGACY_IO 与 PIO resource 一致
3. PCI_FUNCTION：MCFG 命中 + 配置空间直读（P3b 前拒绝）
4. 在 domain lock 内按 locator 找槽位：
   - 空槽：分配 generation=1、incarnation=1
   - 已有 LIVE 槽：expected_generation 必须匹配；generation++
   - 换代/remove：本切片 -ENOTSUP（P7 未裁决）
5. 写入记录、递增 topology_generation、发布 view
6. 返回 {generation, incarnation, evidence}
```

线性化点是第 5 步的槽位写入；并发 view/claim 只会看到旧记录或新记录，不会看到半个记录。
`expected_generation=0` 但槽位已有 LIVE 记录时返回 `-EEXIST`；非 0 但不匹配返回 `-ESTALE`。
槽位耗尽返回 `-ENOSPC`，不得覆盖已有记录。

### 错误语义

| 错误 | 条件 |
|---|---|
| `-EPERM` | 没有 catalog cap、没有 PUBLISH right、或不是 holder |
| `-EINVAL` | size/count/epoch/locator/resource 不合法，LEGACY_IO 与 PIO 不一致 |
| `-EFAULT` | 请求或数组不可读 |
| `-EEXIST` | `expected_generation=0` 但 locator 已有 LIVE 记录 |
| `-ESTALE` | `expected_generation` 与当前记录不符 |
| `-ENOSPC` | 16 个槽位已用尽 |
| `-ENOTSUP` | PCI_FUNCTION、replacement、remove |

## 第一个真实设备：COM2

1. Kernel 启动：建立快照，`main.c` 不再调用 `device_catalog_bootstrap_publish(&com2)`；
   catalog 初始为空。
2. root 调 `ACPI_SNAPSHOT_MAP` 取快照，uACPI OSL 只从快照读表；S1 的 PNP0501 发现逻辑
   在 root 内复用，产出发布请求。
3. root 调 `PUBLISH` 发布 COM2：locator `LEGACY_IO 0x2f8/8`、class 16550、PIO `0x2f8/8`、
   IRQ 3 level/high。Kernel 记 `PROVIDER_ATTESTED`，identity 由 locator 派生。
4. root 创建 INERT driver 进程，按现有 claim 流程代 claim、装 PIO/IRQ caps、启动；
   driver 向 0x2f8 写一个字节，QEMU 第二个串口文件出现该字节。
5. 失败路径：没有快照 → root 不发布；claim 未发布 locator → `-ENOENT`；
   非 root publish → `-EPERM`。

## 负例与门禁

- 非 holder 进程调用 publish：`-EPERM`，catalog 不变。
- holder 无 PUBLISH right（构造测试 cap）：`-EPERM`。
- LEGACY_IO 范围与 PIO resource 不一致：`-EINVAL`，不占槽位。
- 坏 checksum/超长表：快照不建立，root 无表输入；不得回退到 Kernel AML。
- 重复发布：`expected_generation=0` → `-EEXIST`；带正确 generation 的更新成功且 generation++。
- claim 未发布 locator：`-ENOENT`；driver 无 claim cap：`-EPERM`。
- guest：COM2 字节必须在第二个串口可观测；串口文本本身只作支持性证据，不能替代 claim 状态机。

## 未裁决

1. 快照封存 owner：Kernel 复制（本候选推荐）还是 EFI 阶段构造；与 `boot-environment.md`
   的“boot environment 交付 snapshot”措辞需要一次对齐。
2. 快照表的完整集合与预算；FADT/DSDT/SSDT 之外的表是否全部需要。
3. publish 请求用固定布局还是记录流；`properties`/`resources` 的精确编码。
4. `CATALOG_RIGHT_PUBLISH` 是否单独分配 bit，还是复用 `PROPOSE`（本候选不复用）。
5. `ACPI_SNAPSHOT_MAP` 的 VA 选择与是否允许 root 多次映射。
6. 快照建立失败时整机 fail closed（panic）还是仅禁用设备发布；本候选选后者，
   把“无设备”留给平台基线判定。
7. PCI_FUNCTION 的 P3b 适配器与 P2b ECAM window 的接口顺序。
