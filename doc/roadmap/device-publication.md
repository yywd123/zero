# 设备发布与 ACPI 快照（S2 候选）

状态：`PROPOSED`（P3b 实现基线已收口；首轮 fresh review 已处理根表/DSDT 两个 BLOCKER；公共 syscall/header 与映射实现仍需维护者确认）

方向变更候选：`PUBLISH`/catalog/claim 这套设备发布模型已被"内核只做资源仲裁"取代
（`kernel-resource-arbitration.md`，方向 2026-11-15 确认，全迁移）。以下描述当前实现事实。

当前实现事实：`include/zero/experimental/device.h` 已增加 `PUBLISH` request（920 bytes）、
syscall `0x7f000118` 和 Catalog `PUBLISH=bit4`；Kernel 已有 `device_publish_syscall` 与
首次 `LEGACY_IO` 发布路径；Host 已覆盖首次发布、重复 `-EEXIST`、generation 匹配 update、
`-ESTALE` 和 evidence/resources 变化的 `-ENOTSUP`。Kernel 的 COM2 静态发布已删除；
device-acceptance root 和 ones claim probe 都通过公开 PUBLISH 提交 COM2。ones 已跑通
uACPI discovery -> PUBLISH -> claim -> 0x2f8 字节；production root 的 COM2 输入仍是
显式 bootstrap candidate。`PCI_FUNCTION` 已由 Kernel config 复核后允许发布；Bochs VGA
`1234:1111/0x030000` 已由 ones probe 发布。PCI BAR resource 由 Kernel 的
`pci_function_query_bar_info` 生成，caller 不提供 resource；sizing 失败按 0
处理。P7 仍未完成。

范围：root 如何取得 immutable ACPI 表快照、如何把 firmware discovery 的结果发布进 Kernel catalog，
以及第一个真实设备（COM2）的发布与认领链路。本文只定义 root 与 Kernel 之间的新接口候选；
ACPI 表来源与 boot environment 的既有裁决仍由 `doc/roadmap/boot-environment.md` 拥有。

## 要解决的矛盾

现行 Kernel 在 `main.c` 里硬编码发布 COM2，`device_discovery_publication_t` 只被单测使用；
userspace 既没有表输入，也没有 publish 入口。root all-in-one 后，firmware discovery（uACPI）
与 grant 分发都在 root 内，root 同时持有 discovery authority 与 grant 分发权。
因此需要两个新接口，而不是新的 service 或 proposal IPC：

1. 一份 Kernel 校验并封存的 immutable ACPI 快照，只读交给 root；
2. 一个只有 root 能调用的 publish syscall，把 uACPI 得到的 locator/class/resource 写入 catalog。

## 输入：immutable ACPI 快照（SUPERSEDED，仅历史）

T-FW-5a 已删除 Kernel snapshot 生产和 FWTB 映射；本节保留为设计历史。当前输入是
`FIRMWARE_WINDOW` + `FWMW`，见 `firmware-delivery.md`。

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

### 交付：bootstrap attachment_list + sealed memory object

bootstrap block 从固定 144 字节结构改为有界的 **attachment_list**（形状借鉴 UEFI configuration
table，但不用绝对指针、不用 GUID key、不做通用 registry）。一次构造 ABI 换代，之后新增启动事实
只加 attachment，不再动 list header 或已有 payload 的 layout。

```text
struct zero_bootstrap_attachment_list {
    uint32_t magic;        // 'ZALT'
    uint16_t version;      // 1
    uint16_t flags;
    uint32_t size;         // 整个 list 的字节数
    uint16_t entry_count;  // <= 8
    uint16_t reserved0;
    uint32_t crc32;        // IEEE 802.3；计算时本字段置 0
    uint32_t reserved1;
};                         // 24 bytes

struct zero_bootstrap_attachment {
    uint8_t  key[4];       // 4CC，例如 'BASE'、'FWMW'
    uint8_t  flags;
    uint8_t  reserved0;
    uint16_t reserved1;
    uint32_t offset;       // 相对 list 起点，不是绝对指针
    uint32_t length;
};                         // 16 bytes

struct zero_bootstrap_payload {
    uint16_t version;      // 每个 attachment 自己的版本
    uint16_t size;
    uint32_t flags;
};                         // 8 bytes，payload 的公共前缀
```

- payload 内联在 list 中（不指向外部 buffer），offset/length 覆盖公共前缀与内容；Kernel 在启动
  root 前校验 magic/version/size/crc、offset/length 在 list 内、8 字节对齐、互不重叠、
  `entry_count <= 8`、key 不重复；root 按不可信输入再校验一次。
- 新增 attachment 只增加一个 key + payload；不重排、不改变已有 entry/payload layout。payload
  不兼容变化时递增该 payload 的 `version`，或换一个新 key；同一个 key 不得重解释。

#### key 与查询

候选 key（固定表，放在本文；实现时同步到公共 header）：

