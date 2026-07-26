#define IMPORT_BIN(name, path) \
.global __##name, __end_##name;	\
__##name:;	\
.incbin path;	\
__end_##name:;

.data

IMPORT_BIN(ap_boot, "src/arch/x86_64/bin/ap_boot.bin")
#ifdef QEMU_INTEGRATION_TEST
IMPORT_BIN(ring3_smoke, "src/arch/x86_64/bin/ring3_smoke.bin")
IMPORT_BIN(ring3_fault, "src/arch/x86_64/bin/ring3_fault.bin")
IMPORT_BIN(ring3_write_code, "src/arch/x86_64/bin/ring3_write_code.bin")
IMPORT_BIN(ring3_exec_stack, "src/arch/x86_64/bin/ring3_exec_stack.bin")
IMPORT_BIN(ring3_ud, "src/arch/x86_64/bin/ring3_ud.bin")
IMPORT_BIN(ring3_gp, "src/arch/x86_64/bin/ring3_gp.bin")
IMPORT_BIN(ring3_thread_exit, "src/arch/x86_64/bin/ring3_thread_exit.bin")
IMPORT_BIN(ring3_spin, "src/arch/x86_64/bin/ring3_spin.bin")
IMPORT_BIN(ring3_self_unmap_code, "src/arch/x86_64/bin/ring3_self_unmap_code.bin")
IMPORT_BIN(ring3_self_protect_stack, "src/arch/x86_64/bin/ring3_self_protect_stack.bin")
IMPORT_BIN(ring3_wait_hook, "src/arch/x86_64/bin/ring3_wait_hook.bin")
IMPORT_BIN(ring3_phase3_nonblocking, "src/arch/x86_64/bin/ring3_phase3_nonblocking.bin")
IMPORT_BIN(ring3_futex_abi, "src/arch/x86_64/bin/ring3_futex_abi.bin")
IMPORT_BIN(ring3_futex_wait, "src/arch/x86_64/bin/ring3_futex_wait.bin")
IMPORT_BIN(ring3_futex_result, "src/arch/x86_64/bin/ring3_futex_result.bin")
IMPORT_BIN(ring3_futex_remap, "src/arch/x86_64/bin/ring3_futex_remap.bin")
IMPORT_BIN(ring3_endpoint_wait, "src/arch/x86_64/bin/ring3_endpoint_wait.bin")
IMPORT_BIN(ring3_thread_v2_tls, "src/arch/x86_64/bin/ring3_thread_v2_tls.bin")
IMPORT_BIN(ring3_process_wait, "src/arch/x86_64/bin/ring3_process_wait.bin")
IMPORT_BIN(ring3_process_wait_block, "src/arch/x86_64/bin/ring3_process_wait_block.bin")
IMPORT_BIN(ring3_phase4_broker, "src/arch/x86_64/bin/ring3_phase4_broker.bin")
#else
.section .production_init,"a",@progbits
.balign 16
.global __production_init_start, __production_init_end
__production_init_start:
.incbin PRODUCTION_INIT_BIN
__production_init_end:
#endif

.section ".note.GNU-stack"
