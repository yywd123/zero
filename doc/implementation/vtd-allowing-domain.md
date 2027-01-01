# Production VT-d Allowing-domain Runtime 契约（候选）

状态：`PROPOSED`

本文定义首个 xHCI USB HID consumer 使用的 legacy VT-d allowing-domain runtime 候选：第二级页表、
domain id/requester 绑定、context entry 安装、context/IOTLB invalidation、block/detach 和失败终态。
当前已实现 host-only 状态机与测试；production 接线、真实寄存器写入和 QEMU xHCI guest lane 尚未完成。

## Owner 和边界

- `src/arch/x86_64/kernel/vtd.c` 的 activation context 继续拥有 root/context table、寄存器窗口、
  fault runtime、activation receipt 和 root/context 初始构建；不新增第二份 activation state。
- `include/arch/x86_64/kernel/vtd_allowing.h` / `vtd_allowing.c` 拥有第二级页表的页级所有权、
  leaf 权限和 context entry 编码；表页记录 level，非叶目标必须是预期下一层，leaf 不得映射任何
  table page，也不允许自引用或祖先引用。
- `include/arch/x86_64/kernel/vtd_allowing_domain.h` / `vtd_allowing_domain.c` 拥有 domain id
  pool、requester 归属、context entry 值、生命周期和可注入 backend；backend 只提供
  publish/install/block/invalidate 的成功证据，不拥有状态机。
- `include/arch/x86_64/kernel/vtd_allowing_runtime.h` / `vtd_allowing_runtime.c` 拥有 context
  entry 读写、旧 owner/readback 校验和 table 页 writeback 的 backend 适配层；production
  ops 位于 `vtd.c`（activation `ACTIVE` + `GSTS.TES=1` 检查、activation storage 的 context
  page 访问、既有 ICC/IOTLB 寄存器 invalidation）。该层尚未由 QEMU xHCI guest lane 调用。
- `dma_object` / `dma_iova` 拥有 pin 和 IOVA 分配；VT-d 表只镜像已经校验的 IOVA mapping，不能成为
  第二份 IOVA/requester authority。生产接线前必须把同一 mapping 事实以 typed token 绑定到唯一 owner；
  host-only 状态机本身不替代该绑定。
- 公共 syscall、对象编号、rights 位、userspace DMA claim 和 xHCI driver authority 不在本文定义。

## 进入条件

1. VT-d deny-all runtime 已为 `ACTIVE`，`GSTS.TES=1` 并在 claim 时重新验证；activation receipt
   无 fatal/quarantine。host 状态机只校验 plan 结构（`legacy_mode`、非零 `topology_generation`），
   这些激活事实由 production adapter 在创建 domain 前校验并把证据绑定到 owner token。
2. `doc/roadmap/xhci-hid-profile.md` 为 `CONFIRMED` 且当前设备/资源 profile 匹配。
3. requester 身份来自可信 topology/device graph 当前 generation，并通过
   `vtd_requester_audit_resolve()` / `vtd_requester_audit()` 与 Stage 1 的 claim 前
   requester readable/covered 复核；requester 在 RMRR 覆盖时以 `-EPERM` 拒绝。activation plan
   由 boot 期 `dmar_runtime_prepare()` 在未枚举 PCI 时构建，因此通常
   `requester_audit_deferred=true`、`requester_count=0`；此时 `attach` 必须传入与该 plan 匹配的
   `vtd_requester_audit_t` 证据（缺证据 `-EINVAL`、generation 过期 `-ESTALE`、unit/segment
   不符 `-ENODEV`、requester/location 不符 `-EINVAL`）。非 deferred plan 仍只接受 plan 中声明的
   requester，且要求 `audit == NULL`；deferred plan 与非零 `requester_count` 不能混用（`init`
   返回 `-EINVAL`）。
4. domain id 由 `vtd_allowing_domain_pool_t` 的 per-unit 单调 allocator 分配：从 `2` 开始，跳过
   blocked domain id，要求 `< domain_count` 且 `<= UINT16_MAX`，耗尽 fail closed；同一 unit 的
   domain id 在 boot lifetime 不复用（包括 quarantine/released 之后）。pool 必须零初始化。
5. pool 同时维护 per-unit requester 归属（按 `requester_id` 槽记录，`domain_id == 0` 表示空槽）；
   同一 requester 同一时刻只能被一个 domain 持有，跨 domain attach 返回 `-EBUSY`，只有该 domain
   正常 detach 才释放；per-unit 槽耗尽返回 `-ENOSPC`。plan 显式列表和 A2 deferred audit
   两种入口都必须先经过上述匹配/审计校验，再占用同一个 pool 槽。
