# Experimental Call/Completion epoch 1 contract

状态：`EXPERIMENTAL EPOCH 1 IMPLEMENTED; RECEIVE OUTPUT CORE GATE CLOSED`

本文冻结Phase 6首个call/completion纵切。当前已实现internal exactly-once terminal core、Endpoint
acceptance/reply transaction、nonblocking public ABI、absolute deadline participant和ring3 Gate。
这不构成stable ABI或promotion。

## First Slice

- Existing owner-bound Endpoint作为destination。
- Nonblocking submit、server receive和completion read。
- Inline request/reply，最多256 bytes；不携带capability或memory-slice attachment。
- Accepted call在request可见前已经保留caller completion capability。
- Server receive原子发布一个不可duplicate、不可transfer的one-shot reply capability并dequeue request。
- Receive descriptor只有在syscall返回0时才交付可用的`reply_handle`和request payload；`-EMSGSIZE`回写
  fixed prefix，但只有`inline_length/required_size`具有新输出语义。Fitting receive任意非零返回都保持
  完整descriptor逐字节不变，不能把
  reserved handle提前写入用户内存后用“output未指定”掩盖commit失败。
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

## Receive Output Transaction

状态：`IMPLEMENTED`

Server receive先组装完整kernel snapshot并prepare有界RAM output transaction，再prepare可回滚server binding。
Binding状态为`UNBOUND/PREPARED/COMMITTING/COMMITTED`。Prepare在capability锁外通过正常lifetime API安装
可重试subscription；precommit最终检查成功后附加一次性participant并只使用Call private leaf，postcommit可按既有Call leaf -> wait participant
leaf顺序结算terminal，不在capability锁内取得lifetime lock或其他ranked lock。

Capability层完成全部fallible table validation后执行precommit callback。它先在Call leaf lock下检查death pending：
若server已死，在output发布前返回`-EPEERDEAD`并允许其他server重试；否则进入`COMMITTING`并发布fixed prefix与inline
output spans。其后reply capability publication与request dequeue必须不可失败。`COMMITTING`期间的新death只记录
pending，postcommit先dequeue再进入`COMMITTED`并结算terminal。Future reply handle可能被共享alias提前读到但仍
不可lookup；kernel不承诺user bytes与kernel state具有单一全局原子瞬间。

Output prepare失败不建立server binding。Binding prepare或capability final validation失败必须解除binding、
abort reply publication、保留request并保持descriptor不变；abort后同一request可由后续server重试。进入
`COMMITTING`后不再允许可恢复失败，该阶段观察到的server death在dequeue完成后结算terminal。`-EMSGSIZE`不绑定server、不
发布reply authority且不dequeue；其fixed-prefix写回失败返回`-EFAULT`。Fitting RAM eligibility失败规范化为
`-EFAULT`。精确内部生命周期、RAM限制、锁序和验收见
`../../implementation/user-output-transaction.md`。

## Attachment Gate

Call首版禁止attachments。Capability-owned opaque escrow前置ownership Gate已经关闭，但这不自动开放Call
request/reply attachments；未来仍需独立冻结request/reply terminal race、cycle、accounting和wire layout，并复用
现有`cap_escrow`，不得形成第二套异步ownership模型。

## Current Core Evidence

`call_completion`以`KOBJECT_TYPE_CALL_COMPLETION=28`提供reply、cancel、timeout、server-dead、
server-dropped和repeatable read。Experimental Call epoch 1分配`0x7f000600..604`，实现submit、receive、
reply、completion read和cancel descriptors及runtime wrappers。Endpoint acceptance将completion capability
publication与enqueue合并为一个commit；server receive将one-shot reply capability publication与dequeue合并为
一个commit；reply使用consume-only publication，保证REPLIED publication先于detach callback。

历史Phase 6 Gate中GCC/Clang host aggregate均为`37/37`；call suite执行64轮reply-vs-cancel确定性并发，Endpoint事务测试覆盖
reserved handle不可见、receive abort不dequeue及consume reply ordering。Finite absolute deadline通过内嵌
deadline participant产生`TIMED_OUT/-ETIMEDOUT`，reply-before-deadline保持`REPLIED`并回收deadline quota。
该历史Public ring3 profile覆盖submit、pending read、receive、reply、repeatable completion read、late cancel、finite
deadline、explicit cancel、reply descriptor copy fault和completion copyout fault。Release 10轮为`20/20`、
pages`133/133`；当时的receive publication rollback和server authority/lifetime death另有确定性host覆盖。
当前增量新增GCC host `43/43`中的output-prepare/final-validation rollback、`PREPARED/COMMITTING` death和
descriptor unchanged定向覆盖。Call focused Release为`2/2`、pages `137/137`，ring3在只读fitting receive失败后
成功重试同一request，并使用跨两个普通RAM页面的descriptor完成reply handle与payload发布。
