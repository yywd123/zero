# Zero 原生 ABI 生命周期与重置规则

本文是 Zero 原生 syscall、capability、公共 descriptor、ring 3 runtime API 和服务协议成熟度的
事实源。它回答一个与验证 Gate 不同的问题：哪些接口需要兼容，哪些接口仍允许被更安全的设计
直接替换。

## 1. 当前项目状态

状态：`CONFIRMED`

Zero 当前处于 pre-production 打地基阶段，尚未承诺正式生产部署、第三方二进制兼容或长期原生
ABI 稳定性。当前优先级是：

1. 安全不变量和失败语义正确。
2. ownership、transaction、revoke 和 cleanup 边界清楚。
3. 用户 API 能直接表达语义，不把 kernel 实现细节和手工 rollback 转嫁给调用者。
4. 在上述条件满足后，才考虑兼容成本。

因此，Phase 3、Phase 4 和尚未归档的 Phase 5 原生 ABI 都可以在 review 后做破坏性重置，包括
syscall number、rights bit、object type、descriptor layout、handle workflow 和 runtime API。已有 clean
milestone 继续作为对应 commit 的可复现实现与验证证据，但不构成对未来 commit 的兼容承诺。

不得仅因为某个编号进入了公共头文件、某个 Gate 通过或某个 milestone snapshot 已归档，就把它
描述为正式发布 ABI。只有本文定义的显式 promotion 才建立兼容义务。

项目距离正式生产投入预计仍有较长周期，因此默认决策是**不急于开启 stable ABI**。即使某个area
已实现完整、通过全部当前Gate、拥有多个真实消费者并形成clean milestone，也应继续保留在
`experimental`，除非同时出现真实的跨版本或第三方兼容需求、维护者愿意承担长期兼容成本，并由
项目负责人显式授权promotion。技术完成度只是promotion的必要条件，不是触发条件；“暂时看起来稳定”
不是进入stable namespace的理由。

## 2. 四个独立边界

以下边界必须分别记录，不得互相代替：

| 边界 | 证明内容 | 不证明内容 |
|---|---|---|
| implementation checkpoint | 当前工作树或 commit 上存在可运行实现 | 接口已稳定 |
| validation Gate | 指定 artifact、平台和测试矩阵通过 | 未来 ABI 必须兼容 |
| milestone snapshot | clean commit 的 artifact、manifest 和证据可复现 | 正式发布或真机支持 |
| ABI promotion | 接口经过显式稳定性 review 并进入 stable namespace | 所有硬件平台均已发布 |

正式硬件发布仍是第五个独立边界，由各硬件 Gate 管理。

## 3. 成熟度命名空间

### 3.1 Experimental

尚在迭代的原生 ABI 放在：

```text
include/zero/experimental/
```

规则：

- header 使用职责名，例如 `device.h`、`device_runtime.h`，不使用 `device_v1.h`、`device_v2.h`。
- 公共 macro 使用 `ZERO_EXPERIMENTAL_<AREA>_*`。
- C symbol 使用 `zero_experimental_<area>_*`。
- 每个 area 定义 `ZERO_EXPERIMENTAL_<AREA>_ABI_EPOCH`，用于在同一构建或测试环境中检测
  producer/consumer 不匹配。
- epoch 改变表示消费者必须一起迁移，不要求旧 epoch 与新 epoch 共存。
- experimental header 可以依赖 stable header；stable header 禁止 transitively include experimental header。
- experimental symbol、object type、right 和 syscall allocation 必须能被静态搜索和 artifact Gate 识别。
- 不为被替换的 experimental API 保留 forwarding wrapper、typedef alias、兼容 syscall 或旧名称。
- experimental ABI 可以进入专用 production-like validation image，但 manifest 必须标明 experimental scope。

`experimental` 表示兼容性尚未承诺，不表示可以降低安全、事务、teardown、quota 或测试要求。

### 3.2 Stable

完成 promotion 的原生 ABI 放在 `include/zero/`，使用无成熟度前缀的职责名，例如
`include/zero/device.h`。stable ABI 建立向后兼容义务：编号、字段含义、成功线性化点和已记录错误
不能被静默复用或重解释。

从 experimental 提升到 stable 时：

- 迁移 include path 和 symbol 名称，不保留 experimental forwarding compatibility layer。
- 删除旧 experimental 声明和分配。
- 在同一变更中更新所有仓库内消费者。
- stable artifact 必须通过静态检查，确认不依赖 experimental header 或 symbol。

## 4. Promotion Gate

一个 area 只有同时满足以下条件，才能从 experimental 提升为 stable：

- 问题范围、非目标、对象模型、rights、状态机和 ownership 已标为 `CONFIRMED`。
- success 线性化点、prepare/commit/abort、result delivery 和 unknown-commit 防护已明确。
- close、revoke、timeout、cancel、process death、硬件失败和 cleanup debt 均有 terminal 语义。
- wire framing、长度、offset、alignment、reserved 位、溢出和非法输入矩阵有 host ABI tests。
- quota、容量和 deferred work 有硬上限或明确预算。
- 至少有两个行为不同的真实仓库内消费者，避免从单一 fixture 反推通用 ABI。
- fault injection、rollback、stale handle、generation/ABA 和 teardown race 有自动证据。
- API review 证明没有把 kernel index、对象布局、cleanup 顺序或裸硬件标识泄漏给用户。
- 文档、header、runtime wrapper、实现和 Gate 使用同一契约。
- 维护者在 ABI 文档中显式记录 promotion 决策、commit 和兼容范围。