6. 表页 allocator 返回 4 KiB 对齐、唯一、在 HAW 物理宽度内的页；`require_dma32_table_pages`
   为真时拒绝高于 `UINT32_MAX` 的表页。

## 状态机

```text
CREATED --attach--> ATTACHED --allow--> ALLOWING --block--> BLOCKED
   ^                    |                   |                  |
   +----detach(empty)---+                   +----fail---------> QUARANTINED
   |                                                                 ^
   +--------------------------------- cleanup failure ----------------+

CREATED / BLOCKED --(requester_count==0 && mapping_count==0 && owner match)--> RELEASED
```

- `CREATED`：已分配 root 第二级表、domain id、context entry 值；没有任何硬件写入。只允许 `map`、
  `attach`、`unmap`（清理）、`destroy`。
- `ATTACHED`：一个或多个 requesters 已绑定到 blocked domain；硬件仍指向 deny-all context。
  只允许 `attach`（追加 requester）、`unmap`、`detach`、`allow`；禁止继续 map。
- `ALLOWING`：所有 requester 的 context entry 已安装，context cache 和 IOTLB invalidation 已完成。
  禁止 `attach`/`detach`/`map`/`unmap`；只允许 `block`。
- `BLOCKED`：requester context 已恢复为 deny-all 并完成 invalidation；这是撤销后的终态阶段，
  不能重新 `allow` 或重新 `attach`；可以 `detach`、`unmap`、`destroy`（计数归零后）。
- `QUARANTINED`：任一 hardware-facing 步骤失败后的终态；保留表、mapping、requester 和 pins，不能
  重试、不能继续 unmap/unpin、不能 destroy；domain id 和 requester 归属不回收。
- `RELEASED`：table 已释放，mapping 和 requester 均为空；只能从 `CREATED` 或 `BLOCKED` 到达。
  只有 `RELEASED` 之后才允许在零初始化或保留的对象上重新 `init`，且取得新的 domain id/table。

## 固定顺序

创建和映射阶段（无 hardware effect）：

1. 分配 domain id 和 root table，编码 legacy `SLPTPTR`/domain id/context AW 的 128-bit context entry。
2. 所有 `map` 必须在 `attach` 前完成（只在 `CREATED` 允许）；按 profile 覆盖全部角色（核心角色及
   非零 scratchpad pointer array/pages）；每个 4 KiB leaf 只按 `TO_DEVICE -> R`、
   `FROM_DEVICE -> W`、`BIDIRECTIONAL -> R|W` 映射。`allow` 要求 `mapping_count != 0`，完整角色
   覆盖由 profile/driver adapter 提供 proof。
3. attach requester 到 blocked domain；attach 时必须匹配 plan 中的 unit/requester（非 deferred
   plan），或在 deferred plan 下校验调用者提供的 `vtd_requester_audit_t` 的 topology_generation、
   unit、requester_id 与 function.location/segment；owner generation 匹配 domain/claim generation，
   并成功在 pool 登记 per-unit requester 归属。此时 requester 仍命中 deny-all context。

切换为 allowing（线性化点）：

1. 若 unit `table_writeback_required` 为真，调用 `publish_table` 完成全部新表页的 writeback；
   coherent unit 可省略该回调。`publish_table` 失败也进入 terminal `QUARANTINED`，不重试。
2. 对每个 attached requester，把 context entry 通过 backend `install_context` 写入并完成
   readback；回调携带 `(unit, requester_id, domain_id, low, high)`，backend 必须验证当前 context
   归属/readback。context entry 必须与 `CREATED` 时同一 root/domain id。
3. 对 unit 执行 context cache invalidation，bounded 等待完成。
4. 对 `(unit, domain_id)` 执行 IOTLB invalidation，bounded 等待完成；失败不能跳过或缩小为单地址
   失效，直到 hardware completion 规则另行冻结。
5. 只有以上步骤全部成功才发布 `ALLOWING`；之后才允许开启 Bus Master 和发送会产生 DMA 的
   xHCI 命令。

allow 失败清理（partial commit）：

- 若某个 `install_context` 失败，必须对所有本次 attempted 的 requester（包括返回失败的 requester，
  以覆盖“已写入但 readback/返回失败”的不确定状态）逐个执行 best-effort `block_context`
  （带预期 domain id/readback），随后仍尝试 context 和 IOTLB invalidation。
- 若全部已有 install/cleanup 都成功，回到 `ATTACHED` 并返回原始错误，保留 mapping/表以便重试或
  正常 unmap/detach；若任何清理步骤失败，则进入 `QUARANTINED`，保留 `receipt` 标记哪些 requester
  仍可能指向 allowing domain。
