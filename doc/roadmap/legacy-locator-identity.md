# locator 换代：用固件身份替代端口范围

状态：`PROPOSED`（待维护者确认后实施）

父目标：`G-DEV-1`。

## 问题

现有 `LEGACY_IO` locator 用**端口范围本身**当设备身份：

    discovery.c:148   identity.low = (legacy_base << 17) | legacy_length
    discovery.c:125   校验要求 legacy_length != 0

这是"拿资源标识设备"。两个具体后果：

1. **换设备检测不到**：0x2f8 换成别的 UART，locator 完全一样。
2. **没有端口的设备表达不了**：QEMU q35 的 PS/2 鼠标（`PNP0F13`）只有
   `IRQNoFlags{12}`，没有 PIO。`legacy_length=0` 直接判非法，这个 kind
   覆盖不了它。

同时 AGENTS.md 已明确：地址、BDF、handle 数值不能代替当前 occupant 或
authority 证明。`LEGACY_IO` 恰好违反这一条。

## 候选

### D-LIO-1 保留 LEGACY_IO，用"主端口"当判别符

    做法：键盘用 0x60/1 当 locator，两个端口都放 resources。

    代价：仍然是地址当身份；鼠标依然表达不了；下一个 legacy 设备还会
          遇到同样的边界。不采纳。

### D-LIO-2 新增 FIRMWARE_DEVICE locator（推荐）

    做法：
      - 新 kind `FIRMWARE_DEVICE`，locator 装 `_HID` + `_UID`；
      - PIO/IRQ/MMIO 全部留在 `resources[]`，每个范围独立描述；
      - identity 由 (HID, UID) 派生，不含任何资源地址；
      - Kernel 复核：该 HID/UID 在当前固件 namespace 中确实存在，
        且声明的资源与 `_CRS` 一致。

    为什么可行：locator 结构里 `reserved0/1/2/3` 是空的，装一个 8 字节
    HID+UID 不需要改结构大小。新增 kind 是纯增量，旧消费者不发它就不受影响。

    代价：Kernel 需要一条"按固件身份复核资源"的路径。现有 PUBLISH 对
    PCI_FUNCTION 已经有同类逻辑（自己读 config 复核），模式可复用。

### D-LIO-3 一个设备一个 locator，资源全部下放

    这是 D-LIO-2 的核心原则，单独列出以免被当成实现细节：
    **locator 认设备，resources 认资源。** 任何"用资源当身份"的形状都
    不进入 ABI。

## 迁移面（全部仓库内，无外部依赖）

    publish 侧        ones publish-probe、device-claim-probe、
                      production root 的 COM2 candidate
    Kernel 复核       discovery.c 的 locator 校验与 identity 派生
    claim 固定 profile  claim_profile_backend.c 的 COM2 publication
    文档              device.h、device-publication.md、
                      device-publication-tree.md、current_todo.md

按实验接口换代规则：同仓消费者一次迁完，删掉 `LEGACY_IO`，不留兼容层。

## 验收

    - COM2 走 FIRMWARE_DEVICE 完成 publish → claim → 0x2f8 写出 "G"；
    - 同一 HID/UID 改端口后，旧记录必须 ESTALE 或新 identity，不静默沿用；
    - PS/2 鼠标形状（只有 IRQ、无 PIO）能表达并发布；
    - 填洞式资源声明（把间隙一起声明）被拒绝；
    - `LEGACY_IO` 从 header、Kernel、ones、文档中完全消失。

## 关键约束：Kernel 无法独立复核固件身份

已核对源码：Kernel 的 ACPI 支持只有 `table.c`、`madt.c`、`dmar.c`、`acpi.c`
四类**定长结构表**解析（FADT/MADT/DMAR/MCFG/HPET），**没有 AML 解释器，
没有 namespace 遍历**。这是刻意的边界（`G-FW-1`：Kernel 不成为 ACPI/AML
解释器）。

后果直接决定方案形状：

    PCI_FUNCTION locator    Kernel 能自己读 config 复核 → evidence = KERNEL_VERIFIED
    LEGACY_IO locator       端口范围是 root 声称的 → evidence = PROVIDER_ATTESTED
    FIRMWARE_DEVICE locator Kernel 读不了 _CRS → 只能 PROVIDER_ATTESTED

所以 `FIRMWARE_DEVICE` **不可能**做到和 `PCI_FUNCTION` 同级的 Kernel 复核。
它只能做到：

1. 校验 HID/UID 字段格式与范围（结构合法性）；
2. 校验声明的资源与**其它已发布记录**不冲突（跨记录排他）；
3. 承认 evidence 是 provider-attested，并在 view 里如实标注。

这比现状好在哪：现状是"用端口范围当设备身份"，端口一变身份就变，
而且没有端口的设备表达不了。换成固件身份后，身份由固件命名空间给定，
端口只是资源——即使 Kernel 复核不了，身份也不再依赖资源数值。

但必须诚实：**这不是 Kernel 独立验证**。`FIRMWARE_DEVICE` 的信任根是
root 的 uACPI 读取结果，和 `LEGACY_IO` 同级，不因为换了字段而提升。

## 需要维护者确认的点

1. HID/UID 是否足以当固件身份（有些设备 `_UID` 缺失，需要定义缺省规则）。
2. Kernel 复核"资源与 `_CRS` 一致"要做到多严：只校验范围存在，还是逐字段
   比对 trigger/polarity。
3. 是否在同一变更里删掉 `LEGACY_IO`（推荐是），还是分两步。

## 前置

    T-LIO-1 多 PIO 与端口独占（已完成）
    T-LIO-2 evidence 驱动的 IRQ 路由（已完成）

这两项与 locator 形状无关，先做完可以独立验证，不必等本决策。
