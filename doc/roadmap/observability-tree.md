# 可观测性依赖树：root 终止证据子树

状态：`PROPOSED`

父目标：`G-OBS-1`（正文在 `../engineering/requirement-index.md`；本文件不重新定义 G）。

本树只展开 `G-OBS-1` 中 **root 启动/终止证据** 这一支。启动 typed records、
kernel ring reader、userspace observability service 不在本树内；它们要另立子树，
不能因为名字都叫“可观测性”就塞进这里。

架构 owner 仍是 `observability.md`（`CONFIRMED`）；具体实现契约仍由
`../implementation/silent-boot-diagnostics.md`、`../gates/logging-diagnostics.md`
和 `../status/current.md` 拥有。本文件只记录需求、约束、假设和依赖，不复制 schema、
字段布局或锁序。

## 当前问题

root 正常退出时，Kernel 只能输出自己拼的 scalar：

    main_state=exited main_source=thread-exit ...
    primary_state=absent ...

root 无法提交自己的最终结论。`SYSCALL_DEBUG_WRITE` 不是替代品：它写的是可覆盖的
kernel ring，不是 root 终止槽位；而且它本身是登记在 `DEV-005` 下、等待删除的临时 seam。
`observability.md` 的 `## Termination Report` 仍是 `PROPOSED`，不能把本节写成已实现。

## 需求树

### G-OBS-1（父目标，摘要）

root 的启动和终止事实可被独立验证；诊断不得变成 ABI 或安全 authority 的判定依据。

### R-OBS-1 root main 终止事实是冻结 scalar

    父：G-OBS-1
    状态：ACTIVE
    验收：QEMU/Scaffold 能收到 zero.dump.root-terminal.experimental 的
          main_source / main_status_state / primary_state / stop_* 字段；
          字段来自 Kernel 冻结的 scalar，不跟随可变对象。
    证据：../implementation/silent-boot-diagnostics.md
          ../status/current.md
    未覆盖：root 自述内容；全部 CPU 冻结证明。

### R-OBS-2 root 能提交一块有界最终报告

    父：G-OBS-1
    状态：PROPOSED
    验收：root 在 main thread 终止转换中写入一个 Kernel 提供的 bounded slot；
          slot 有明确容量和 size 前缀；Scaffold 能在同一 terminal evidence 中
          读到 payload；root 不通过 capability 命名或转交该 slot。
    反例：未写 size、size 超过容量、payload 撕裂、slot 不存在时，
          只能标记为无报告/ERROR/INCOMPLETE，不能补造 PASS。
    证据：待实现；候选见 observability.md 的 Termination Report。
    未覆盖：自由文本的业务含义；报告内容的完整性。

### R-OBS-3 Kernel 只做 transport/envelope，不解释报告

    父：G-OBS-1
    状态：PROPOSED
    验收：Kernel 只校验 size 范围和一次读取；不解析 payload、不根据 payload
          改变 terminal reason、completion 分类或 authority。
    反例：把 payload 文本当作 syscall 结果、PASS/FAIL 或 capability 依据。
    证据：observability.md 的 Owner/披露边界；实现待冻结。

### R-OBS-4 冻结与 stop 覆盖必须独立证明

    父：G-OBS-1
    状态：BLOCKED
    验收：报告读取发生在 root main 终止事实冻结之后；其他 CPU/线程不能再写；
          stop_available / delivery_failed / acknowledgements / coverage 不能由
          main-thread-exit 推导；无法证明冻结或覆盖时按“无报告/INCOMPLETE”处理。
    反例：ACK 数量相等但 started CPU 覆盖未知仍声称 complete。
    证据：../implementation/silent-boot-diagnostics.md 的 stop 事实；
          ../implementation/concurrency.md。
    未覆盖：真机 APIC/CPU 拓扑；QEMU 单拓扑不等于全部环境。

### R-OBS-5 消费者严格拒绝，不回退到文本推断

    父：G-OBS-1
    状态：PROPOSED
    验收：Scaffold/host parser 对缺失、重复、截断、越界、未知 identity 的报告
          给出 ERROR/INCOMPLETE；不得从 debug marker、dump 缺失或自由文本
          反推 semantic PASS/FAIL。
    反例：没有报告时把“没有错误”解释成成功。
    证据：../gates/logging-diagnostics.md；../roadmap/testing.md。
    未覆盖：报告 payload 内部的业务协议；那属于 producer/consumer 自己的 schema。

