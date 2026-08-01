# Experimental Registry

Registry is an experimental epoch 1 service interface. Its native actor/runtime APIs and implementation may change
without compatibility support. The only `V1` name in the active contract identifies serialized Registry Wire V1 bytes.

- Epoch: `ZERO_EXPERIMENTAL_REGISTRY_ABI_EPOCH == 1`.
- Wire schema: `include/zero/experimental/registry_wire.h`.
- Native actor/runtime API: `include/service/experimental/registry_actor.h`, `registry_runtime.h` and service-private
  headers under `include/service/experimental/`.
- Wire V1 magic: `0x5a524547`; protocol version 1; descriptor version 1.

Wire V1 fixes the byte encodings for message headers, publish/connect/watch/rescan descriptors, property records,
opcodes, statuses, bounds and snapshot stride. It does not version or stabilize the in-memory registry object model,
worker transaction API, actor scheduling, endpoint plan, service deployment or native C symbol names.

Registry currently consumes experimental Endpoint epoch 1 and Memory Slice epoch 1. Wire V1 messages do not restore
historical Endpoint V1 syscall numbers or attachment semantics. Descriptor tokens and returned capability handles are
process-local native values carried under the current experimental service protocol, not portable persisted authority.

There is no promotion proposal, compatibility commitment or project-owner approval for Registry. Production use,
passing host/QEMU tests, the `V1` byte-format suffix and historical Phase 4 milestones do not imply stable status.
Incompatible native API changes advance the Registry experimental epoch; incompatible serialized bytes require an
explicit new wire format only if multiple formats genuinely need to coexist.
