# 测试、故障注入与自动验收

并发测试的目的不是提高“碰巧复现”的概率，而是验证
`concurrency.md` 定义的 ownership、publication、grace period 和 progress 不变量。
Concurrency Gate 关闭前，任何后续 Phase 的功能测试通过都不构成开工依据。

## 自动退出 Runner

状态：`CONFIRMED`

所有 QEMU integration test 必须自行退出，不依赖宿主发送信号：

```text
success
    -> guest writes isa-debug-exit success code

kernel panic
    -> bounded panic dump
    -> guest writes panic code

guest watchdog
    -> detects test deadline/no progress
    -> writes watchdog code
```

- runner必须配置 `isa-debug-exit`。
- 构建/运行开关使用 `QEMU_INTEGRATION_TEST=1`；Makefile 自动定义 guest 测试宏，并向 `QEMU_EXTRA_ARGS` 追加 `-device isa-debug-exit,iobase=0xf4,iosize=0x04`。
- QEMU integration mode 使用独立 `output/obj/<mode>/<arch>-qemu-integration/` 构建目录，避免与普通构建共享带不同预处理宏的对象文件。
- 每个测试使用 absolute deadline。
- 超时输出 current CPU/thread、wait reason、scheduler state和最后 progress marker。

## 测试层级

- host unit：handle编码、range overflow、rights attenuation、descriptor parser、state helper。
- single-CPU integration：entry、syscall、fault、mapping、seal、IPC、futex。
- SMP integration：ownership、TLB shootdown、revoke、close/lookup race。
- CPU matrix：xAPIC/x2APIC，1/2/4/8 CPU，以及关键可选 CPU feature 组合。
- destructive VM：guard overflow、`#DF`、panic stop、driver death、forced teardown。
- fault injection：allocator/quota failure、target death、timeout和rollback。
- long stress：cap churn、map/unmap、waiters、thread exit和service restart。

## 必测不变量

```text
execution
    no double-CPU thread ownership
    DYING never returns LIVE
    final thread exits process

entry
    reject bad selector/RIP/RSP/RFLAGS/IOPL
    unknown syscall -> -ENOSYS

memory
    zero-fill
    commit rollback
    RWX and W/X alias rejection
    seal irreversibility
    user-copy fault fixup

capability
    stale generation
    move rollback
    recursive revoke
    close-vs-operation

IPC/futex
    no lost wake
    complete attachment transaction
    timeout/cancel/peer-death race
    futex mismatch does not sleep

device
    claim conflict/group expansion
    stale generation
    driver death revoke

lifecycle
    last ref in IRQ
    bounded deferred destructor
    double shutdown prevention
```

## 测试规则

- 并发/fault injection测试记录 deterministic seed，可复现。
- SMP 测试必须支持在状态发布、锁释放、IPI publish/ack、retire/reclaim 边界注入
  preemption、yield 和延迟；仅循环运行同一路径不算充分竞态测试。
- debug build在关键状态转换执行 invariant assertions。
- CPU feature缺失导致 skip必须明确显示，不能静默跳过。
- 每个 Phase有独立自动验收集合，不能只以“能启动”作为完成。
- 每次架构优化必须运行基础路径和fast path等价测试。
- `git diff --check`、强制全量构建和现有 unit tests继续作为每步最低门槛。
