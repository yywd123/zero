# PCI 配置空间窗口依赖树：P2b ECAM window

状态：`PROPOSED`

父目标：`G-DEV-1`（正文在 `../engineering/requirement-index.md`）。

本树只展开 **P2b：MCFG allocation -> 有界只读 ECAM window -> root 枚举/BAR 事实**。
PCI_FUNCTION 的 publish、claim、VT-d requester 审计和 P7 退休不在本树内；它们分别由
`device-publication-tree.md`、`device-authority.md` 和后续树拥有。

## 当前缺口

    Kernel 已能把每个 MCFG allocation 登记为 protected interval（P2a）
    T-WIN-0 已有 Kernel 内部 window identity/范围模型和 host 负例
    但没有 userspace window object，也没有 OPEN/DESCRIBE/MAP
    root 不能按 allocation 读取 config space，也不能从真实 BAR 构造 PCI locator
    因而 PCI_FUNCTION 的发布方仍然没有生产输入

## 需求

### R-WIN-1 每个 MCFG allocation 派生一个只读窗口

    父：G-DEV-1
    状态：PROPOSED
    验收：Kernel 从 MCFG allocation 派生窗口，identity 只由
          (segment, start_bus, end_bus) 与本次启动的 allocation 记录确定；
          index 只作为 bootstrap 选择器，不是 device locator 或 authority。
    反例：按物理基址、BDF 或调用者提供的 segment/bus 猜窗口；把 index 当
          稳定设备身份。
    证据：P2a protected interval；`pci_init_ecam`；T-WIN-0
          `include/kernel/pci_window.h`。
    未覆盖：多 MCFG allocation、同一 segment 多窗口、热插拔。

### R-WIN-2 root 只能读窗口内、严格属于 allocation 的范围

    父：G-DEV-1
    状态：PROPOSED
    验收：root 得到窗口 capability 后，可通过 OPEN/DESCRIBE/MAP 操作；DESCRIBE
          只返回 segment/start_bus/end_bus、长度和 identity，不返回物理基址；
          MAP 只允许窗口内范围，且映射为 UC、只读、NX。
    反例：越界映射、窗口外 alias、可写/可执行映射、把物理基址写入用户可见字段。
    证据：D11；P2a protected interval；MMIO map 的权限检查。
    未覆盖：256 MiB 以上 allocation 的分块边界、IOMMU 页表组合。

### R-WIN-3 大窗口按 2 MiB 分块安装，失败不留下半成品

    父：G-DEV-1
    状态：PROPOSED
    验收：256 MiB 级 allocation 不会一次性建立 64K 个 PTE；按 2 MiB 叶子/分块
          安装，任一块失败时保留原映射或整体回滚，返回 typed error。
          部分 unmap/protect 失败不得丢弃原 mapping。
    反例：中途失败留下 present 的 PMD；用户看到部分窗口却被告知成功；
          忽略 `paging_unmap` 的 `-ENOENT`。
    证据：`2m_leaf_map_unmap`；P0a/P6；memory_object 2 MiB 条件。
    未覆盖：NUMA、跨 allocation 的连续 VA 合并。

### R-WIN-4 窗口与 discovery authority 同生命周期

    父：G-DEV-1
    状态：PROPOSED
    验收：窗口由 root 持有；root 终止、catalog authority 吊销或显式 close 时，
          映射立即拆除；不存在“还能读 config space 但已无 discovery 权”的状态。
          close 后再次 MAP 返回明确终态错误，不静默重新建立权限。
    反例：catalog 冻结/吊销后窗口仍可写；close 只释放对象不拆 PTE；
          子进程继承窗口 authority。
    证据：D10/D11；catalog 吊销路径；待 P2b 生命周期实现。
    未覆盖：grant 分发拆出 root 后的持有者模型；P7 退休。

