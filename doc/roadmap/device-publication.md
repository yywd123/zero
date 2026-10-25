# 设备发布与 ACPI 快照（S2 候选）

状态：`PROPOSED`（P3b 实现基线已收口；首轮 fresh review 已处理根表/DSDT 两个 BLOCKER；公共 syscall/header 与映射实现仍需维护者确认）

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
- 包含：RSDP、XSDT/RSDT 根表、XSDT/RSDT 索引到的所有已校验表，以及 FADT 的 `x_dsdt`/`dsdt`
  指向的 DSDT。DSDT/SSDT 是 uACPI 命名空间输入；FACS（live state）、OpRegion backing、runtime
  method 数据或任何可写页面不包含。
- 每张表校验 signature、长度、checksum 与总预算（候选上限：32 条目录记录 / 1 MiB）；任一失败则快照不发布，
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
        uint64_t orig_base;  // 本次启动可解析的物理地址；RSDP 记录是 Kernel 副本页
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

### 交付：bootstrap envelope + sealed memory object

bootstrap block 从固定 144 字节结构改为 UEFI configuration-table 风格的**有界、无指针、按 kind 扩展**的
envelope。一次构造 ABI 换代，之后新增启动事实只加 entry，不再动 envelope 尺寸。

```text
struct zero_bootstrap_header {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint32_t size;         // 整个 envelope 的字节数
    uint32_t entry_count;  // <= 8
    uint32_t reserved;
};

struct zero_bootstrap_entry {
    uint16_t kind;         // BASE=1, FIRMWARE_TABLES=2, ...
    uint16_t flags;        // 例如 ABSENT
    uint32_t offset;       // 相对 envelope 起点，不是绝对指针
    uint32_t length;
};
```

- entry 只带相对 offset；不允许绝对指针、函数指针、循环引用。Kernel 在启动 root 前校验
  offset/length 在 envelope 内、对齐、互不重叠、count 有界；root 按不可信输入再校验一次。
- `kind` 是固定小枚举，不是通用 plugin registry；新增事实增加 kind，未知 kind 由旧 root 忽略。
- `BASE=1` 承载现有 process/thread/domain、page size、vaddr 边界、bundle address；
  `FIRMWARE_TABLES=2` 的 payload 候选：

```text
struct zero_bootstrap_firmware_tables {
    uint64_t address;      // Kernel 预映射的只读 VA
    uint64_t bytes;
    uint64_t generation;   // boot generation 或快照内容摘要
    uint32_t table_count;
    uint32_t flags;        // PRESENT | ABSENT
};
```

快照本体由 Kernel 建为 memory object：表数据复制进页面、`MEMORY_SEAL_NO_WRITE` 封存、RO/NX。
Kernel 在 `production_init_launch` 里把它映射到 root 的保留 VA，和 bundle source、stack、
bootstrap block 同一批 mapping 安装；映射建立后才释放 creator 引用，映射生命周期与 root 相同。

不把 snapshot 的 map cap 交给 root：root 不需要选 VA、重映射或 unmap，一个 cap 只会引入
right、duplicate/transfer、alias 和生命周期问题。需要“受限映射”的是 claim 期的 MMIO：那里
resource 在认领时才授予，才适合 memory object cap + 受限 map。快照是启动输入，预映射更直接。

失败语义：封存或映射失败时，`FIRMWARE_TABLES` entry 标 `ABSENT`、`bytes=0`；root 仍可启动，
但不得发布设备，也不得回退到 raw physical 或 Kernel AML。是否在 `production_init_launch`
里直接拒绝 root 属于未裁决项。

迁移代价：旧 root 严格检查 `size == 144` 且 `reserved1[0..3] == 0`
（`user/init/production_init.c:255`、`user/playground/playground.c:44`），所以 envelope 是
**不兼容构造 ABI 变化**：递增 construction ABI epoch，迁移 `user/init`、`user/playground`、
ones root 等全部消费者，删除旧固定布局。按接口纪元规则，递增前需维护者确认。

替代（未选）：EFI 阶段直接构造快照并作为 root bundle 成员；或新增 `ACPI_SNAPSHOT_MAP` syscall。
前者需要 EFI 侧解析完整表闭包，后者把启动前提变成运行期服务，二者都比预映射多一层状态。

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
   - 已有 LIVE 槽：expected_generation 必须匹配；比较 evidence 与 resources，任一不同 →
     `-ENOTSUP`（replacement 未实现）；相同则 generation++、incarnation 不变
   - 换代/remove：本切片 `-ENOTSUP`（P7 未实现）
5. 写入记录、递增 topology_generation 与 publication_ticket、发布 view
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
| `-ENOTSUP` | PCI_FUNCTION、replacement、remove、update 中 evidence/resources 变化 |

## 第一个真实设备：COM2

1. Kernel 启动：建立快照，`main.c` 不再调用 `device_catalog_bootstrap_publish(&com2)`；
   catalog 初始为空。
2. root 从 bootstrap envelope 的 `FIRMWARE_TABLES` entry 取预映射快照，uACPI OSL 只从快照读表；
   S1 的 PNP0501 发现逻辑在 root 内复用，产出发布请求。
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
- 重复发布：`expected_generation=0` → `-EEXIST`；带正确 generation 且 evidence/resources 不变的
  更新成功且 generation++；任一变化 → `-ENOTSUP`。
- claim 未发布 locator：`-ENOENT`；driver 无 claim cap：`-EPERM`。
- guest：COM2 字节必须在第二个串口可观测；串口文本本身只作支持性证据，不能替代 claim 状态机。

