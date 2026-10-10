#define IMPORT_BIN(name, path) \
.global __##name, __end_##name;	\
__##name:;	\
.incbin path;	\
__end_##name:;
#define STRINGIFY_INNER(value) #value
#define STRINGIFY(value) STRINGIFY_INNER(value)
#define GENERATED_BIN(name) STRINGIFY(ZERO_BIN_OUTPUT_DIR/name.bin)

.data

IMPORT_BIN(ap_boot, GENERATED_BIN(ap_boot))
#ifdef QEMU_INTEGRATION_TEST
IMPORT_BIN(ring3_fault, GENERATED_BIN(integration/common/ring3_fault))
IMPORT_BIN(ring3_write_code, GENERATED_BIN(integration/memory/ring3_write_code))
IMPORT_BIN(ring3_exec_stack, GENERATED_BIN(integration/memory/ring3_exec_stack))
IMPORT_BIN(ring3_ud, GENERATED_BIN(integration/common/ring3_ud))
IMPORT_BIN(ring3_gp, GENERATED_BIN(integration/common/ring3_gp))
IMPORT_BIN(ring3_syscall_frame, GENERATED_BIN(integration/common/ring3_syscall_frame))
IMPORT_BIN(ring3_ownership, GENERATED_BIN(integration/common/ring3_ownership))
IMPORT_BIN(ring3_debug_write, GENERATED_BIN(integration/common/ring3_debug_write))
IMPORT_BIN(ring3_thread_exit, GENERATED_BIN(integration/thread/ring3_thread_exit))
IMPORT_BIN(ring3_spin, GENERATED_BIN(integration/scheduler/ring3_spin))
IMPORT_BIN(ring3_self_unmap_code, GENERATED_BIN(integration/memory/ring3_self_unmap_code))
IMPORT_BIN(ring3_self_protect_stack, GENERATED_BIN(integration/memory/ring3_self_protect_stack))
IMPORT_BIN(ring3_wait_hook, GENERATED_BIN(integration/scheduler/ring3_wait_hook))


IMPORT_BIN(ring3_futex_wait, GENERATED_BIN(integration/futex/ring3_futex_wait))
IMPORT_BIN(ring3_futex_result, GENERATED_BIN(integration/futex/ring3_futex_result))
IMPORT_BIN(ring3_futex_remap, GENERATED_BIN(integration/futex/ring3_futex_remap))
IMPORT_BIN(ring3_endpoint_wait, GENERATED_BIN(integration/endpoint/ring3_endpoint_wait))


IMPORT_BIN(ring3_process_wait_block, GENERATED_BIN(integration/process/ring3_process_wait_block))

IMPORT_BIN(ring3_waitset_timeout, GENERATED_BIN(integration/waitset/ring3_waitset_timeout))
IMPORT_BIN(ring3_waitset_block, GENERATED_BIN(integration/waitset/ring3_waitset_block))
IMPORT_BIN(ring3_call_completion, GENERATED_BIN(integration/call/ring3_call_completion))

IMPORT_BIN(ring3_smoke_supervisor, GENERATED_BIN(integration/common/ring3_smoke_supervisor))
IMPORT_BIN(ring3_registry_broker, REGISTRY_BROKER_BIN)
#endif

.section ".note.GNU-stack"
