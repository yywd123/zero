# Zero 全模块正式发布审计

> 历史审计说明：P0/P1/P2/P3 正文记录 2026-07-23 发现问题时的代码快照，不是当前问题
> 清单。保留下文原始证据用于说明整改来源；当前事实只看紧随其后的状态表、
> `doc/status/current.md` 和各专题 Gate 文档。

日期：2026-07-23

本报告依据 `doc/engineering/review-standard.md`，由十二个独立模块审查任务并行完成，再由主审
交叉复核、去重和调整严重度。审查对象是当前完整工作树，不只包含已经对外宣称完成的能力，
也包含 `ipcbuf`、`wqueue`、uACPI runtime binding、诊断驱动和发布脚本等基础或未完成设施。

当前结论（2026-07-24）：**历史 P0/P1 以及 Release 长压测随后发现的两项 scheduler P1 均已
整改，AP partial-start fail-stop P1 也已关闭，Phase 2 代码候选的软件 Gate 已通过。**
Release 100 轮执行 2700 次、interleaving
10 轮执行 270 次，AHCI masks `8/16/32`、fatal-stop 和 xAPIC fallback 均为 PASS。
这不是正式硬件发布声明：非 OVMF、xAPIC/x2APIC 真机、多 IOAPIC、非零 BSP APIC ID 和
真实 AHCI 失控设备等 Gate 仍未关闭。

## 当前模块 Gate 表

| 模块 | 当前状态 | 当前证据或冻结边界 |
|---|---|---|
| scheduler | 代码 Gate 通过 | 两项 terminal wake/exit P1 已修复；Release 100 轮与 10 轮 interleaving 复跑通过 |
| phase2 core | 通过 | ownership、CLOSING、activation、teardown、remote mapping；host 12/12、QEMU 27 项 |
| virtual memory | 当前软件 Gate 通过 | return-fault、W^X、EXEC_FINAL、direct-map RX/NX 和 TLB/mapping 回归已覆盖 |
| IPC/wait | 内部原型 Gate 通过，ABI 冻结 | blocked wake/destroy/terminate 通过；无 process authority、endpoint/futex 用户 ABI |
| boot/ACPI | OVMF/合成输入 Gate 通过，真机未关闭 | x2APIC/xAPIC partial-start 注入均证明前序 AP 已启动、后续 AP 失败时收到全部 started AP ACK；非 OVMF strict firmware policy 仍需证据 |
| CPU/interrupt | QEMU 软件 Gate 通过，真机未完成 | x2APIC、四核 fatal-stop 通过；xAPIC 2 轮执行 54 次、页数 132/132；真实 APIC/firmware delivery 待验证 |
| device/AHCI | boot diagnostic Gate 通过，正式设备模型冻结 | masks 8/16/32 通过；AHCI 不绑定、不发布块服务，真实失控 HBA 未验证 |
| allocator | 当前规模软件 Gate 通过 | host 12/12、guest allocator reclaim；稀疏高 PFN memmap 是扩展边界 |
| logging/diagnostics | 软件 Gate 通过 | console/log/format 与 SMP fatal-stop 证据均已闭合 |
| syscall/ABI | V1 freeze 证据通过 | 固定 descriptor/state/errno/rights、R10 六参数、exit frame；host 12/12、QEMU 27 项 |
| build/testing | 代码候选 Gate 通过 | scheduler 修复后四组合 build matrix、relocation、Release 100 轮、interleaving、AHCI injection、普通/partial-AP fatal-stop 和 xAPIC 均通过并进入有序 aggregate |
| documentation | 当前事实源已同步 | 不得把下方历史发现计数或旧测试数量当作当前结论 |

## 历史 P0：发现时发布阻断（已整改）

### 用户可以通过合法 syscall 让 return-to-user 校验 panic

当前状态：已整改。非法用户返回被转换为目标 process fault 并直接切离；ring3 自 unmap
code/stack、code 去 X、stack 去 W 的定向用例已经进入 27 项 guest matrix。

`MEMORY_UNMAP`/`MEMORY_PROTECT` 允许当前 process 修改自己的 mapping；如果调用方撤销当前
RIP 所在代码页，或撤销当前 RSP 页的写权限，syscall 完成后的 `validate_user_return()` 会把
无效用户返回 frame 当作内核不变量破坏并直接 panic。

