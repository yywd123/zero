# KVM预实机调试指南

本文定义Zero在进入真机Gate前，如何使用QEMU/KVM进行接近真实CPU执行语义的调试。目标不是把
KVM结果包装成真机证据，而是在可重复、可保留现场的环境中提前发现SMP、APIC、页表、异常入口、
TLB、CPU feature和时序依赖问题。

本文属于工程方法。当前子系统是否通过、哪些真机仍未覆盖，以`doc/status/current.md`和对应
`doc/gates/`文档为准。

## 1. KVM在验证层次中的位置

一次x86虚拟机运行至少包含四层：

```text
Zero guest
    -> QEMU machine/device model
    -> KVM kernel execution backend
    -> host CPU、microcode和host kernel
```

TCG、KVM和真机证明的事实不同：

| Backend | 主要价值 | 不能证明 |
|---|---|---|
| QEMU/TCG | 指令级可观测性、异常链、MMU日志、确定性复现 | host CPU真实执行、KVM ioctl/irqchip路径、真实时序 |
| QEMU/KVM | host CPU执行、KVM LAPIC/irqchip、SMP并发、接近真实feature组合 | 真实主板、固件、SMM、芯片组、物理IOMMU和设备电气行为 |
| 真机 | 最终firmware/chipset/microcode/device组合 | TCG/KVM提供的可重复指令级现场 |

因此推荐顺序是：

```text
TCG基线
    -> KVM同配置
    -> KVM feature变体
    -> TCG诊断性重放
    -> 真机Gate
```

KVM通过是进入真机前的重要过滤器，但不能把Gate中的“真机未验证”改写为“已验证”。

## 2. 运行前记录host基线

KVM结果依赖host。每组证据至少记录：

```sh
uname -a
qemu-system-x86_64 --version
lscpu
test -r /dev/kvm && test -w /dev/kvm
```

发生CPU语义或异常注入差异时，再记录：

```sh
cat /proc/cpuinfo
modinfo kvm
modinfo kvm_intel 2>/dev/null || true
modinfo kvm_amd 2>/dev/null || true
```

正式证据不应只写“在KVM通过”。至少保留host CPU vendor/family/model/stepping、microcode、host
kernel、QEMU版本、KVM模块参数、guest CPU model、SMP数、APIC模式、构建identity和OVMF hash。

## 3. CPU model不是调试开关

常用组合：

```text
-accel tcg -cpu max
-accel kvm -cpu host
-accel kvm -cpu host,-vmx
```

`-cpu host`向guest暴露host允许KVM转发的CPU feature。它适合寻找TCG通用模型无法表现的真实CPU
组合问题，但会降低跨机器可复现性。

`-cpu host,-vmx`只是不向guest暴露VMX。它适合排除nested virtualization参与，不会让异常日志
自动变得更详细，也不会改变QEMU对三重错误的基本捕获能力。AMD host上的对应nested feature和
具体可禁用名称应以`qemu-system-x86_64 -cpu help`及本机QEMU输出为准，不能机械照搬`-vmx`。

调查CPU feature时一次只改变一个变量，并保留同artifact对照：

```text
TCG max SMP4
KVM host SMP4
KVM host,-vmx SMP4
KVM host SMP8
```

不要同时更换compiler、build mode、OVMF、CPU model、SMP和APIC模式，否则无法归因。

## 4. 首先阻止失败现场被重启覆盖

AP三重错误、machine shutdown和guest reset经常表现为“只看到下一轮固件启动”。调查时至少加入：

```text
-no-reboot
-D qemu.log
```

`-no-reboot`使guest reset不再自动开始下一次启动。是否同时使用`-no-shutdown`取决于调查目标：
后者会让QEMU在guest shutdown后停留，适合连接QMP/HMP检查状态，但自动化流程必须有host timeout，
不能因此永久挂起。

Serial、QEMU stderr、QEMU debug log和host terminal reason必须分别保存。不能只保留终端tee后的混合文本：

```text
serial.log
qemu.stdout.log
qemu.stderr.log
qemu.log
runner-terminal.txt
```

