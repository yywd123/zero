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

本节测试机制用于验证KARCH-012的Kernel closure隔离、opaque Root Bundle candidate、mode-bound verified launch以及authority/identity分离高层边界；
具体matrix、attempt schema、parser、oracle、Result和ArtifactSet绑定由本文及对应engineering/Gate契约拥有，不由KARCH-012冻结格式。

- Production与test共用Root Bundle format、transport、固定首验证器、verified launch和userspace loader路径；模式、member、capability plan和
  artifact identity分别绑定。认证root policy与首验证器拒绝production中的test-only member/authority；Kernel不解析member role，而是对全部
  由首验证器选择并请求启动的后继component使用同一mode/source/image/target-bound verified launch transaction；Kernel不枚举或盲目启动
  Root Bundle member。
- Test dispatcher、fixture和被测外部component只作为integration-mode Root Bundle member，不得embedded进Kernel或通过运行时`test_mode`、
  weak replacement、callback registry替换production算法。
- Kernel production closure不仅不得包含test代码，也不得依赖Root Bundle/test内容来选择TU、generated input、configuration、tool/environment、
  link order或Kernel artifact identity。Result绑定typed Kernel build record、Root Bundle Manifest/bundle、mode applicability source/runtime fact和
  最终System ArtifactSet。
- Dispatcher启动前的bundle/policy/image/authorization失败使用独立versioned launch-attempt schema。Root-policy recovery domain预装record/query
  authority；attempt admission按KARCH-003预留terminal/replay/completion/fence容量并具备幂等operation identity。固定launch surface只产生semantic result，
  Scaffold拥有独立parser/verdict；unknown/missing字段稳定成为`INCOMPLETE/ERROR`，不能由dump、
  log或dispatcher completion补造。
- Result target在envelope前使用candidate、member验证中允许untrusted selector、验证后才允许canonical member；authorization issuance与atomic launch
  commit分别使用独立
  operation identity和query。Host timeout不证明guest未提交，新attempt必须先query或fence旧attempt。
- Parser/oracle必须覆盖attempt stage：candidate/envelope validation、member/policy rejection、image construct/seal、authorization issuance、atomic
  consume/first-thread launch commit和target running；attempt outcome保持`definitely-not-issued | issuance-unknown | definitely-not-consumed |
  atomic-commit-unknown | launch-committed`不可改写。Completion和Process lifecycle各自拥有独立terminal，attempt projection只能关联immutable引用，
  不得把completion/target termination折叠为attempt terminal。
- Required issuance反例使用有效runtime fact但替换member/package revision、capability plan、terminal policy或delegation issuer/revision，必须证明Kernel
  逐字段验证source record或其授权的small typed selector/proof，而不是只比较共同identity。
- Issuance还必须拒绝跨launch-attempt authorization、terminal/retry contract错配、issuance后扩大participant slots/classes/credit及runtime participant登记到
  未预留slot。Attempt admission先冻结retry contract并预留全部fence/query/quarantine/cleanup credit，issuance只能认领同一attempt的不可放大预留。
  即使terminal policy和attempt reservation有效，source record未授权retry contract identity/selector也必须拒绝。
- Atomic launch commit必须绑定从未启动thread的sealed INERT construction state，冻结并发thread/capability/mapping/effect/construction入口，验证当前完整
  pre-state、无authority staged reservations、plan delta和expected post-state，再证明`post = authorized base union exact plan`并提交runnable state、
  发布immutable launch-commit identity。Completion authority必须是显式plan entry，封闭bootstrap类别只能作为该entry的source；按
  component contract预装Process-bound completion authority和故障域外canonical record/query；任一步失败不得发布thread、部分plan或消费authorization。
- Completion必须引用同一boot/root-policy、attempt、launch-commit identity和process incarnation，host拒绝缺失、重复、跨attempt/process或顺序不可
  证明的组合。同operation/payload重放幂等、异payload冲突，Process死亡或transport丢失后
  仍可query。Host只验证canonical completion commit proof，该proof表明Kernel已验证并消费publication authority；durable diagnostic intent后、dump
  引用或顺序不明结果永久tainted。
- Required attempt/completion反例覆盖attempt同identity异请求冲突、容量不足确定未开始、detail/tombstone/ACK/expiry后的窗口内外重放和identity
  retirement、预装额外capability/PIO/MMIO/mapping/effect、并发install-vs-consume、MOVE source回滚、launch commit任一步失败无部分可见状态，以及
  completion deadline与publication/death/唯一结果选择竞态。Launch committed后默认`INCOMPLETE_NO_RETRY`；只有authorization预声明并收费的封闭retry
  effect set在全部participant quiesce后可重试。
- Atomic launch commit unknown只能恢复为`definitely-not-committed`，或`committed + exact Process fenced/terminated`；后者只恢复commit事实，默认
  `INCOMPLETE_NO_RETRY`，只有预声明retry effect set全部participant经query证明contained/quiesced时可新建attempt。Host timeout不得折叠为未提交。
- Initial capability plan反例覆盖entry/bytes超限、unknown source/bootstrap类别或object/type、stale source authority/incarnation、rights/scope扩大、错误target、
  非法transfer/delegate、过期expiry/generation、断裂revoke lineage、quota/accounting不足、unknown/overlap entry和通用root/install入口。首验证器、
  `init`/`system_manager`、system、ordinary四类矩阵必须证明使用同一Kernel机制且名称/PID/类别不产生authority；后续capability只允许attenuated
  derive/move、正式service session或独立typed Kernel transaction。Capability与mapping/IRQ/DMA/device effect分别结算；`init`死亡只提交Process
  terminal，只有预授权独立fail-stop transaction可提交system terminal。
- Retry effect set反例覆盖未登记effect、多跳derive/move、service broker转移、child launch、claim/DMA commit、participant超限及detach/adopt竞态；任一
  participant identity/incarnation、gate ordering、settlement容量或quiesce结果不明都必须保持`INCOMPLETE_NO_RETRY`。
- Root Bundle required matrix覆盖完整mode混淆、sealed candidate mutation、member substitution、错配认证descriptor/首验证器、test member进入production、
  未授权launch plan和外部component mutation。前六类只能形成对应pre-launch rejection stage，不得发布canonical target、launch commit或completion PASS；
  外部component mutation必须保持Kernel closure/artifact不变。
- Parser必须按stage拒绝错误target variant：envelope前只能`candidate-only`，member验证中只能`candidate-only`或`untrusted selector/digest`，验证完成后
  才允许`canonical member/component`。
- Userspace Kernel ABI case只调用public ABI并消费public typed result；Kernel internal dump、private symbol/source line、stack、layout和内部日志
  只用于诊断，不能成为ABI oracle。Typed completion与dump即使共用terminal transport或基础词法也必须分离schema owner、semantic-result
  owner、parser condition和verdict；共享transport仍只有一个terminal owner。
- 同一ABI identity的预期不得按Debug/Release或其他Kernel构建类型分叉。Result记录exact variant用于复现；构建差异只能影响认证diagnostic
  profile已允许的optional诊断是否可用、完整或可符号化，不得扩大披露authority或改变ABI PASS/FAIL。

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
