# COM2 从 claim 迁到 resource grant

状态：PROPOSED（P1-1 产出，待 P1-2 实施时按实际代码更新）
关联：`resource-grant-contract.md`（CONFIRMED 机制）、`g4-inventory.md`（消费清单）

## 目标

让 `user/init/production_init.c` 的 COM2 控制台不再依赖 catalog/claim，这样 G4 才能删除
`src/kernel/device/claim*.c`、`publish.c` 与 class 形状表。

## 现状（真实调用链）

    production_com2_spawn()            production_init.c:208 / 调用点 :495
      └─ device_claim_spawn_*          user/service/core/device_claim_spawn.c
      └─ device_com2_claim_ops         :1590   八条回调
           device_com2_status_create   :1376   状态页 memory_create + map（不依赖 claim）
           device_com2_claim_propose   :1402   按 profile 申请 PIO+IRQ
           device_com2_claim_commit    :1490
           device_com2_receipt_wait    :1495   轮询 receipt 状态直到 ACTIVE
           device_com2_control_revoke  :1569
           device_com2_receipt_forget  :1575
           device_com2_proposal_parse  :1469 / device_com2_proposal_close :1564
    production_com2_reconcile()        :1607   owner 死亡后 abort_step / cleanup_step

    device_find_com2()                 :1168   catalog_scan + scan_next + view_read + revalidate
    device_view_read()                 :993    解析 DEVICE_SUMMARY / RESOURCE / PIO / IRQ / MMIO 记录
    device_view_is_com2()              :1077   用 class_identity 与 PIO/IRQ 存在性判定
    production_publish_com2()          :1114   PUBLISH（生产侧唯一发布者）

    用到的 syscall（12 个）：CATALOG_OPEN、CATALOG_SCAN、SCAN_NEXT、VIEW_DESCRIBE、
    VIEW_REVALIDATE、PUBLISH、CLAIM_PROPOSE、PROPOSAL_DESCRIBE、CLAIM_COMMIT、
    RECEIPT_STATE_READ、RECEIPT_FORGET、CONTROL_REVOKE

## catalog 到底提供了什么

只有三样，且都已在别处可得：

    class_identity = LEGACY_UART_16550   → 只用来回答"这是不是 COM2"
    PIO base/len   = 0x2F8 / 8           → grant 的 CREATE 参数
    IRQ            = 4                   → grant 的 CREATE 参数

状态页（`device_com2_status_create/map`）走 `zero_memory_create` + `zero_memory_map`，与 claim
无关，迁移时不动。

## 候选

### 甲（选中）：init 直接向 root 申请 COM2 范围

    ROOT_OPEN(KIND_PIO) → CREATE(0x2F8, 8, RW) → INSTALL(child)
    ROOT_OPEN(KIND_IRQ) → CREATE(4, 1, IRQ_RIGHT_MASK) → INSTALL(child)
    然后 spawn；owner 死亡后 grant 随进程 generation 失效，不需要 receipt/control

    代价：init 里保留两个平台常量（PC 兼容 16550 的固定口与 ISA IRQ 4）。这是 bootstrap
          数据，与现在 `production root 的 COM2 candidate 仍是显式 bootstrap 数据`
          （`current_todo.md` 已记）性质相同，没有新增一类知识。
    收益：claim 生命周期整段删除（约 600 行 + 12 个 syscall 中的 9 个），一个切片解锁 G4。

### 乙：先做 registry 事实段，init 读事实再申请

    firmware_service 把 PIO/IRQ 作为 registry property 发布 → init 查询 → CREATE

    代价：`include/service/experimental/registry.h` 目前是通用 key/property 存储（`registry_key`、
          `registry_property`、`registry_publication`），没有设备事实 schema；需要新增 property
          约定、两个仓库各一处消费者、一个新的 owner 文档。G4 至少推迟两到三个切片。
    收益：删掉平台常量，"设备在哪"由枚举服务回答。

