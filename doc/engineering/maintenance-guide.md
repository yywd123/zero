# 单人维护指南

本文不是又一份规范，而是"只有一个维护者 + AI 副驾"时的生存手册。它把通用原则映射到
本仓库的实际文件，让你在忙碌或低谷时也能快速恢复判断。它不新增架构决策，只回答
"怎么维护已经有的东西"。

阅读前提：先读 `doc/README.md` 的权威层次，再读本指南。

---

## 0. 存活定义：每年自问一次

你能证明项目没烂掉，只需两个条件同时成立：

1. 你能**独立讲清**核心不变量为什么成立（不看源码、不看 AI 也能重述）。
2. 有一组 **Gate** 能在你改动后证明"这些不变量没有倒退"。

"慢"不可怕，"烂"才可怕。这两条任意一条失效，就该停下来回到本文第 1 节。

自检方法（每季度 30 分钟）：

- 挑一条不变量（例如 `last-put` 只在 reaper 安全点析构），关掉文档，向自己复述它
  为什么不能锁内析构。能讲清，pass；讲不清，进入学习轨（第 5 节）。
- 改动一个非平凡文件后运行 `./scaffold check repository`。若你的改动会让某个语义
  Gate 失真，那就是你在破坏第 2 条。

---

## 1. 严谨 ≠ 仪式

两者混在一起，就是你"目测压力很大"的来源。分开后，保留项和可瘦身项一目了然。

**严谨（Rigor）**：不变量、引用计数、竞态 suite、语义 Gate。保命，必须留。

**仪式（Ceremony）**：治理税。它防止的是"AI 乱写"和"自己失忆"，不是不变量破坏。
可以按你的节奏删，但不能在没想清楚时删。

### 本仓库的严谨清单（改动时一个都不能丢）

| 不变量 / 机制 | 位置 | 一句话 |
|---|---|---|
| `last-put` 只在 reaper 安全点析构，锁内归零即 panic | `src/kernel/kobject.c:96-100` | 引用计数不能破坏 |
| CPU ownership 不变量（ready queue ↔ `running_cpu`） | `include/kernel/sched.h:7-13` | 调度正确性根基 |
| capability 只信内核 entry，不信用户 handle 位 | `include/kernel/capability.h:1-9` | ABI 安全边界 |
| slot 状态机 FREE/OCCUPIED/RESERVED/RETIRED | `include/kernel/capability.h:11-16` | handle 防复用 |
| kobject lifecycle LIVE/CLOSING/DEAD 线性化 | `include/kernel/kobject.h` | 关闭与并发操作 |
| production/integration artifact 隔离 | `check-release-artifacts`、`check-kernel-service-isolation` | 测试不得泄漏进发布产物 |
| LTO 实效、EFI 可复现、ELF/PE 契约 | `check-lto`、`check-efi-reproducible` | 构建侧保命项 |
| QEMU 完成/fatal 协议 oracle | `tools/scaffold/integration_oracle.py` | 结果不能靠猜 |

### 本仓库的仪式清单（可瘦身，删前先记录）

- `doc/status/current.md` 这种超长状态文档（真实值：当前事实入口；仪式值：被当成
  唯一真相后，任何遗漏都会制造恐慌）。
- exact-hash receipt / milestone 仪式：保底价值是"防误用旧产物"，但可以压缩成
  `./scaffold release milestone` 一个入口 + 一份 JSON，不必维护并行叙述。
- 一部分 check script 里偏"行为规约"的断言：如果它既不能证明不变量，又不能捕获
  AI 的明显错误，就有删的资格。
- `milestone-snapshots/` 历史快照：不再重新生成，只作为历史证据保留。

### 判定规则（每次想加/想删 Gate 时都问）

> 这个 Gate 防的是**不变量破坏**，还是**AI 乱写**？

- 答案是"不变量破坏"→ 严谨，保留且必须自动执行。
- 答案是"AI 乱写"→ 仪式，可以精简，但不能裸删到"改了没人知道"。
- 两者都不是 → 直接删。

---

## 2. 穷的时候冻结表面

这个项目 pre-production、无外部兼容承诺——你有资格冻结，这是商业项目给不了的奢侈。
冻结意味着：

- 不建新子系统。
- 不动 ABI（`abi/` 下的 experimental epoch 1 保持冻结，见 `abi/lifecycle.md`）。
- 不扩 Gate 数量。
- 不追新技术。

冻结期只做三件事：

1. 修存量缺陷（当前头号：SMP8 8-vCPU 早期启动三错误复位，见 `doc/status/current_todo.md`）。
2. foundation cleanup（`doc/status/current_todo.md` 的 "Foundation cleanup" 一节）。
3. 跑 Gate 保证据。

判断"能不能动"的边界：只改**实现**不改**契约**。任何会触碰 `abi/`、公共 header、
`scaffold.toml` profile 语义、或 Gate 判定逻辑的改动，都默认不做，除非你写下理由。

### 微内核cleanup判定

Zero的长期边界是微内核，不以ring 0代码量小作为保留抽象的理由。发现内核registry、
callback backend、多态device interface或动态lifecycle时，先问它是否由内核安全职责和
真实消费者共同要求：

- 只服务假想后端或测试自身的抽象，删除。
- 属于设备策略、日志发布、console/terminal或service lifecycle的职责，迁到ring 3。
- 属于架构入口、硬件隔离、fatal terminal path等不可下放机制，保留最小固定接口，不扩展
  成通用子系统。

