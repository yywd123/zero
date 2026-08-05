# Zero

Zero 目前是一个基于 x86_64 架构的内核，当前处于从单体内核向**微内核**迁移的过程中。

**!!本项目目前正大量使用AI生成内容塑造项目架构,实现与文档仍需要大量人工审查!!**

## Zero 当前是什么

- UEFI 引导的 x86_64 内核，支持 SMP（多核）。
- 具备 pmem、buddy、SLUB 与 kmalloc 物理/内核内存管理。
- 仅支持 x86_64 4 级页表；检测到 LA57 固件模式会明确停止启动。支持多核 TLB shootdown 和空中间页表回收。
- 具备抢占式多任务调度器（32 级优先级、per-CPU 状态、deferred reaper）。
- 已跑通 ring 3 process/thread construction、capability、memory mapping、暂停/恢复、
  yield/exit 等 syscall；用户 page fault 只终止本进程。

## 长期目标

Zero 的最终形态是一个以**消息传递和 capability 为核心的微内核**：

- 所有普通可调度线程运行在 ring 3。
- 驱动作为独立 ring 3 进程向其他进程提供服务。
- ring 0 内核只提供执行、内存、IPC、权限、中断和硬件隔离等基础机制。
- 当前仍能看到 ring 0 驱动和单体内核遗留代码，这些将在后续迁移阶段逐步移出内核。

长期架构从 [`doc/roadmap/README.md`](doc/roadmap/README.md) 开始阅读；旧总体计划仅保留在
[`doc/archive/legacy/microkernel-plan.md`](doc/archive/legacy/microkernel-plan.md) 供历史追溯。

## 参考项目

Zero会阅读成熟系统和同类独立内核以理解机制、失败模式与工程取舍，但不会因此继承其内部ABI、对象模型或
兼容承诺。参考项目不是Zero的代码来源或派生关系；所有进入Zero的接口、实现、注释和测试都必须依据本项目
约束独立设计和表达。