Zero的Scaffold Debug事务采用capture-first：失败时先保存原始现场，再运行分析器。新增KVM profile
或CLI override后也必须维持这一顺序。

## 5. QEMU `-d`日志

先查看当前QEMU支持的类别：

```sh
qemu-system-x86_64 -d help
```

### 5.1 KVM初筛

KVM下推荐从小日志集合开始：

```text
-d int,cpu_reset,guest_errors
-D qemu.log
-no-reboot
```

各项用途：

| 项目 | 用途 | KVM限制 |
|---|---|---|
| `cpu_reset` | reset前打印vCPU寄存器状态 | 通常只能看到最终reset附近状态 |
| `guest_errors` | 非法guest操作、部分shutdown/triple-fault提示 | 不保证包含完整异常链 |
| `int` | 中断和异常短记录 | KVM内核内部处理的异常不一定回到QEMU userspace |
| `pcall` | x86 far call/return/exception辅助信息 | 主要对TCG有用 |
| `mmu` | MMU活动 | 主要对TCG有用，日志量较大 |

不要一开始启用`exec,cpu,nochain`。这些选项在TCG中会产生巨大日志，在KVM中也不能替代内核侧
tracepoint。

### 5.2 TCG异常链重放

若KVM只报告最终`KVM_EXIT_SHUTDOWN`，尝试用同一artifact在TCG重放：

```text
-accel tcg
-cpu max
-no-reboot
-d int,mmu,pcall,cpu_reset,guest_errors
-D qemu.log
```

TCG更可能显示：

```text
#PF vector=14, CR2和error code
    -> exception delivery再次失败
#DF vector=8
    -> double-fault delivery再次失败
triple fault / CPU reset
```

TCG不复现不能反证KVM问题不存在。KVM可能暴露host CPU、irqchip、并发或硬件维护accessed/dirty
bit的不同路径。

## 6. QEMU KVM trace events

QEMU自身可列出编译进当前二进制的trace event：

```sh
qemu-system-x86_64 -d trace:help
```

当前常见的KVM相关event包括`kvm_run_exit`、`kvm_run_exit_system_event`、`kvm_ioctl`、
`kvm_vcpu_ioctl`和`kvm_memory_fault`，但具体集合取决于QEMU版本。使用前必须从本机列表确认，
不能把不存在的event写入固定Gate。

示例：

```text
-d trace:kvm_run_exit,trace:kvm_run_exit_system_event
-D qemu-kvm-trace.log
```

这类日志适合确认QEMU userspace观察到的exit reason，例如shutdown、system event、MMIO或异常相关
exit；它不能替代KVM内核中没有退出到userspace的中间过程。

## 7. Linux KVM tracepoints

KVM模式下，guest exception、APIC和vCPU exit的大量状态只存在于host kernel。先检查本机事件：

```sh
sudo ls /sys/kernel/tracing/events/kvm
sudo cat /sys/kernel/tracing/events/kvm/kvm_exit/format
```

若安装了`trace-cmd`，可以在一个终端记录本机存在的事件，在另一个终端启动QEMU：

```sh
sudo trace-cmd record \
  -e kvm:kvm_entry \
  -e kvm:kvm_exit \
  -e kvm:kvm_inj_exception
```

事件名随host kernel和架构变化。不存在`kvm_inj_exception`时，从
`/sys/kernel/tracing/events/kvm/`选择本机实际提供的exception、APIC、MMU或page-fault事件。
不要使用`kvm:*`作为长期默认配置；它可能产生巨大且与问题无关的日志。

记录时注意：

- tracepoint是host全局资源，同机其他虚拟机可能污染结果。
- vCPU ID、host thread ID和guest APIC ID不是同一个命名空间，需要通过QEMU启动信息和时间线关联。
- `KVM_EXIT_SHUTDOWN`通常能证明vCPU进入shutdown/triple-fault类终态，但未必说明第一个异常是什么。
- KVM trace中没有某个exception event，不等于guest没有发生该exception；它可能完全在硬件或KVM内部完成。

