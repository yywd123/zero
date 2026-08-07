# Build / release engineering Gate

状态：**CODE CANDIDATE SOFTWARE GATE PASS；正式硬件发布 PENDING**
（2026-07-24）。构建产物门禁已经机器化；固定 Release
guest 曾在第 56 轮暴露两项 scheduler terminal wake/exit P1，修复后相同 100 轮和
interleaving Gate 均已通过。该状态只覆盖仓库代码和 QEMU 自动 Gate，不替代真机支持矩阵，
也不代表 dirty 工作树可以生成正式 manifest。下方 27 项与 30 项记录均为 Phase 2 历史证据；
当前 Phase 3 的 42 项里程碑证据见后文。

## 仓库内已闭合的门禁

- `make build-matrix` 固定执行 GCC/Clang × Debug/Release 四组合的强制全量构建、host
  tests、LTO 实效检查、ELF/PE 契约检查和 EFI 双转换可复现检查。
- `-flto` 同时进入 compile 和 link；Gate 对 GCC object 的 `.gnu.lto_*` 和 Clang LLVM IR
  object 做独立检查，避免只有链接参数的假 LTO。
- kernel 改用 `-fPIC -mcmodel=small`。镜像小于 2 GiB且整体重定位，内部 RIP-relative
  引用不依赖运行物理/高半基址；这同时消除了 GCC large-model LTO 产生未重定位 GOT slot
  的 host crash。
- EFI 时间戳固定为 Git commit 的 `SOURCE_DATE_EPOCH`；同一 ELF 连续转换的 SHA-256 必须
  相同，而且重建结果必须与将被归档的 `zero.efi` 逐字节一致；转换显式包含
  `.production_init`。
- PE 保留一个合法的 DIR64 Base Relocation block，删除了 `entry.S` 的旧伪造 block；默认
  preferred ImageBase 为 16 MiB。`make run-qemu-relocation-gate` 另生成 ImageBase=0 的镜像，
  迫使 OVMF 非首选装载，用真实启动证明 relocation directory 被消费。
- artifact Gate 拒绝 RWX LOAD、可执行栈、未解析符号、非 `R_X86_64_RELATIVE` 动态重定位、
  缺失 GNU build-id、错误 PE timestamp/ImageBase，以及越界、截断、无 DIR64 或包含未知
  relocation type 的 PE Base Relocation Directory。
- integration object variant包含compiler、mode和Device V1 supplementary regression；seed、iterations、inject mask和focused
  profile由runtime manifest提供。Scaffold integration run使用私有ESP staging，GCC/Clang或不同测试运行不共享可变的`TEST.MF`。
- production init只由Git跟踪的`production_init.nasm`确定生成到当前`OBJ_DIR`；`container.S`显式
  依赖并`incbin`该variant路径。artifact Gate接收本次生成的bin，拒绝把ignored源码树bin作为输入或
  oracle，并验证start/end符号精确覆盖整个`.production_init` section。
- `clean` 清理整个 generated `output/` 与 NASM `.bin`；`.gdbinit` 是 ignored generated file，
  不再提交开发机绝对路径，需要时由当前 variant 强制重写，`check-gdbinit` 校验其精确 ELF
  路径。
- 不再公开独立archive或receipt make target；`milestone-snapshot`在同一shell完成全部Gate、full-commit
  production重建、静态校验、同hash production smoke和归档调用。smoke通过后才内联生成一次性临时
  receipt，绑定commit/tree、随机nonce、实际`OBJ_DIR`
  artifact路径与hash、TCG和本次实际完成的Gate profile；归档脚本严格消费并删除receipt，缺失、格式
  错误、HEAD/tree或artifact不匹配均失败。clean tree 才能按完整 Git commit/tree、工具
  版本、OVMF hash、SOURCE_DATE_EPOCH、ELF build-id 和 ELF/EFI SHA-256 生成 manifest。
  manifest 明确标为 QEMU/q35/OVMF code candidate，不得冒充正式硬件发布。
- 归档先复制到同一文件系统的临时目录，重新执行 artifact validation、计算归档副本 hash，
  再原子 rename；目标 commit 目录已存在时拒绝覆盖，失败不会留下“manifest 已写但 artifact
  尚未复制”的半归档。
- integration 完成行报告 executed/skipped；Release topology固定1/2/4/8 CPU，单核明确允许并要求
  remote-only skip，2/4/8核要求`skipped=0`。其他正式release targets要求`skipped=0`。
  调度 pause（mask 7）与 AHCI allocation/timeout error injection（mask 8/16/32）已拆为不同
  Gate，三种 AHCI 错误要求分别出现对应路径 marker，不能把 pause 当真实资源错误。

## 2026-07-24 Phase 2 历史实测证据

- `make build-matrix`：四种 compiler/mode 组合全部完成；每组 host tests `12/12`，LTO、
  artifact 与 reproducibility Gate 全部 PASS。
- `make run-qemu-relocation-gate`：ImageBase=0，OVMF 将 kernel 装载到非零地址；4 vCPU、
  seed 424242、2 iterations、27 tests，`executed=54 skipped=0 failures=0`，页数 `131/131`。
- `make release-guest-gate`：历史运行曾在第 56 轮暴露 scheduler P1；两项整改后使用相同
  Release/O2/LTO、4 vCPU、seed 1592594996、100 iterations 复跑通过：27 项，
  `executed=2700 skipped=0 failures=0`，页数 `131/131`。历史 panic marker 为：

  ```text
  sched: wake non-blocked thread=... state=6 owner=4294967295
  ```

