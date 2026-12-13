# Root 角色依赖树：production root 是否仍是产品需求

状态：`PROPOSED`

父目标：`G-BOOT-1`（正文在 `../engineering/requirement-index.md`）。

本文只分析当前 `user/init/reference_root.c`（下称 production root）在需求树中的位置，
不重新定义 KARCH-012 的 Root Bundle 契约，也不把某个具体 init 程序写成 Kernel 依赖。

## 结论先行

production root 目前仍有意义，但它的意义正在从“系统 root 的参考实现”收缩为
“Kernel 启动/终结与 device-acceptance 的受控消费者”。

它不应成为长期独立的产品方向，也不应继续吸收 supervisor、registry、COM2、device
manager 等越来越多的业务逻辑。正确做法是：

    A. 现在保留一个最小 production root，冻结功能范围
    B. ones 的 init 角色接管相应职责后，逐步用它替换 production root
    C. 只有 Kernel Root Bundle transport、terminal 和真实 production gates 继续需要它

## 当前事实

- KARCH-012 要求 Kernel 从指定 Root Bundle 启动唯一 root；它不要求某个固定
  `production_init.c`、固定进程名或固定成员集合。
- `production_init.c` 现在是 Zero 的 **外部 roots/userspace component**，不属于 Kernel
  production closure；它通过公开 ABI 工作，不是 Kernel 机制 owner。
- 它承担了比“启动一个 root”更多的职责：registry actor、supervisor、COM2 service
  acceptance、device acceptance、terminal completion 等。
- ones 已经能独立启动，并完成 uACPI namespace、COM2 discovery、PUBLISH 和 claim；
  这些能力与 production root 有重叠。
- `production_init.c` 的具体代码不定义 Kernel authority；Kernel 只验证 root 启动输入、
  初始 capability 和 terminal 事实。
- 2026-11-07：Kernel 已删除静态 COM2 发布；device-acceptance production root 改用
  公开 PUBLISH 提交显式 COM2 candidate，ones 则跑通 uACPI discovery -> PUBLISH ->
  claim -> 0x2f8。

## 需求

### R-ROOT-1 Kernel 能启动一个由 bundle 指定的 root

    父：G-BOOT-1
    状态：ACTIVE
    验收：Root Bundle 有界索引 + root 映像；Kernel 完成映射、bootstrap、初始 authority
          和首次执行提交；不依赖 `production_init.c` 的名称或内容。
    证据：qemu-root-bootstrap；KARCH-012。
    未覆盖：所有真实平台/格式；ones root 的等价 gate。

### R-ROOT-2 root 自己选择并启动后续 component

    父：G-BOOT-1 / G-USER-1
    状态：ACTIVE
    验收：root 只能通过公开 construction/capability/device ABI 创建和授权成员；
          Kernel 不解释 supervisor/registry/device policy。
    证据：production root 的 spawn/supervisor 路径；ones 的 process/device probe。
    未覆盖：ones 成为完整的 init/supervisor。

### R-ROOT-3 production 与 test 共用 Root Bundle transport

    父：G-BOOT-1
    状态：ACTIVE
    验收：同一 Kernel entry 和 Root Bundle envelope 可启动不同 root；不存在
          test-only Kernel 启动入口。
    证据：KARCH-012；root bundle fixtures；ones smoke。
    未覆盖：未来多 root 选择策略（当前不需要）。

### R-ROOT-4 root main thread 终止触发 Kernel terminal

    父：G-BOOT-1 / G-OBS-1
    状态：ACTIVE
    验收：root main thread 退出/终止产生 terminal facts；Kernel 不等待后代、不重启 root；
          root 自述内容不是 authority。
    证据：`zero.dump.root-terminal.experimental`；terminal smoke。
    未覆盖：root 文字报告仍 PROPOSED。

### R-ROOT-5 具体 production root 是可替换的 reference consumer

    父：G-BOOT-1 / G-USER-1
    状态：PROPOSED
    验收：删除或替换 `production_init.c` 不应改变 Kernel API、Root Bundle envelope、
          terminal 语义或 device authority；只允许相应 production gates 迁移到新的
          root 或明确标记未覆盖。
    反例：为了保留 production root，把 test policy、device profile 或 component
          选择逻辑重新塞回 Kernel。
    未覆盖：迁移完成后的 gate identity。

### R-ROOT-6 zero 仓内 userspace 只保留 ABI 证人与功能性测试

    父：G-USER-1 / G-BOOT-1
    状态：PROPOSED
    验收：`user/` 下每个目录都能回答“它证明哪条内核契约”；答不出的进 `user/integration/` 或迁往 ones。
          每个目录必须在 `tools/scaffold/checkers.py` 的 `USERSPACE_SCOPE` 登记角色，未登记时
          `check repository` 直接红（`check-userspace-scope`）。
    反例：为“跑起来好看”“先方便”在 `user/` 新增产品化组件；同一职责在 zero 与 ones 各有一份实现
          并长期并存（例如 subprocess 装载：zero 的 `user/service/core/spawn.c` 与 ones 的
          `elf_loader.c` + allocator）。
    证据：`check-userspace-scope`（含两条反例单测：未登记目录、登记了不存在的目录）。
    未覆盖：逐个文件的“证明哪条契约”仍需人读，checker 只保证目录级登记不漂移。