当前代表性cleanup是删除kernel console：正常`printk`只写diagnostic ring，用户态服务负责
发布；正常运行期间kernel不初始化、不访问COM1。COM1只在不可恢复终态由唯一fatal owner停止其他CPU后，
在panic/fatal路径中重新初始化并接管，执行最小dump。

---

## 3. 让 Gate 管语义，别管仪式

"防不变量破坏"的 Gate 必须留在 CI / 本地入口里，且保持**自动化**。手工核对不算
Gate——你在低谷时会跳过它。

加新 Gate 前过三问：

1. 它防的是哪条**已有**不变量？（没有就说明你在为还不存在的东西建仪式。）
2. 有没有更便宜的方式（单项 `make check-*` 而不是新复合入口）？
3. 半年后我不看文档还能解释它为什么存在吗？

当前格局是：Make 服务日常开发，只做基本编译/链接/打包、简单构建变体、简单运行和手动调试；
Scaffold 是自动测试框架，负责自动测试编排、判断、证据和归档。
往任何一边塞不属于它的职责，都会让"删什么"变模糊。

---

## 4. 一次只啃一个纵切：ownership/capability 是王冠

整个项目里你认知差最大、回报也最大的纵切是 **ownership / capability**。吃透它，
其余（device、waitset、IPC、spawn）都是它的衍生品。

学习材料（按顺序）：

1. `doc/learning/capability-and-kobject.md` — 概念层。
2. `include/kernel/kobject.h` + `src/kernel/kobject.c` — 引用计数与 retire 机制本体。
3. `include/kernel/capability.h` — slot 状态机、generation、escrow。
4. `src/kernel/capability.c` — 分配/查找/derive/destroy 的实际路径。
5. `doc/implementation/concurrency.md` — 锁序与发布不变量。
6. `src/kernel/endpoint/endpoint.c` — 看一个真实消费者怎么用 escrow 做 send/receive。

"吃透"的判据不是"读懂了"，而是能**脑内重放**：

> 为什么这里 last-put 不能锁内析构？
> （答案要点：析构可能触发 wake/回写，而 ranked lock 上下文里再拿锁会死锁；且
> 析构的副作用不能被半途中断，所以必须推迟到无锁的 reaper 安全点统一执行。）

把这条和 `CPU ownership`、`slot generation 防复用`三条串起来，你就掌握了王冠。

---

## 5. 双轨纪律：学习轨 vs 推进轨

两轨别混。混了的结果是：改着改着发现自己不懂自己在改什么，然后变成"乱搞"。

**学习轨**（认知不足时走）：

1. 读契约文档（`doc/abi/`、`doc/implementation/`）。
2. 读对应源码。
3. 让 AI 当**考官**：你复述不变量，让 AI 找漏洞并引用代码反驳。
4. 直到能脑内重放（见第 4 节）为止，不写任何新代码。

**推进轨**（认知足够时走）：

1. 文档先行（`engineering/document-centered-development.md`）。
2. 实现 + 单项 Gate + focused 验证。
3. 完整 acceptance 出证据。

判据：当你需要问 AI "这段代码为什么这样写"时，你在学习轨；当 AI 反过来问你
"你确定不变量还成立吗"时，你才在推进轨。

---

## 6. AI 只当副驾

不变量必须由你持有。AI 永远是**提案者 + 反驳者**，你是**论证者**。否则它搭的下一套
机制，又会变成你新的认知空洞。

协作协议：

- 让 AI 改代码前，先让它**引用**它要改的不变量和对应代码位置；引用不出来就是它不懂。
- 改完让 AI 反向列举它**可能破坏**的现有不变量，你来验证它没漏。
- 关键判断（"这能否删"、"这算不算冻结外"）永远由你下，AI 只给证据。
- 每次 AI 引入新概念/新机制，你至少要能独立讲清它为什么必要——讲不清就降级为
  学习轨。

---

## 7. 单人工作流速查

| 周期 | 动作 |
|---|---|
| 每次改动 | `./scaffold check repository` + 相关单项 Gate + `git diff --check` |
| 每次动并发/引用计数 | focused 重放（如 `./scaffold debug <profile> -P reuse`），对比页数/计数基线 |
| 每次动 ABI/公共 header | 先写 `abi/` 契约，冻结期内默认拒绝 |
| 每周 | 更新 `doc/status/current_todo.md`，删除已完成的条目 |
| 每季度 | 第 0 节自检 |
| 感觉失控时 | 回到冻结纪律：只做存量缺陷 + cleanup + Gate 证据，不碰新东西 |

失败现场的处置：QEMU 失败会保留在 `output/scaffold-runs/<run-id>/`，不要急着删，
先看 `runner-terminal.txt`（qemu_status/exit_reason）和 `serial.log`，判断是
guest 协议失败还是宿主/固件问题（参考 SMP8 的排查路径：先用同一 ESP 手工跑 QEMU，
再换 `-smp`、`-cpu`、`-d int` 隔离变量）。

---

## 8. 仪式税账本（随手记，定期清）

把你想删的仪式、删它的理由、删后的替代证据写在这里。每季度清理一次，已经删的
打勾，犹豫的注明"留着，因为 X"。

| 项目 | 状态 | 理由 / 保留原因 |
|---|---|---|
| `doc/status/current.md` 超长叙述 | 待瘦身 | 入口有价值，叙述冗余 |
| exact-hash receipt 仪式 | 已压缩 | 只剩 `scaffold release milestone` 一个入口 |
| `milestone-snapshots/` 历史快照 | 冻结 | 历史证据，不再生成 |
| SMP8 存量缺陷 | 待修复 | 阻塞 clean milestone，非迁移问题 |