| 项目 | 主要参考范围 | Zero保留的差异 |
|---|---|---|
| [Linux](https://kernel.org/) | 调度、并发、内存管理、VFS、设备与成熟硬件机制；同时是长期Linux x86-64用户态兼容profile的语义参考 | 不引入Linux kernel ABI、内核模块或内部对象模型；GPL源码只用于理解机制，禁止复制或近似改写 |
| [Managarm](https://github.com/managarm/managarm) | 微内核系统集成、异步IPC、用户态driver、service discovery、memory view、IRQ和DMA/IOMMU | 保留Zero的slot加generation handle、capability derivation/revocation、transactional spawn/device claim和bounded cleanup |

Managarm专题对照见
[`doc/learning/managarm-comparison.md`](doc/learning/managarm-comparison.md)。参考源码的许可证和独立表达规则见
[`doc/engineering/phase-workflow.md`](doc/engineering/phase-workflow.md)。

## 当前迁移进度

Phase 2和Phase 3的软件Gate已通过，但这不等于完成正式硬件发布：非OVMF固件、多类真机
APIC/IOAPIC拓扑和真实AHCI失控设备证据仍未关闭。Phase 3 V1 在历史 milestone 内固定；clean commit
`f58ca02`已开放memory slice、bounded endpoint create/send/receive/shutdown/inspect、WAIT+absolute deadline、
一次性wait-token cancel以及process-private 32-bit futex wait/wake。`ipcbuf`/`wqueue`仍只是内部原型，
不能视为公开IPC ABI；对应snapshot已由归档commit `7d9ab19`纳入仓库。

Zero 仍处于 pre-production 打地基阶段，尚未承诺正式原生 ABI 兼容。clean milestone 用于保存对应 commit
的验证证据，不自动建立兼容义务；Phase 3、Phase 4 和 Phase 5 的 syscall、rights、descriptor 与 runtime API
均可在 review 后做破坏性重置。新接口先进入 `include/zero/experimental/`，显式 promotion 后才成为 stable
ABI，详见 [`doc/abi/lifecycle.md`](doc/abi/lifecycle.md)。

Phase 4.1 clean commit `3fd9aca`已完成共享freestanding runtime、受限native image、production spawn、registry
actor和supervisor闭环，并归档milestone snapshot；对应历史host表为`28/28`，QEMU integration表为`52 tests`。
Production ready smoke尚未发送真实`WATCH_CREATE`/`RESCAN`，因此不宣称production watch/rescan端到端已跑。

当前active设备接口是Experimental Device epoch 1：Catalog/Scan/View discovery、Proposal/Receipt、atomic claim
commit、bundle以及typed PIO/MMIO/IRQ均已实现。Production ready smoke已验证Experimental Catalog open、COM2
PIO/IRQ claim lifecycle和VGA MMIO claim lifecycle，并校验exact marker、EFI hash与QMP退出。当前GCC/Clang
active host均为`39/39`，Device V1 supplementary host为独立`4/4`。退役`wqueue`专属测试后的默认SMP4
QEMU active profile为`54/54`，并包含3项Experimental Device epoch 1测试；此前56项表的100轮
`5600/5600`只保留为历史证据。Device V1只在显式`5/5`
regression profile中构建。这些结果是
pre-production实现和回归证据，不是stable promotion，也不替代非OVMF或真机验证。

Phase 6的software/QEMU acceptance已关闭，Phase 7设计/复审准备可以开始。按照Phase workflow，Phase 7
implementation entry仍等待当前候选提交并生成clean milestone snapshot。Experimental
Waitset epoch 1提供CREATE/ADD/DELETE/WAIT以及Endpoint READABLE/完整shape WRITABLE、Process EXITED；
Experimental Call epoch 1提供submit/receive/reply/completion read/cancel、finite deadline和exactly-one terminal。
Production init已使用nonblocking maintenance/poll加blocking waitset处理provider Endpoint/Process lifecycle。
Release focused证据为waitset 10轮`60/60`、call/completion 10轮`20/20`，均pages `133/133`。
这些接口仍为experimental；当前dirty tree尚未生成Phase 6 clean milestone snapshot。

旧Phase 5 Device V1 ABI已经`SUPERSEDED`，只作为隔离的机制回归基线保留，不提供兼容层。历史精确接口和
证据见`doc/abi/checkpoints/phase5-device-v1-superseded.md`；当前epoch契约见
`doc/abi/experimental/device.md`与`doc/abi/experimental/device-schema.md`。
当前权威状态见
[`doc/status/current.md`](doc/status/current.md)。
x86_64 最低能力和可选扩展策略见
[`doc/implementation/x86-64-cpu-baseline.md`](doc/implementation/x86-64-cpu-baseline.md)。

文档权威层次见 [`doc/README.md`](doc/README.md)，详细进度见
[`doc/status/current.md`](doc/status/current.md)。各阶段目标与验收条件见
[`doc/roadmap/phases.md`](doc/roadmap/phases.md)。当前experimental native契约见
[`doc/abi/experimental/`](doc/abi/experimental/)，Phase 3历史精确设计见
[`doc/abi/checkpoints/phase3-v1.md`](doc/abi/checkpoints/phase3-v1.md)，后续阶段统一推进流程见
[`doc/engineering/phase-workflow.md`](doc/engineering/phase-workflow.md)。

## 构建与运行

### 依赖

- GCC（默认）或 Clang，均使用 x86_64 ELF target 和 GNU binutils
- NASM
- GNU Make
- OVMF（UEFI firmware，用于 QEMU）
- QEMU（提供 `qemu-system-x86_64`）
- socat（集成测试通过有界 QMP shutdown 使用）

### 普通构建

```sh
make all
```

使用 Clang 时可执行 `make all CC=clang CXX=clang++`。

默认 GCC 输出：`output/obj/debug/x86_64-gcc/zero.efi`；Clang 使用并行隔离的
`output/obj/debug/x86_64-clang/zero.efi`。

### 运行 QEMU

```sh
make build-run
```

这会将 EFI 文件复制到 FAT 镜像并启动 QEMU（4 核、q35 芯片组）。

当前自动发布验证平台是 **QEMU q35 + OVMF**。启动还要求四级分页固件模式、ACPI
MADT/IOAPIC 和 HPET；bootstrap direct-map 能覆盖的最高物理/MMIO 地址低于 512 GiB。
ACPI namespace 或中断拓扑验证失败会明确停止启动。多 IOAPIC、非零 BSP APIC ID 的
算法已实现，但在宣称通用真机支持前仍需要对应平台证据，详见
[`doc/gates/acpi-ioapic.md`](doc/gates/acpi-ioapic.md)。

### 集成测试

```sh
make run-qemu-integration
```

默认命令编译`ZERO_DEVICE_V1_REGRESSION=0`，host测试不发现或链接V1源码。Active profile每轮54项；
永久IRQ vector quarantine当前把同一VM内的安全上限固定为16轮，因此无参数运行预期`864/864`。需要单轮快速回归时使用
`ZERO_TEST_ITERATIONS=1 make run-qemu-integration`。此前默认100轮会越过vector预算并在active Device commit处fail-stop；
在实现certified vector reclaim前不应手动恢复100轮。此前56项表的30轮`1680/1680`和100轮`5600/5600`只作为历史证据保留。
设备epoch 1、被取代V1机制回归与Phase 6定向表分别使用：

```sh
make run-qemu-active-device-integration
make run-qemu-device-v1-regression
make run-qemu-phase6-waitset
make run-qemu-call-completion-integration
```

自动构建后启动 QEMU，正常路径由 guest 自行退出并返回结果。宿主 watchdog 超时后
优先通过 QMP 请求退出；若 QMP 已损坏，最终只终止本次 runner 创建的 QEMU 子进程，
保证测试命令有界返回。

默认使用TCG。仅在本机明确需要KVM压力时可执行：

```sh
ZERO_QEMU_ACCEL=kvm make run-qemu-integration
```

KVM不是默认release Gate，测试流程、seed/injection、skip和证据边界见
[`doc/roadmap/testing.md`](doc/roadmap/testing.md)。

### 单元测试

```sh
make run-unittest
```

当前GCC/Clang active aggregate结果均为`39/39`；Device V1 supplementary host regression为独立`4/4`。
Active覆盖范围包括capability batch/dependency、层级resource domain、
formal wait cleanup ownership、deadline、wait token、memory slice、blocking endpoint、private futex、clocksource、
native image、production spawn、registry/supervisor runtime、lifetime anchor、device claim与Phase 4故障事务。
该命令不是Experimental Device epoch 1的完整QEMU/milestone Gate。

### 里程碑快照

| 范围 | 当前状态 |
|---|---|
| Phase 2 core / syscall ABI / allocator | 新增 remote TLB 定向证据；host `12/12`、QEMU `30` 项、Release 100 轮通过 |
| Boot OVMF | 正常启动与 x2APIC/xAPIC partial-start fatal-stop Gate 通过 |
| IPC/wait/call | Phase 3 ABI在历史 milestone 内固定但尚未stable promotion；clean commit `f58ca02`与snapshot `7d9ab19`保留当时的`25..34`布局。当前Wait、Waitset和Call/Completion均为experimental epoch 1；Phase 6 software/QEMU acceptance已关闭，Release waitset `60/60`、call `20/20`，pages均`133/133`。Clean milestone仍pending |
| Init / spawn / registry | Phase 4.1 clean commit `3fd9aca`及snapshot已完成shared runtime/native image/spawn、双单向registry actor endpoint、descriptor snapshot、death/restart generation 2和supervisor lifecycle；历史host `28/28`、QEMU表`52`项。当前production init已使用waitset event loop；ready smoke仍未发送真实watch/rescan |
| Device / ring3 driver | Active状态为Experimental Device epoch 1；Catalog/Scan/View、Proposal/Receipt、atomic claim、bundle和typed PIO/MMIO/IRQ已实现。Production COM2/VGA claim smoke通过；active host `39/39`，V1 supplementary host `4/4`，默认active QEMU `54/54`，active-only表3项，显式Device V1 regression `5/5`。此前56项表的100轮`5600/5600`为历史证据；旧V1数字不作为active phase证据 |
| AHCI | 仅 boot-time IDENTIFY 诊断；masks `8/16/32` 可恢复错误与 mask `256` quiesce fatal-stop 通过，不绑定、不发布块服务 |
| Logging / CPU interrupt | 普通、注入、xAPIC fallback 和四核 fatal-stop 软件 Gate 通过 |
| Build/release | 本轮四组合 matrix、Release 100 轮、interleaving、relocation、xAPIC 与 fatal-stop 已复跑通过；clean commit 才能生成 manifest |
| 真机 | 非 OVMF、xAPIC/x2APIC、多 IOAPIC、非零 BSP APIC ID、真实 AHCI 异常均未关闭 |

阶段性验证归档入口是 `make milestone-snapshot`。入口不绑定具体 Phase，会依次要求 clean tree、机械静态检查、四组合构建、
Release 长压测、interleaving、AHCI error injection、EFI relocation、xAPIC fallback、
四核普通/partial-AP fatal-stop；正式Gate显式固定TCG。QEMU证明带测试代码的integration variant运行，
随后在私有output中强制重建production variant，经test隔离、ELF/PE契约与可复现性静态检查，并对
最终同hash EFI执行production init smoke，再将其二进制和环境manifest归档到
`milestone-snapshots/<commit>/`；任一
前置 Gate 失败，后续未运行项不能记录为通过。详情见
[`doc/gates/build-and-artifact.md`](doc/gates/build-and-artifact.md)。

该 manifest 会明确写入 `scope=validated-software-qemu-q35-ovmf` 和
`formal_hardware_release=false`。里程碑快照是阶段性开发检查点，不是非 OVMF/真机发布证明；正式硬件支持仍以各设备、
固件和 CPU Gate 中列出的外部证据为准。

## 仓库目录结构

```text
zero/
├── README.md                       本文件
├── Makefile                         构建系统
├── include/                         头文件
│   ├── base.h                       基础宏、类型和工具
│   ├── zero/                        userspace 公共 ABI、runtime 与 experimental schema
│   ├── kernel/                      内核内部机制（process、sched、intr、paging …）
│   ├── service/                     userspace service 私有实现契约
│   ├── mm/                          内存管理（pmem、buddy、slub、kmalloc、memory_object）
│   ├── arch/x86_64/                 x86_64 架构补充头文件
│   ├── drv/                         早期驱动接口
│   ├── efi/                         UEFI 类型定义
│   └── utils/                       低层工具（list、lock、atomic、encoding …）
├── src/                             实现文件
│   ├── arch/x86_64/                 x86_64 架构代码
│   │   ├── boot/                    启动（EFI entry、早期页表）
│   │   ├── kernel/                  调度、中断、页表、APIC …
│   │   ├── mm/                      架构相关内存管理
│   │   └── drv/                     架构相关驱动
│   ├── kernel/                      内核通用实现（分阶段迁移）
│   ├── integration/                 integration框架、模块测试与userspace guest composition
│   ├── mm/                          通用内存管理实现
│   ├── drv/                         通用驱动实现
│   └── third-party/                 第三方代码（uACPI、nanoprintf）
├── user/                            production userspace
│   ├── init/                        production init executable composition
│   ├── runtime/                     userspace syscall/runtime基础实现
│   └── service/                     registry/supervisor syscall backend
├── regression/                      被取代 ABI/实现的物理隔离回归树
├── mk/                              测试与隔离 variant 的 Make 规则
├── doc/                             文档
│   ├── status/                      当前实现、验证边界和下一步
│   ├── roadmap/                     长期架构决策和实施阶段
│   ├── abi/                         ABI 生命周期与历史 checkpoint
│   ├── engineering/                 代码、文档 Review 与 Phase 流程
│   ├── implementation/              当前子系统实现契约
│   ├── gates/                       构建、产物和硬件验证边界
│   ├── learning/                    面向新读者的当前实现导读
│   └── archive/                     历史计划、review 和 Gate 证据
├── unittests/                       单元测试
├── hosttests/                       userspace service/backend host tests
├── milestone-snapshots/             经 Gate 验证并有意跟踪的历史二进制快照
└── scripts/                         Gate、runner 与辅助脚本
```

## 推荐阅读顺序

第一次阅读代码时，建议从高层往下、从简单往复杂。**不要**从 UEFI protocol、LA57 或 TLB shootdown 开始。

```text
README.md
    → src/arch/x86_64/main.c                     内核入口，看初始化顺序
    → include/kernel/process.h                   进程与地址空间契约
    → include/kernel/sched.h                     调度器与线程契约
    → include/zero/abi.h                         公共 syscall 与 descriptor 基础契约
    → include/zero/runtime.h                     userspace runtime 入口
    → include/zero/experimental/construction.h   当前进程构造 ABI schema
    → include/zero/experimental/construction_syscall.h
                                                   对应公共 syscall wrapper
    → src/arch/x86_64/bin/integration/common/ring3_smoke.nasm
                                                   raw syscall/entry 集成测试夹具
    → src/kernel/syscall.c                       syscall 分发与用户态交互
    → src/mm/memory/memory_object.c              用户态内存映射抽象
    → src/arch/x86_64/kernel/sched.c             调度器实现
    → src/mm/pmem.c → buddy.c → slub.c → kmalloc.c  内存管理四层链路
    → src/arch/x86_64/kernel/paging.c            页表操作与 TLB shootdown
    → src/arch/x86_64/boot/efi/entry.c           UEFI 启动编排
    → src/boot/environment.c                     通用 boot_env 状态机与 ledger
    → src/arch/x86_64/boot/efi/environment.c     x86/UEFI provider
    → src/arch/x86_64/boot/early_pagetable.c     早期页表构建
```

完整文档导航见 [`doc/README.md`](doc/README.md)，学习文档见 [`doc/learning/`](doc/learning/)，roadmap 见
[`doc/roadmap/`](doc/roadmap/)。

推进新的实施阶段前，先阅读 [`doc/engineering/phase-workflow.md`](doc/engineering/phase-workflow.md)。该流程要求
先确认前一阶段 Gate，再基于当前文档和实现打磨架构；需要参考 Linux 实现时，会在当次任务中
向用户询问本机 Linux 源码绝对路径，之后才进行 API 文档、公共头文件和具体实现。

## 常见概念入口

- `doc/learning/glossary.md` — 术语表（process、thread、memory object、page table …）
- `doc/learning/architecture-headers.md` — 架构头文件与 `#include_next` 机制
- `doc/learning/memory-layers.md` — 物理内存管理四层（pmem → buddy → SLUB → kmalloc）
- `doc/learning/process-and-thread.md` — 进程与线程模型
- `doc/learning/scheduler.md` — 调度器状态机与并发规则
- `doc/learning/interrupt-and-syscall.md` — 中断、异常和 syscall 路径
- `doc/learning/virtual-memory.md` — 虚拟内存、页表和内存对象
- `doc/learning/capability-and-kobject.md` — capability handle、rights、引用与移动语义