### R-WIN-5 窗口不成为设备 authority

    父：G-DEV-1
    状态：PROPOSED
    验收：窗口只允许读 config space；不能据窗口内容直接 claim、建立 DMA/IRQ、
          修改设备或伪造 PCI locator。root 仍必须按 PCI evidence 复核后
          publish/claim。
    反例：从窗口读到的 BDF 无复核就发布；窗口 capability 被当作
          PCI_FUNCTION claim cap；窗口范围被用作 BAR 授权。
    证据：D11；device authority D7/D9。
    未覆盖：Kernel 侧 PCI 复核适配器的具体实现。

### R-WIN-6 负例与 oracle 可独立复现

    父：G-DEV-1
    状态：PROPOSED
    验收：host/guest 至少覆盖：非 holder OPEN、越界/未对齐 MAP、窗口外范围、
          可写/可执行请求、部分安装失败、close 后 MAP、authority 吊销后 MAP。
          每个负例命中具体 errno；timeout/panic 不算证人。
    证据：T-WIN-0 host 负例矩阵；QEMU isolation lane 待 P2b 公共路径。
    未覆盖：真机 MCFG 多段、热插拔和 fault remapping。

## 约束

- `C-WIN-1` 不把物理基址、raw bus/segment 选择权或任意 physical-map 权限交给 root；
  identity 由 Kernel 的 MCFG allocation 记录派生。
- `C-WIN-2` 映射固定 UC、只读、NX；不提供 write/protect-to-writable/free/physical
  alias；窗口不是 memory_object 的通用可写对象。
- `C-WIN-3` 窗口不创建 device record、claim、IRQ/DMA authority 或第二份 catalog；
  PCI_FUNCTION 的发布仍由 P3b 的复核和 publish 路径完成。
- `C-WIN-4` 256 MiB 级窗口必须分块；失败回滚或保留原映射，不留下 present 的
  partial mapping。
- `C-WIN-5` close/吊销必须拆映射；不能只释放对象而留下可读 PTE。

## 泛化边界

这里要区分“机制”与“authority”：

- **PCI 专有的是选择和语义**：MCFG allocation、segment/start_bus/end_bus、
  config space、BAR/locator、UC 访问。这些不能伪装成通用物理窗口。
- **可以复用/内部泛化的是映射机制**：有界范围校验、RO/NX、UC 的页表安装、
  2 MiB 分块、失败回滚、close/revoke 拆映射。它们不应复制三份实现。
- **不能泛化的是权限**：不新增一个可对任意 physical range 建立只读窗口的
  用户可见 capability。那会把“PCI ECAM 读取”扩大成任意物理内存读取。
- 当前已有 `firmware_window`（firmware ledger 区域、WB、4K）作为第二个真实
  窗口消费者；它证明可以抽出 Kernel-internal 的 bounded-window mapping helper，
  但不证明应把 firmware 与 PCI 合成同一个公共对象。两者的 identity、cache policy、
  分块粒度和吊销来源都不同。
- 只有当第三个真实消费者出现，且它的 identity/policy 能由同一个 typed selector
  表达时，才考虑抽出公共 window 对象；在此之前保持 `pci_ecam_window` 专有，
  共享只能发生在 Kernel 内部映射 helper。

## 假设与失效条件

- `A-WIN-1` 每个 MCFG allocation 能由 (segment, start_bus, end_bus) 唯一区分；
  若存在重叠/重复 allocation，Kernel 必须拒绝而不是让 index 决定。
- `A-WIN-2` root 是唯一初始 window holder，且不需要委派给子进程；若未来需要
  root 之外的 grant 分发者，重新审 authority transfer。
- `A-WIN-3` P2a 的 protected interval 覆盖窗口来源；若 MCFG allocation 与保护区间
  不一致，窗口 fail closed。
- `A-WIN-4` 2 MiB 叶子足以覆盖主要窗口；碎片/不对齐范围回退 4 KiB，不声称全大页。

## 非目标

