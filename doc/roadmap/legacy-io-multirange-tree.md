# 传统 I/O 多段范围依赖树：一个 claim 持有不连续 PIO

状态：`PROPOSED`

父目标：`G-DEV-1`（正文在 `../engineering/requirement-index.md`）。

本树只展开 **Kernel 如何表达和仲裁不连续的 legacy port I/O 范围**。
它由 PS/2 键盘（ones `ONS-003-D`）暴露出来，但**不含任何 PS/2 驱动、
扫描码解析或键盘语义**：那些属于 ones 的设备服务，计划在 ones 仓库内维护。

## 为什么需要这棵树

`RM-001` 的 COM2 是一个连续 8 字节窗口，现有 `LEGACY_IO` locator、
单 PIO profile 和 level IRQ backend 都是按这个形状长出来的。第一个真正
**不连续**的老设备是 PS/2 控制器：

    QEMU q35 DSDT `\_SB.PCI0.ISA.KBD`（PNP0303）
        _CRS: IO(0x60, len 1), IO(0x64, len 1), IRQNoFlags{1}

三条形状差异，都不是 PS/2 特有：

- 一个设备可以有两个不连续 PIO 范围；
- 两个范围必须由同一个 owner 同时持有，否则会互相吃掉字节；
- `IRQNoFlags` 是 **edge、active high**，与 COM2 的 level/high 不同。

如果 Kernel 不解决这三条，每个未来的 legacy 设备消费者都要自己绕。

## 当前缺口（已核对源码）

1. **一个 claim 只能持有一个 PIO**
   `src/kernel/device/claim_authority.c:328-337`：stage 只分配一个
   `pio_pool` 槽；第二个 PIO 资源直接把 `resources_valid` 置 false，
   commit 返回 `-ENOTSUP`。
2. **`LEGACY_IO` locator 无法表达非连续范围**
   `discovery.c:125-131` 只接受单一 `legacy_base/legacy_length`，identity
   由 `(base << 17) | length` 派生。用 `[0x60, 0x65)` 填洞会把 0x61/0x62/0x63
   （NMI/扬声器/控制器旁路）一并划入 authority，是扩权。
3. **PIO 没有独占仲裁**
   MMIO 走 `physical_resource_registry`，重叠返回 `-EEXIST`/`-EADDRINUSE`；
   PIO 在 publish 和 claim 全程没有任何区间冲突检查。
4. **IRQ backend 硬编码 level/high**
   `prepare_com2` 与 `com2_publication_valid` 只接受
   `IRQ_POLICY_LEVEL_SERVICE`。`IRQ_TRIGGER_EDGE` 常量存在但没有 backend
   消费它。

## 需求

### R-LIO-1 一个 claim 能持有多个 PIO 范围

    父：G-DEV-1
    状态：PROPOSED
    验收：profile 可请求 2 个 PIO 范围；commit 后两个 cap 都装进 target；
          任一范围越界或重叠时整体回滚，不留半张表。
    约束：C-LIO-1 全有或全无，不能只装一半 cap。
    非目标：不引入 per-端口独立 authority 的抽象。
    证据：待建。

### R-LIO-2 PIO 与 MMIO 一样有物理独占

    父：G-DEV-1
    状态：PROPOSED
    验收：两个 claim 请求重叠 PIO 区间，第二个返回 `-EEXIST`；第一个释放后
          第二个可以成功。
    约束：C-LIO-2 仲裁点在 Kernel，不能靠 userspace 自律。
    理由：MMIO 已有这套，PIO 缺它是口径不一致，不是新机制。
    证据：待建。

### R-LIO-3 IRQ 触发/极性由 evidence 决定

    父：G-DEV-1
    状态：PROPOSED
    验收：level/high 与 edge/high 两种组合都能 claim；backend 按资源记录
          的 `detail.irq.trigger/polarity` 选择路由方式，不按设备类型分支。
    约束：C-LIO-3 不支持的组合 fail closed，不静默降级。
    证据：待建。