## 8. GDB、QMP和HMP

### 8.1 GDB入口

QEMU可使用：

```text
-S -s
```

`-S`让vCPU创建后暂停，`-s`在TCP 1234开启GDB stub。连接后可以加载kernel symbol、查看寄存器、
设置硬件断点并按vCPU切换线程。

AP trampoline位于低物理地址且跨16/32/64-bit模式，调试时要特别注意：

- 实模式地址、protected-mode selector和long-mode virtual address不能混为同一种地址解释。
- GDB在模式切换附近对反汇编架构的自动判断可能错误。
- 软件断点会修改guest代码，不适合验证只读页或代码完整性问题；优先使用hardware breakpoint。
- KVM single-step会频繁退出到userspace，能改变时序；它是定位证据，不是并发通过证据。

### 8.2 QMP/HMP

发生hang而非reset时，保留QMP socket并查询：

```text
query-status
query-cpus-fast
stop
```

HMP中的`info registers`、`info cpus`和`xp`适合临时交互检查。自动化证据应保存请求和响应，不能
只在终端人工观察后写“寄存器正常”。

## 9. AP启动专项检查

AP问题优先按以下时序检查：

```text
BSP准备低内存trampoline和parameter page
    -> trampoline identity/direct-map leaf为RWX
    -> 写CR3、stack、C entry参数
    -> INIT assert/deassert
    -> SIPI vector
    -> AP real mode入口
    -> load temporary GDT
    -> protected mode
    -> load CR3并打开paging/long mode
    -> 设置bootstrap stack、x87/MXCSR、early IDT
    -> 进入普通C入口
    -> 发布CPU_STARTED和ready
    -> 所有AP ready后BSP将trampoline收紧为RX
    -> 所有已启动CPU失效低地址和高半alias TLB entry
```

逐项核对：

| 检查项 | 常见失败 |
|---|---|
| trampoline物理地址和SIPI vector | 地址不在SIPI可表示范围、vector错误 |
| AP CR3 | 超过32-bit trampoline字段、页表未发布、identity mapping缺失 |
| temporary GDT | limit/base错误、descriptor accessed bit触发写入只读页 |
| early IDT | 空IDT导致首个异常直接升级，gate offset或selector错误 |
| stack | 未映射、不可写、不canonical、多个AP共享同一stack |
| CR0/CR4/EFER | 模式切换顺序错误、NXE/PAE/PGE或SSE状态缺失 |
| trampoline权限 | AP仍启动时过早RX，或全部ready后长期保持RWX |
| TLB收敛 | BSP修改PTE但AP保留旧RWX translation |
| readiness | 缺少release/acquire、参数页被下一个AP过早覆盖 |
| APIC模式 | xAPIC目标ID截断、x2APIC状态转换非法、ICR pending覆盖 |

临时GDT descriptor预置accessed bit和提供非空early IDT属于defense in depth，不能替代AP启动阶段
trampoline必须可写的权限契约。

## 10. 三重错误调查模板

看到guest reset、QEMU status 0或`KVM_EXIT_SHUTDOWN`时，不要立即断言“三重错误已定位”。按以下顺序
收集证据：

1. 加`-no-reboot`确认不是正常reboot路径。
2. 保存`cpu_reset,guest_errors,int`日志和QEMU stderr。
3. 确认哪个vCPU最后运行、其RIP/CR0/CR3/CR4/EFER/CS/SS/RSP/IDTR/GDTR。
4. 检查是否发生在AP SIPI后、普通C入口前。
5. 用TCG的`int,mmu,pcall`尝试恢复第一个exception。
6. 用KVM tracepoint确认最终exit和可能的exception injection。
7. 检查fault address所在PTE及identity/high-half alias是否共享预期leaf。
8. 只改变一个条件重跑，例如RWX、SMP数、xAPIC/x2APIC或`host,-vmx`。

结论应区分：