证据：

- `src/kernel/syscall.c:288-297`
- `src/mm/memory_capability.c:66-84`
- `src/arch/x86_64/kernel/intr.c:162-191`

这是普通用户权限内可稳定触发的全内核停止。无效用户返回状态必须转换成 process fault：
原子进入 DYING，记录 fault reason，并直接通过 interrupt-frame scheduler path 切离；只有内核
自己构造出非法 kernel return frame 才允许 panic。

定向 Gate：ring3 自 unmap code、自 unmap stack、code 去 X、stack 去 W，均只能终止调用
process，其他 CPU/process 必须继续运行且页数回到基线。

## 历史 P1：发现时发布阻断

### 1. thread capability 安装失败与 terminate 并发双重回收（已整改）

当前状态：失败撤销已进入 scheduler/process 唯一状态机，`cap_install_fail` 定向用例通过。

`thread_create()` 已把 INERT thread 发布到 process list 后，capability install 失败会调用不持
`sched_lock`、不重新判态的 `thread_destroy_inert()`；并发 terminate 可以把同一 thread 排入
reaper，最终形成重复摘链、重复释放 kernel stack、重复扣计数和引用破坏。

证据：`src/arch/x86_64/kernel/sched.c:674-710`、`:513-585`、`:1037-1073`。

失败撤销必须进入 scheduler/process 唯一状态机和唯一回收 owner。

### 2. thread start 没有最终重新验证 RIP/RSP mapping（已整改）

后续实现已把最终 RIP/stack mapping 验证、scheduler reference、首次 process 激活和 thread
发布合并到 `thread_start()` 的同一锁域事务；失败返回 `-EFAULT`，不激活或 enqueue。

context 只在 create 时验证；create 后 mapping 可以 unmap/protect，`thread_start()` 仍会 enqueue。
首次返回用户态时再由通用 validator panic，构造期错误因此升级为 kernel crash。

证据：`src/arch/x86_64/kernel/sched.c:261-388`、
`src/arch/x86_64/kernel/intr.c:162-191`。

最终 context 验证、首个 process 激活和 thread 发布必须组成一个事务；失败返回 `-EFAULT`，
不得部分 enqueue。

### 3. kernel image 通过 direct-map RWX alias 执行（已整改）

后续实现新增 `paging_direct_map_finalize_nx()`：kernel text 页拆分并验证为 RX，其余普通
direct-map 页收紧为 NX；AP bootstrap 的临时执行页也在 AP 启动完成后验证为 RX。

early direct-map leaf 默认带 `PAGE_RW`，包含 text 的 2 MiB leaf 只清 NX、没有清 RW；内核又从
该 higher-half direct-map 地址执行。因此正常启动即存在 writable+executable text，边界 leaf
内的其他数据也可能 RWX。

证据：`src/arch/x86_64/boot/early_pagetable.c:39,201-220`、
`src/arch/x86_64/kernel/paging.c:197-224`、
`src/arch/x86_64/boot/efi_entry.c:201-210`。

正式方案应使用独立 section-aware image mapping：text RX、rodata R+NX、data/bss RW+NX，
普通 physical direct map 全 NX，并验证 CR0.WP。

### 4. ACPI namespace 初始化失败后继续 discovery/bind（已整改）

后续实现让 namespace load/initialize/interrupt-model 错误传播到 `kernel_main`，任何失败都在
device discovery 和 driver bind 前 fail-stop。

namespace load/init 失败只打印，interrupt model 返回值被忽略，主启动链仍无条件发现设备并
绑定驱动。损坏 AML 或部分初始化状态会被转化为二次 fault 或错误硬件访问。

证据：`src/arch/x86_64/acpi/acpi.c:440-449`、
`src/arch/x86_64/main.c:118-124`。

当前架构依赖 ACPI，应使用结构化返回值并 fail-stop；不得静默进入未验证的 degraded mode。

### 5. ACPI 设备发现完全忽略 `_STA`（已整改）

后续 discovery 在发布设备前求值 `_STA`；方法不存在采用规范默认值，失败、not-present、
disabled 或 not-functioning 的节点及其子树均跳过。

