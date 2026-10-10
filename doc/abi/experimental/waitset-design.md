# Experimental Waitset epoch 1 contract

状态：`EXPERIMENTAL EPOCH 1 IMPLEMENTED; NOT PROMOTED`

本文记录Phase 6.1首个实现切片的边界。事实源是`include/zero/experimental/wait.h`；当前接口仍为
experimental epoch 1，不构成stable兼容承诺或promotion。

已分配：

- syscalls `0x7f000305..0x7f000308`：CREATE、ADD、DELETE、WAIT。
- `KOBJECT_TYPE_WAITSET = 27`。
- object-local CONTROL/WAIT rights和resource-domain CREATE_WAITSET authority。
- fixed create/add/wait descriptors与16-byte ready record。

Waitset首版不可transfer/delegate，只允许同process capability使用；registration source authority使用
frozen incarnation和REVOKE_ONLY dependency。

## Scope

首版只支持：

- Endpoint `READABLE`。
- Endpoint `WRITABLE`，registration携带完整inline bytes与memory-slice bytes admission shape。
- Process `EXITED`，只在`PROCESS_DEAD`和exit record稳定后ready。
- 每次wait调用一个absolute monotonic deadline和一个可选one-shot wait token。

不支持Device receipt/control、Device IRQ、Futex、notification、call/completion、任意kobject readiness、
edge-triggered、one-shot registration、多个并发waiter或跨process transfer。

长期方向已确认：替代Device ABI的通用`INTERRUPT_EVENT`必须成为waitset source，IRQ/SCI delivery保持
persistent直到exact ACK。该变化属于后续experimental epoch重置，不回填或兼容扩展当前waitset epoch 1。

## Lifetime Model

Waitset kobject持有有界registration metadata。Registration冻结source capability incarnation，持有source strong
reference、frozen authority和capability dependency；handle close/move/revoke不能把registration重定向到复用slot。

每次`waitset_wait`创建一个临时derived `wait_operation`：

```text
one waitset_wait syscall
    -> one scheduler association
    -> one optional deadline participant
    -> one optional token participant
    -> N temporary endpoint/process source participants
    -> one terminal winner
```

Source waiter只在这次wait期间arm。Operation完成后全部source participants detach/settle；registration metadata保留，
下次wait重新在source lock下check-and-arm。首版不实现跨wait调用常驻subscription、event ring或独立waitset-core
reference domain。

## Readiness And Return

Readiness是level-triggered retry hint，不预留Endpoint queue capacity，也不消费Process exit record：

- Endpoint READABLE：queue非空，或receive方向已进入不可能再接收消息的terminal状态。
- Endpoint WRITABLE：给定registration shape的完整request当前可admit；caller醒来后仍必须执行nonblocking send并处理竞争。
- Process EXITED：target已进入`PROCESS_DEAD`；caller使用现有nonblocking Process Wait读取immutable exit record。

Wake只表示至少一个registration可能ready。Syscall恢复后重新扫描registration snapshot并输出当前ready records；不得把
internal `wait_result_t`、participant index、generation、pointer或terminal detail暴露给userspace。

输出容量不足不消费readiness。返回记录标记`MORE`，caller以NONBLOCK重复扫描；private round-robin cursor只在成功copyout后
推进。因为没有kernel event history queue，首版不存在queued overflow、drop、ACK或rescan protocol，中间transition允许
coalesce。

## Mutation And Concurrency

- 一个waitset同一时刻只允许一个active wait；第二个返回`-EBUSY`。
- Active wait期间ADD/DELETE返回`-EBUSY`；首版不实现generation restart或并发mutation。
- ADD必须在source lookup、authority freeze、dependency attach、quota charge和registration allocation全部成功后原子publish。
- DELETE返回时，后续wait不能再arm该registration；它按registration id删除，不依赖原source handle仍有效。
- Source check与waiter attach必须在同一source lock critical section内完成，关闭lost-wake窗口。
- Source callback在source lock下取得operation reference，锁外竞争terminal并settle participant；不得分配、同步drain或调用
  source-specific scheduler cleanup。
- Scheduler只观察一个`wait_operation *`；thread death只终止当前wait，不删除waitset或registrations。

## Deferred Work

以下内容明确推迟：

- Persistent source subscriptions和每registration coalesced event queue。
- Counted/edge notification、overflow sequence和acknowledgement。
- Device one-waiter语义转换及hard-IRQ bounded fanout。
- Futex wait-many；Futex保持compare-and-sleep consuming semantics。
- Event payload、Process exit record或IRQ delivery record内嵌。
- Registration MODIFY、atomic batch、inspect/enumerate、dynamic resize和multiple consumers。
- Stable namespace、低编号syscall、兼容alias或promotion。

## Implementation Sequence And Evidence

实现按以下顺序完成；该顺序保留为后续review和回归定位依据：

1. Synthetic-source waitset core host tests。
2. Waitset kobject/capability/create-control-wait surface。
3. Endpoint READABLE/shape-WRITABLE adapter。
4. Process EXITED adapter。
5. 独立QEMU waitset profile与production-like nonblocking event loop。

验收覆盖lost wake、source-ready-before-arm、timeout/token/revoke/thread-death终止路径、基础ADD allocation/quota rollback、
`MORE`公平扫描、single-active-wait、strict deferred quiescence和page/quota baseline。Handle slot reuse、public copyout
fault后的cursor重试及完整pairwise terminal race仍需单独确定性Gate，不能由现有focused profile外推。
当前focused profile每轮5项内部测试；公共就绪结果已迁外置bundle。迁移后的Debug SMP2证据为5项执行、0跳过、pages`92/92`。
迁移前的Release 10轮`60/60`、pages`133/133`仅为历史证据，不代表当前catalog的Release验证。
