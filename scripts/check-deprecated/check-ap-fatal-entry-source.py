#!/usr/bin/env python3
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
AP = (ROOT / "src/arch/x86_64/bin/ap_boot.nasm").read_text()
INTR = (ROOT / "src/arch/x86_64/kernel/intr.S").read_text()
CPU = (ROOT / "src/arch/x86_64/kernel/cpu.c").read_text()
MAIN = (ROOT / "src/arch/x86_64/main.c").read_text()
CPU_HEADER = (ROOT / "include/arch/x86_64/kernel/cpu.h").read_text()
APIC = (ROOT / "src/arch/x86_64/kernel/apic.c").read_text()
PAGING = (ROOT / "src/arch/x86_64/kernel/paging.c").read_text()
INTR_C = (ROOT / "src/arch/x86_64/kernel/intr.c").read_text()
FATAL_DUMP = (ROOT / "src/arch/x86_64/kernel/fatal_dump.c").read_text()
FATAL_CAPTURE = (ROOT / "src/arch/x86_64/kernel/fatal_capture.c").read_text()
PANIC = (ROOT / "src/kernel/panic.c").read_text()
LOG = (ROOT / "src/kernel/log.c").read_text()
SERIAL = (ROOT / "src/arch/x86_64/drv/early_serial.c").read_text()
MAKEFILE = (ROOT / "Makefile").read_text()
DUMP_SCHEMAS = (ROOT / "tools/scaffold/dump_schemas.py").read_text()


call = AP.index("call [AP_PARAM_JUMPADDR]")
for instruction in ("fninit", "ldmxcsr [mxcsr_initial]", "lidt [early_idtr]"):
    if AP.index(instruction) > call:
        raise SystemExit(f"AP/fatal entry source gate: {instruction} occurs after C entry")
if "CR4_OSFXSR | CR4_OSXMMEXCPT" not in AP:
    raise SystemExit("AP/fatal entry source gate: AP pre-C SSE contract missing")
for descriptor in (
    "dq 0x00cf9b000000ffff",
    "dq 0x00af9b000000ffff",
    "dq 0x00cf93000000ffff",
):
    if descriptor not in AP:
        raise SystemExit(
            "AP/fatal entry source gate: RX trampoline GDT accessed bit missing"
        )
for transition in ("bits 32", "jmp 8:protected_mode", "jmp 16:long_mode"):
    if transition not in AP:
        raise SystemExit("AP/fatal entry source gate: staged long-mode transition missing")
prepare_rwx = CPU.find("paging_ap_bootstrap_prepare_rwx();")
wakeup_ap = CPU.find("cpu_wakeup_ap(cpu);")
finalize_rx = CPU.find("paging_ap_bootstrap_finalize_rx();")
if prepare_rwx < 0 or wakeup_ap < 0 or finalize_rx < 0 \
        or prepare_rwx > wakeup_ap or finalize_rx < wakeup_ap or "\tmb();" not in CPU:
    raise SystemExit("AP/fatal entry source gate: trampoline RWX-to-RX contract missing")
for contract in (
    "*pte = (*pte | PAGE_RW) & ~PAGE_NX;",
    "*pte &= ~(PAGE_RW | PAGE_NX);",
    "paging_tlb_shootdown_kernel(AP_BOOTSTRAP_PADDR);",
    "paging_tlb_shootdown_kernel(vmem_higher_half(AP_BOOTSTRAP_PADDR));",
):
    if contract not in PAGING:
        raise SystemExit("AP/fatal entry source gate: trampoline permission/TLB contract missing")
entry_begin = INTR.find(".macro FATAL_IST_ENTRY")
entry_end = INTR.find(".endm", entry_begin)
entry = INTR[entry_begin:entry_end]
save = entry.find("\tFATAL_SAVE_GPRS")
normalize = entry.find("\tFATAL_NORMALIZE_GS", save)
guard = entry.find("%gs:CPU_FATAL_IST_ACTIVE_OFFSET", normalize)
fatal_call = entry.find("\tcall arch_fatal_ist_entry", guard)
if min(save, normalize, guard, fatal_call) < 0 or not save < normalize < guard < fatal_call:
    raise SystemExit("AP/fatal entry source gate: capture-before-C IST entry missing")
if "FATAL_RESTORE_GPRS" not in INTR or "iretq" not in INTR:
    raise SystemExit("AP/fatal entry source gate: resumable owner NMI path missing")
if "io_wrmsr(MSR_GS_BASE, 0);" not in CPU:
    raise SystemExit("AP/fatal entry source gate: user GS zero invariant missing")
for field in ("fatal_stop_targeted", "fatal_stop_acknowledged", "fatal_ist_active", "crash_slot"):
    if field not in CPU_HEADER:
        raise SystemExit(f"AP/fatal entry source gate: per-CPU {field} state missing")
if "early_serial" in APIC:
    raise SystemExit("AP/fatal entry source gate: APIC stop path must not write serial")
for state in ("APIC_FATAL_STOP_PREPARING", "APIC_FATAL_STOP_STOPPING", "APIC_FATAL_STOP_TERMINAL"):
    if state not in APIC:
        raise SystemExit(f"AP/fatal entry source gate: missing fatal state {state}")
