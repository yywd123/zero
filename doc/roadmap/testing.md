# 测试、故障注入与自动验收

状态：`CONFIRMED`

本文只定义长期测试职责、证据原则、反例要求和阶段退出约束。Runner与authoring机制由
`doc/engineering/build-test-framework.md`和`doc/engineering/integration-test-authoring.md`拥有，Gate拥有验证入口语义。`scaffold.toml`拥有
Scaffold transaction profile声明；guest profile/suite membership最终必须来自一个typed target catalog owner。当前C/Python多处镜像偏差见
`doc/status/current.md`，object路径、oracle field、timeout实现、完成度和限制也只在status登记。历史输入见`doc/archive/testing-roadmap-migration.md`。

## 自动终止与有界运行

- 正常完成、受控失败和panic必须由target通过backend-neutral completion contract形成typed terminal result；test case和suite不得直接依赖
  QEMU I/O port、QMP或host process细节。
- 每个可能阻塞的关键等待必须有absolute deadline和可诊断wait reason。Host watchdog只是有界run owner的最后兜底，不能把guest hang误报为
  semantic FAIL或PASS。
- Global guest watchdog仅在真实失效窗口无法由局部deadline覆盖时引入；不得用于掩盖缺失的局部deadline、lock-order或progress proof。
- Completion transport、diagnostic transport和semantic oracle是独立职责；日志marker、未见错误或QEMU退出本身不能证明被测事务成功。

## Artifact与构建隔离

- Production kernel、architecture production、kernel integration、architecture integration和userspace guest使用互斥正向source group；
  production artifact不得携带test symbol、payload、registration、relocation或injection branch。
- Seed、iterations、named injection selection及focused suite属于runtime input，不应无限扩展kernel build variant。每个result必须绑定exact kernel、
  guest payload、runtime manifest和backend identity。
- Host-only adapter只替换host无法执行的最小底层设施，并复用production transaction、state machine、refcount、lock order和teardown算法。
- Integration case必须执行真实production transaction、entry或跨CPU路径；host只验证完成协议、预算、artifact identity和typed result。

### Root Bundle测试边界

状态：`CONFIRMED`

本节测试机制用于验证KARCH-012的Kernel closure隔离、指定bundle的root安全启动以及authority/identity分离高层边界；
具体matrix、attempt schema、parser、oracle、Result和ArtifactSet绑定由本文及对应engineering/Gate契约拥有，不由KARCH-012冻结格式。

- Production与userspace test共用Root Bundle format、transport与root启动路径。Kernel不要求首验证器、包认证或专用签发链，
  只启动索引描述的root；其余内容由root处理，不枚举或盲目启动member。
- Test dispatcher、fixture和被测外部component只作为integration-mode Root Bundle member，不得embedded进Kernel或通过运行时`test_mode`、
  weak replacement、callback registry替换production算法。
- Kernel production closure不仅不得包含test代码，也不得依赖Root Bundle/test内容来选择TU、generated input、configuration、tool/environment、
  link order或Kernel artifact identity。Result绑定typed Kernel build record、Root Bundle Manifest/bundle、mode applicability source/runtime fact和
  最终System ArtifactSet。
- Root启动拒绝反例覆盖索引缺失/截断、算术溢出、越界source、source替换、非法保护、entry、页级重叠、保留区间冲突、
  容量不足与初始authority扩大。失败不能发布可运行root，也不能回退embedded映像。
- 同一Kernel必须运行布局不同的合法root；修改root、production member、acceptance member须保持Kernel closure与字节不变。
- Root初始main thread终止必须进入唯一全局terminal；非main线程单独退出不能触发。显式process退出、异常退出及存在活跃后代的情况
  均须覆盖；停止CPU不得被当作DMA/effect回收证明。
- Kernel只提交退出事实与有界报告，不把退出码或自述解释成业务PASS。报告缺失/损坏、输出失败与并发writer必须有反例；
  精确格式及提交协议待首个真实root退出实验确定，不在本节预建。
