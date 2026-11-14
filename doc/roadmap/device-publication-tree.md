# 设备发布依赖树：LEGACY_IO / COM2 端到端

状态：`PROPOSED`

父目标：`G-DEV-1`（正文在 `../engineering/requirement-index.md`）。

方向变更候选：本树描述的 `PUBLISH → catalog → claim` 模型将被"内核只做资源仲裁"取代
（`kernel-resource-arbitration.md`，2026-11-15 方向确认，全迁移）。迁移完成前条目保持现状，
迁移时统一归档为 `SUPERSEDED`；新增需求不要再往本树里加 claim 形状条目。

本树只展开 **LEGACY_IO 发布 → claim → 第一个字节** 这一支，作为 `RM-001` 的需求树。
PCI_FUNCTION、P2b ECAM window、替换/退休（P7）不在本树内；它们各自拥有后续树或设计文档。
机制细节仍归 `device-publication.md`、`device-authority.md` 和 `device.h`，本文件只记录
需求、约束、假设和依赖。

## 当前实现切片

2026-11-07 已落：

    public PUBLISH request（920 bytes）、syscall 0x7f000118、
    Catalog PUBLISH=bit4、Kernel 首次 LEGACY_IO decode/publish
    host parser 正常/边界负例
    ones publish-probe：首次发布 0，重复 locator -EEXIST（QEMU）

仍未完成：

    Kernel 静态 COM2 profile 已删除
    ones uACPI discovery -> PUBLISH -> claim 端到端已跑通（0x2f8 "G"）
    expected_generation 的 update 路径已实现；replacement/remove 仍 -ENOTSUP
    production root 的 COM2 输入仍是显式 bootstrap candidate
    P2b/P7/PCI_FUNCTION

## 当前缺口

    Kernel 静态 COM2 profile 已删除
    ones 已有公开 PUBLISH + uACPI discovery，并跑通 claim/effect
    production root 仍使用显式 COM2 bootstrap candidate，不是 uACPI discovery
    因此完整生产发现链仍未覆盖 production root

当前 `com2 claim` 只证明 claim 路径可用，不证明发布者、identity 派生和 catalog
准入已经闭合。

## 需求

### R-DEV-1 root 能取得 catalog 的 PUBLISH authority

    父：G-DEV-1
    状态：PROPOSED
    验收：只有 Kernel 实际创建的 production root 持有 catalog capability
          和新增 PUBLISH right；普通 child、伪造 capability 或仅凭 bundle
          自述的进程调用时得到 -EPERM，catalog 不变。
    证据：device-publication.md 的调用者/权限；待公共 header 和实现。
    未覆盖：未来 init/registry 的授权模型（匹配归驱动，不再有集中 matcher）。

### R-DEV-2 root 能发布一个 LEGACY_IO 设备候选

    父：G-DEV-1
    状态：PROPOSED
    验收：请求只携带有界 locator、class hint、properties/resources；
          Kernel 从 locator 派生 identity/generation/incarnation，不采信
          调用者提供的 authority 字段；LEGACY_IO 范围必须与某个 PIO
          resource 完全一致，否则拒绝且不占槽位。
    反例：locator 与 PIO 不一致、资源重叠、计数/大小越界、epoch 不符。
    证据：device-publication.md 的请求/Kernel 检查；ones firmware-probe
          目前只发现 COM2，尚未发布。

### R-DEV-3 发布是线性化且可重复验证的

    父：G-DEV-1
    状态：PROPOSED
    验收：首次发布分配 generation=1/incarnation=1；已有 LIVE 记录时
          expected_generation=0 返回 -EEXIST，非 0 不匹配返回 -ESTALE；
          相同 evidence/resources 的 update 只递增 generation，不改变
          incarnation；并发 view/claim 只能看到旧记录或新记录。
    反例：半写入记录可见；重复发布覆盖旧槽；stale generation 成功。
    证据：P3a 的 locator/计数器；P3b host 负例矩阵。
    未覆盖：replacement/remove（P7）。

### R-DEV-4 uACPI discovery 是发布输入，不是 authority

    父：G-DEV-1
    状态：PROPOSED
    验收：ones 从 FWMW/window 的真实 namespace 得到 COM2 locator/resource，
          交给 root 的 publish 请求；uACPI 解析结果不直接成为 Kernel
          identity/evidence，也不允许 raw physical fallback。
    反例：未登记物理地址、错误 _UID/_CRS、表缺失时伪造发布。
    证据：ones firmware-probe（PNP0501/UID2/0x2f8/8/IRQ3）；待 publish 连接。
    未覆盖：独立 firmware_service 的 table directory / private copy。

