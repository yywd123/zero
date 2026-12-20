# Firmware 表交付：需求树与候选

状态：`PROPOSED`

本文是 `doc/engineering/requirement-tree-workflow.md` 的第一次实践。它只拥有 ACPI/firmware
表如何交付给 root 的需求、候选和推荐，不建立 ABI 事实；具体发布接口仍由
`doc/roadmap/device-publication.md` 拥有，当前 snapshot 实现细节也由该文拥有。

## 主目标

```text
G-FW-1 root 能完成固件设备发现，同时 Kernel 不成为 ACPI/AML 解释器，
       也不向 root 转交不受控的物理内存 authority。
```

这个目标不要求“必须有一个 snapshot”，也不要求“必须直接映射原始表”。机制可以替换。

## 需求树

```text
G-FW-1
  R-FW-1 root 能读到 ACPI 表字节，足以让 uACPI 建立表目录和 namespace。
  R-FW-2 不要求在 Kernel 内批量复制 ACPI 表闭包。
  R-FW-3 Kernel 的 ACPI 代码只覆盖自身启动事实（MADT/HPET/MCFG/DMAR 等），
         不负责为 root 生成完整表闭包。
  R-FW-4 root 通过该路径不能获得可写、可执行或任意 physical read。
  R-FW-5 固件表页在 root 使用期间保持 reserved，不能被 buddy 回收或复用。
  R-FW-6 失败 fail closed：不伪造设备，不回退 Kernel AML 或 raw physical。
  R-FW-7 root 能把表里的 physical reference 解析到可读地址，不要求
         snapshot 的 orig_base→offset 副本目录。
```

约束：

```text
C-FW-1 隔离模式下 VT-d deny-all 在 root 运行前已建立，设备 DMA 不能写表页；未隔离模式（`TRUSTED_UNISOLATED`）下设备驱动属 TCB 路径且显式登记，不得宣称表页对 DMA 不可写（KARCH-015）。
C-FW-2 不新增任意 physical read；窗口只能覆盖 boot 已声明的 firmware 区域。
C-FW-3 表页不能进入 buddy；不能通过 memory_object_release 释放。
C-FW-4 任何 construction ABI/attachment 变化必须单独确认 epoch 和迁移。
C-FW-5 root VA 预留必须与 bundle、stack、bootstrap 和未来显式映射不重叠。
```

假设：

```text
A-FW-1 ACPI 表在 boot handoff 后基本不可变；FACS/OpRegion/NVS 仍是 live 数据。
      失效条件：固件在 OS 运行期间修改表内容。此时“原始视图”也只能看到 live 字节，
      不能承诺多表一致性。
A-FW-2 root 内确实有 uACPI/firmware discovery 消费者。
      失效条件：设备发现改为静态描述或 Kernel 提供完整设备图，R-FW-1 可能消失。
A-FW-3 EFI memory map 能可靠区分 ACPI reclaim/NVS 与 RSDP 所在页。
      失效条件：RSDP 或表落在未分类的 firmware 私有区域。
A-FW-4 root 是 all-in-one 的最终 authority；它已经能启动服务和管理设备。
      失效条件：root 被降权或拆成多个互不信任的进程。
```

非目标：

```text
N-FW-1 不把 ACPI 表伪造成 device catalog 记录或 claim 对象。
N-FW-2 不把 firmware 页塞进 memory_object。
N-FW-3 不为了“统一”而保留 snapshot 和 firmware window 两套交付机制。
N-FW-4 不把 EFI RuntimeServicesCode/Data、EfiReservedMemory 或所有 MMIO 一起交给 root。
N-FW-5 不在本文定义 publish syscall；设备发布由 device-publication 继续负责。
```

## 候选与上游/下游

### D-FW-SNAP：现有 snapshot 复制

- 思想：Kernel 枚举 ACPI 表闭包，复制进一个 sealed memory_object，root 读副本。
- 上游：Kernel `acpi_tables_init` 的已接纳表闭包、snapshot builder、buddy 页。
- 下游：root 通过 `orig_base→offset` 目录解释表引用；uACPI OSL 只读副本。
- 依赖/上限：32 条记录、1 MiB、2 MiB 连续 extent、construction `FWTB`。
- 失败语义：任一表非法/超预算/不连续 → `FWTB ABSENT`；root 无表输入。
- 代价：Kernel 承担表闭包和复制；副本是点-in-time 投影。
- 撤回条件：R-FW-2/R-FW-3 被删除后仍可保留；否则应被替换。

