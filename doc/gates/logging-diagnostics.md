# 日志与诊断Gate

状态：下述Phase 2 console实现仍是当前代码已经验证的基线，但其架构已经被取代。删除
kernel console、完成normal logging ring-only迁移、验证用户态发布路径并闭合COM1终态转储
契约前，替代Gate保持打开。

## 当前实现基线

- Console发布受`CONSOLE_SNAPSHOT_CAPACITY`限制，拒绝重复注册；注销时先从registry摘除
  对象，再等待所有active writer pin释放。动态console只有在注销返回后才允许释放。
- 旧实现中的`printk()`和`log_flush()`曾通过console registry向early serial同步发布；该console
  抽象已经过时，迁移目标是删除整个发布路径。正常运行期间内核不初始化、不访问COM1，内存ring
  才是普通kernel日志的唯一记录。
- early serial只保留fatal/panic终态转储所需的底层传输能力。UART初始化必须位于panic/fatal路径，
  由唯一fatal owner在停止其他CPU后重新初始化COM1；正常启动路径不得初始化串口。
- Panic输出不依赖普通log和console锁。当前实现已改为先关闭本地中断、选出唯一fatal
  owner并停止其他已启动CPU；远端NMI只执行per-CPU一次性ACK并halt。owner随后重新初始化
  COM1，输出panic/exception record和结构化stop结果，最后执行debug-exit或halt。
- nanoprintf已禁用`%n`写回。用户指针和用户控制字符串不作为format string；当前
  debug-write syscall每次最多复制127字节，并在使用`%s`前自行补终止符。

这些事实仍可作为当前代码证据，但不能成为cleanup期间保留console registry或同步COM1
发布路径的理由。

## 目标不变量

1. 内核不存在console registry、动态publisher、backend callback或console对象生命周期协议。
2. `printk()`和受限`SYSCALL_DEBUG_WRITE`只向bounded kernel diagnostic ring追加记录。
   syscall必须标记用户来源，不能直接或间接访问COM1。
3. capability保护的reader观察单调record sequence和明确的overwrite gap。reader或
   observability service死亡不能阻塞内核。
4. 普通用户态日志使用用户态IPC；配置后的串口发布使用用户态UART driver和serial service。
5. `printk()`format string必须是内核控制的literal。外部字节串只有在有界复制并终止后
   使用`%s`，或在验证长度后使用`%.*s`。
6. 只有唯一fatal owner可以写COM1。owner先捕获primary context并停止其他CPU，再在panic/fatal
   路径中mask并重新初始化COM1，输出build/image identity、异常信息、寄存器和有界验证的stack trace。
7. primary dump完成后，owner在其他secondary section前尝试有界、fatal-safe的kernel ring
   尾部转储，并包含sequence及overwrite/drop信息。损坏或未commit的record只截断该section。
8. 各secondary dump section相互独立且best-effort。Panic不得获取allocator、scheduler、
   普通日志或设备栈锁；UART永久busy不能阻止terminal halt。
9. 每个dump模块携带独立协议版本。当前已分配`zero.fatal.envelope.v1`、
   `zero.fatal.panic.v1`、`zero.fatal.exception.v1`、`zero.fatal.ist.v1`、
   `zero.fatal.stack.v1`、`zero.fatal.stop.v1`和`zero.fatal.ring.v1`；模块可以独立演进，
   parser不得只依据envelope版本猜测内部layout。

## 当前验证证据

- [x] GCC Debug构建。
- [x] GCC Release构建。
- [x] Host单测证明`%n`不能修改参数，precision-bounded `%s`不会扫描超过给定字段。
- [x] QEMU integration证明重复console注册被拒绝，注销会等待active writer，retired console
      不再收到后续record。
- [x] SMP QEMU panic测试证明best-effort remote CPU stop不递归进入logging或获取普通锁；
      三个远端CPU均确认terminal NMI，日志中不存在`fatal-stop incomplete`marker。
- [x] 四CPU scheduler故障注入运行（`mask=7`，10轮）完成，`failures=0`且页计数
      `131/131`平衡。
- [x] 当时Host单测为12/12通过，包括bounded formatting和`%n`拒绝覆盖。

## 替代Gate

- [ ] 静态检查：production和integration kernel不存在kernel console注册、snapshot/pinning、
      正常COM1输出路径或正常启动期串口初始化。
- [ ] Host/QEMU检查：`printk()`和授权`DEBUG_WRITE`生成带sequence/source metadata的ring
      record；未授权writer失败，overwrite gap明确可见。
- [ ] 用户态检查：attenuated reader可以跨logger重启恢复，并通过用户态UART service发布，
      不阻塞kernel producer。
- [ ] Debug和Release fatal QEMU检查：恰有一个owner停止其他CPU、接管并重新初始化COM1、
      输出完整primary dump、尝试有界ring尾部转储；secondary section失败或UART busy时仍halt。
- [ ] Artifact/oracle检查：普通PASS、boot dump和ready marker不依赖正常kernel COM1输出；
      fatal COM1、用户态serial和completion evidence是可区分的typed channel。

当前迁移进度：唯一owner、stop-first、远端无串口写入、per-CPU一次性ACK、owner重新初始化
COM1以及Debug/Release fatal oracle唯一性检查已经实现。Fatal输出已使用独立versioned
section；panic和普通kernel exception支持已知stack bounds内最多32帧的frame-pointer回溯；
当前global byte ring以odd/even commit generation提供无锁一致性检查，并有界输出最后4 KiB。
Writer和fatal reader都以原子byte access访问并发窗口，payload使用hex编码，日志内容不能伪造
section delimiter。`ring.v1`是内部过渡转储格式，不是未来kernel-log-read ABI。Exact build ID、IST完整GPR、
per-CPU record ring、UART busy注入和正常console删除仍未完成，因此替代Gate保持打开。
