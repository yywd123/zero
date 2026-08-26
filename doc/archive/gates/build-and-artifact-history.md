# Build / Release Engineering历史Gate

状态：`ARCHIVED; NON-AUTHORITATIVE`

当前Gate见`../../gates/build-and-artifact.md`，当前机制与缺口见`../../engineering/build-test-framework.md`、`../../status/current.md`及
`../../status/current_todo.md`。下文所有实现、迁移、路径、命令和结果只按归档时快照阅读。

状态：**REQUIRED CONTRACT；RELEASE REPOSITORY STABILITY IMPLEMENTATION PENDING；正式硬件发布 PENDING**

本文记录当前Build/Release验证契约和证据边界。历史Phase 2结果见`doc/archive/gates/phase2-core-2026-07-24.md`；历史checkpoint只由
`doc/abi/checkpoints/`和Git记录，不作为当前Gate PASS。

## Required Gate

- `scaffold release milestone`登记GCC/Clang × Debug/Release四个强制Build步骤和对应host Debug步骤；
  BuildResult记录LTO、Release ELF/PE契约和EFI双转换可复现检查。
- `-flto` 同时进入 compile 和 link；Gate 对 GCC object 的 `.gnu.lto_*` 和 Clang LLVM IR
  object 做独立检查，避免只有链接参数的假 LTO。
- kernel 改用 `-fPIC -mcmodel=small`。镜像小于 2 GiB且整体重定位，内部 RIP-relative
  引用不依赖运行物理/高半基址；这同时消除了 GCC large-model LTO 产生未重定位 GOT slot
  的 host crash。
- EFI 时间戳固定为 Git commit 的 `SOURCE_DATE_EPOCH`；同一 ELF 连续转换的 SHA-256 必须
  相同，而且重建结果必须与将被归档的 `zero.efi` 逐字节一致；转换显式包含
  `.production_init`。
- PE 保留一个合法的 DIR64 Base Relocation block，删除了 `entry.S` 的旧伪造 block；默认
  preferred ImageBase 为 16 MiB。旧relocation入口缺少当前ImageSpec要求的manifest和runtime payload，
  已删除且不计入当前Release证据；重建该Gate必须使用完整BuildResult/ImageSpec。
- artifact Gate 拒绝 RWX LOAD、可执行栈、未解析符号、非 `R_X86_64_RELATIVE` 动态重定位、
  缺失 GNU build-id、错误 PE timestamp/ImageBase，以及越界、截断、无 DIR64 或包含未知
  relocation type 的 PE Base Relocation Directory。
- integration object variant包含compiler和mode；seed、iterations、named injection selection和focused
  profile由runtime manifest提供。Scaffold integration run使用私有ESP staging，GCC/Clang或不同测试运行不共享可变的`TEST.MF`。
- production init只由Git跟踪的`production_init.nasm`确定生成到当前`OBJ_DIR`；`container.S`显式
  依赖并`incbin`该variant路径。artifact Gate接收本次生成的bin，拒绝把ignored源码树bin作为输入或
  oracle，并验证start/end符号精确覆盖整个`.production_init` section。
- `clean` 清理整个 generated `output/` 与 NASM `.bin`。仓库不再生成`.gdbinit`或写入开发机绝对路径；
  integration交互调试由Scaffold从当前BuildResult选择精确ELF，并通过命令行`-ex`加载运行时image base。
- Release由`./scaffold release milestone`串行执行。完整事务要求clean worktree，并记录起止
  repository identity；`--only`仅生成`PARTIAL_PASS`，不得生成milestone receipt。当前实现尚未在全部子结果接收点及结束同时验证
  `commit + content identity + dirty=false`，该缺口由`doc/status/current_todo.md`跟踪，因此此项尚未闭合。
- production release构建通过后生成内容寻址`ProductionArtifactSet`，归档ELF、EFI和production init，
  同时绑定BuildResult、Release起始的完整repository identity、OVMF与全部SHA-256。generic production smoke直接启动归档
  EFI并将artifact-set identity和精确EFI hash写入step result。只有完整事务全部通过且repository稳定时，
  Scaffold才生成`scaffold.milestone-receipt.v1`；该receipt明确`formal_hardware_release=false`。
- integration 完成行报告 executed/skipped；Release topology固定1/2/4/8 CPU，单核明确允许并要求
  remote-only skip，2/4/8核要求`skipped=0`。其他正式release targets要求`skipped=0`。
  调度pause与设备资源错误必须由不同typed Gate和marker证明；历史数字mask不是当前Required contract。

## 仍需区分的发布边界

- Milestone receipt只能在已提交、clean HEAD的完整ReleaseTransaction上生成；历史checkpoint不构成当前receipt。
- OVMF nonpreferred relocation 证明了当前自动平台，不替代不同厂商真实 UEFI、不同 MADT/
  IOAPIC 拓扑和真实硬件证据。硬件 Gate 仍需外部测试记录。
- 各测试层级的作用、seed/iteration/injection含义、TCG/KVM证据区别、watchdog分类和失败重放流程见
  `doc/roadmap/testing.md`。正式release targets显式固定`ZERO_QEMU_ACCEL=tcg`；KVM只用于非正式本机压力，
  ambient环境不能改变归档Gate的执行环境。

阶段性验证入口是`./scaffold release milestone`；执行图可由`./scaffold plan release milestone`审计。
ReleaseTransaction固定有序执行xAPIC、fatal-stop、双模式partial-AP fatal-stop、topology和production Gate，
并在`output/scaffold-results/release/<run-id>/`保存逐步日志、argv、状态与最终receipt。production归档位于
`output/scaffold-releases/<artifact-set-identity>/`，generic smoke消费该归档而不是可变的默认构建路径。

这里的receipt用于防止误绕过aggregate、误拿旧产物或把partial run当作完整Gate
证据，并准确连接同一ReleaseTransaction中的Gate、归档与exact-hash smoke。它是同一工作区内的工程防误用机制，不是签名或远端证明，
不声称能抵抗拥有仓库、脚本或构建产物写权限的恶意维护者。