## 约束

- `C-OBS-1` 不新增 syscall、capability 或可编程报告授权；报告槽位由 Kernel 在
  bootstrap 时创建，root 只能写，不能命名、复制或转交。
- `C-OBS-2` 容量、写入次数和读取次数在 bootstrap 固定；terminal 路径不得分配、
  获取普通 scheduler/log 锁或依赖 userspace service。
- `C-OBS-3` 报告属于诊断 evidence，不是 authority；不得改变 terminal reason、
  completion、PASS/FAIL 或资源 disposition。
- `C-OBS-4` payload 只能由实际初始 root 撰写；不允许 child/service 借用 root 作为
  转发管道，也不得携带需要解析的 handle、用户/内核地址、PID/TID 或没有绑定的 generation。
- `C-OBS-5` 报告 section 与 kernel ring、integration completion 分离；ring 可覆盖，
  completion 有自己的 semantic owner，不能共用一个 verdict。

## 假设与失效条件

- `A-OBS-1` 初始 root 的 main thread 终止是一个可识别的单调线性化点。
  失效：出现多个可终止 root，或 root main 之外还能继续写报告。
- `A-OBS-2` root 能在 Kernel 冻结报告之前完成写入。
  失效：写入和冻结无法排序；此时只能按“无报告”处理，不能等待。
- `A-OBS-3` 单个固定容量足以承载 root 的最终结论。
  失效：结论需要无界/分片增长；应重评需求，而不是扩大为通用日志通道。
- `A-OBS-4` Host 能在不改 ABI verdict 的前提下解析新增 section。
  失效：parser 与 semantic owner 绑定到旧 completion；需拆分 parser owner，
  不能把缺少报告算成 ABI 失败。

## 非目标

- `N-OBS-1` 不是 userspace observability service，不是 attenuated kernel-log-read，
  也不是 `SYSCALL_DEBUG_WRITE` 的替代或前置。
- `N-OBS-2` 不建立通用 logging bus、console registry、动态 publisher 或第二套
  ring 生命周期。
- `N-OBS-3` 不为 child/service 建立终止报告入口；它们的结果必须经 IPC 交给 root。
- `N-OBS-4` 不把报告内容变成 authority、attestation、稳定 ABI 或 PASS/FAIL oracle。
- `N-OBS-5` 本树不展开 runtime kernel ring reader、userspace service、UART/serial
  publishing；这些是未来 runtime ring / observability service 子树的候选范围，当前没有足够消费者，也尚未分配 G ID。

## 依赖

```text
上游：
  root process/thread lifecycle 与 main-exit 冻结点
  terminal owner / stop 覆盖事实
  bootstrap 固定容量与 memory object/映射
  既有 terminal dump schema 与 host parser

下游：
  root report writer
  terminal evidence builder
  Scaffold strict parser / receipt
  未来的 userspace observability（仅链接，不是本树实现）

不依赖：
  userspace observability service
  kernel-log-read capability
  DEBUG_WRITE 退役
```

`DEV-005` 的删除不由本树完成；它需要 runtime ring reader 和 observability service
先有替代消费者。不能因为报告子树存在就删除 DEBUG_WRITE。

`SUPERSEDED`（2026-12-13）：`DEV-005` 已由 `DEV-011` 关闭（`doc/status/current_todo.md`）。替代消费者不是本树的 ring reader，而是 userspace 自有资源授权：ones 直接拿 COM2 PIO 写授权记录日志，Kernel 不再提供日志入口。替代：`doc/status/current_todo.md`。

## 待冻结项

- 报告的精确前缀/容量/提交点：`observability.md` 仍是 `PROPOSED`。
- 冻结协议和 stop coverage 证明：`implementation/concurrency.md` 拥有。
- Host section 名、parser condition 和 receipt identity：`implementation/silent-boot-diagnostics.md`
  与 `gates/logging-diagnostics.md` 拥有。
- T 切片尚未展开；先确认 R/C/A/N，不用实现反向改写需求。

## 与全局索引的关系

本文件是 `G-OBS-1` 的第一棵子树，不新增 G，也不把 `G-OBS-1` 提升为 `CONFIRMED`。
全局索引只登记 `G-OBS-1 -> roadmap/observability-tree.md` 的链接；G 的目标正文仍在
`../engineering/requirement-index.md`。