| key | payload | 说明 |
|---|---|---|
| `BASE` | 旧固定块的事实：process/thread/domain、boot timestamp、generation、page size、vaddr 边界、audit cookie、bundle address/bytes | 每个 list 恰好一条 |
| `FWMW` | `{handle, region_count, flags, rsdp_physical}` | firmware window capability + RSDP 物理查找键；handle 仅在 root capability namespace 有效；可 `ABSENT` |
| `TIME` 等 | 后续按真实消费者增加 | 现在不预留空项 |

- 查询用 key 线性扫描（最多 8 条），不需要 hash 或固定序号。固定序号的问题不是性能，而是
  “插入/重排会静默改变旧消费者的绑定”；key 查询让顺序不进入契约。
- 为什么用 4CC 而不是 GUID：这些 attachment 是 Kernel 自己写的启动事实，不是第三方可扩展的
  配置表；GUID 的 vendor 唯一性在这里没有收益，16 字节不透明 key 反而更难审阅、容易写错，
  也会诱导出 registry/plugin 模型。4CC（ACPI 风格）可读、可 grep、4 字节比较，代价是需要一张
  很小的中央 key 表；这正是我们愿意接受的治理成本。
- 如果将来真的出现第三方扩展，增加一个 `VNDR` attachment，在其 payload 内放 GUID；不要现在
  把整个容器做成 GUID keyed。

#### CRC32

- `crc32` 覆盖 header（本字段置 0）+ 全部 entries + 内联 payloads；算法是 IEEE 802.3
  （poly 0x04C11DB7，init/final 0xFFFFFFFF，reflected），与 UEFI config table 的常见实现一致。
  firmware table 本体是独立 memory object（1 MiB 上限），由每张表自己的 checksum 覆盖，
  不再整块 CRC。
- CRC 只证明“这份 list 没有被截断/错位/部分复制”，**不是认证，也不是 authority**：Kernel 是
  作者，映射是 RO。root 校验失败按 `ABSENT`/拒绝启动事实处理，不能因为 CRC 通过就相信内容。
- Kernel 在封存前计算并写入 CRC；root 在消费前重算。任何一边发现 magic/version/size/CRC/
  边界不符都 fail closed，不做部分解释。

#### 快照本体

表交付机制的需求树、候选与上游/下游由 `firmware-delivery.md` 拥有；本节保留当前 snapshot
实现和发布接口的细节，不把该候选写成已确认方案。

快照由 Kernel 建为 memory object：表数据复制进页面、`MEMORY_SEAL_NO_WRITE` 封存、RO/NX。
Kernel 在 `production_init_launch` 里把它映射到 root 的保留 VA，和 bundle source、stack、
attachment_list 同一批 mapping 安装；映射建立后才释放 creator 引用，映射生命周期与 root 相同。

不把 snapshot 的 map cap 交给 root：root 不需要选 VA、重映射或 unmap，一个 cap 只会引入
right、duplicate/transfer、alias 和生命周期问题。需要“受限映射”的是 claim 期的 MMIO：那里
resource 在认领时才授予，才适合 memory object cap + 受限 map。快照是启动输入，预映射更直接。

失败语义：封存或映射失败时，`FWTB` attachment 标 `ABSENT`、`bytes=0`；root 仍可启动，但不得
发布设备，也不得回退到 raw physical 或 Kernel AML。是否在 `production_init_launch` 里直接拒绝
root 属于未裁决项。

#### FWTB 指向的快照映射窗口与连续前提（SUPERSEDED）

`FWTB` 是 attachment_list 里的一个 key，不是第二份表。它的 payload 携带 `address/bytes`；
Kernel 当前把该 `address` 指向的快照映射放在 root 的 `[0x20000000, 0x20200000)`，大小 2 MiB，
使用 NOREPLACE 映射。这个窗口不属于 root bundle plan 的任意段；如果 plan 的 bootstrap、bundle、
stack 或段范围与它重叠，Kernel 不建立快照并写 `FWTB ABSENT`，不会覆盖已有映射。窗口是 Kernel
当前实现的保留值，不是 construction ABI 的固定地址：root 只消费 payload 的 `address`，不得硬编码
`0x20000000`。将来移动窗口必须同时审计 root 消费方、VA 分配器和本文。

快照当前要求一个 2 MiB extent 覆盖物理连续内存；`memory_object_commit` 不能保证连续时，
本次启动标 `ABSENT`，不回退到 scatter 缓冲。原因不是 uACPI 接口要求某个固定 VA，而是当前
快照 builder 直接以 `vmem_higher_half_from_page(page_at(0))` 作为连续写缓冲；scatter builder
需要新的快照写入/读取契约，不能在这个前提下静默改变语义。

迁移代价：旧 root 严格检查 `size == 144` 且 `reserved1[0..3] == 0`
（`user/init/production_init.c:255`、`user/playground/playground.c:44`），所以 attachment_list
是**不兼容构造 ABI 变化**：递增 construction ABI epoch，迁移 `user/init`、`user/playground`（现名 `user/root_template`）、
ones root 等全部消费者，删除旧固定布局。维护者已于 2026-10-25 确认这次换代。

替代（未选）：EFI 阶段直接构造快照并作为 root bundle 成员；或新增 `ACPI_SNAPSHOT_MAP` syscall。
前者需要 EFI 侧解析完整表闭包，后者把启动前提变成运行期服务，二者都比预映射多一层状态。