结论：不满足 R-FW-2/R-FW-3，不作为目标方案；保留为当前实现基线，直到 cutover。

### D-FW-PREMAP：Kernel 枚举表页并预映射到 root VA

- 思想：Kernel 只枚举表范围，不复制内容；把表页安装到 root 的保留 VA。
- 上游：Kernel 表闭包枚举、表页 physical resource 保护、root VA 预留。
- 下游：root 需要 `orig_base→VA` 的物理线性公式或表目录；uACPI OSL 查表。
- 依赖/上限：表页 PTE 数量、VA 预留跨度、表闭包枚举仍在 Kernel。
- 失败语义：表范围无法保护/VA 不足/映射冲突 → 无表输入。
- 代价：比 snapshot 少复制和预算，但 Kernel 仍理解 ACPI 表闭包。
- 撤回条件：R-FW-3 被放宽，或需要快速消除复制时。

结论：可作为过渡，不满足 R-FW-3 的“Kernel 不承担表闭包”。

### D-FW-WINDOW：firmware window，root 自己解析

- 思想：boot ledger 标出 ACPI reclaim/NVS 和 RSDP 页；Kernel 只提供受保护的只读
  firmware window；root 从 RSDP 自行解析 XSDT/DSDT，按需映射表页。
- 上游：
  - boot memory ledger 的 ACPI reclaim/NVS 条目与 RSDP 页；
  - `physical_resource_registry` 的 `PROTECTED_FIRMWARE`；
  - 一个 `firmware_window` 对象/rights，负责区域范围校验和只读 PTE；
  - root VA 预留。
- 下游：
  - root uACPI OSL `map(phys,len)` 只需验证窗口范围并换算 VA；
  - root 负责表 checksum/闭包/namespace；
  - 不再需要 snapshot header 或 orig_base→offset 目录；
  - 设备发布仍走既有/后续 publish 路径。
- 依赖/上限：窗口区域数、每次 map 的页数、root VA、protected firmware 账本。
- 失败语义：没有 ACPI 区域/RSDP、窗口 map 失败、范围越界 → root 无表输入；
  root 仍可启动，但不发布设备；不回退 raw physical。
- 代价：新增对象/rights/map syscall、construction attachment 变化；root 获得一片
  只读固件视图（范围必须限定）。
- 撤回条件：R-FW-1 消失（root 不再需要 ACPI），或 firmware window 的 authority
  无法限定到 boot 声明区域。

结论：当前推荐。它最接近 R-FW-2/R-FW-3，同时避免把固件页塞进 memory_object。

### D-FW-VIRT：把表当虚拟设备的 MMIO

- 思想：给 ACPI 表编 device locator/class/resource，root 通过 claim/MMIO 映射。
- 上游：伪造 device catalog 记录。
- 下游：claim、IRQ、quiesce、revoke、occupancy。
- 结论：拒绝。表不是设备；会制造假的 device identity 和不适用的生命周期。

## 推荐决策

```text
D-FW-WINDOW 推荐，范围限定为：
  - EFI ACPIReclaimMemory
  - EFI ACPIMemoryNVS
  - RSDP 所在页（如果不在上述范围）

不给：
  - RuntimeServicesCode/Data
  - EfiReservedMemory
  - 其他未分类 firmware 区域

映射属性：RO、NX、WB；禁止 write/protect/seal/free。
物理页：PROTECTED_FIRMWARE，永不进 buddy。
生命周期：root 退出只撤销 mapping，不释放页。
```

这是 authority/ABI 层的变化，尚未确认；实现前必须由维护者确认：

> 把 root 的 ACPI 输入从“Kernel 复制的 snapshot”改为“只读 firmware window”，
> 并替换 `FWTB` attachment/payload。

如果这个 authority 点不被接受，回退候选是 D-FW-PREMAP；不回到 D-FW-VIRT。

## 实现切片