- 后续程序使用普通public ABI，按各自capability、construction、mapping与effect契约测试，不恢复旧authorization issuance/retry协议。
- Host timeout不证明guest未提交或effect已回收；未知结果不得补造PASS或盲目重放。
- Userspace Kernel ABI case只调用public ABI并消费public typed result；Kernel internal dump、private symbol/source line、stack、layout和内部日志
  只用于诊断，不能成为ABI oracle。Typed completion与dump即使共用terminal transport或基础词法也必须分离schema owner、semantic-result
  owner、parser condition和verdict；共享transport仍只有一个terminal owner。
- 同一ABI identity的预期不得按Debug/Release或其他Kernel构建类型分叉。Result记录exact variant用于复现；构建差异只能影响启动时来源明确、
  权限有界的diagnostic profile已允许的optional诊断是否可用、完整或可符号化，不得扩大披露authority或改变ABI PASS/FAIL。

### Root main-thread最小切片红证人候选

状态：`PROPOSED; MAINTAINER CONFIRMATION REQUIRED BEFORE IMPLEMENTATION`

以下是实现前必须先建立的红证人计划，不是已有Gate或已测结果；本轮仅文档准备，全部未运行。
机制owner为`../implementation/concurrency.md`的root终态候选，事实schema owner为
`../implementation/silent-boot-diagnostics.md`的root schema候选。Fixture须复用真实production转换，不能平行模拟代替。

| 必须先红的反例 | 替换后最低判据 |
|---|---|
| main直接THREAD_EXIT，root另一线程及已发布child仍活 | actual main EXITED产生一次中性终态；status不适用；不等待child/reap，不声称DMA回收 |
| 非main单独退出而main继续 | 不claim main latch、不产生root terminal；不能把非main的退出当验收完成 |
| start pre-commit失败/回滚；远端在start返回前退出 | 失败disarm无root终态；成功绑定在首次READY已生效，不漏早退 |
| CPU A非main先process exit winner，CPU B main EXITED；重复terminate重入 | B仍提交唯一main待办，process primary与main trigger各自正确；无completion node双挂、锁内stop或递归取锁 |
| 篡改reason/status、bare THREAD_EXIT伪零status、旧acceptance字面量或未知schema | host拒绝；profile只判退出匹配，不推业务ready/authority/PASS |
| sink busy/预算耗尽或required报告/信封缺失 | guest仍有界停止；consumer ERROR/INCOMPLETE，不能从退出或无failure补PASS |
| claim后解锁恢复IF，嵌套IRQ/wake或callback仍持reader/settle ownership | 本入口明确持锁按LIFO释放且全程IF=0，立即noreturn terminal；不返回外层解锁/settle、不传播scope/token；唯一claim，无yield/completion/普通cleanup，terminal不取普通锁 |
| actual main EXITED走wait completion/accounting/INERT walk/put；THREAD_EXIT与terminate/fault竞争 | 专用短路在这些普通工作前分流；同sched_lock冻结输入与唯一claim，显式reason/status适用性；primary缺失真实absent，不合成LAST_THREAD或零status |
| 非main栈claim main终态；stop不足且其他CPU继续清理 | 不借读main stack/thread指针；claimant栈由现running/current/previous/next quiescent保护；对象binding refs独立记账，不要求新增stackref或声称全部债务永久保留 |
| AS reservation失败、内部未知来源或process-dying触发main EXITED | 明确实际reason/status为unknown或not-applicable，不猜fault、正常返回或成功；同锁仲裁且不覆盖首个有效输入 |
| root envelope夹带image_base、capture/stack/ring/secondary私有字段；原始输入完全无ring | 默认披露拒绝越权附加字段；无ring独立解析事实，本片root不接收附加ring，其他kind/internal test原契约不变 |
| guest nonce/build unknown与host attempt/artifact binding混用；source/artifact/receipt精确快照错配 | 不伪称guest nonce/build；unknown只支持声明范围内事实；需要guest incarnation/exact build的profile为ERROR；不支持的schema或错配的host内容identity拒绝对应声明 |
| stop unavailable、delivery failed、ACK不足、0==0或started CPU coverage未知 | availability/delivery/ACK/coverage分别required；unknown coverage ERROR、已知不足INCOMPLETE；不得声称全机冻结/完整PASS，有界退出 |
| started CPU coverage 的证明强度 | `proven` 只覆盖"我们尝试启动的集合"（启动循环跑完 + 每个非BSP CPU 已 READY 或显式跳过），并带 `started`/`skipped_unusable` 计数；不主张硬件全集。循环中途 panic 仍为 `unknown` |

