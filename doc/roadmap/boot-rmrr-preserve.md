# Boot 期 RMRR-preserve allowing domain

状态：`CONFIRMED`（2027-01-01 维护者确认并开始实现）

本文件补充 `doc/implementation/vtd-deny-all-activation.md` 的 production
`VTD_DENY_ALL_ACTIVATION` lane：在 activation 前根据 DMAR RMRR 固件事实为
RMRR scope 声明的 requester 建立 boot preserving domain，避免启动期仍活跃的
iGPU 等设备在 deny-all 切换后继续发出的 DMA 触发 fault-stop。它不改变公共 ABI、不开放通用
IOMMU syscall，也不把驱动搬进内核。

## 范围与不变量

- 范围来源只使用 DMAR RMRR 的 `base/limit`（4 KiB 对齐）和 scope；不猜 iGPU
  GTT/stolen/寄存器，不使用 pass-through，不全局忽略 fault。
- 遍历全部 DMAR RMRR scope，按 `(DRHD, requester)` 合并该 requester 的
  RMRR ranges，每个 requester 一个 boot preserve domain；不按 PCI class
  或 BDF 手工白名单筛选设备。
- 每个 boot preserve domain 只 identity-map 其 requester 的 RMRR 覆盖页，
  方向 BIDIRECTIONAL（真机 fault 记录出现 `wr=1`），使用现有 4 KiB leaf
  页表能力；当前真机 iGPU RMRR 为 40 MiB，不需要新增 2 MiB leaf。
- scope 解析失败、target 不是 PCI normal endpoint、requester/DRHD 归属
  不一致或范围未对齐一律 fail closed（activation 失败，不得静默降级）；
  一个 requester 最多合并 8 个 RMRR 范围，超出同样 fail closed。
- boot preserve domain id 从同一个 domain-id 池分配并登记实际占用；
  `device_lease` 分配 domain id 时跳过被 preserve entry 占用的 id，不能复用。

## 顺序

1. `pci_quiesce_endpoints_before_vtd()` 之后捕获 PCI topology snapshot。
2. `vtd_boot_rmrr_prepare()` 解析 DMAR RMRR scope 到 PCI function 和 DRHD，
   形成 RMRR-driven preserve 计划；日志输出
   `vtd: boot rmrr preserve unit=... domain=... requester=... ranges=...`。
3. `vtd_runtime_activate_deny_all()` 在建立 blocked table image 后安装
   preserve context entries（仍指向 blocked 的 requester 保持原样），写回新
   page table，再发布 root/context 表并启用 TE。
4. boot preserve domain 归 Kernel boot reservation；driver 接管时由
   `vtd_allowing_runtime` 校验当前 context 精确等于该 requester 的 boot
   preserve context 后写入新 lease domain context，并按 allow 事务执行
   context/IOTLB invalidate。allow 成功后 `vtd_boot_rmrr_retire()` 再次
   invalidate context 和旧 boot domain 的 IOTLB，成功后销毁 boot table 页
   并清除该 entry 的 domain id 占用；任一步失败都保留 boot entry 和表页，
   不释放无法证明已静默的资源。

## device lease 的 RMRR 处理

`device_lease` 认领的 requester 若被 RMRR 覆盖，不再由 audit 直接拒绝，而是
在认领时把该 requester 对应的 RMRR 范围 identity-map 进自己的 allowing
domain；xHCI 真机的 `0xce601000-0xce620fff` 128 KiB RMRR 属于此类。映射失败
则销毁刚建立的 lease domain 并 fail closed。boot preserve context 到 lease
domain context 的替换只允许精确匹配同一 `(unit, requester)` 的已安装 boot
context，不能接受其他非 blocked 状态。通用 requester audit
（`vtd_requester_audit`）仍保持对 RMRR 的 `-EPERM` 默认行为；只有显式选择
`vtd_requester_audit_with_rmrr()` 的 lease 路径会携带并映射 RMRR 范围。

## 验证

- 真机 DMAR 实测：两条 RMRR 为 `0xce601000-0xce620fff`（xHCI requester
  `0x00a0`）和 `0xd9000000-0xdb7fffff`（iGPU `00:02.0` requester `0x0010`）；
  先前 fault 地址 `0xd9900000`、`0xd9a80000` 均在后者范围内。
- 宿主单测：`make run-unittest` 74/74 通过；`QEMU`：
  `./scaffold debug production-vtd-deny-all-smoke` PASS。
- 真机 clean fail-closed 启动：activation 成功，root xHCI monitor 能完成
  `device_lease_open`、`ALLOW`（替换 xHCI boot preserve context 并 retire
  boot entry）并扫描 26 个 port（本次键盘/鼠标未接，monitor 以 `fail 160`
  结束；没有 iGPU VT-d fault panic）；维护者已确认真机屏幕仍保持点亮。
- 真机 igfx-probe（默认测试路径）在 igfx driver 内置的 `device_lease`
  OPEN/ALLOW/ARM 下运行完整 probe，日志记录 `probe: igfx domain lease=257`、
  `gtt[0]=0xd9800001`、flip/gtt-alias-done、root 退出状态 0；未触发 VT-d
  fault panic。