**选甲**：被删的是内核里的 claim/catalog 机制，"设备在哪"不依赖它存在；将来 ACPI 或 registry
回答同一问题时不需要复活 claim。乙不与甲冲突，是甲之后的可选升级，不构成删除阻塞。

## 实施切片

    P1-2a  init 侧换 grant（PIO + IRQ 两 leaf，INSTALL 给 child），保留状态页逻辑
           实测尺寸比最初估计大：`production_com2_spawn` 是一台 spawn-transaction 状态机
           （`production_com2_pre_start_cleanup` 有 5 段 cleanup、`device_child_bootstrap_t`
           128 字节握手、ready_nonce/audit_cookie/generation），claim 只是其中一段。
           要动的是 prepare/abort/commit 三个回调 + bootstrap 字段语义，不是替换一次调用。
           oracle：`./scaffold debug production-kernel-fatal-smoke` 仍 PASS（2026-11-28 实测
                   干净 master PASS）——它要求 init 跑到注入点并打出同一条 panic record，
                   COM2 拿不到端口就到不了那一步
           红证人：把 CREATE 的 PIO 长度改成 4 → init 写 LCR 失败，panic record 消失，
                   该 profile 变红；恢复长度即回绿

    P1-2b  删除 production 的 claim 路径：device_com2_*_ops、device_find_com2、device_view_*、
           production_publish_com2、device_claim_spawn 的 production 用法
           oracle：同上 profile 仍 PASS；`grep -c device_claim production_init.c` = 0
           红证人：删掉 IRQ leaf 的 INSTALL → COM2 收不到输入，dump 里的输入回显断言失败

    P1-3   三个探针（device_claim_probe 已迁、pci_window_probe、publish_probe）与
           `device_claim_spawn.c` 的去留；零消费者的 3 个 syscall 一并删

    P1-4   G4 收尾：删 claim*.c / catalog*.c / publish.c / class 形状表，以及
           `physical_resource_registry` 的 device_identity/device_generation 字段

## 实测：production COM2 目前没有绿色验收 gate

`production-vtd-deny-all-smoke` 在干净 master 上是 ERROR（`capture: partial`），且
`output/scaffold-runs/` 里 11-21 起 6 次同样 partial，com2.log 停在 UEFI `BdsDxe`，
根本不覆盖 COM2 输出——它不是本次改动引入的，也不能作为迁移 oracle。

`production-com2-mismatch-smoke` 已就地挂起（`scaffold.toml:789` 的注释）：device lane 不建立
VT-d deny-all 时在 bootstrap 入口就 fail closed（早于 `create_root`），completion 路径不可达。

所以 P1-2a 只能用 `production-kernel-fatal-smoke` 当回归门（弱但真实：init 必须跑到注入点），
另外记一条独立 TODO——建立 production COM2 的绿色 gate，需要 device isolation lane 与
completion owner，不阻塞本次迁移。

## 残余风险

1. `device_claim_spawn.c` 是 production 与探针共用的编排器。P1-2b 之后它只剩测试消费者，
   按 G4 的口径应一起删；但 `unittests/device_claim_spawn_test.c` 需要同步删除，不能留孤儿测试。
2. PCI 窗口（`ZERO_EXPERIMENTAL_PCI_*`）与 catalog 是不同 syscall 族，fb/fb_panel 依赖的是
   前者。G4 删 catalog 不会打断面板，但 `pci_window_probe` 用 PUBLISH，需要单独处理。
3. 生产 COM2 的 accept 路径当前有 ACPI 枚举（ones 侧 uACPI）与显式 bootstrap 两条来源；
   甲只替换后者，前者在 ones 里本来就是 registry/claim 演示，随 P1-3 处理。

## 不做

- 不引入"grant spawn"通用框架。把 CREATE+INSTALL 写进 init 的两段局部代码即可，等第二个
  生产消费者出现再抽象（第二消费者目前是 PS/2，在 ones 侧）。
- 不为乙预留 property schema 或空 hook。