- `N-WIN-1` 不实现 PCI_FUNCTION 的 publish/claim 或设备匹配。
- `N-WIN-2` 不实现 VT-d/DMA/IRQ、P7 replacement/remove 或 hotplug rescan。
- `N-WIN-3` 不建立通用 PCI driver、MMIO broker 或第二份 PCI topology。
- `N-WIN-4` 不把窗口范围当 BAR 或 resource authority；BAR 仍需 claim/复核。
- `N-WIN-5` 不在本树决定 userspace PCI 扫描器的服务拆分。
- `N-WIN-6` 不新增“任意 physical range 只读窗口”的通用用户 ABI；不把
  `firmware_window` 直接当成 PCI ECAM 对象，也不把 PCI 权限塞进 firmware ledger。

## 依赖

```text
上游：
  P2a：MCFG allocation -> protected interval
  G-CAP-1：window capability、OPEN/DESCRIBE/MAP rights
  G-MEM-1：映射/paging 与 2 MiB 回滚
  G-DEV-1：locator/P3b 的 PCI 复核与 publish

下游：
  root PCI 枚举/BAR 事实
  P3b PCI_FUNCTION 发布
  RM-003 Bochs/PS2 设备服务

不依赖：
  VT-d Stage 1B/DMA
  P7 replacement/remove
```

## 待裁决

- `DEC-RM-002-1`：window 是独立 kobject + capability，还是 root 启动时预映射的
  固定 VA 区域。维护者已确认 P2b 可做；实现采用独立对象，因为 close/revoke
  需要拆映射，且不能把物理基址或固定 VA 写成构造 ABI。公共 OPEN 的具体
  selector 仍未冻结，T-WIN-1 先接 catalog authority。
- `DEC-RM-002-2`：OPEN/DESCRIBE/MAP 的精确 right/epoch；是否复用 MMIO mapping
  语义，还是使用 window-local right。
- `DEC-RM-002-3`：无 MCFG、allocation 重叠、窗口数耗尽时的 fail-closed 分类。
- `DEC-RM-002-4`：root 是否能在同一窗口上多次 MAP 到不同 VA；推荐禁止或限制为
  单次映射，避免 alias 与生命周期歧义。

## 当前实现切片

### T-WIN-0 Kernel 内部 window 模型（完成）

    文件：
      include/kernel/pci_window.h
      src/kernel/device/pci_window.c
      unittests/pci_window_test.c

    内容：
      - window identity = segment/start_bus/end_bus
      - 只接受与 bus 区间一致的 1 MiB/总线长度
      - 拒绝未对齐、溢出、重叠 allocation
      - DESCRIBE 不暴露 physical base
      - validate_map 只校验范围和用户 VA，不安装 PTE

    证据：
      host-unittest PASS（“PCI config window model”）
      不含公共 header、syscall 或 capability

### T-WIN-1 公共 OPEN/DESCRIBE（完成）

    文件：
      include/zero/experimental/pci_window.h
      src/kernel/device/pci_window_syscall.c

    内容：
      - object 30 PCI_WINDOW
      - OPEN(catalog, index) 要求 catalog DESCRIBE_HARDWARE
      - 从当前启动 MCFG allocation 建立单窗口对象
      - DESCRIBE 返回 segment/start_bus/end_bus/length/window_index
      - 不返回 physical base
      - capability 只给 root，非 delegatable，revocable
      - T-WIN-2a/2b 已增加 4K 与 2 MiB MAP/UNMAP；close/authority 见 2c

    证据：
      ones `pci-window-probe` 通过真实 production EFI 启动；
      OPEN 使用 catalog DESCRIBE_HARDWARE，DESCRIBE 返回 identity；
      MAP 一页 ECAM 并读取 vendor ID，UNMAP/CLOSE 后；
      `main_source=thread-exit`、runner exit 0。