所有 namespace DEVICE 都会直接注册/枚举，没有求值 `_STA`。固件标记为不存在、禁用或不可
工作的设备仍可能被访问，PCI root 还可能被重复枚举。

证据：`src/arch/x86_64/acpi/acpi.c:294-392`；uACPI 已提供 `uacpi_eval_sta()`。

需要正确处理方法不存在的默认状态、父节点禁用和 AML 求值失败，并增加状态组合测试。

### 6. IOAPIC 路由目标 APIC ID 固定为 0（已整改）

后续 redirection destination 使用 BSP 的真实 APIC ID；大于 255、需要 interrupt remapping 的
拓扑明确拒绝启动。

redirection high dword 固定为零，而 BSP APIC ID 并没有必须为零的契约。非零 BSP 平台会把
全部外部 IRQ 投递到错误或不存在的 CPU。

证据：`src/arch/x86_64/kernel/ioapic.c:76-86`、
`src/arch/x86_64/kernel/cpu.c:77-79`。

### 7. 未实现 MADT ISO、多 IOAPIC 和 polarity/trigger（已整改，保留真机 Gate）

后续 bounded MADT parser 和 IOAPIC GSI domain 已支持有界多控制器、ISA ISO、polarity 和
trigger；异常/重叠/空洞拓扑 fail-stop。多 IOAPIC 和非零 BSP APIC ID 仍需真机证据。

当前遇到第二 IOAPIC 就拒绝，完全未解析 Interrupt Source Override，所有路由固定 edge/high。
常见 low/level SCI 会丢中断或形成风暴。

证据：`src/arch/x86_64/kernel/ioapic.c:83-120`、
`src/arch/x86_64/acpi/uacpi_binding.c:466-493`。

必须建立 GSI domain，解析 ISO，并把 polarity/trigger/destination 带入 route transaction。

### 8. syscall 第四参数实现为 RCX，违反已确认 R10 ABI（已整改）

后续 dispatcher 与 ring 3 stub 已统一使用 R10，learning 文档也同步到 CONFIRMED ABI。

`CONFIRMED` ABI 明确规定 R10，dispatcher、ring3 stub 和 learning 文档却统一使用 RCX。当前
测试把错误契约固化；未来 `SYSCALL` 指令会覆盖 RCX，两种入口将无法等价。

证据：`doc/roadmap/entry-abi.md:481-506`、`src/kernel/syscall.c:295-309`、
`src/arch/x86_64/bin/integration/common/ring3_smoke.nasm:111-288`、
`doc/learning/interrupt-and-syscall.md:102`。

必须统一迁移到 R10，并加入六参数 register sentinel 测试；修复前不得冻结 ABI。

### 9. self PROCESS_TERMINATE 可以在 DYING 后返回 ring3（已整改）

当前状态：self process/thread terminate 与 exit 统一消费外层 syscall interrupt frame并直接切换，
不会返回 DYING process 的 ring3。

外部 terminate 路径没有区分 caller==target。当前 RUNNING thread 只设置 terminate request；
SMP reschedule 广播排除自己，而 return validator 又允许 PROCESS_DYING，因此 syscall 可以返回
用户态继续运行到下一次本地调度事件。

证据：`src/kernel/syscall.c:164-180`、`src/arch/x86_64/kernel/sched.c:539-640`、
`src/arch/x86_64/kernel/intr.c:169-172`。

self terminate 成功后必须直接走不返回的 frame-switch 路径；DYING process 不得返回 ring3。

### 10. device/driver 模型没有可闭合生命周期

通用 driver 只有 probe，没有 remove/shutdown/quiesce；resource 只有描述没有 claim；device
deinit 不处理 driver_data、链表、children 或硬件活动。当前模型只能定义为启动期诊断器，
不能承载正式设备生命周期、ring3 authority、hotplug 或 DMA。

证据：`include/kernel/device.h:9-45`、`src/drv/bus/driver.c:38-77`、
`src/kernel/device.c:37-44`、`include/mm/resource.h:3-12`。

在建立 DISCOVERED/PROBING/BOUND/QUIESCING/REMOVED 状态机和 resource claim/revoke 前，必须
冻结 driver framework；AHCI、GMBUS、显示路径不得扩展为正式 ABI。

## 历史 P2：架构、错误路径与发布工程