- `make release-interleaving-gate`：Release、mask 7、10 iterations，27 项共执行 270 次，
  `skipped=0 failures=0`，页数闭合。
- `make release-error-injection-gate`：AHCI masks `8/16/32` 三组全部通过，对应 marker、无绑定
  和页数平衡均满足。
- scheduler 修复后的最终 `make build-matrix` 再次通过 GCC/Clang × Debug/Release 四组合；
  每组 host 12/12、LTO、artifact 和 reproducibility 检查均为 PASS。
- `make run-qemu-fatal-stop` 通过。
- `make release-partial-ap-fatal-stop-gate` 在 x2APIC 与 xAPIC 两种模式均通过；AP1 已启动、
  AP2 尚未启动时的受控 panic 收到全部 started remote CPU ACK。
- xAPIC fallback（`max,-x2apic`、4 CPU、2 iterations）通过：27 项共执行 54 次，0 skip、
  0 failure，页数 `132/132`。
- `make check-clean-tree`：当前开发工作树 exit 2 并列出 dirty paths，拒绝行为符合契约。

## 仍需区分的发布边界

- milestone manifest 只能在已提交、clean tree 的验证快照上生成；Phase 3 已在clean commit
  `f58ca02`完成，并由commit `7d9ab19`归档对应snapshot。
- OVMF nonpreferred relocation 证明了当前自动平台，不替代不同厂商真实 UEFI、不同 MADT/
  IOAPIC 拓扑和真实硬件证据。硬件 Gate 仍需外部测试记录。
- 各测试层级的作用、seed/iteration/injection含义、TCG/KVM证据区别、watchdog分类和失败重放流程见
  `doc/roadmap/testing.md`。正式release targets显式固定`ZERO_QEMU_ACCEL=tcg`；KVM只用于非正式本机压力，
  ambient环境不能改变归档Gate的执行环境。

阶段性验证归档入口是 `make milestone-snapshot`。该入口不编码 Phase 名称；它在单一有序 recipe 开始时快照 HEAD
并检查 clean tree，依次执行全部 Gate，结束时再次检查 HEAD 未变化且工作树仍 clean，才以
起始 commit 归档 `milestone-snapshots/<commit>/` 下的二进制与 `manifest.txt`。aggregate 显式包含
`release-xapic-gate`、`release-fatal-stop-gate` 与双模式
`release-partial-ap-fatal-stop-gate`和`release-topology-gate`；外层传入 `make -j` 也不能打乱顺序。
integration Gate之后以full commit `BUILD_ID`构建最终production variant，先静态校验，再对精确EFI
hash运行production ready smoke；receipt与manifest记录该smoke hash及
`archived_artifact_qemu_tested=true`。该快照仍不是正式硬件发布
manifest；目录独立于 `output/`，不会被 `make clean` 删除。

这里的receipt用于防止误绕过aggregate、误拿旧产物或把其他一次运行的公开HEAD字符串当作本次Gate
证据，并准确连接同一命令中的Gate与归档。它是同一工作区内的工程防误用机制，不是签名或远端证明，
不声称能抵抗拥有仓库、脚本或构建产物写权限的恶意维护者。

## Phase 3 42项里程碑证据

- clean commit `f58ca02`的永久guest表为42项；Release 100轮为
  `executed=4200 skipped=0 failures=0 pages=131/131`。
- Release injection mask `7` 10轮通过，并另有30轮`executed=1260`压力通过；1/2/8 CPU、xAPIC、
  EFI relocation、四组合构建、LTO、artifact test-isolation和EFI reproducibility均已闭合。
- 对应production artifact与manifest由commit `7d9ab19`归档；QEMU只直接启动integration variant，
  production artifact的边界仍是test隔离、ELF/PE契约和可复现性静态检查。

## Paging/TLB Phase 2 历史复验补充

新增 `remote_tlb` 后，当时的 guest 表为 30 项。该轮完整复验结果：

- `make build-matrix`：GCC/Clang × Debug/Release、host `12/12`、LTO、artifact 和 EFI
  reproducibility 全部 PASS。
- `make release-guest-gate`：100 iterations，
  `executed=3000 skipped=0 failures=0 pages=131/131`。
- `make release-interleaving-gate`：10 iterations，
  `executed=300 skipped=0 failures=0 pages=131/131`。
- `make release-xapic-gate`：2 iterations，
  `executed=60 skipped=0 failures=0 pages=132/132`。
- `make run-qemu-relocation-gate`：2 iterations，
  `executed=60 skipped=0 failures=0 pages=131/131`。
- `make release-error-injection-gate`：masks `8/16/32` 各执行 30 项且页数闭合；mask `256`
  命中预期 AHCI quiesce fatal-stop。
- emergency serial 整条 record 共享预算后，普通 fatal-stop 与双模式 partial-AP Gate PASS。

压力复验同时修复了 shootdown 读取 residency snapshot 的自等待风险：TLB receiver 可能在本
CPU odd-generation CR3 commit 中断窗口运行，sender 也可能与另一 sender 形成 stable-snapshot
环等。TLB 路径现在不等待 snapshot 变为 stable even；odd 或前后变化一律保守视为 target/flush。
mailbox/ACK wait 使用 1 秒 monotonic deadline，并保留 clocksource 不可用时的固定自旋兜底。