### T-WIN-2a 公共 MAP/UNMAP 的 4K 路径（完成）

    内容：
      - MAP 固定 UC/RO/NX，4 KiB 页；
      - 范围校验复用 T-WIN-0；
      - 每页安装失败回滚；mapping pool 8；
      - UNMAP 精确匹配 `(vaddr,length)`；
      - window close 扫描并拆除该窗口剩余映射。

    证据：
      ones production EFI/QEMU `pci-window-probe`：
      MAP 4K -> read vendor != 0xffff -> UNMAP -> CLOSE；
      runner exit 0，`main_source=thread-exit`。

### T-WIN-2b 2 MiB 分块（完成）

    内容：
      - offset/length/vaddr/physical 均 2 MiB 对齐时使用 PMD.PS；
      - 256 MiB allocation 映射为 128 个 2 MiB leaf，而不是 64K 个 PTE；
      - 任一块失败回滚已安装 2 MiB leaf；
      - 不对齐范围回退 4 KiB。

    证据：
      ones production EFI/QEMU `pci-window-probe` 映射 2 MiB ECAM、
      读取 vendor、UNMAP/CLOSE，runner exit 0。

### T-WIN-2c close、catalog authority 与 MAP 负例（完成）

    已完成：
      - misaligned MAP 返回 `-EINVAL`；
      - 同一窗口同一 VA 的第二次 MAP 返回 `-EEXIST`，第一次映射保留；
      - window capability close 绑定 `capability_dependency`；
        close 时在 retire 前拆除该窗口映射；
      - catalog capability 也绑定 dependency；catalog close 关闭 window cap，
        再由 window close-wake 拆 PTE；
      - guest probe：close-with-mapping 后重开同 VA 可再 MAP；
        catalog close 后旧 window MAP 返回错误。

### T-WIN-3 root ECAM 枚举事实（完成）

    内容：
      - root 在已映射的 256 MiB 窗口内枚举 bus0 dev0..31；
      - 读取 vendor/device/class；
      - 找到 QEMU `-vga std` 的 Bochs VGA：`1234:1111`、class `0x030000`；
      - 该结果仅作为 PCI evidence 输入，不发布、不 claim、不建立 resource authority。

    证据：
      ones production EFI/QEMU `pci-window-probe`，runner exit 0，
      `main_source=thread-exit`；错误 vendor 的 update 返回 `-EINVAL`，
      正确记录可从 catalog scan 取得。

### T-WIN-7 PCI MMIO claim backend（完成）

    内容：
      - 新 `DEVICE_CLAIM_BACKEND_PCI_MMIO`；
      - 接受一个 PCI function 的多个 MMIO aperture，每个 aperture 独立建立
        physical lease，map 时按资源自己的 `lease_slot` 验证；
      - `prepare` 先从 Kernel 自己的 PCI fact 派生范围、登记
        `physical_resource_registry` publication，再建立 lease；
      - 位于 bootstrap direct-map 窗口内的 aperture 必须先逐页拆除 alias
        （`paging_direct_map_quarantine_mmio`），登记为
        `DIRECT_MAP_QUARANTINED`；跨窗口边界的 aperture 本纪元直接
        `-ENOTSUP`，不猜拆分语义；
      - quiesce 仍为 no-op；VGA 模式设置不在 Kernel 侧；
      - host 覆盖 profile select，host 路径用 TEST_ONLY fixture publication。

    证据：
      ones production EFI/QEMU `pci-window-probe`：root 经 catalog scan 取到
      Bochs VGA view，propose/commit 一个含 3 个 MMIO aperture 的 profile，
      receipt 到 COMMITTED；child 用安装到它表里的 MMIO cap 映射 LFB，
      从 BAR2 的 Bochs dispi 寄存器读出当前 `1280x800x32`，按真实
      pitch/bpp 填满整屏渐变后显式 UNMAP 退出；runner exit 0，
      `main_source=thread-exit`；QMP `screendump` 截帧经采样验证
      全屏无未填充区域。

    该证据同时确认：
      - Kernel 侧 MMIO publication 是 claim 的前置条件；缺失时 commit
        返回 `-ENOENT`（已作为红证人固定过）；
      - child 若在退出前不拆除 MMIO 映射，退出等待会超时；显式 UNMAP
        后正常。

    未覆盖：
      - 显示模式切换（VBE 模式设置）仍由 firmware/guest 既有模式决定；
      - 未接 VT-d per-RID 阻断，本切片不声称 DMA 隔离；
      - aperture 跨 direct-map 窗口边界。