- `invalidate_context`/`invalidate_iotlb` 失败同样执行上述 cleanup；只有 cleanup 全部成功才能回到
  `ATTACHED`，否则 `QUARANTINED`。`publish_table` 失败发生在任何 context 写入前，但仍按 terminal
  `QUARANTINED` 处理（writeback 失败表示缓存/内存状态不可信，不释放/不重试）。

撤销/恢复为 blocked：

1. 在设备 quiescence/stop 之后，对每个 requester 调用 `block_context` 恢复 deny-all context entry
   并 readback；即使某个 requester 失败，也继续尝试其余 requester，记录 attempted/blocked mask。
2. 无论 requester 恢复是否有失败，都尝试 context cache invalidation 和 `(unit, domain_id)` IOTLB
   invalidation，并记录完成标志；不能因首次失败提前跳过 invalidate。
3. 只有所有 requester 都恢复且两次 invalidation 都成功才发布 `BLOCKED`；否则发布 `QUARANTINED`，
   保留已完成步骤的 `receipt` 和未完成 requester 的证据。
4. `BLOCKED` 后只允许 detach、unmap、unpin 和 destroy；不执行“重新 allow”或新的 attach。

## 失败语义与并发

- 所有会改变状态或产生硬件 effect 的 API 都携带 `owner_generation` 并统一校验；不匹配返回
  `-EKEYREVOKED`。host 结构持有 `receipt`：`first_error`、`failed_step`、attempted/installed/
  blocked/cleanup-failed requester mask、publish/context/iotlb 完成标志和 `cleanup_failed`。
  receipt 只记录软件回调证据，不冒充硬件 readback。
- `allow` 部分失败清理成功时回到 `ATTACHED`；清理失败或 `publish_table` 失败进入 `QUARANTINED`。
  `block` 任一步骤失败进入 `QUARANTINED`。`QUARANTINED` 期间全部变更拒绝，只允许读取状态/receipt；
  `RELEASED` 之后 re-init 必须取得新的 domain id 和新的 table。
- `init` 要求 domain 结构零初始化或处于 `RELEASED`；其他状态再次 `init` 返回 `-EBUSY`，不能覆盖
  quarantine 证据或泄漏表页。`init` 校验 plan 的 `legacy_mode` 和非零 `topology_generation`。
- production wrapper 必须在 claim/domain 锁下串行化 lifecycle，并把 backend 的成功返回绑定到
  真实 register readback / invalidation completion；busy/超时、部分 requester 安装或不确定
  hardware state 按 commit 后失败处理，不能返回“未隔离/未启用”。backend 必须拒绝 context 旧
  owner/domain id 不匹配的写回。
- 旧 generation 的 context、IOVA、ring 和 requester 不得出现在新 generation 的 table/walk 中；
  fault record 若无法绑定当前 generation，保持 quarantine evidence，不重新归属。
- pool 的单调分配和 requester 归属是 host-only 状态机的一部分；production canonical owner 仍需把
  它们与 activation receipt/claim generation 绑定，避免第二份 authority。

## 验证边界

- host 已覆盖（`unittests/vtd_allowing_test.c`、`vtd_allowing_domain_test.c`、
  `vtd_allowing_runtime_test.c`）：第二级表 3-level/4-level 正反例、direction 权限、表页
  所有权/自引用拒绝、逐级分配失败回滚、非 coherent publish、单/多 requester、domain id 不重用、
  requester 跨域排他、re-init 拒绝、allow 部分失败 cleanup 成败、block 首个/后续 requester 失败
  和 invalidation 失败、quarantine 后拒绝释放、owner generation 不匹配、plan legacy/topology
  负例、参数边界，以及 runtime 适配层的 blocked/domain-id/readback 校验、writeback 和
  runtime↔domain 正反例；deferred audit 覆盖缺证据、generation/unit/segment/requester_id/location
  不符、跨域排他、owner 槽耗尽、非 deferred 拒 audit 和混用 plan 拒绝。production ops 已由 QEMU
  xHCI guest lane 的 `xhci_vtd_allowing_attach` 以 Bus Master off 执行一次
  blocked→allowing→blocked：domain=2 unit=0 rid=0010，publish/context_invalidated/
  iotlb_invalidated 均为真；这只证明 activation storage/context entry 写回与 ICC/IOTLB
  completion 路径可运行，不证明真实设备 DMA 的翻译/权限/fault 或真机 VT-d。
- 尚需 production gate：硬件实际读取 context entry 并产生 DMA 的 translation/权限/fault 证据、
  requester audit 与全量 deny-all 复核在真实 DMA 前的绑定、typed mapping token 绑定、
  MSI-X mask/readback 和 xHCI HID guest lane。host 测试不证明真机 VT-d、xHCI 或公共 ABI 稳定。