实现状态（2026-11-07，T-FW-5a）：attachment_list 类型、CRC32、builder 与 host 单测仍在；
Kernel 已删除 ACPI snapshot builder、2 MiB snapshot object 和 FWTB key/payload，
construction ABI 为 epoch 4。root 的实际输入是 firmware ledger 建立的
`FIRMWARE_WINDOW` 对象，以 non-delegatable capability 安装，并经 `FWMW` 交付
handle/RSDP physical；window 的 `MAP/DESCRIBE/UNMAP` syscall 已实现。ones root 已在
guest 中完成 T-FW-4a/T-FW-4b，uACPI `initialize/namespace_load` 返回 0 并找到
`\_SB`，但不产生 PCI/IO/IRQ effect。`user/init`、`user/playground` 与 19 个
`user/integration/root_bundle/*` 消费者已同步迁移，construction ABI epoch 为 3；
设备发布 syscall 仍未接线。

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
- `PCI_FUNCTION` 已打开，Kernel 用自身 config 读取复核 BDF/vendor/device/class；
  caller 不提供 resource，Kernel 用 `pci_function_query_bar_info` 生成 MMIO BAR；
  claim backend 仍未完成。
- 请求内资源不得互相重叠；数量、大小、right/policy mask 全部有界。

### Kernel 检查与提交

```text
1. size/counts/epoch 有界；catalog cap 含 PUBLISH right
2. locator 合法；LEGACY_IO 与 PIO resource 一致
3. PCI_FUNCTION：MCFG 命中 + 配置空间直读，复核 BDF/vendor/device/revision/class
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
| `-ENOTSUP` | replacement、remove、update 中 evidence/resources 变化 |

## 第一个真实设备：COM2

1. Kernel 启动：建立快照，`main.c` 不再调用 `device_catalog_bootstrap_publish(&com2)`；
   catalog 初始为空。
2. root 从 bootstrap attachment_list 的 `FWTB` attachment 取预映射快照，uACPI OSL 只从快照读表；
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
   预映射到 root 的保留 VA（NOREPLACE、WB/RO/NX）；当前窗口是
   `[0x20000000, 0x20200000)`，见“保留 VA 与连续前提”。attachment_list 的 `FWTB` attachment
   携带 `{address, bytes, generation, table_count, flags}`；映射随地址空间拆除。快照缓冲必须是
   独立的 2 MiB 连续 extent 且清零，`header.total_bytes` 是逻辑长度；不连续时标 `ABSENT`，
   不回退到 scatter。公共 wire header 定稿时放 `include/zero/experimental/acpi_snapshot.h`，
   同步 MIT allowlist。bootstrap block 改为 attachment_list 属于 construction ABI 不兼容变化，
   已确认（2026-10-25）并迁移全部 root 消费者。
6. **快照失败**：只禁用设备发布，不 panic；root 得不到表输入，平台基线决定“无设备”，不回退到
   Kernel AML。
7. **PCI 适配器顺序**：P3b 的 PCI 复核使用 Kernel 内部 `pci_read_config_segment`/MCFG 直读，
   不依赖 P2b 的 userspace ECAM window；P2b window 是 root 枚举/BAR 事实的前置，属于 PCI
   publication 切片，不阻塞 LEGACY_IO/COM2。
8. **`private_binding`**：publish 请求不携带；Kernel 派生。`LEGACY_IO` 为零；`PCI_FUNCTION`
   从 locator 与配置空间复核得到的 requester/singleton 事实派生；claim 仍从 view 读取同一值。

## 未裁决

1. **construction ABI 换代**：已确认（2026-10-25）接受这次不兼容换代并递增 construction epoch。
   bootstrap block 改为 attachment_list，迁移 `user/init`、`user/playground`、ones root；具体编号
   在实现时按接口纪元规则分配。
2. **attachment key 集合**：BASE 与 FWTB 之外是否立刻增加 TIME/CONSOLE 等 key；key 表与 4CC
   中央登记规则需要维护者确认，本候选只要求固定小表，不建通用 registry。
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
| attachment_list entry 越界 / 重叠 / 未知 key / 计数超限 / CRC 不符 | Kernel 拒绝构造；root 侧再校验并拒绝 |
| 旧 root 收到 attachment_list | 拒绝启动（construction epoch 不匹配），不得静默按旧布局解释 |
| update 后旧 view claim commit | `-ESTALE`，已成立 claim 不被 update 撤销 |

每个负例必须命中具体断言；timeout/panic 不算证人。S5 依赖 P2b ECAM window。S6 的输入刺激
由 Scaffold runner 的可选 QMP `send-key` 注入提供（`ZERO_QEMU_SEND_KEYS` /
`ZERO_QEMU_SEND_KEY_INTERVAL` / `ZERO_QEMU_SEND_KEY_LIMIT`，默认关闭，且必须借用 runner
自己那一条 QMP session）。guest 没有对 host 可观测的就绪通道（`printk` 只进 Kernel ring），
所以不用 readiness marker，改用周期性注入 + guest 有界轮询覆盖启动抖动。
