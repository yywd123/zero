# 设备子系统职责边界

Active Experimental Device 实现将通用权威机制与具体硬件策略分离。该边界属于内核内部实现，不改变
公开的 epoch 1 ABI。

## 通用核心

以下通用模块不得识别 COM2、UART、VGA、Bochs 或具体 PCI identity：

- `src/kernel/device/discovery.c`、`discovery_object.c`和`discovery_capability.c`负责通用拓扑记录与权威。
- `src/kernel/device/claim_profile.c`解析通用 userspace profile records；尽管文件名中包含`profile`，它不负责
  具体硬件策略。
- `src/kernel/device/claim.c`负责 proposal、commit transaction和原子 capability publication。
- `src/kernel/device/claim_authority.c`负责 claim生命周期、resource objects、revoke顺序和cleanup debt。
- `src/kernel/device/claim_manifest.c`解析 privileged view、匹配请求的资源子集并记录已选中的内部backend。
- `src/kernel/device/claim_pio.c`、`claim_mmio.c`和`claim_irq.c`实现typed resource authority，不识别具体设备。
- `src/kernel/device/catalog_bootstrap.c`收集通用publication，并把唯一catalog root交付给获授权的初始manager。
- `src/kernel/device/irq_route.c`把调用者提供的ISA IRQ适配到架构路由。

commit必须使用校验immutable view时选出的backend，不得通过resource count、顺序或类型形状推断设备。

## 具体配置（Profile）

`src/kernel/device/claim_profile_backend.c`是epoch 1的具体策略边界，可以了解：

- COM2的16550 identity、PIO区间、ISA IRQ和safe-unowned quiesce顺序。
- QEMU Bochs VGA已验证的PCI identity和已quarantine的scratch-page profile。

每个backend负责校验完整的discovery publication，并提供窄接口`prepare`和`quiesce`。通用authority代码仍
拥有状态转换，只在规定的commit和revoke阶段调用这些操作。

即使新设备拥有相同resource shape，也必须增加显式backend，绝不能回落到已有profile。

具体publication constructor和完整publication validator必须归属于同一个profile owner，并共享identity与
resource常量。platform和driver调用者只提供运行时来源数据，例如已quarantine的physical base；不得复制
profile identity或validation policy。

## 发布（Publication）所有权

platform和driver provider必须在catalog root交付前构造并提交具体publication：

- x86 platform setup发布当前COM2 profile。
- 已绑定的Bochs VGA driver在完成quarantine和physical-resource registration后发布已审计的framebuffer资源。

bootstrap只接受通用publication records。root交付后，它必须拒绝继续publication和重新初始化，并释放creator
reference，使catalog生命周期由capability及其子对象拥有。

driver probe若保留quarantine、registry或catalog状态，必须返回绑定成功。返回未绑定成功的diagnostic probe
不得留下任何持久状态。

## Boot Framebuffer 与显示驱动

未来boot framebuffer不应由Device discovery根据地址形状直接伪装成已绑定显卡资源。`boot_env`交接的
provider-neutral framebuffer descriptor可以由后续consumer包装成`raw_fb`或其他fallback对象；具体显示对象
模型不在这里固定。运行期继续使用时必须由正常physical resource与mapping机制保护其物理extent、cache
alias和active users。该artifact本身不授予PCI config、BAR重编程、mode setting或其他device authority。

显示驱动绑定后，可以用自己的已验证memory resource是否完整包含`raw_fb` exact extent来建立候选关系，
但containment不是ownership证明。接管必须拒绝多设备/多BAR歧义、stale resource generation、cache class
冲突、未受控alias和其他active lease。设备与显示子系统必须提供一条受控关联/接管途径，协调既有writer并
转移或重建resource/mapping ownership；Driver不能直接重复注册或映射同一framebuffer范围。具体transaction
形状和最终display provider模型留待首个真实consumer决定。详细future边界见
`doc/roadmap/boot-environment.md`的“Future Raw Framebuffer 交接”。

## 测试边界

对于Active Experimental Device，`device_test_backend`只替换host环境最底层的PIO、MMIO和IRQ platform
operations。它不选择profile，也不得绕过claim state、capability publication、physical lease、owner lifetime或
cleanup debt。

共享backend类型只保留Active Device host coverage使用的PIO、MMIO、IRQ platform operations与claim prepare观察点；
已退役Device V1 lane的allocator、lock、cleanup-stage和interleave transaction-replacement hooks均已删除。

具体fixture值属于profile模块和profile-focused tests。即使unsupported identity拥有与受支持设备相同的
resource shape，generic core tests也必须验证它会被拒绝。

## 目录归属

Active Device discovery、profile parsing和manifest construction都是kernel components，位于
`src/kernel/device/`，对应头文件位于`include/kernel/device_*`。不能仅因为未来userspace device manager可能消费
该ABI，就把这些实现放进`src/service/`。

## 静态约束

`make check-device-boundaries`目前对claim core、authority、bootstrap、废弃的构建耦合和目录归属执行高信号检查。
上述规范边界比token扫描更宽：审查还必须检查manifest/profile parsing、discovery、IRQ routing和typed resource
adapters。

新增generic Device源文件时，必须复审并在有价值时扩展`scripts/check-device-boundaries.py`。Makefile递归发现
文件只会更新编译收集，不会自动更新架构Gate。
