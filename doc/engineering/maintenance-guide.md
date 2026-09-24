# 单人维护与AI协作指南

本文不是又一份规范，而是"一个维护者 + AI共同开发"时的生存手册。它把通用原则映射到
本仓库的实际文件，让你在忙碌或低谷时也能快速恢复判断。它不新增架构决策，只回答
"怎么维护已经有的东西"。

阅读前提：先读 `doc/README.md` 的权威层次，再读本指南。

---

## 0. 存活定义：每年自问一次

你能证明项目没烂掉，只需两个条件同时成立：

1. 维护者和AI能从源码、契约与证据共同重建核心不变量，维护者能够质疑关键取舍并找到主要实现入口。
2. 有一组 **Gate** 能在改动后证明"这些不变量没有倒退"，且双方都知道Gate没有证明什么。

"慢"不可怕，"烂"才可怕。这两条任意一条失效，就该停下来回到本文第 1 节。

自检方法（每季度 30 分钟）：

- 挑一条不变量（例如 `last-put` 只在 reaper 安全点析构），从源码入口重放它为什么不能锁内析构，并让AI或维护者
  从反例方向质疑。能够定位事实和回答反例才算pass；讲不清时进入学习轨（第5节），不要求先独立掌握整个子系统。
- 改动一个非平凡文件后运行 `./scaffold check repository`。若你的改动会让某个语义
  Gate 失真，那就是你在破坏第 2 条。

---

## 1. 严谨 ≠ 仪式

两者混在一起，就是你"目测压力很大"的来源。分开后，保留项和可瘦身项一目了然。

**严谨（Rigor）**：不变量、引用计数、竞态 suite、语义 Gate。保命，必须留。

**仪式（Ceremony）**：治理税。它防止的是未经理解的改动和共同记忆丢失，不是不变量破坏。
可以按你的节奏删，但不能在没想清楚时删。

### 本仓库的严谨清单（改动时一个都不能丢）

| 不变量 / 机制 | 位置 | 一句话 |
|---|---|---|
| `last-put` 只在 reaper 安全点析构，锁内归零即 panic | `src/kernel/object/kobject.c:96-100` | 引用计数不能破坏 |
| CPU ownership 不变量（ready queue ↔ `running_cpu`） | `include/kernel/sched.h:7-13` | 调度正确性根基 |
| capability 只信内核 entry，不信用户 handle 位 | `include/kernel/capability.h:1-9` | ABI 安全边界 |
| slot 状态机 FREE/OCCUPIED/RESERVED/RETIRED | `include/kernel/capability.h:11-16` | handle 防复用 |
| kobject lifecycle LIVE/CLOSING/DEAD 线性化 | `include/kernel/kobject.h` | 关闭与并发操作 |
| production/integration artifact 隔离 | `tools/scaffold/artifact_validation.py` | 测试不得泄漏进发布产物 |
| LTO 实效、EFI 可复现、ELF/PE 契约 | Scaffold Build validation registry | 构建侧保命项 |
| QEMU 完成/fatal 协议 oracle | `tools/scaffold/integration_oracle.py` | 结果不能靠猜 |

### 本仓库的仪式清单（可瘦身，删前先记录）

- `doc/status/current.md`只保留当前事实、限制和偏差；下一步、历史流水和精确Gate结果分别由TODO、Git和Scaffold拥有。
- exact-hash receipt / milestone 仪式：保底价值是"防误用旧产物"，但可以压缩成
  `./scaffold release milestone` 一个入口 + 一份 JSON，不必维护并行叙述。
- 一部分 check script 里偏"行为规约"的断言：如果它既不能证明不变量，又不能捕获
  AI 的明显错误，就有删的资格。
- 旧`milestone-snapshots/`二进制已从当前tree删除；需要时从Git历史取回。新里程碑只由
  `./scaffold release milestone`生成内容寻址release结果和receipt。

### 判定规则（每次想加/想删 Gate 时都问）

> 这个 Gate 防的是**不变量破坏**，还是**协作过程失控**？

- 答案是"不变量破坏"→ 严谨，保留且必须自动执行。
- 答案是"协作过程失控"→ 仪式，可以精简，但不能裸删到"改了没人知道、没人能接管"。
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

1. 修`doc/status/current_todo.md`当前排序中的存量缺陷，不在本指南镜像具体优先级。
2. 执行`doc/status/current_todo.md`中的Foundation cleanup。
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
2. 能否复用现有Scaffold checker/profile或更窄的单元测试，而不是增加新的复合入口？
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
2. `include/kernel/kobject.h` + `src/kernel/object/kobject.c` — 引用计数与 retire 机制本体。
3. `include/kernel/capability.h` — slot 状态机、generation、escrow。
4. `src/kernel/capability/capability.c` — 分配/查找/derive/destroy 的实际路径。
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

**学习轨**（共同理解不足时走）：

1. 读契约文档（`doc/abi/`、`doc/implementation/`）。
2. 读对应源码。
3. 维护者和AI轮流当提案者与反驳者：一方解释不变量，另一方必须引用代码或反例质疑。
4. 大问题拆成可逆的观察、测试或局部实现探针；尚未理解的公共契约和不可逆机制不落盘，但不要求理解整个系统后才开始学习性工作。

**推进轨**（认知足够时走）：

1. 候选契约、实现反馈和共同理解双向推进（`engineering/document-centered-development.md`）。
2. 实现 + 单项 Gate + focused 验证。
3. 完整 acceptance 出证据。

判据不是谁向谁提问，而是双方能否把判断落到同一组源码、反例和证据。任何一方发现关键前提不清楚，都可以把任务退回学习轨；
推进轨也允许随实现反馈再次分解问题。

---

## 6. 共同论证，不互相架空

维护者拥有项目方向、合并和发布的最终责任，AI承担独立技术判断、深入实现、主动反驳和降低理解成本的责任。
这不是"维护者想、AI写"，也不是"AI设计、维护者签字"。双方都必须能够提出方案、指出错误和要求回到事实；经验差距通过分步解释和
实际代码接触缩小，不能成为一方架空另一方的理由。

协作协议：

- 让AI改代码前，先让它引用要改的当前路径、不变量和现实反例；引用不出来时先调查，不用文档层级猜答案。
- AI认为维护者方向有问题时必须明确反对，并给出最小反例、替代方案和落地步骤；维护者不得把这种反对视为越权。
- 维护者认为AI钻牛角尖、过度设计或偏离项目目标时，应要求缩小到一个可运行纵切；AI不得用更多抽象文档回避。
- 一句话可以启动局部实现，但高风险设计确认必须绑定已经展示的精确语义。维护者暂时不会不等于默认同意，AI经验更强也不等于自动正确。
- 改完后由AI列出可能破坏的既有边界、调试入口和未覆盖范围；维护者通过提问、运行和局部修改逐步接管，不要求一次记住全部细节。
- 大的不会做就拆成读取一个调用链、复现一个反例、增加一个oracle、修改一个纵切。每一步都必须增加共同理解或可观察证据，
  不能只增加文档体积和确认记录。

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
先看 `runner-terminal.txt`（qemu_status/exit_reason）和`serial.log`，判断是guest协议失败还是宿主/固件问题；先用receipt中的精确
rerun argv重放，再一次只改变SMP、CPU、accelerator或诊断选项中的一个变量。

---

## 8. 仪式税处理

需要删除或压缩的仪式直接登记到`doc/status/current_todo.md`，并同时写明替代证据和停止条件。本指南不维护第二份状态账本；
已删除的脚本、artifact和历史缺陷由Git追溯。