先用production seam的host反例验证latch/冻结scalar与parser拒绝，再在隔离target真实scheduler路径验证危险窗口。
最小后续矩阵为GCC/Clang × Debug/Release的host/focused构建；focused QEMU分别singleCPU与SMP（至少双CPU），
覆盖main non-last、bare THREAD_EXIT、process exit/terminate及user fault，不以process winner替代actual main EXITED。
新增红例：传播期间remote构造/安装/AS reservation仍允许，不因本片引入admission拒绝；other fatal先占owner时不产生第二信封，缺root报告非业务FAIL/PASS。
Stop unavailable/delivery failure/少ACK/coverage unknown/incomplete沿`src/integration/hooks.c`、`include/integration/hooks.h`与
`src/integration/tests/common_arch.c`既有integration-only注入/entry边界建立negative证人，复用真实stop预算，
无runtime test_mode、weak替换、可变callback或production注入分支。无法在该合法边界演练的项保持未覆盖，不伪造QEMU结果。
Host证明不了CPU停止或跨CPU执行顺序；target也不证明真机、DMA、effect回收或关机。精确命令/profile留待确认后的测试接线，
不重跑已拒绝的正常root归档，不将现有R5b ready/layout证据转称本片终态验证。

## 测试层级

- Static/repository checks验证source boundary、layout、generator ownership、public header和artifact exclusion，不替代semantic or runtime proof。
- Host unit tests验证纯算法、有界parser、state machine、failure transaction和反例；不能用平行host实现替代production core。
- Target integration验证真实entry、scheduler、IPC、capability、paging、interrupt、device与cross-CPU path。
- Production smoke验证shipping artifact不含test authority，并在受控环境达到typed ready/deny-all/terminal condition。
- Hardware evidence只证明记录的machine、firmware、topology和artifact；QEMU、KVM、TCG、simulator、hosted和真机不得互相替代。

## 必测不变量

- 每个状态改变型transaction覆盖prepare前、reservation后、首次publication前及commit后的失败窗口；pre-commit失败零effect，commit后失败进入
  明确terminal、quarantine、reconcile或fail-stop。
- 生命周期覆盖create、publish/install、lookup/use、close/revoke、exit、last-reference和release；每个terminal result唯一且可查询。
- 并发覆盖lost wake、timeout/cancel/close、owner death、ABA/generation reuse、publication visibility、IPI/TLB ACK和bounded progress。
- Capability覆盖wrong type、rights forgery、stale handle、derive/revoke race、quota exhaustion和partial transfer rollback。
- Hardware effect覆盖enable-last、disable/readback、source quiesce、DMA/IOTLB completion、fault generation、resource retention和reissue前证明。
- Parser与wire覆盖size/count overflow、unknown/duplicate field、noncanonical encoding、truncation、mutation及required unknown classification。

## Evidence Owner

- 每次结果必须记录resolved catalog/profile、variant、compiler/tool identity、backend、topology、seed、artifact set、repository identity、budget和
  terminal classification；精确schema由Build/Check/Debug/Release contract拥有。