```text
T-FW-1 boot ledger / region 分类
  满足：R-FW-1、R-FW-5
  改动：把 ACPI reclaim/NVS 和 RSDP 页作为有界 firmware region 描述交付
  证据：host 单测覆盖类型分类、重叠、越界、无 RSDP
  反例：把 RuntimeServices/Reserved 误纳入；区域重叠未拒绝

T-FW-2 firmware_window 对象
  满足：R-FW-1、R-FW-4、R-FW-5
  改动：window 对象、MAP_READ、map/unmap、区域范围校验、protected firmware 绑定
  证据：host 单测 + integration 负例（越界、未对齐、写请求、重叠映射）
  反例：允许 map 到 ledger 外；允许 writable/protect；释放页

T-FW-3 construction 交付
  满足：R-FW-1、R-FW-7
  改动：新的 attachment/payload 携带 RSDP 物理地址和 window handle/区域数
  证据：bootstrap attachment host 测试 + root parser 负例
  反例：仍硬编码 snapshot 地址；窗口 handle 类型/rights 错误

T-FW-4 root uACPI OSL 接线
  满足：R-FW-1、R-FW-7
  改动：root 从 RSDP 解析表；OSL map 只做窗口范围检查
  证据：QEMU production root 读取真实 ACPI 表；表 checksum/namespace 断言
  反例：表地址在窗口外仍可读；需要 snapshot offset 才能工作

T-FW-5 删除 snapshot 路径
  满足：R-FW-2、R-FW-3、N-FW-3
  改动：移除 snapshot builder、FWTB snapshot 语义、相关预算/连续测试
  证据：全仓无 snapshot 消费者；production smoke 无回归
  反例：仍有代码引用 acpi_snapshot 或 FWTB offset 目录
```

## 验收矩阵

| 需求 | 证据 | 未证明 |
|---|---|---|
| R-FW-1 | QEMU root 读取 RSDP/XSDT/DSDT；uACPI 初始化成功 | 真机固件多样性 |
| R-FW-2 | 无 snapshot builder 调用；无表内容复制路径 | 不证明 root 内部不复制 |
| R-FW-3 | Kernel 只保留启动事实读取器；无表闭包 builder | 仍存在 Kernel 自身 ACPI 读取器 |
| R-FW-4 | window 拒绝写/protect/越界；PTE RO/NX | 不证明 DMA/其他 alias |
| R-FW-5 | firmware region 不进 buddy；release 不 free | 不证明固件自身不写 |
| R-FW-6 | 无 ACPI/窗口失败时 root 不伪造设备 | 设备发布接口尚未接线 |
| R-FW-7 | root OSL 只做窗口换算，无 snapshot 目录 | 表闭包外的 live 数据另行处理 |

## 实现进度

`T-FW-1` 已落地：

- `boot_memory_entry_t` 增加 `firmware_class`，EFI 将 ACPIReclaimMemory、
  ACPIMemoryNVS、RuntimeServices 和 Reserved 分类；
- `firmware_memory` ledger 只接收 ACPI reclaim/NVS，校验对齐、溢出、重叠和容量，
  失败时永久标 incomplete；
- `pmem_init` 在 boot memory 导入时填充 ledger；
- host suite `firmware memory ledger` 覆盖分类、合并、重叠、未对齐和 incomplete；
- QEMU root-bootstrap 启动日志为 `firmware: ledger regions=5 complete=1`。

`T-FW-2a` 已落地：

- `firmware_window` kobject；T-FW-3 起是公共 object type 29，初始由 Kernel 安装为
  root 的 non-delegatable capability；
- 从完整 ledger 建立 window，区域按值复制，不引用 buddy 页；
- `firmware_window_validate_map` 校验 region、4 KiB 对齐、范围溢出和 user VA；
- host suite `firmware window` 覆盖合法/越界/未对齐/空长度/closed 对象。

`T-FW-2b` 已落地：

- `firmware_window_map/unmap` 安装/撤销 RO、NX、WB 的 4 KiB 用户 PTE；
- 每个 mapping 持有 address-space active reference，并注册
  `address_space_mapping_t`，随 address-space teardown 撤销；
- window/mapping 使用内部静态池，不拥有或释放 firmware 页；
- 集成用例 `firmware_window_map` 映射 ledger 第一个 region，验证 translate、
  duplicate map、unmap，并检查 buddy 基线；
- 该用例在临时并入 root-bootstrap lane 时执行 11 项、0 failure；当前 profile 已恢复。

`T-FW-3` 已落地：

- 公共 `include/zero/experimental/firmware_window.h`：`DESCRIBE/MAP/UNMAP` syscall
  `0x7f000c00..c02`，rights 为 `DESCRIBE/MAP/UNMAP`；
- `FIRMWARE_WINDOW` 对象 type 29；Kernel 在 production root 启动时从 ledger 建立
  window、以 non-delegatable capability 安装，并把 handle/region_count 经 `FWMW`
  attachment 交付；
- construction ABI epoch 4；`FWMW` payload 40 bytes，FWTB 已删除；
- host 测试覆盖 FWMEM 编码、CRC、space 不足和 root 侧解析校验。

