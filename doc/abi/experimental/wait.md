# Experimental Wait ABI epoch 1

状态：`IMPLEMENTED EXPERIMENTAL EPOCH 1`

事实源是`include/zero/experimental/wait.h`、`wait_syscall.h`和formal-wait implementations。Historical Phase 3/4
低编号只由checkpoint描述；当前没有active alias，调用未分配编号返回`-ENOSYS`。低端段此后不再分配给任何入口（迁移见
`doc/abi/lifecycle.md`第3.1节），因此该段内不存在"属于本接口的历史空洞"这一概念。

## Allocation And Objects

| Syscall | Value | Contract |
|---|---:|---|
| token create | `0x7f000300` | descriptor -> one-shot wait-token handle |
| cancel | `0x7f000301` | token -> 0 or terminal error |
| private futex wait | `0x7f000302` | address, expected, flags, deadline, token, reserved |
| private futex wake | `0x7f000303` | address, maximum count, flags -> selected count |
| process wait | `0x7f000304` | process, descriptor -> exit record |
| waitset create | `0x7f000305` | descriptor -> waitset handle |
| waitset add | `0x7f000306` | waitset, registration descriptor |
| waitset delete | `0x7f000307` | waitset, registration id |
| waitset wait | `0x7f000308` | waitset, wait descriptor -> readiness records |

Wait-token kobject type is 6. Rights are bind bit 36 and cancel bit 37 plus explicitly granted generic rights. Process
wait authority is Construction process right bit 38.

## Descriptors And Records

- Token create descriptor: 32 bytes; rights at offset 16 and capability flags at 24.
- Process wait descriptor: 112 bytes; deadline at 16, optional token at 24, exit record at 32.
- Process exit record: 80 bytes, record version 1; reason at 6, status 16, process identity 24, winning thread identity
  32, timestamp 40, fault address/RIP 48/56 and audit cookie 64.
- Descriptor epoch is 1; unsupported epoch is`-EABIEPOCH`; reserved fields are zero.

Exit reasons are normal, terminated, user fault, last thread and construction failure. Secondary flags record competing
terminate/fault/last-thread/owner-teardown facts without replacing the single winning reason.

## Token Contract

- A token is one-shot. Exactly one wait can bind it and exactly one terminal result is published.
- Cancel-before-arm is retained: a later bind observes cancellation instead of sleeping.
- Closing an unbound token only drops that handle. Revoking the bound authority wins the same formal-wait terminal race.
- A successfully completed, timed-out, canceled or revoked token cannot be reused.

## Futex Contract

- The address is an aligned readable 32-bit word in the caller's current address space. The key is the non-reused
  address-space identity plus aligned VA; equal VAs in different processes do not share a queue.
- Flags and reserved are zero in epoch 1. `expected` must fit 32 bits.
- Compare mismatch returns`-EAGAIN` without sleeping. Publication closes the compare/register/block lost-wake window.
- Deadline is absolute monotonic nanoseconds; `UINT64_MAX` means no deadline. Token 0 means not explicitly cancelable.
- Wake selects at most `maximum_count` matching waiters and returns the selected count; it does not transfer lock
  ownership. `maximum_count == 0` is a valid no-op after address validation.
- Unmap/remap invalidation completes the old waiter with`-EFAULT`; wake, timeout, cancel, unmap and thread death have one
  winner.

## Process Wait Contract

- `NONBLOCK` requires deadline 0 and token 0. A live target returns`-EAGAIN`; a dead target returns its immutable exit
  record.
- Blocking waits use an absolute monotonic deadline and optional one-shot token. The process capability incarnation is
  frozen across sleep; close/move/revoke of that authority terminates the wait rather than allowing a recycled handle.
- Success is linearized only after target `PROCESS_DEAD` and resource teardown, then the exit record is stabilized and
  copied. Output failure returns`-EFAULT`; it does not resurrect or consume the process record.
- Multiple observers may read the same terminal record while they retain independent process authority.

## Errors, Limits And Future Work

Common errors are malformed`-EINVAL`, bad address/copy`-EFAULT`, live nonblocking`-EAGAIN`, timeout`-ETIMEDOUT`,
cancel/thread death`-ECANCELED`, closed source`-EOBJCLOSED`, revoked authority`-EKEYREVOKED`, and capability lookup errors.
Each thread supports one active formal wait; waiter/deadline/futex registrations are resource-account charged and
bounded by fixed pools.

Experimental Waitset epoch 1已实现，包含CREATE/ADD/DELETE/WAIT、Endpoint READABLE/完整shape WRITABLE和
Process EXITED source；object type、rights、descriptor和lifetime契约见`waitset-design.md`。Experimental
Call/Completion epoch 1也已实现，见`call-design.md`。Notification、persistent subscription、completion-as-waitset-source、
shared futex、PI/robust futex、signal interruption和独立`PROCESS_EXITED`/`PROCESS_REAPED` API仍为后续工作。