## 约束

- `C-ROOT-1` 不把 `production_init.c` 的成员、路径、名称或 supervisor 策略写进
  Kernel closure 或 ABI。
- `C-ROOT-2` production root 与 test root 共用机制，但不共用 authority、member
  选择或 semantic result。
- `C-ROOT-3` 不新增 test-only Kernel 启动入口、`test_mode` 或 embedded fallback。
- `C-ROOT-4` Root 退出是 terminal，不是“系统还要继续运行”的故障；不自动重启。
- `C-ROOT-5` `user/` 按三档收口：**ABI 证人**（`init`、`root_template`、`runtime`）、
  **功能性测试**（`integration`）、**冻结的策略实例**（`service` 只修 bug，新需求进 ones）。
  判据三条：① 每个文件能指出它证明的内核契约；② 同一职责只允许一个 owner，zero 与 ones
  各一份即视为 bug，登记后要么迁走要么删；③ 新增目录必须先登记角色，否则 `check repository` 红。
  文档只解释理由，可执行判据在 `tools/scaffold/checkers.py:USERSPACE_SCOPE`。
- `C-ROOT-6` Kernel 闭包不认识任何用户态协议：`<service/...>` 只允许 userspace 实现
  （`user/**`）、它自己的头（`include/service/**`）和驱动它们的测试 owner（`integration`）
  包含。Kernel TU 一旦包含它就说明内核认识了某个用户态协议，也就是 ones 与内核开始耦合。
  判据在 `check-production-includes`（`service header outside userspace/test owner`），
  反例单测在 `tests/test_checkers.py:ServiceHeaderOwnershipTests`。
  这一条只覆盖**路径级**耦合；常量抄写、字符串、为某个用户态特设的 syscall 不在它的射程内，
  那些靠 syscall/ABI 评审与人来判断——故意耦合不是能靠扫描器拦住的类别。

## 假设与失效条件

- `A-ROOT-1` production root 目前仍是 Zero-owned production/acceptance gate 的
  真实消费者。失效：对应 gate 已由 ones 或另一个 root 等价覆盖。
- `A-ROOT-2` ones 目前还没有完整替代 production root 的 supervisor/registry/
  device acceptance 能力。失效：ones 能运行同一组 production gates。
- `A-ROOT-3` production root 的 COM2/registry 逻辑是 acceptance/reference policy，
  不是 Kernel 必需机制。失效：出现无法由 ones 的 init 角色解释的 Kernel 需求。

## 非目标

- `N-ROOT-1` 不把 production root 变成新的 Kernel 内部模块或 ring 0 组件。
- `N-ROOT-2` 不为保留 production root 而阻止 ones 接管 root 职责。
- `N-ROOT-3` 不在本树决定具体 init/service 拆分；那属于 G-USER-1。
- `N-ROOT-4` 不把 production root 当前的 COM2 静态候选当成 Kernel authority 或
  长期 firmware discovery 方案。

## 方向

推荐分阶段：

1. **现在**：保留 production root，但只作为最小 reference/acceptance root；
   冻结新增业务功能。COM2 由 root 通过公开 `PUBLISH` 提交，Kernel 不再静态发布。
2. **迁移**：把可复用的 supervisor/registry/device 逻辑迁入 ones；
   为等价的 production gates 建立新的 root owner。
3. **收口**：当 ones 的 init 角色能覆盖 Root Bundle 启动、terminal、device
   acceptance 和必要 smoke 后，删除或降级 production root；Kernel 只保留 Root Bundle
   transport 与 root 启动契约。

何时提前删除 production root 都不应仅因为“代码很长”或“ones 已经能启动”；
必须有一个等价 gate/owner 接手，否则会把未覆盖的 production 路径误写成已完成。

## 依赖与证据

```text
G-BOOT-1 -> R-ROOT-1..4
G-USER-1 -> R-ROOT-2 / R-ROOT-5 / R-ROOT-6
G-OBS-1  -> R-ROOT-4
G-DEV-1  -> device acceptance (消费，不是 root 需求)

当前证据：
  qemu-root-bootstrap
  production-device-acceptance build
  ones device-claim（PUBLISH -> claim -> 0x2f8 字节）
  zero.dump.root-terminal.experimental

未覆盖：
  production root 删除后的 gate 等价性
  ones 完整替代 supervisor/registry/device acceptance
```

## 与全局索引的关系

本树是 `G-BOOT-1` 的 root 角色子支，不新增 G，也不把具体 `production_init.c`
提升为 Kernel 需求。`G-USER-1` 仍拥有 ones 的组件和系统管理器范围。