`T-FW-4a`（root window 消费）已落地：

- ones root 从 FWMW 取 window handle/region count/RSDP physical；
- 只对包含 RSDP 的 window region 做 4 KiB RO 映射，校验 RSDP v1 signature/checksum，
  再 unmap；不读取 FWTB 目录，也不使用 snapshot offset；
- QEMU TCG SMP1 联合 smoke 通过，root 以 `thread-exit` 结束；
- 这证明 guest 消费了真实 window，不证明 uACPI namespace 已加载。

`T-FW-4b`（uACPI OSL）已落地：

- ones root 预映射全部 window region 为 root VA 的只读视图；`uacpi_kernel_map`
  只在该视图内换算地址，不调用 raw physical map；
- 8 MiB uACPI heap 来自 `memory_object`；
- OSL 的 PCI/IO read 返回 `0xFF`（设备视为不存在），write 为 no-op，IRQ handler
  只登记软件 token；没有实际 PCI/IO/IRQ 访问或硬件 effect；
- `uacpi_initialize` 与 `uacpi_namespace_load` 在 QEMU TCG SMP1 返回 0，
  并找到 `\_SB`；flags 打开 bad-checksum/bad-signature/proactive checksum；
- root 以 `thread-exit` 结束。

`T-FW-5a`（删除 snapshot producer）已落地：

- 删除 `include/kernel/acpi_snapshot.h`、`src/arch/x86_64/acpi/snapshot.c`、
  `acpi_snapshot_from_tables` 及其 host suite；
- `production_init` 不再创建 2 MiB snapshot object、不建立 FWTB mapping；
- FWTB key/payload 在 T-FW-5b 中已连同 `out_fwtb` 参数删除，construction ABI 为 epoch 4；
- QEMU root-bootstrap 与 ones uACPI smoke 在无 snapshot 下通过。

`T-FW-5b` 已完成：FWTB key/payload 和 `bootstrap_open` 的 `out_fwtb` 参数已删除，
construction ABI 递增到 epoch 4；所有 root 消费者和 host 测试同步迁移。

## 暴露边界与可移植性

`firmware_memory` ledger 是 Kernel 内部 boot 状态：

- 没有 syscall、capability、`include/zero/experimental` 公共 header；
- root 看不到 EFI memory type、EFI descriptor 或 Kernel 的 `boot_memory_entry_t`；
- ledger 只作为未来 `firmware_window` 的输入，不是可直接查询的用户对象。

如果未来暴露 `firmware_window`，暴露的也只是 window 和区域描述，不是 ledger 本身。ABI
必须使用语义化字段，而不是当前 provider 的编码：

```text
uint64_t physical_start;
uint64_t bytes;
uint32_t region_kind;   // 语义类，例如 ACPI_RECLAIM / ACPI_NVS / PLATFORM_FIRMWARE
uint32_t flags;
```

禁止进入公共 ABI：

- EFI memory type 数值或 EFI memory descriptor 布局；
- `uintptr_t`、`Efi*` 名称、x86 segment/BDF 字段；
- “必须有 ACPI”这一前提；
- UEFI 专属的 descriptor 顺序或 GUID。

当前 EFI provider 只是 boot memory entry 的一个 provider。非 UEFI 固件可以实现同一个
boot provider 接口并填入自己的 firmware region；没有 ACPI 的平台得到 0 个 region，
window 不建立，root 按“无 ACPI 输入”启动。`ACPI_RECLAIM/ACPI_NVS` 是 ACPI 语义，
不是 x86/UEFI 专属；非 ACPI 平台不需要伪造它们。

未来的 `firmware_window` 对象应放在 architecture-neutral 的 Kernel 对象层，区域描述
只依赖 64 位物理地址和语义 kind；不要把它命名为 `x86_firmware_window` 或让 root
include 任何 EFI header。

## 重开条件

- A-FW-2 失效：root 不再需要 ACPI，则 R-FW-1 删除，window 不实现。
- A-FW-3 失效：RSDP/表落在无法分类的 firmware 区域，需要先修 boot ledger，不扩大
  window 到任意 physical。
- root 无法接受只读固件视图的暴露面：回退 D-FW-PREMAP，或把窗口缩小到由 boot
  environment 枚举的精确表范围。
- construction ABI 变化成本不可接受：先保留 D-FW-SNAP，但把 R-FW-2/R-FW-3 标为
  `BLOCKED`，不假装已解决。
