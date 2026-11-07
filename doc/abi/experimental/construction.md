# Experimental Construction ABI epoch 3

状态：`IMPLEMENTED EXPERIMENTAL EPOCH 3`

事实源是`include/zero/experimental/construction.h`、`construction_syscall.h`和`src/kernel/syscall/syscall.c`。
本接口未promotion；历史Phase 4 V1编号和layout只存在于checkpoint。低端段不再分配给任何入口（迁移见
`doc/abi/lifecycle.md`第3.1节），其中的编号没有active定义，按unknown syscall返回`-ENOSYS`。

## Allocation

| Syscall | Value | Shape |
|---|---:|---|
| process create | `0x7f000200` | descriptor -> process handle |
| process terminate | `0x7f000201` | process, status -> 0 |
| process inspect | `0x7f000202` | process, descriptor -> 0 |
| thread create | `0x7f000203` | request -> thread handle |
| thread start | `0x7f000204` | thread -> 0 |
| thread suspend | `0x7f000205` | thread -> suspend token |
| thread resume | `0x7f000206` | thread, suspend token -> 0 |
| thread terminate | `0x7f000207` | thread -> 0 |
| thread inspect | `0x7f000208` | thread -> state ordinal |
| resource-domain create | `0x7f000209` | descriptor -> domain handle |
| memory map into process | `0x7f00020a` | memory, process, VA, protections -> 0 |

Kobject types are process 2, thread 3 and resource domain 7. Epoch 3 additionally delivers a `FIRMWARE_WINDOW`
object type 29 through the `FWMW` attachment; it is not a new construction syscall.

## Descriptor Framing

All descriptors are 8-byte aligned fixed-width little-endian C layouts. `size` must be at least the epoch 3 size and no
larger than `SYSCALL_DESCRIPTOR_MAX_SIZE`; `version == 3`; flags and reserved fields are zero. Wrong epoch returns
`-EABIEPOCH`, malformed framing returns`-EINVAL`, oversized descriptors return`-E2BIG`, and user-copy failure
returns`-EFAULT`.

| Descriptor | Size | Key offsets |
|---|---:|---|
| process create | 64 | domain 16, rights 24, flags 32, audit 40, ABI identity 48 |
| process inspect | 64 | state 16, process identity 24, audit 32 |
| thread create | 96 | process 16, RIP 24, RSP 32, stack base/size 40/48, rights 56, args 72/80, FS 88 |
| resource-domain create | 136 | parent 16, quotas 24..96, rights 104, audit 120 |
| production bootstrap | 24 + entries | attachment_list header 24, entry 16, BASE payload 112, FWTB payload 56, FWMW payload 40; CRC32 |

## Production bootstrap identity

当前唯一experimental布局是 attachment_list：header 24 bytes（magic `'ZALT'`=`0x5a414c54`、version 1、
entry_count<=8、crc32），entry 16 bytes（4CC key、offset、length），payload 公共前缀 8 bytes。
`BASE` payload 112 bytes：process self 8、thread self 16、root domain 24、boot timestamp 32、
boot generation 40、page size 48、vaddr min/max 56/64、audit 72、bundle address 80、bundle bytes 88。
`FWTB` payload 56 bytes：address 8、bytes 16、generation 24、table count 32、flags 36。
T-FW-5a 起 Kernel 不再生产 FWTB；该 key/payload 只保留为 epoch 3 的 `ABSENT` 兼容
解析面，当前没有 live consumer。删除 key 本身需要改变公共 attachment 集合，另行裁决。
`FWMW` payload 40 bytes：handle 8、region count 16、flags 20、RSDP physical 24、
reserved 32；它交付 `FIRMWARE_WINDOW` capability 的 handle 和 RSDP 物理地址，不交付
EFI 类型或其它 physical authority。`handle` 只在该 root process 的 capability namespace
内有效；RSDP physical 只作为 window region 内的查找键。
`address` 是 Kernel 预映射的选择，由 payload 交付，不是固定 ABI；root 必须使用该字段，
不得硬编码 VA。当前实现保留的具体窗口和连续前提由 `doc/roadmap/device-publication.md`
的“FWTB 指向的快照映射窗口与连续前提”维护。
启动参数为argument0=list地址、argument1=list逻辑字节数。旧144-byte布局与parser删除，
所有消费者同步重建。CRC32覆盖header（crc字段置0）+entries+内联payloads，只作完整性，不是认证或authority。
本迁移不改变initial capability rights、DEV-005 DEBUG_WRITE、VT-d或终止报告。

## Rights

- Process: create-thread bit 16, map-memory 17, terminate 19, inspect 20, install-capability 21, wait 38,
  bind-lifetime 42, plus explicitly granted generic duplicate/transfer/close/revoke.
- Thread: start 24, suspend/resume 25, terminate 26, inspect 27, plus generic rights.
- Resource domain: create-waitset bit 18, create-child 39, create-process 40, create-endpoint 41, plus generic rights.
- Rights are object-local. Process right bit 18 and the historical process-start operation remain retired; resource-domain
  epoch 1 independently uses its bit 18 for create-waitset authority.

## State And Linearization

- `process_create` publishes one inert process, address space and capability table only after resource-domain charge and
  capability installation can succeed. Failure publishes no handle.
- `thread_create` snapshots the complete initial context once and publishes an inert thread. It does not enqueue it.
- `thread_start` is the one-shot linearization from inert to runnable and, for the first thread, from process inert to
  active. Validation failure leaves the thread inert.
- Suspend returns a generation token. Resume consumes the matching active token; the last token permits scheduling.
- Process/thread terminate are irreversible acceptance points. Terminating the current execution path does not return to
  user mode after success.
- `memory_map_into_process` requires memory map authority and target process map authority. The committed mapping belongs
  to the target address space; later source-capability close/revoke does not retroactively unmap it.
- `process_inspect` may inspect terminal objects and writes only the state/identity/audit snapshot. `thread_inspect`
  returns the epoch ordinal directly.

## Errors And Non-Goals

Capability lookup preserves the common distinctions `-EBADF`, `-ESTALE`, `-EINVAL` wrong type, `-EPERM` rights and
`-EKEYREVOKED`. Lifecycle conflicts use `-EOBJCLOSED`, `-EALREADY` or `-EBUSY` as selected by the concrete operation;
range/context failures use `-EINVAL`, `-ERANGE`, `-EFAULT` or `-EPERM`; quota/allocation use `-EDQUOT`, `-ENOSPC` or
`-ENOMEM`.

Epoch 1 does not define fork, active exec, a kernel ELF spawn syscall, stable bootstrap persistence, debugger register
mutation, or compatibility aliases for historical Phase 4 layouts.