for source, label in ((INTR_C, "interrupt"), (PANIC, "panic")):
    stop = source.find("apic_fatal_stop_others()")
    seize = source.find("early_serial_terminal_seize()")
    if stop < 0 or seize < 0 or stop > seize:
        raise SystemExit(f"AP/fatal entry source gate: {label} serial seizure precedes CPU stop")
ist_capture = INTR_C.find("x86_crash_capture_ist(")
ist_ack = INTR_C.find("apic_fatal_stop_acknowledge()", ist_capture)
ist_stop = INTR_C.find("fatal_begin()", ist_capture)
if min(ist_capture, ist_ack, ist_stop) < 0 or not ist_capture < ist_ack < ist_stop:
    raise SystemExit("AP/fatal entry source gate: IST capture does not precede ACK/election")
exception_capture = INTR_C.find("x86_crash_capture_exception(")
exception_stop = INTR_C.find("fatal_begin()", exception_capture)
if min(exception_capture, exception_stop) < 0 or exception_capture > exception_stop:
    raise SystemExit("AP/fatal entry source gate: exception capture does not precede election")
panic_capture = PANIC.find("x86_crash_capture_panic(")
panic_stop = PANIC.find("apic_fatal_stop_others()", panic_capture)
if min(panic_capture, panic_stop) < 0 or panic_capture > panic_stop:
    raise SystemExit("AP/fatal entry source gate: panic capture does not precede election")
if "CPU_DIAG_READY" not in APIC or "CPU_STARTED" in APIC:
    raise SystemExit("AP/fatal entry source gate: fatal stop targets are not diagnostic-ready CPUs")
for source, label in ((CPU, "AP"), (MAIN, "BSP")):
    if "intr_load_idt();\n\tcpu_mark_diagnostic_ready();" not in source:
        raise SystemExit(f"AP/fatal entry source gate: {label} diagnostic readiness precedes IDT")
if "apic_fatal_stop_owner_is_self" not in APIC or "fatal_stop_owner" not in APIC:
    raise SystemExit("AP/fatal entry source gate: resumable terminal owner identity missing")
if SERIAL.find("void early_serial_terminal_seize(void)") < 0:
    raise SystemExit("AP/fatal entry source gate: terminal COM1 seizure missing")
for schema in (
    "zero.dump.envelope.v1", "zero.dump.stack.v1", "zero.dump.stop.v1",
    "zero.dump.ring.v1", "zero.dump.capture.v1", "zero.dump.cpus.v1",
):
    if schema not in FATAL_DUMP:
        raise SystemExit(f"AP/fatal entry source gate: missing dump schema {schema}")
for schema, source in (
    ("zero.dump.panic.v1", PANIC),
    ("zero.dump.exception.v1", INTR_C),
    ("zero.dump.ist.v1", INTR_C),
):
    if schema not in source:
        raise SystemExit(f"AP/fatal entry source gate: missing dump schema {schema}")
if '"zero.dump.capture.v1": decode_capture' not in DUMP_SCHEMAS:
    raise SystemExit("AP/fatal entry source gate: strict capture decoder is not registered")
if '"zero.dump.cpus.v1": decode_cpus' not in DUMP_SCHEMAS:
    raise SystemExit("AP/fatal entry source gate: strict per-CPU decoder is not registered")
for token in (
    "SERIAL_DUMP_BYTE_LIMIT", "SERIAL_DUMP_POLL_LIMIT",
    "serial_dump_budget.polls_remaining--",
    "EARLY_SERIAL_EMERGENCY_POLL_BUDGET_EXHAUSTED",
):
    if token not in SERIAL:
        raise SystemExit("AP/fatal entry source gate: dump-wide UART budget missing")
if "SERIAL_TX_SPIN_LIMIT" in SERIAL:
    raise SystemExit("AP/fatal entry source gate: per-write UART budget remains")
for token in (
    "INTEGRATION_TEST_INJECTION_FATAL_UART_BUSY", "INTEGRATION_HOOK_FAULT_ENABLED(",
    "serial_dump_budget.force_busy", "!serial_dump_budget.force_busy",
):
    if token not in SERIAL:
        raise SystemExit("AP/fatal entry source gate: UART busy injection seam missing")
for token in (
    "integration_test_runtime_config(", "integration_test_injection_enabled(",
    "integration_hook_query(",
):
    if token in SERIAL:
        raise SystemExit("AP/fatal entry source gate: serial uses integration implementation directly")
if "log_fatal_snapshot_tail" not in LOG or "log_commit_generation" not in LOG:
    raise SystemExit("AP/fatal entry source gate: fatal-safe ring snapshot missing")
if "atomic_store(&log_buf[head]" not in LOG or "atomic_load(&log_buf[" not in LOG:
    raise SystemExit("AP/fatal entry source gate: ring bytes are not atomically sampled")
for obj in (
    "kernel/intr.c.o", "kernel/apic.c.o", "kernel/fatal_dump.c.o",
    "kernel/fatal_capture.c.o",
    "drv/early_serial.c.o", "src/kernel/panic.c.o", "src/kernel/log.c.o",
):
    if obj not in MAKEFILE:
        raise SystemExit(f"AP/fatal entry source gate: restricted flags missing for {obj}")
if "-mgeneral-regs-only" not in MAKEFILE or "filter-out -flto" not in MAKEFILE:
    raise SystemExit("AP/fatal entry source gate: fatal C closure is not restricted")

print("AP/fatal entry source gate: pre-C state and fatal GS contract PASS")