### R-DEV-5 发布后 claim 才能产生设备 effect

    父：G-DEV-1
    状态：PROPOSED
    验收：child 只能按已发布 locator claim；成功 claim 才安装 PIO/IRQ
          capability，child 写 0x2f8 一个字节被 QEMU COM2 捕获；
          未发布 locator、缺 claim cap、错 resource key 均明确拒绝。
    反例：claim 未发布设备成功；无 cap 写入；stale view claim commit。
    证据：ones COM2 claim 窄切片；P3b S3/S4；待 publish 后复跑。
    未覆盖：IRQ 投递、quiesce、remove；当前只验证 PIO effect。

### R-DEV-6 失败不产生第二份 authority

    父：G-DEV-1
    状态：PROPOSED
    验收：publish/claim 失败不占槽、不写 catalog、不安装 cap、不保留
          mapping；错误分类使用 public typed errno；consumer 不从串口文本
          推导成功。
    证据：device-publication.md 负例矩阵；host/QEMU 断言。
    未覆盖：P7 退休失败语义。

## 约束

- `C-DEV-1` 不新增 root 之外的发布者，不建立第二个 catalog/registry/manager
  副本；catalog 仍是唯一 authority。
- `C-DEV-2` 调用者不提供 identity、generation、incarnation、topology_generation
  或 evidence；这些由 Kernel 从 locator/实际事实派生。
- `C-DEV-3` LEGACY_IO 只接受与 PIO resource 精确一致的 locator；不按
  class hint、ACPI 名称或物理地址猜设备身份。
- `C-DEV-4` 本切片不打开 PCI_FUNCTION、DMA、IRQ 投递、replacement 或 remove；
  这些能力不能借 publish 请求预先扩大。
- `C-DEV-5` 发布失败/槽位耗尽不得覆盖已有 LIVE 记录；错误和线性化点必须
  与 consumer 的 stale 检查一致。

## 假设与失效条件

- `A-DEV-1` production root 是最终 holder（拓扑 A），firmware discovery 和
  grant 分发都在 root 内；若把 grant 分发拆出 root，需重审授权来源。
- `A-DEV-2` FWMW window 足以让 ones 得到 COM2 的 `_HID/_UID/_CRS`；
  若表/namespace 不完整，根因归 firmware 树，不在此伪造候选。
- `A-DEV-3` 首个设备仍是 COM2，且已有 LEGACY_IO claim backend；
  若首个设备改为 PCI/Bochs，RM-001 顺序改变，P2b 会成为前置。
- `A-DEV-4` publish 请求的公共布局可以在 P3b 内冻结而不改变已有 device
  epoch 消费者；若旧消费者拒绝新字段/right，按 ABI 生命周期重新裁决。

## 非目标

- `N-DEV-1` 不在本树实现 PCI_FUNCTION、ECAM/BAR 枚举、P2b window。
- `N-DEV-2` 不在本树实现 IRQ 投递、MMIO claim、VT-d/DMA、quiesce 或 remove。
- `N-DEV-3` 不建立通用 driver registry、自动匹配框架或第二个设备数据库。
- `N-DEV-4` 不把 uACPI 结果、class hint、ACPI 名称或串口文本当作 identity/evidence。
- `N-DEV-5` 不用 P7 replacement/remove 补 publish 缺口；本切片对它们保持 `-ENOTSUP`。

## 依赖

```text
上游：
  G-FW-1：FWMW/window、RSDP、uACPI namespace（已交付）
  G-DEV-1：P3a locator/双计数器/claim 键；P2a protected interval
  G-CAP-1：catalog capability、PUBLISH right、claim cap
  G-USER-1：ones root 的 bootstrap、runtime、COM2 child

下游：
  ones firmware-probe → publish 请求
  catalog view/claim → COM2 PIO effect
  Scaffold/QEMU COM2 字节证据

不依赖：
  P2b ECAM window（LEGACY_IO 不需要）
  P7 replacement/remove
  独立 firmware_service 的 table directory
```

## 待冻结项

- `PUBLISH` syscall 号、public header、请求精确布局和 `CATALOG_RIGHT_PUBLISH`
  的 bit/epoch 处理：`device-publication.md` + `device.h` 拥有，需维护者确认。
- `request.expected_generation` 的更新语义和 evidence/resources 比较边界：
  P3b host 负例矩阵。
- 是否在首个切片保留 Kernel 静态 COM2 profile：按 P3b 顺序删除，不双写两份
  authority。
- T 切片尚未展开；先确认 R/C/A/N，不能先写实现反向修改需求。
