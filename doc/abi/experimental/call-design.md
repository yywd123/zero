# Experimental Call/Completion epoch 1 contract

状态：`EXPERIMENTAL EPOCH 1 IMPLEMENTED; SOFTWARE/QEMU GATES CLOSED`

本文冻结Phase 6首个call/completion纵切。当前已实现internal exactly-once terminal core、Endpoint
acceptance/reply transaction、nonblocking public ABI、absolute deadline participant和ring3 Gate。
这不构成stable ABI或promotion。

## First Slice

- Existing owner-bound Endpoint作为destination。
- Nonblocking submit、server receive和completion read。
- Inline request/reply，最多256 bytes；不携带capability或memory-slice attachment。
- Accepted call在request可见前已经保留caller completion capability。
- Server receive原子发布一个不可duplicate、不可transfer的one-shot reply capability并dequeue request。
- Receive descriptor只有在syscall返回0时才交付可用的`reply_handle`和request payload；`-EMSGSIZE`只保证
  `inline_length/required_size`有效，其他失败返回后的output字段均未指定。Commit前写入的reserved handle
  数值不可lookup、consume、close或抢占authority。
- Caller completion capability可重复读取immutable terminal record；copyout失败不消费completion。
- Explicit cancel和absolute monotonic call deadline。
- Endpoint owner death、reply capability close/revoke或server process death均参加同一terminal race。

首版明确不包含completion queue、blocking completion wait、completion waitset source、parent/nested call、
forwarding、streaming reply或同步kernel wrapper。

## Terminal Contract

Accepted call恰有一个terminal：

```text
REPLIED
CANCELED
TIMED_OUT
SERVER_DEAD
SERVER_DROPPED
```

Reply、cancel、deadline、Endpoint owner death和reply-authority detach竞争一个`wait_operation` terminal CAS。
Winner先在call lock下写入immutable payload/status，再发布terminal；loser返回already-terminal且不得覆盖payload。
Public record不得暴露`wait_result_t`、participant、kernel pointer或internal generation。

## Lifetime And Acceptance

- 一个underlying call/completion object同时由caller completion capability、queued request、server reply
  capability和in-flight callback references持有。
- Accepted线性化点是completion capability publication与Endpoint request enqueue的单一原子commit。
- Commit前任何allocation、quota、copyin、capability reservation或Endpoint admission失败都不发布handle或request。
- Queue full返回`-EAGAIN`，不创建无observer的accepted call。
- Finite deadline在acceptance commit前只保留quota/global capacity，不进入可过期队列；Endpoint在commit前重验
  absolute deadline，成功commit并释放Endpoint/capability锁后才激活timer。因此deadline不可能先于accepted
  线性化点发布terminal或让过期request进入server queue。
- Completion handle普通close表示abandon observation，不隐式cancel；caller-death policy保留后续review。
- Reply capability首版不可transfer，使用all-detaches dependency；其close、revoke或table destroy产生
  `SERVER_DROPPED`。

## Attachment Gate

Call首版禁止attachments。扩大request/reply attachment前，必须先完成capability-owned opaque escrow，
不能在Endpoint transport storage中新增capability lineage裸指针，也不能复制现有transport-owned batch
transaction形成第二套异步ownership模型。

## Current Core Evidence

`call_completion`以`KOBJECT_TYPE_CALL_COMPLETION=28`提供reply、cancel、timeout、server-dead、
server-dropped和repeatable read。Experimental Call epoch 1分配`0x7f000600..604`，实现submit、receive、
reply、completion read和cancel descriptors及runtime wrappers。Endpoint acceptance将completion capability
publication与enqueue合并为一个commit；server receive将one-shot reply capability publication与dequeue合并为
一个commit；reply使用consume-only publication，保证REPLIED publication先于detach callback。

GCC/Clang host aggregate均为`37/37`；call suite执行64轮reply-vs-cancel确定性并发，Endpoint事务测试覆盖
reserved handle不可见、receive abort不dequeue及consume reply ordering。Finite absolute deadline通过内嵌
deadline participant产生`TIMED_OUT/-ETIMEDOUT`，reply-before-deadline保持`REPLIED`并回收deadline quota。
Public ring3 profile覆盖submit、pending read、receive、reply、repeatable completion read、late cancel、finite
deadline、explicit cancel、reply descriptor copy fault和completion copyout fault。Release 10轮为`20/20`、
pages`133/133`；receive publication rollback和server authority/lifetime death另有确定性host覆盖。
