# P1：删除 device-acceptance userspace 设备 lane

状态：CONFIRMED（2026-11-28 执行；原 PROPOSED 方案"把 production COM2 迁到 grant"被否决）
关联：`g4-inventory.md`、`doc/status/current_todo.md`

## 结论

内核仓不再承载用户态设备实现。production init 里唯一的生产 claim 消费者（COM2 设备服务）
只存在于 `ZERO_PRODUCTION_DEVICE_ACCEPTANCE=1` 时，而那个宏只有 `PRODUCTION_INIT_PROFILE=
device-acceptance`（`mk/bundle-config.mk:78`）会置 1，该 lane 本身早已不可达：

- `production-com2-mismatch-smoke` 就地挂起：device lane 不建立 VT-d deny-all 时在 bootstrap
  入口即 fail closed（早于 `create_root`），completion 路径不可达；
- `production-vtd-deny-all-smoke` 在干净 master 上就是 ERROR（`capture: partial`），
  `output/scaffold-runs/` 里 6 次运行同样 partial，`com2.log` 停在 UEFI boot，从未覆盖 COM2。

所以不存在"运行中的 claim 消费者"，迁移它反而是给死支路续命。维护者裁定：内核只要
`emergency_serial`，用户态 COM2 归 ones（`tests/device_claim_probe` 已用 grant 跑绿：
PIO 0x2F8/8 + IRQ 3）。

被否决的原方案（留档）：init 里 ROOT_OPEN + CREATE + INSTALL 两 leaf 给 child。它需要动
`production_com2_spawn` 那台 spawn-transaction 状态机（5 段 cleanup、128 字节 bootstrap 握手、
ready_nonce/audit_cookie/generation），而唯一能验证它的 lane 又是死的。

## 原来的调用链（已删除，留作 G4 参照）

    production_com2_spawn()            production_init.c:208 / 调用点 :495
      └─ device_claim_spawn_*          user/service/core/device_claim_spawn.c
      └─ device_com2_claim_ops         八条回调：status_create / claim_propose / claim_commit /
                                       receipt_wait / control_revoke / receipt_forget /
                                       proposal_parse / proposal_close
    device_find_com2()                 catalog_scan + scan_next + view_read + revalidate
    device_view_is_com2()              用 class_identity + PIO/IRQ 存在性判定
    production_publish_com2()          PUBLISH（唯一生产发布者）

    用到的 syscall：CATALOG_OPEN、CATALOG_SCAN、SCAN_NEXT、VIEW_DESCRIBE、VIEW_REVALIDATE、
    PUBLISH、CLAIM_PROPOSE、PROPOSAL_DESCRIBE、CLAIM_COMMIT、RECEIPT_STATE_READ、
    RECEIPT_FORGET、CONTROL_REVOKE

## 删除了什么

    user/init/production_init.c     2334 → 906 行
      16 个 #if ZERO_PRODUCTION_DEVICE_ACCEPTANCE 块（主块 975-2178，1204 行）
      production_com2_* / device_com2_* 全部实现
      device_child_bootstrap_t / device_driver_status_t / production_device_view_t
    src/arch/x86_64/bin/member/com2_child.nasm   547 行（claim-era COM2 驱动成员）
    src/arch/x86_64/bin/member/vga_child.nasm    （没有任何 init 引用，孤儿成员）
    mk/bundle-config.mk                          MEMBER_NASM_SRCS 去掉两者
    scripts/check-production-init.py             device marker 与 device symbol 断言
    scaffold.toml                                3 个 build、3 个 debug、matrix 2 条、release 1 条
    tools/scaffold/tests/test_config.py          4 条断言改成新现实

## 验证

    ./scaffold build production-generic               PASS（artifacts=3）
    make                                              OK（83 个 syscall 编号）
    ./scaffold debug production-kernel-fatal-smoke    PASS
    tools/scaffold 单测 vs HEAD 基线                   零新增失败

基线本身有 2 failure（`test_checkers` EarlyDirectMap 两条）与一批 import error
（`test_integration_oracle`、`test_production_runner`、`test_root_terminal`），预先存在。

## 未完成（登记在 current_todo）

`tools/scaffold` 里仍有 lane 的字符串分支：`capture.py:75`、`config.py:462`、
`release.py:852/856/927`、`production_runner.py:441/822/829/1148-1187`。清理要连带改
`test_production_runner.py` / `test_dump_decode.py`，而这两个测试文件在基线里本来就 import
失败，所以必须单独一片做。

## 与 G4 的关系

claim 的 production 消费者已归零。G4 剩下的是纯删除：`claim*.c`、`catalog*.c`、`publish.c`、
class 形状表、`physical_resource_registry` 的 device_identity/device_generation。
`pci_window_probe`、`publish_probe` 与 ones 侧探针是最后一批 device syscall 消费者。

## 不做

- 不在内核仓重建任何用户态设备驱动（包括 COM2 与 VGA 成员）。
- 不为已删 lane 保留 compatibility identity、profile 别名或 wrapper。