以下列表是发现时被判断为需要关闭或明确冻结的问题；其当前状态由本文顶部表取代：

### 生命周期与 capability

- `KOBJECT_CLOSING` 从未写入；process DYING/thread EXITED 期间普通 lookup 仍视为 LIVE，形成
  公共 lifecycle 与具体 state 双轨。
- process `INERT -> ACTIVE` 与首个 thread start 是两个提交点，违反已确认状态机。
- `memory_object_destroy()` 与 commit/map 缺少 operation gate 和销毁线性化。
- memory object 同时存在 capability/mapping reference 和 `process_adopt_memory_object()` 双轨
  所有权；process finalizer 已开始按资源类型扩张。
- capability table destroy 的“无并发 operation”前置条件无法由 API 验证。
- capability derivation 使用单一全局 IRQ spinlock，所有 process lookup/revoke 被串行；这是
  SMP 扩展和 IRQ latency 风险，应在正式性能 Gate 中测量并收敛。

### memory/IPC

- 远程 mapping 没有 mapping handle/对称 remote unmap；close/revoke memory capability 不撤销
  已建立页表 authority。
- `paging_map()` 实际无条件 replace，却没有通过名称、返回旧 entry 或所有权契约表达。
- `ipcbuf/wqueue` 使用全局可预测 handle，没有 owner/rights/quota；ipcbuf 只允许单 address
  space mapping，wqueue 只保存不拥有的裸数值。
- wait hook 的裸 `wait_lock/context` 生命周期依赖调用方自行 pin；当前 wqueue 做对了，但公共
  接口不足以安全扩展为 endpoint/waitset。

### CPU、异常和诊断

- `#CP/#VC/#SX` 被当作无 error-code 异常，frame layout 错位。
- panic/fatal 只停止当前 CPU，其他 CPU 和 DMA 继续运行，崩溃现场不是 fail-stop。
- log/console 在 IRQ-off 锁内执行最坏数千万到数十亿次串口轮询。
- console register/unregister 没有 membership、引用或 grace period，动态使用可 UAF/破坏链表。

### ACPI、设备和物理内存

- uACPI 没有启用坏 checksum/signature fatal 策略。
- EFI/early page table 依赖 identity-map、root[0] 和 <512 GiB，但入口契约与 README 未完整编码。
- uACPI mutex/event 是启动期忙等，deferred work 未实现；runtime ACPI 必须继续禁用。
- AHCI IDENTIFY 错误回滚遗失在途 CT/buffer，无法 quiesce 时仍可能返回绑定成功。
- AHCI 作为诊断设施却持续保持 bus master 和 DMA engine；必须完成生命周期或探测后完整停止并
  返回未绑定。
- PCI BAR sizing 是无锁破坏性配置事务；只允许在单线程启动枚举期运行。
- EFI memory descriptors 未验证重叠、页对齐和物理地址宽度，可能重复导入同一页到 buddy。
- `page_t` 按最高 PFN 建稠密数组，稀疏高地址 RAM 可能造成巨大连续 metadata 需求和启动失败。

### ABI、构建和文档

- inspect syscall 直接返回内部 enum；thread-create descriptor 固化内核 C 布局且不可尾部扩展。
- 所有 integration variant 共用 `output/esp`，并行 runner 会互相覆盖 bootx64.efi，产生假验证。
- Release guest/matrix 不是固定 Gate；Debug 通过不能覆盖 `assert` 被移除和 `-O2` 差异。
- EFI PE 时间戳不可复现；相同源码重复构建的 `zero.efi` hash 不同。
- PE Base Relocation Directory 为零，只验证了 OVMF 接受自重定位镜像，真实 UEFI 契约未闭合。
- dirty BUILD_ID 不能唯一定位工作树内容，正式 release 应拒绝 dirty tree并生成 manifest。
- README/roadmap phases 仍声称 concurrency Gate 已关闭，与最新审计和架构冻结结论冲突。
- CPU baseline 文档声称 APIC/SSE/FXSAVE 等已 gate，代码实际未完整检测。

## 历史 P3 与基础契约

