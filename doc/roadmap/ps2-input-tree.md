# PS/2 输入依赖树：第一个键盘事件

状态：`PROPOSED`

父目标：`G-DEV-1`（正文在 `../engineering/requirement-index.md`）。

本树只展开 **PS/2 键盘从固件发现到用户态按键事件** 这一支，承接
`RM-003`（ones 第一个 PCI/输入设备服务）。显示那半已经在
`pci-window-tree.md` 的 T-WIN-7/T-WIN-8 完成，本树不重复。
鼠标（`ONS-005`）、dispatcher 焦点（`ONS-003-E`）、Doom 移植（`ONS-004`）
不在本树内。

## 已核实的硬件事实

QEMU q35 的 DSDT（`/usr/share/seabios/acpi-dsdt.aml`，反汇编后 `\_SB.PCI0.ISA`）：

    Device (KBD)   _HID = PNP0303   _STA = 0x0F
        _CRS: IO(0x60, len 1), IO(0x64, len 1), IRQNoFlags{1}

    Device (MOU)   _HID = PNP0F13   _STA = 0x0F
        _CRS: IRQNoFlags{12}

三条推论，都直接影响机制：

- **键盘的 PIO 是两个不连续的单字节窗口**（0x60 数据端口、0x64 命令/状态端口），
  不是一段连续区间。
- `IRQNoFlags` 是 **edge、active high**，和 COM2 的 level/high 不同。
- 键盘与鼠标共用 0x60/0x64 这条物理通道，鼠标没有自己的 PIO；两者在硬件上
  必须由**同一个 controller owner** 管理，否则谁独占谁就吃掉另一方的字节。

## 当前缺口（全部已核对源码）

1. **一个 claim 只能持有一个 PIO 和一个 IRQ**
   `src/kernel/device/claim_authority.c:328-337` 的 stage 只分配
   `pio_pool`/`irq_pool` 各一个槽；第二个 PIO 资源直接把 `resources_valid`
   置 false → commit 返回 `-ENOTSUP`。PS/2 需要 0x60 与 0x64 两个范围。
2. **`LEGACY_IO` locator 无法表达非连续范围**
   `discovery.c:125-131` 的校验只接受单一 `legacy_base/legacy_length`，且
   identity 由 `(base << 17) | length` 派生。0x60+0x64 用现有 locator 只能
   二选一，或者伪造成 `[0x60, 0x65)` 一段——但那样会把 0x61/0x62/0x63
   （NMI、扬声器、键盘控制器旁路）一并划进 authority，是扩权。
3. **PIO 没有独占仲裁**
   MMIO 走 `physical_resource_registry`（重叠返回 `-EEXIST`/`-EADDRINUSE`），
   PIO 在 publish/claim 全程没有任何区间冲突检查。两个 claim 可以同时
   拿到 0x60，谁先进中断谁先读。
4. **没有 edge-trigger 的 IRQ backend**
   `prepare_com2` 硬编码 level/high；`com2_publication_valid` 只接受
   `IRQ_POLICY_LEVEL_SERVICE`。`IRQ_TRIGGER_EDGE` 常量存在但没有 backend
   消费它。
5. **ones 侧只有 host 解析器**
   `drivers/ps2/src/decode.c` 覆盖 WASD/空格/Enter/Esc/方向键，有
   `test_ps2.py` 八种编译器的 host 测试，但没有控制器、没有 IRQ、没有
   guest 证据。`doc/progress.md` 已两次记录"未找到公开 PS2 资源接线"。

## 需求

### R-PS2-1 controller 是唯一 owner，通道不拆分

    父：G-DEV-1
    状态：PROPOSED
    验收：0x60/0x64 与 IRQ 1 由同一个 claim 持有；第二个 claim 拿同一端口
          返回 `-EEXIST`/`-EPERM`，且不改变已有 claim 的状态。
    约束：C-PS2-1 键盘与鼠标共用通道，任何切分都会让一方丢字节。
    非目标：不做 per-port（kbd/mouse）独立 authority 的假抽象。
    证据：待建。

### R-PS2-2 一个 claim 能持有多个 PIO 范围

    父：G-DEV-1
    状态：PROPOSED
    验收：profile 可请求 2 个 PIO；commit 后两个 cap 都装进 target；
          任一范围越界/重叠仍整体回滚。
    约束：C-PS2-2 回滚必须全有或全无，不留半张表。
    理由：PS/2 用两个不连续端口；这是通用形状，不是 PS/2 特化——
          任何 16550 之外的老设备都可能有两段 PIO。
    证据：待建。

### R-PS2-3 PIO 与 MMIO 一样有物理独占

    父：G-DEV-1
    状态：PROPOSED
    验收：两个 claim 请求重叠 PIO 区间，第二个返回 `-EEXIST`；释放后
          第一个之外的能成功。
    约束：C-PS2-3 仲裁点必须在 Kernel，不能靠 userspace 自律。
    理由：MMIO 已有这套；PIO 缺它是口径不一致，不是新机制。
    证据：待建。