### R-LIO-4 locator 能表达多段 PIO

    父：G-DEV-1
    状态：PROPOSED
    验收：一个 locator 能描述两个不相邻范围，identity 稳定；填洞式
          表示（把间隙一起声明）被拒绝。
    约束：C-LIO-4 locator 是 discovery 输入，不是 hardware authority；
          Kernel 仍需按自己的事实复核。
    证据：待建。

## 实现切片

### T-LIO-0 红证人

    内容：用一个多 PIO profile 跑 propose/commit，断言当前返回 `-ENOTSUP`。

    理由：先红再修。没有这条，改动无法证明解决了什么。

### T-LIO-1 多 PIO stage 与独占仲裁（R-LIO-1/R-LIO-2）

    内容：
      - PIO 池容量与 profile 上限对齐，持有 N 个范围；
      - PIO 区间进独占表，重叠拒绝；
      - 失败整体回滚。

    门禁：host 覆盖双范围和重叠拒绝；COM2 单 PIO 路径不回归。

### T-LIO-2 证据驱动的 IRQ backend（R-LIO-3）

    内容：backend 按 `trigger/polarity` 选路由；不支持的组合
          `-ENOTSUP`。

    门禁：host 覆盖两种组合；COM2 不回归。

### T-LIO-3 locator 身份换代（R-LIO-4）

    结论（2026-11-08 维护者确认方向）：locator 认设备，resources 认资源；
    不再用端口范围当设备身份。方案见 `legacy-locator-identity.md`（D-LIO-2）。

    已完成（2026-11-14）：新增 `FIRMWARE_DEVICE` locator（HID + UID +
    uid_declared 位），删除 `LEGACY_IO`，同一次迁移 COM2 的
    production root、ones 的 device_probe/device_claim_probe/publish_probe
    与 Kernel 的 COM2 fixture。kind 2 标为退役、不复用。
    COM2 的 `_UID` 由 ones 的 producer 从真实 DSDT 读出，取值 2。

## 顺序

    T-LIO-0 → T-LIO-1 → T-LIO-2 → T-LIO-3（已完成）

T-LIO-1/T-LIO-2 是 Kernel 内部形状。T-LIO-3 改公共 locator 语义，
已在同一次变更内迁移全部消费者，旧 kind 不复用、不保留兼容层。

## 进展：PS/2 backend 已落地（2026-11-08）

`DEVICE_CLAIM_BACKEND_PS2_KEYBOARD` 已实现：识别两个单字节端口
（0x60/0x64）+ edge IRQ 1 的 publication，prepare 时两段端口各自
建立租约、IRQ 按资源记录的 edge/high 路由，失败整体回滚。

这同时解决了"多 PIO 端到端无处验证"的问题——多 PIO 的形状现在
有一个真实设备 backend 承载，不再需要在 COM2 backend 上造抽象。

## 已知阻塞：backend 选择按设备形状写死

2026-11-08 尝试给多 PIO 形状写 host 端到端测试时发现：

`device_claim_profile_select()` 只认 COM2 的形状——恰好 2 个资源、
PIO + level IRQ、class 为 16550。多 PIO 的 publication 会被判成
`-ENOTSUP`，走不到 `prepare_com2` 里的多 PIO 路径。

这不是 bug，是 backends 表按设备写的：每个 backend 自己判断
"这个 publication 是不是我的设备"。多 PIO 只是资源形状，不是设备类型，
所以多 PIO 的验证必须落在**某个具体设备的 backend** 上（PS/2 键盘），
而不是造一个抽象的"多 PIO backend"。

结论：T-LIO-1 的结构改动（多 PIO 池、端口租约）已经落地并有独立
`pio_lease` host 测试覆盖；但"多 PIO 端到端"要等 PS/2 backend 出现，
不能在 COM2 backend 上验证。

## 不做

- PS/2 驱动、控制器初始化、扫描码解析、按键事件：归 ones `ONS-003-D`。
- 鼠标 packet 解析：ones `ONS-005`。
- 输入 dispatcher 与焦点：ones `ONS-003-E`。
- Scan set 1 / translation 模式支持：没有消费者。
- 热插拔 / 端口重新扫描。