- `buddy_get_suitable_order()` 对超范围请求返回不能容纳请求的最大 order。
- kmalloc 同时设置 DMA/DMA32 或未知 flags 时静默选择/忽略。
- PCI subsystem ID 字段存在但匹配器忽略。
- GMBUS 使用循环次数超时、无 mutex，失败后仍可能清 hardware ownership。
- stage hook 无 name/order/status/rollback，只能冻结为单一 best-effort firmware capture。
- ACPI 固定 4 个 IRQ vector slot，没有集中 vector allocator。
- wqueue 每次变化 wake-all，存在 thundering herd。
- nanoprintf 开启不需要的 `%n` writeback。
- `sort()` 未约束 `nmemb * size` 可表示性。
- stacktrace resolver usage 写成不存在的 `tool.py`。
- build 的 `-flto` 只在链接参数、`clean` 不完整、`.gdbinit` 可能指向旧 variant。
- integration 输出总测试数但不报告 skipped；inject mask 只是调度 pause，不是资源/硬件错误注入。

## 交叉复核排除项

虚拟内存审查最初提出：`copy_from_user` fault metadata 存在 per-CPU，而线程可在复制期间迁移。
该模型在未来启用可抢占 syscall 或 `SYSCALL` fast path 时确实不安全，但当前唯一生产调用点都
位于 DPL3 interrupt gate；入口清 IF，汇编也保持 `cli`，复制期间不会发生 timer/reschedule
抢占。因此不列为当前 P1。

它仍是明确的迁移约束：一旦允许 syscall 内抢占、显式 schedule 或可迁移 continuation，必须
先把 fixup state 移到 thread，或引入覆盖整个复制区间的 CPU pin/preemption-disable 机制，并
增加 migration+fault 测试。

## 发现时已确认健康的基础

- scheduler prepare -> assembly commit -> deferred finish 对 kernel stack/CR3 ownership 的处理方向
  正确，wake-before-commit 和 reaper quiescence 基础成立。
- per-process capability handle 的 slot+generation、rights attenuation、move 失败保持 source、
  derivation tree 强引用和锁外 cleanup 基础成立。
- address-space active ref、SWITCHING 中间态、mapping strong ref、页表失败回滚与 TLB shootdown
  主协议成立。
- 用户 mapping W^X、NX-by-default、EXEC_FINAL/NO_WRITE seal 基础成立；当时 kernel image
  mapping 尚未达到同等标准，现已由 direct-map RX/NX 整改关闭。
- buddy/SLUB/kmalloc 常规分配与 OOM 返回路径基本一致；主要缺口在 firmware map 导入、稀疏
  metadata 和并发/故障注入测试。
- IRQ unregister 的 mask -> handler clear -> active drain -> uninstall 协议合理。
- QEMU runner 能区分 timeout、panic、guest FAIL 和预期 debug-exit；当前 Debug/Release 构建、
  host tests 和默认 QEMU 压力结果仍是有效的回归证据，但不能覆盖上述定向缺口。

## 历史整改顺序（当前状态由顶部表取代）

建议按以下顺序推进，禁止跨 Gate 扩建：

1. 修复 P0 return-to-user fault policy，增加四类自撤销 mapping 测试。
2. 修复两个 thread P1：失败撤销唯一回收、start 最终验证；同时合并首次 process 激活事务。
3. 落实 `KOBJECT_CLOSING` 和统一 operation gate，再处理 memory object destroy/adopt 双轨。
4. 建立 kernel image section mapping 和 direct-map NX，加入启动 PTE 自检。
5. 完成 IOAPIC GSI/ISO/destination 和 ACPI `_STA`/namespace fail-stop，跑异常固件 corpus 与真机。
6. 把 syscall arg4 迁移到 R10，修复 self terminate，版本化 ABI descriptor；此后才允许 ABI freeze。
7. 当前 device/driver、ipcbuf/wqueue、uACPI runtime 保持冻结；先完成 claim/revoke/quiesce、正式
   endpoint/wait registration 和 DMA transaction ownership。
8. 隔离 integration ESP，建立 GCC/Clang x Debug/Release、真实错误注入、可复现 EFI、clean-tree
   manifest 和真实 UEFI/硬件 Gate。
9. README/roadmap 顶部统一标记 `BLOCKED/REOPENED`；全部 Gate 和定向测试通过后才能重新记录
   concurrency/Phase 2 closed。