- `PASS`只证明该result声明的环境和范围；`SKIP`、`PARTIAL_PASS`、`INCOMPLETE`、未运行或旧dirty-tree result不得写成完整PASS。
- Required evidence缺失、identity不一致、tool failure或预算耗尽必须按typed contract形成FAIL/ERROR/TIMEOUT，不得静默降级。
- 完整milestone receipt只来自同一clean committed HEAD上的完整ReleaseTransaction；focused `--only`或dirty candidate最多产生
  `PARTIAL_PASS`且不得生成receipt。
- `scaffold.toml`拥有Scaffold transaction profile声明；guest profile/suite membership必须收敛到一个typed target catalog owner，并由受控
  generator或严格adapter产生C/Python consumer view。Result/receipt与`doc/status/current.md`只记录resolved identity、观测、限制和偏差。

## Machine Evidence

- Backend和guest各输出versioned machine-evidence record，至少标识backend kind、host/runner、firmware、machine/topology、CPU/APIC、memory、
  PCI/IOMMU、kernel build/artifact及unsupported/unknown原因。
- Machine evidence是可追溯观测，不是security identity、remote attestation或hardware compatibility承诺。
- Promotion到真机支持前必须覆盖不同firmware、APIC/IOAPIC/ISO、IOMMU group/fault、device reset/quiesce及真实异常；软件模型证据不能替代。

## Evidence与Verdict边界

- Evidence中的driver/service generation必须使用typed issuer identity；legacy composite字段不得与logical service、Deployment、Process/Provider、
  READY、Publication、Session或Registry namespace incarnation混比较。
- Guest PASS只来自host已完整接收、绑定attempt并验证的typed completion。QMP/GDB、partial dump、日志marker和“未见失败”只能产生
  FAIL/INCOMPLETE/ERROR。
- Receipt分别绑定guest evidence、host action、transport、parser identity/version和verdict。Required unknown/missing必须降级整体结果；
  optional unknown只限制对应附加声明。
- Debug grant/delegate/renew/revoke、attach/detach、audit exhaustion、descendant invalidation、overlay conflict和safe-detach quarantine必须覆盖
  lost reply、owner death、revoke race及唯一settlement root。

## Consumer与Verdict Owner

状态：`PROPOSED; MAINTAINER CONFIRMATION REQUIRED BEFORE IMPLEMENTATION`

正式test的consumer共享同一个entry分叉：`main.c`的`QEMU_INTEGRATION_TEST`分支选择integration runner或production bootstrap。
非正式消费者（开发期夹具）不属于该契约：它只允许人读，不产生可被Gate接受的结果。

| Consumer | 入口 | Verdict producer | Primary evidence |
|---|---|---|---|
| Production root | Kernel bootstrap固定启动描述 | Kernel，代表root干净退出 | `zero.dump.production.v1` |
| Integration runner | 同一entry的integration分支 | Integration runner | `zero.dump.test.v1` + debug-exit status |

- **非正式消费者不得冒充正式consumer**：开发期夹具既不声明正式identity，也不得产生任何Gate会接受为正式结果的PASS。判据必须是
  artifact与行为；"当前profile没有把它接进Gate"不构成证明，配置正确性不进入该判据。
- **Root终止不等于验收完成**：当前任何terminating root都必然产生acceptance record（terminating root与非armed completion共用同一
  提交点），因此"仅开发用"的root今天无法在不冒充验收的情况下终止。该缺口关闭前，非验收root不得接入任何自动流程。
- **Entry唯一**：entry分叉只有一个。新consumer必须复用现有entry（占用root image槽，或作为Root Bundle member），不得新增第三个
  `QEMU_INTEGRATION_TEST`式条件分支。
- **Owner分离**：Kernel拥有terminal transport、envelope和kernel-owned capture；consumer的协议判定属于该consumer的verdict owner，
  同一consumer不得由两个owner分别声明结果。
- **Closure不变**：新增consumer不得改变Kernel production closure，也不得为它在production source中增加条件编译分支或injection call site。