以上清单只定义“允许被考虑”的最低门槛，不形成promotion倒计时或默认下一步。没有明确外部兼容
需求时，即使全部满足也维持experimental；不得为了完成Phase、减少experimental数量、获得整洁命名或
展示项目成熟度而promotion。promotion必须作为独立提案审查，并得到项目负责人的明确人工批准。

milestone snapshot 可以在 promotion 前用于保存实验进展，但必须明确其 ABI maturity 为
`experimental`。它不能自动触发 promotion。

## 5. 持久化与长期 Wire 格式

experimental 数据禁止写入需要跨版本读取的磁盘、固件变量或其他持久化介质。测试产生的临时
数据必须与 artifact 一起销毁，或由 epoch 严格拒绝不匹配输入。

只有确实需要长期共存、跨升级读取或独立 producer/consumer 演进的 wire/persistence schema，才使用
`V1/V2` 格式版本。格式版本用于兼容多个已发布 schema，不用于掩盖尚未成熟的内部 API 迭代。

当前 Registry Wire V1 和 Native Image Wire V1 只标识serialized byte format。两者的active native API均为
experimental epoch 1，没有promotion提案、兼容承诺或负责人批准。Native Image parsed API与Registry
actor/runtime API不使用`V1`表示成熟度。不得从wire版本名、production消费或测试通过推导stable状态。

## 6. 当前重置范围

状态：`CONFIRMED`

本轮允许统一审查并重置 Phase 3、Phase 4 和 Phase 5 原生 ABI，而不是只修补 Device API。实施时仍应
按依赖分批推进，避免一次无边界重写：

1. 先建立 experimental namespace、分配规则和静态 Gate。
2. 以 Device ABI 作为第一项完整重设计，验证新生命周期流程。
3. 再审查 Phase 3 IPC/wait 和 Phase 4 construction/spawn/registry 的 syscall、descriptor 与 runtime API。
4. 对每一项明确选择直接保留、迁入 experimental 后重做或提升为 stable；不能因历史 milestone 默认保留。

该决策不要求删除历史 snapshot，也不否定其中的正确性证据。旧 snapshot 描述旧 commit；新 commit
可以使用不兼容但更稳固的接口。

## 7. Device ABI 教训

Phase 5 checkpoint 暴露出以下可复用教训：

- 固定容量 nested snapshot/proposal/resource descriptor 把 kernel discovery、policy review 和 authority
  installation 混成一个用户态复制协议。
- 让 manager 按 snapshot index、裸 handle 和逐资源 derive 驱动流程，会把 stale revalidation、安装顺序和
  rollback 责任转嫁给每个消费者。
- `size/version/reserved/flags` 只能解决 framing，不能替代清晰的对象和事务模型。
- proposal、owner、generation、rights attenuation、revoke 和 physical registry 是必要安全语义；device
  index、resource index、bootstrap offset 和 cleanup 顺序是实现细节，不应成为公共 ABI。
- 一组不可分割的 authority 应由 kernel 原子 commit 和安装；调用者不应靠 accept 后逐项 derive、spawn
  patch 和反向 close 猜测补偿顺序。
- revoke 是 kernel-owned irreversible transaction。停止新操作、等待在途操作、硬件 neutralize、unmap、
  TLB ACK、释放 lease 和 generation commit 必须由 kernel 持有 cleanup debt 并最终推进。
- IRQ readiness 应通过owner-bound IRQ capability和typed delivery state表达，不应把裸 sequence counter当作
  授权凭据或独立生命周期协议；是否为每次delivery创建event object由精确ABI review决定。
- descriptor builder 不能修复错误的 workflow；当调用顺序本身泄漏实现事务时，应替换对象模型。

Device 重设计的目标方向是 scan handle、inspect-only device handle、immutable proposal handle、atomic
claim commit、resource bundle、typed PIO/MMIO/IRQ capability和kernel-owned revoke。第一轮具体草案位于
`experimental/device.md`；epoch 1精确 syscall、record framing、rights 和 terminal 状态已完成当前
experimental review和实现，但仍不构成stable promotion。

2026-08后续审计确认epoch 1仍把扁平Catalog、固定property allowlist、PCI-specific private binding和
每IRQ专用wait/read/ack接口固化为公共形状。该ABI立即进入不兼容重置范围：替代设计以
`doc/roadmap/device-graph.md`的provider-neutral graph projection和通用`INTERRUPT_EVENT`为准。
实现迁移时推进Device experimental epoch并同步更新全部仓库内consumer，不保留旧syscall、record、typedef、
numeric alias或translation shim。Epoch 1文档在替代实现落地前继续描述当前代码事实，不构成兼容义务。

第一轮 promotion 至少使用两个不同真实消费者：COM2 PIO+IRQ 和 QEMU VGA MMIO。单一 synthetic fixture
不足以证明通用性。

## 8. Review Checklist

- [ ] 文档明确接口是 experimental 还是 stable。
- [ ] Gate、snapshot、promotion 和硬件发布没有混写。
- [ ] experimental 变更没有增加旧 epoch 兼容层。
- [ ] stable header 没有 include experimental header。
- [ ] experimental 数据没有形成持久化兼容义务。
- [ ] `V1/V2` 只用于确需共存的 wire/persistence schema。
- [ ] 公共 ABI 保存安全语义，没有暴露 kernel 索引、布局和 cleanup 编排。
- [ ] commit 前已保证结果可交付，或使用 kernel-owned transaction 消除 unknown-commit。
- [ ] milestone 文档记录 ABI maturity，不从 clean commit 自动推导稳定性。
- [ ] promotion有真实外部兼容需求和项目负责人显式批准，不是由技术Gate或Phase完成自动触发。