```text
observed: vCPU以KVM_EXIT_SHUTDOWN结束
supported inference: 符合triple-fault/shutdown终态
root cause evidence: 首个#PF写入temporary GDT所在只读页
remaining uncertainty: KVM未暴露完整#PF -> #DF注入链
```

不能只凭“改成RWX后通过”就删除GDT、IDT、CR3和stack检查；修复可能只是改变时序或掩盖另一个
异常入口问题。

## 11. Scaffold接入要求

权威Debug运行应进入Scaffold，而不是长期依赖手写QEMU或Make命令。当前内置KVM预实机profile为：

```sh
./scaffold debug qemu-kvm-host-smp4 --output on-failure
./scaffold debug qemu-kvm-host-smp8 --output on-failure
./scaffold debug qemu-kvm-host-no-vmx-smp8 --output on-failure
```

Profile catalog未覆盖的单变量实验可以使用typed CLI override：

```sh
./scaffold debug qemu-topology-smp4 \
  --accel kvm --cpu host --smp 4 --qemu-timeout 60 \
  --output on-failure
```

KVM预实机profile和typed CLI override遵守：

- `accel`、CPU model、SMP、timeout等覆盖进入normalized RunSpec。
- 显式覆盖逐项写入manifest的`run_overrides`，最终RunSpec产生新identity，并进入receipt绑定和rerun command。
- BuildResult只在build identity一致时复用；run override不能污染artifact identity。
- 不开放任意环境变量透传，不允许覆盖oracle expected count、skip或PASS合同。
- `host,-vmx`等CPU字符串原样记录，但profile必须同时记录host CPU identity。
- KVM不可用时明确失败，不能静默fallback到TCG。
- QEMU `-d`类别、`-D`输出和host KVM trace artifact需要成为有角色的evidence，而不是散落临时文件。
- Release Gate继续使用提交到`scaffold.toml`的固定profile；本地override不能冒充发布证据。

当前Scaffold会把host kernel、CPU identity、microcode和KVM模块参数写入KVM Debug manifest。QEMU
stdout/stderr拆分、角色化`-d`日志、host trace artifact以及override对应的持久化ImageResult仍未完成；因此
现有KVM profile属于可追责的预实机调试证据，不自动满足正式硬件或release publication Gate。

常用组合必须回到固定Scaffold profile；CLI override只保留为有完整记录的临时调查手段。Release Gate仍不得
消费本地override。

## 12. 进入真机前的最低矩阵

与CPU、APIC、SMP、页表或异常入口相关的改动，至少建议覆盖：

| 运行 | 目的 |
|---|---|
| TCG `max` SMP1 | BSP和无remote路径 |
| TCG `max` SMP2/4/8 | 可观测SMP矩阵和高核数启动 |
| TCG `max,-x2apic` SMP4 | xAPIC fallback |
| KVM `host` SMP4 | host CPU与KVM基础路径 |
| KVM `host` SMP8 | 高核数INIT/SIPI、TLB和时序 |
| KVM `host,-vmx` SMP4或8 | 排除nested VMX暴露影响 |
| KVM host的xAPIC变体 | KVM irqchip和目标ID边界 |
| 真机xAPIC与x2APIC各至少一台 | firmware/chipset最终Gate |

某项因host不支持而未运行时记录为未覆盖，不得silent skip。

## 13. 证据清单

一次可review的KVM调查至少包含：

- exact commit和dirty状态。
- BuildResult、artifact hash、OVMF hash和RunSpec identity。
- host kernel、QEMU、KVM模块和CPU identity。
- 完整QEMU argv或Scaffold rerun argv。
- accel、CPU model、SMP、APIC模式、seed、iterations和injection。
- serial、QEMU stdout/stderr、`-d`日志、QMP transcript和terminal reason。
- 使用过的host tracepoint及其format。
- 首个已知错误、最终退出类别和二者之间尚未证明的部分。
- TCG/KVM/真机各自覆盖与未覆盖范围。

预实机调试的目标不是获得更多日志，而是建立一条可复现、可归因、不会把虚拟化结论扩大为真机
结论的证据链。
