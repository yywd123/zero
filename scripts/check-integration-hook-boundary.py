#!/usr/bin/env python3
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[1]

production_callers = (
    "src/kernel/syscall.c",
    "src/kernel/panic.c",
    "src/kernel/address_space/address_space.c",
    "src/kernel/capability.c",
    "src/kernel/process/process.c",
    "src/arch/x86_64/kernel/intr.c",
    "src/arch/x86_64/kernel/sched.c",
    "src/arch/x86_64/drv/early_serial.c",
)

for relative in production_callers:
    text = (ROOT / relative).read_text()
    if "#include <kernel/integration_test.h>" not in text:
        raise SystemExit(f"integration hook gate: {relative} misses common hook header")
    for forbidden in (
        "integration_test_inject(",
        "integration_test_syscall_override(",
        "integration_test_panic_exit(",
        "qemu_test_sched_commit_hook(",
        "qemu_test_address_space_last_release_hook(",
        "qemu_test_formal_wait_callback_hook(",
        "qemu_test_interrupt_eoi_hook(",
        "qemu_test_thread_create_fault(",
    ):
        if forbidden in text:
            raise SystemExit(
                f"integration hook gate: direct test hook {forbidden!r} in {relative}"
            )

header = (ROOT / "include/kernel/integration_test.h").read_text()
for marker in (
    "#ifdef QEMU_INTEGRATION_TEST",
    "void integration_hook_emit(",
    "uintptr_t integration_hook_query(",
    "#define INTEGRATION_HOOK_EMIT(event, argument0, argument1) ((void)0)",
    "#define INTEGRATION_HOOK_QUERY(query, argument0, argument1) ((uintptr_t)0)",
    "#define INTEGRATION_HOOK_FAULT_ENABLED(point)",
):
    if marker not in header:
        raise SystemExit(f"integration hook gate: missing {marker!r}")

dispatcher = (ROOT / "src/integration/hooks.c").read_text()
for marker in ("integration_hook_emit", "integration_hook_query"):
    if marker not in dispatcher:
        raise SystemExit(f"integration hook gate: dispatcher misses {marker}")

print("integration hook boundary gate: conditional common dispatcher PASS")