### R-PS2-4 IRQ 的触发/极性由 evidence 决定

    父：G-DEV-1
    状态：PROPOSED
    验收：level/high（COM2）与 edge/high（PS/2）都能 claim；backend
          按资源记录选择，不按设备类型硬编码。
    约束：C-PS2-4 不支持的组合 fail closed，不静默降级。
    证据：待建。

### R-PS2-5 locator 能表达多段 PIO

    父：G-DEV-1
    状态：PROPOSED
    验收：一个 locator 能描述 0x60 与 0x64 两个范围，identity 稳定且不含
          未授权区间；`[0x60,0x65)` 这种"填洞"表示被拒绝。
    约束：C-PS2-5 locator 是 discovery 输入，不是 hardware authority；
          仍需 Kernel 侧复核。
    证据：待建。

### R-PS2-6 按键事件有界、可撤销、不伪造

    父：G-DEV-1
    状态：PROPOSED
    验收：QEMU 中真实按下/释放产生事件；截断/非法序列不产生按键；
          控制器超时不无限循环；claim 吊销后停止投递。
    约束：C-PS2-6 命令回复字节不得进入键盘解析器。
    证据：ones `test_ps2.py` 已有 host 侧解析证据，guest 侧待建。

## 实现切片

### T-PS2-0 红证人：先证明缺口存在

    内容：
      - 用一个 PS/2 形状的 publication（2 个 PIO + edge IRQ）跑 propose/commit；
      - 断言当前返回 `-ENOTSUP`（stage 拒绝第二个 PIO）。

    理由：先红再修。没有这条，R-PS2-2 的改动无法证明"确实解决了什么"。

### T-PS2-1 uACPI 发现 PNP0303

    内容：
      - ones `firmware_discovery` 增加 PNP0303 查询，读 `_CRS`；
      - 输出 2 个 IO 范围 + IRQ + trigger/polarity，断言
        0x60/0x64/IRQ1/edge/high；
      - 不发布、不 claim。

    门禁：guest uACPI 实际读到上述值；读不到就失败，不猜端口。

### T-PS2-2 Kernel 侧多 PIO + 独占仲裁（R-PS2-2/R-PS2-3）

    内容：
      - stage 支持 N 个 PIO，池容量与 profile 上限对齐；
      - PIO 区间进 `physical_resource_registry`（或等价的独占表），
        重叠 `-EEXIST`；
      - 失败整体回滚。

    门禁：host 覆盖 2 PIO、重叠拒绝、单 PIO 回滚；MMIO 现有行为不回归。

### T-PS2-3 edge IRQ backend（R-PS2-4）

    内容：
      - IRQ backend 按 `detail.trigger` 选择 level/edge；
      - PS/2 的 IRQ 1 走 edge/high；
      - 不支持的组合 `-ENOTSUP`。

    门禁：host 覆盖两种组合；COM2 路径不回归。

### T-PS2-4 locator 多段表示（R-PS2-5）

    内容：
      - 扩展 `LEGACY_IO` locator 或新增 kind，使 0x60+0x64 可表达；
      - 拒绝填洞式表示。

    这是**公共 ABI 变化**，需要维护者确认后再动。备选：本切片先用
    `PCI_FUNCTION`-式的"多资源随 publication 一起声明 + Kernel 复核"
    代替新 locator 字段。

### T-PS2-5 ones controller 与 guest 证据

    内容：
      - child 拿到 0x60/0x64/IRQ1 cap；
      - 初始化控制器（关 translation、验证 scan set）、
        读 scancode、送进 `decode.c`；
      - 按键按下/释放写成可观测事件（串口一行或 receipt）。

    门禁：QMP `sendkey` 注入 → guest 观察到对应 code；截断序列不产生
    按键；claim 吊销后无投递。

## 顺序与依赖

    T-PS2-0  红证人
    T-PS2-1  uACPI 发现（独立，可并行）
    T-PS2-2  多 PIO + 独占仲裁        ← 依赖 T-PS2-0 变红
    T-PS2-3  edge IRQ backend
    T-PS2-4  locator 多段             ← 公共 ABI，需确认
    T-PS2-5  ones controller + guest

T-PS2-2/T-PS2-3 是 Kernel 内部形状，风险中等，可不经确认推进。
T-PS2-4 改公共 locator 语义，必须先给候选、等确认。

## 不做

- 鼠标（`ONS-005`）：复用同一 controller，但 packet 解析与按钮语义另立。
- 输入 dispatcher 与焦点（`ONS-003-E`）：事件流先要有一个真实消费者。
- 键盘布局系统：PS/2 与 Doom 都不需要完整布局表。
- Scan set 1 / translation 模式：先只支持 set 2，控制器关闭 translation。
- 热插拔 / 端口重新扫描：没有消费者。

## 对 Doom 的意义

`ONS-004` 的门禁是"构建、资源读取、计时、画面、输入"五项。当前：

    构建/资源读取   未做（ONS-004-B）
    计时            已有 CLOCK_MONOTONIC
    画面            已完成（T-WIN-8，1280x800x32 全屏）
    输入            本树

所以 Doom 可玩 = 本树跑通（输入）+ ONS-004-B（C runtime 与 WAD 加载）
+ ONS-004-C（把两者接起来）。本树是其中唯一涉及硬件 authority 的一段，
也是最容易在微内核结构上翻车的部分——先做它是合理的。
