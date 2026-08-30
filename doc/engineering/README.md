# 工程规范入口

本目录集中跨子系统通用的开发规范。子系统自己的状态机、锁和实现不变量放在
`../implementation/`，长期架构决策放在 `../roadmap/`。

## 通用规范

- `review-standard.md`：代码结构、接口归属、命名、返回值、字符串、ownership、生命周期、锁、
  原子发布、内存、硬件、文档和验证的统一审查标准。
- `phase-workflow.md`：从前置 Gate、架构讨论、ABI 文档、公共 header、实现到 milestone 的推进顺序。
- `document-centered-development.md`：文档作为可审查契约、实现与文档双向同步，以及从文档追踪到代码和验证证据的方法。
- `build-test-framework.md`：先提供Make、`decode-dump`、单profile和matrix的快速入门，再说明Scaffold事务、失败现场和演进边界。
- `workspace-preparation.md`：已确认的`SCAFFOLD-PREP-001`工作区输入取得契约。
- `workspace-preparation-revision.md`：已确认的`SCAFFOLD-PREP-002`资源、consumer binding和Build输出隔离修订。
- `workspace-preparation-simplification.md`：已确认、实现并进入当前`HEAD`祖先提交的`SCAFFOLD-PREP-003`可信边界简化修订。
- `scaffold-tool-environment.md`：Semantic Python/LLVM环境的manual provisioning、Repository Check零影响及未来Prepare准入边界候选。
- `static-semantic-analysis.md`：将字符串source Gate迁移到AST、类型、调用关系和普通编译空展开annotation macro分析的
  `PROPOSED`路线，以及Zero semantic tool、LSP、外部Linux checker研究和Coccinelle的职责边界。
- `license-migration.md`：`PROPOSED`许可证边界的provenance/重许可授权审计、原子切换、第三方保留和验证事务；仅推进顺序已确认。
- `kvm-pre-hardware-debugging.md`：TCG/KVM/真机证据边界、KVM trace、三重错误、AP启动和预实机调试方法。
- `maintenance-guide.md`：单人维护的存活手册——严谨/仪式分离、冻结纪律、双轨学习、核心纵切与 AI 副驾协议。
- `integration-test-authoring.md`：integration 测试的模块文件、suite/profile、backend、fixture、故障注入和
  资源闭合模板。
- `device-subsystem-boundaries.md`：Active Experimental Device 的通用机制、具体profile、publication、
  bootstrap、test backend和目录归属边界。

## 命名与术语

文档叙述中英文专有名词与中文解释的取舍统一为"中文叙事、英文锚点、命名原样"：

1. **叙事以中文为主**，负责讲清"是什么、为什么"。
2. **专有名词首次出现给英文锚点**：`capability（能力）`，英文原词在前，与
   `doc/learning/glossary.md` 的格式一致；同一文档内后续可只用中文或继续用英文，保持一致即可。
   英文锚点防止翻译漂移——多个文档各自把同一术语译成不同中文后，`grep` 该术语就断了。
3. **实现命名永远原样并加 code font**：`kobject_put`、`running_cpu`、`KOBJECT_LIVE` 不翻译、
   不省略 code font。这是文档与源码、commit、panic 文案相互追踪的唯一锚。
4. **不建立每文档的局部术语对照表**（会产生第二权威源）；唯一权威是
   `doc/learning/glossary.md`，其末尾的"实现命名速查"提供命名→概念的反向对照。文档首次
   使用术语时链接到 glossary 即可。

新增文档或改写既有文档时按此规则处理；不必一次性全量回改存量文档，随改动逐步对齐。

修改Device或integration source layout时应运行`./scaffold check repository`。其中
`check-device-boundaries`和`check-integration-layout`分别约束具体设备策略不得泄漏到generic core，以及
architecture integration代码不得重新进入生产kernel目录。

新增代码规范时，优先加入 `review-standard.md` 的对应章节，不另建宽泛的 `style.md`、`rules.md` 或
`best-practices.md`。只有内容拥有独立适用范围、责任人和验证方法时才拆分新文件。