## P3b 实现基线（PROPOSED，首轮 fresh review 已处理）

以下取值把 S2 候选收口为可实现的 P3b 基线；公共 header 定稿前仍需维护者确认。

1. **快照封存 owner**：Kernel 从 `acpi_tables_init` 已接纳的闭包复制，boot environment 仍是唯一
   来源；不在 EFI 阶段另建解析器。
2. **表集合与预算**：RSDP + XSDT/RSDT 根表 + 根表索引到的每张已校验表 + FADT 的 `x_dsdt`/`dsdt`
   指向的 DSDT；上限 32 条目录记录（含 RSDP、根表和 DSDT）/ 1 MiB。超预算或任一表校验失败则整份
   快照不发布，不裁剪、不部分发布。`ACPI_MAX_TABLES`（96）是 Kernel 索引上限，不是快照预算；
   QEMU 闭包远小于 32。
3. **请求布局**：固定布局；`size`/`flags`/`abi_epoch`/`expected_generation`/locator kind/计数/
   class identity hint/properties[16]/resources[16]。精确偏移在公共 header 定稿时冻结，不在实现中
   另立第二套编码。
4. **PUBLISH right**：单独分配 `CATALOG_RIGHT_PUBLISH`（下一个空闲 bit），不复用 `PROPOSE`；
   additive，不递增 epoch。若旧消费者拒绝未知 right，按接口纪元规则处理，不静默剥离。
5. **快照映射**：不新增 syscall。Kernel 在 `production_init_launch` 里把 sealed memory object
   预映射到 root 的保留 VA（NOREPLACE、WB/RO/NX），envelope 的 `FIRMWARE_TABLES` entry 携带
   `{address, bytes, generation, table_count, flags}`；映射随地址空间拆除。快照缓冲必须是独立整页
   分配且清零，`header.total_bytes` 是逻辑长度；公共 wire header 定稿时放
   `include/zero/experimental/acpi_snapshot.h`，同步 MIT allowlist。bootstrap block 改为
   envelope 属于 construction ABI 不兼容变化，递增前需维护者确认并迁移全部 root 消费者。
6. **快照失败**：只禁用设备发布，不 panic；root 得不到表输入，平台基线决定“无设备”，不回退到
   Kernel AML。
7. **PCI 适配器顺序**：P3b 的 PCI 复核使用 Kernel 内部 `pci_read_config_segment`/MCFG 直读，
   不依赖 P2b 的 userspace ECAM window；P2b window 是 root 枚举/BAR 事实的前置，属于 PCI
   publication 切片，不阻塞 LEGACY_IO/COM2。
8. **`private_binding`**：publish 请求不携带；Kernel 派生。`LEGACY_IO` 为零；`PCI_FUNCTION`
   从 locator 与配置空间复核得到的 requester/singleton 事实派生；claim 仍从 view 读取同一值。

## 未裁决

1. **construction ABI 换代**：bootstrap block 改为 envelope，旧 root 的 `size == 144` 检查会拒绝；
   是否接受这次不兼容换代、以及 construction epoch 的编号与迁移范围（`user/init`、`user/playground`、
   ones root）需要维护者确认。
2. **envelope entry 集合**：BASE 与 FIRMWARE_TABLES 之外是否立刻增加 BOOT_TIME/CONSOLE 等 kind；
   本候选只要求固定小枚举，不建通用 registry。
3. **快照失败策略**：root 以 `ABSENT` 启动但禁止发布（当前基线），还是在 `production_init_launch`
   直接拒绝 root。
4. **publish 请求编码**：固定布局的精确偏移与 `properties`/`resources` 上限；定稿前进公共 header。
5. **PUBLISH right**：单独 bit（当前基线）还是复用 `PROPOSE`。
6. **PCI_FUNCTION 顺序**：P3b 的 Kernel 直读复核与 P2b ECAM window 的先后。

## 实现顺序与负例矩阵

顺序：S1 快照（内部 builder + host 证据）→ S2 PUBLISH syscall + host 单测 → S3 ones root 发布并
删除 `main.c` 的 COM2 profile → S4 update/stale guest 负例 → S5 PCI_FUNCTION/Bochs → S6 PS/2。

| 负例 | 期望 |
|---|---|
| 非 holder publish | `-EPERM`，catalog 不变 |
| holder 无 PUBLISH right | `-EPERM` |
| LEGACY_IO 与 PIO resource 不一致 | `-EINVAL`，不占槽位 |
| `expected_generation=0` 但已 LIVE | `-EEXIST` |
| `expected_generation` 不匹配 | `-ESTALE` |
| update 的 evidence 变化 | `-ENOTSUP` |
| update 的 resources 变化 | `-ENOTSUP` |
| PCI_FUNCTION / replacement / remove | `-ENOTSUP`（本切片） |
| 槽位耗尽 | `-ENOSPC`，不覆盖 |
| 快照坏 checksum / 超预算 / 重复 orig_base / 重叠 / 未登记表 | 快照不发布，无部分 |
| 非 holder map / 二次 map | 已删除：快照在启动前预映射，无 map syscall |
| envelope entry 越界 / 重叠 / 未知 kind / 计数超限 | Kernel 拒绝构造；root 侧再校验并拒绝 |
| 旧 root 收到 envelope | 拒绝启动（construction epoch 不匹配），不得静默按旧布局解释 |
| update 后旧 view claim commit | `-ESTALE`，已成立 claim 不被 update 撤销 |

每个负例必须命中具体断言；timeout/panic 不算证人。S5 依赖 P2b ECAM window，S6 依赖 QMP
`send-key` 与 readiness marker。
