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
IMPORT_BIN(ring3_smoke, GENERATED_BIN(ring3_smoke))
IMPORT_BIN(ring3_fault, GENERATED_BIN(ring3_fault))
IMPORT_BIN(ring3_write_code, GENERATED_BIN(ring3_write_code))
IMPORT_BIN(ring3_exec_stack, GENERATED_BIN(ring3_exec_stack))
IMPORT_BIN(ring3_ud, GENERATED_BIN(ring3_ud))
IMPORT_BIN(ring3_gp, GENERATED_BIN(ring3_gp))
IMPORT_BIN(ring3_thread_exit, GENERATED_BIN(ring3_thread_exit))
IMPORT_BIN(ring3_spin, GENERATED_BIN(ring3_spin))
IMPORT_BIN(ring3_self_unmap_code, GENERATED_BIN(ring3_self_unmap_code))
IMPORT_BIN(ring3_self_protect_stack, GENERATED_BIN(ring3_self_protect_stack))
IMPORT_BIN(ring3_wait_hook, GENERATED_BIN(ring3_wait_hook))
IMPORT_BIN(ring3_phase3_nonblocking, GENERATED_BIN(ring3_phase3_nonblocking))
IMPORT_BIN(ring3_futex_abi, GENERATED_BIN(ring3_futex_abi))
IMPORT_BIN(ring3_futex_wait, GENERATED_BIN(ring3_futex_wait))
IMPORT_BIN(ring3_futex_result, GENERATED_BIN(ring3_futex_result))
IMPORT_BIN(ring3_futex_remap, GENERATED_BIN(ring3_futex_remap))
IMPORT_BIN(ring3_endpoint_wait, GENERATED_BIN(ring3_endpoint_wait))
IMPORT_BIN(ring3_thread_v2_tls, GENERATED_BIN(ring3_thread_v2_tls))
IMPORT_BIN(ring3_process_wait, GENERATED_BIN(ring3_process_wait))
IMPORT_BIN(ring3_process_wait_block, GENERATED_BIN(ring3_process_wait_block))
IMPORT_BIN(ring3_common_abi, GENERATED_BIN(ring3_common_abi))
IMPORT_BIN(ring3_phase4_broker, INTEGRATION_PHASE4_BIN)
#else
.section .production_init,"a",@progbits
.balign 16
.global __production_init_start, __production_init_end
__production_init_start:
.incbin PRODUCTION_INIT_BIN
__production_init_end:
#endif

.section ".note.GNU-stack"