### T-WIN-8 framebuffer 可见内容（完成）

    内容：
      - child 通过公开 `MMIO_MAP` 拿到 LFB，按 dispi 报告的真实分辨率与
        bpp 绘制全屏渐变；
      - 绘制前不假设模式，读不到 dispi 就失败；
      - 绘制后显式 UNMAP，再退出。

    证据：
      `scaffold` QMP `screendump`（`ZERO_QEMU_SCREENDUMP`）在 root 终止
      事实到达后截一帧 PPM；像素采样显示从 `(0,0,64)` 到 `(255,255,224)`
      的连续渐变，抽样黑像素比例为 0。

### T-WIN-6 Kernel 生成 BAR 资源（完成）

    内容：
      - PCI_FUNCTION PUBLISH 的 caller resource_count 必须为 0；
      - Kernel 从自己的 PCI fact 调 `pci_function_query_bar_info` 做 sizing；
      - 对每个有效 MMIO BAR 生成 UC/RO 可用 MMIO resource；
      - sizing 返回 false 或 size=0 时按 0 处理，不发布该 BAR；
      - BAR 长度不由 root 提供。

    证据：
      ones production EFI/QEMU：PUBLISH 后 scan/view 中出现 Bochs VGA
      BAR 的 MMIO detail，physical_base 与 root 读取的 BAR base 一致。

### T-WIN-5 root 读取 BAR 事实（完成，未发布 resource）

    内容：
      - 在 ECAM 中读取 Bochs VGA 的 BAR0/BAR1；
      - 识别 MMIO BAR、处理 64-bit BAR 拼接；
      - 校验非零、页对齐、type 不为保留值；
      - 不写 config space、不做 BAR sizing、不发布 MMIO resource。

    理由：当前没有 BAR 长度 authority；直接把 BAR 范围写成 resource 会让
    root 单方面决定长度，跳过资源复核。

    证据：
      ones production EFI/QEMU `pci-window-probe`，runner exit 0，
      `main_source=thread-exit`。

### T-WIN-4 root 发布经过复核的 PCI_FUNCTION（完成）

    内容：
      - root 从 window 枚举 bus0，找到 Bochs VGA `1234:1111/0x030000`；
      - 构造 PUBLISH request（locator kind PCI_FUNCTION、无 resource）；
      - Kernel 用自身 config 读取复核 BDF/vendor/device/revision/class；
      - 发布成功，不 claim；
      - 该切片不建立 BAR/resource authority。

    证据：
      ones production EFI/QEMU `pci-window-probe`，runner exit 0，
      `main_source=thread-exit`。

### T-WIN-2d 全窗口与部分 2 MiB 回滚（完成）

    内容：
      - guest probe 直接映射整个 descriptor.length（QEMU 为 256 MiB）；
      - 128 个 2 MiB leaf，不使用 64K 个 4 KiB PTE；
      - 先占住第二个 2 MiB 块，再请求 4 MiB；
        第二个块 EEXIST，首个块被回滚；
      - 回滚后首个 2 MiB 可重新 MAP，证明没有留下 present 的半成品。

    证据：
      ones production EFI/QEMU `pci-window-probe`，runner exit 0，
      `main_source=thread-exit`。

## 与全局索引的关系

本树是 `G-DEV-1` 的 PCI 子支，不新增 G。P2b 的对象/公共 ABI 在 `DEC-RM-002-1`
确认前只做 host 模型和负例，不写死公共 header 或 syscall 编号。
