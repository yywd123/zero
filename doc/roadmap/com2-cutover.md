# P1：删除 device-acceptance userspace 设备 lane

状态：CONFIRMED（2026-11-28 执行；原 PROPOSED 方案"把 production COM2 迁到 grant"被否决）
关联：`g4-inventory.md`、`doc/status/current_todo.md`

## 结论

删除的正当性来自维护者裁定：内核仓不承载用户态设备实现，内核只留 `emergency_serial`，
用户态 COM2 归 ones。**不是**因为这条 lane 从来没跑通。

### 修正：lane 曾经是绿的（2026-11-28 复审纠正）

    2026-08-18T070346Z-debug-381331  build=production-device-acceptance-completion
      dump.txt 含四条标记：COM2 claim verified / COM2 driver READY verified /
      COM2 serial service verified / COM2 owner-death recovery verified
    2026-10-01、2026-10-02 另有三次同 profile 运行

真正的现状是：**它自 2026-10-02 起没有再被执行**。近期尝试（含 2026-11-28）在
`com2.log` 末尾停在 `BdsDxe: starting Boot0001`、`capture: partial`、
`runner_terminal.exit_reason=timeout`——内核根本没起来，属于运行环境/启动失败，
不能读作"设备路径不可达"。初版文档写"早已不可达"是错的，已改。

### 能力净损失（必须补偿）

删除后仓库里不再有"production root 内 spawn 用户态设备驱动 + owner-death 回收"的证明。
ones 的 `device_claim_probe` 走 claim（将随 G4 删除），`ps2_probe` 只覆盖 grant PIO/IRQ。
补偿验收：ones 侧用 grant 在 root 内跑通 COM2（PIO+IRQ）与 owner-death 回收并归档 run id，
**必须在 G4 删 claim 之前存在**。已登记在 `current_todo.md`。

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

## 残留（2026-12-13 已清理 Makefile/init/checker 侧）

    user/init/production_init.c           ZERO_PRODUCTION_DEVICE_ACCEPTANCE 三元 → 常量
                                          （slot_count=1、waitset capacity=2）
    mk/kernel.mk                          device-acceptance profile 分支、两个 inject-mask
                                          守卫、-DZERO_PRODUCTION_DEVICE_ACCEPTANCE 全部删除；
                                          profile 白名单只剩 generic
    mk/bundle-config.mk                   两处 -DZERO_PRODUCTION_DEVICE_ACCEPTANCE 删除；
                                          SMOKE_INJECT_MASK 保留（registry_child.nasm 用它造注入点）
    scripts/check-production-init.py      profile 白名单 → generic
    scripts/check-member-artifacts.py     变体排除注释同步为“成员无条件进映像”

判据：`build production-generic` PASS、`check repository` 19/19、
五个 production smoke 全 PASS。`grep -rn ZERO_PRODUCTION_DEVICE_ACCEPTANCE src include user mk scripts`
零命中。

## 仍未完成

`tools/scaffold` 里仍有 lane 的字符串分支：`capture.py:75`、`config.py:462`、
`release.py:852/856/927`、`production_runner.py:441/822/829/1148-1187`，以及
`tests/test_production_runner.py`、`tests/test_release.py` 里的 `"device-acceptance"` 夹具参数。
它们是**校验器/夹具的 profile 形参**，与构建面已解耦：即使把这些字符串删掉，也不改变任何
现有 gate 的判据。清理要连带改三个测试文件，单独一片做。

## 与 G4 的关系

claim 的 production 消费者已归零。G4 剩下的是纯删除：`claim*.c`、`catalog*.c`、`publish.c`、
class 形状表、`physical_resource_registry` 的 device_identity/device_generation。
`pci_window_probe`、`publish_probe` 与 ones 侧探针是最后一批 device syscall 消费者。

## 不做

- 不在内核仓重建任何用户态设备驱动（包括 COM2 与 VGA 成员）。
- 不为已删 lane 保留 compatibility identity、profile 别名或 wrapper。
