#!/usr/bin/env python3
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
AP = (ROOT / "src/arch/x86_64/bin/ap_boot.nasm").read_text()
INTR = (ROOT / "src/arch/x86_64/kernel/intr.S").read_text()
CPU = (ROOT / "src/arch/x86_64/kernel/cpu.c").read_text()
CPU_HEADER = (ROOT / "include/arch/x86_64/kernel/cpu.h").read_text()
APIC = (ROOT / "src/arch/x86_64/kernel/apic.c").read_text()
PAGING = (ROOT / "src/arch/x86_64/kernel/paging.c").read_text()
INTR_C = (ROOT / "src/arch/x86_64/kernel/intr.c").read_text()
FATAL_DUMP = (ROOT / "src/arch/x86_64/kernel/fatal_dump.c").read_text()
PANIC = (ROOT / "src/kernel/panic.c").read_text()
LOG = (ROOT / "src/kernel/log.c").read_text()
SERIAL = (ROOT / "src/arch/x86_64/drv/early_serial.c").read_text()
MAKEFILE = (ROOT / "Makefile").read_text()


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
for entry in ("FATAL_NORMALIZE_GS 8", "FATAL_NORMALIZE_GS 16"):
    if entry not in INTR:
        raise SystemExit("AP/fatal entry source gate: fatal GS normalization missing")
if "io_wrmsr(MSR_GS_BASE, 0);" not in CPU:
    raise SystemExit("AP/fatal entry source gate: user GS zero invariant missing")
for field in ("fatal_stop_targeted", "fatal_stop_acknowledged"):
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
if SERIAL.find("void early_serial_terminal_seize(void)") < 0:
    raise SystemExit("AP/fatal entry source gate: terminal COM1 seizure missing")
for schema in (
    "zero.fatal.envelope.v1", "zero.fatal.stack.v1", "zero.fatal.stop.v1",
    "zero.fatal.ring.v1",
):
    if schema not in FATAL_DUMP:
        raise SystemExit(f"AP/fatal entry source gate: missing dump schema {schema}")
for schema, source in (
    ("zero.fatal.panic.v1", PANIC),
    ("zero.fatal.exception.v1", INTR_C),
    ("zero.fatal.ist.v1", INTR_C),
):
    if schema not in source:
        raise SystemExit(f"AP/fatal entry source gate: missing dump schema {schema}")
if "log_fatal_snapshot_tail" not in LOG or "log_commit_generation" not in LOG:
    raise SystemExit("AP/fatal entry source gate: fatal-safe ring snapshot missing")
if "atomic_store(&log_buf[head]" not in LOG or "atomic_load(&log_buf[" not in LOG:
    raise SystemExit("AP/fatal entry source gate: ring bytes are not atomically sampled")
for obj in (
    "kernel/intr.c.o", "kernel/apic.c.o", "kernel/fatal_dump.c.o",
    "drv/early_serial.c.o", "src/kernel/panic.c.o", "src/kernel/log.c.o",
):
    if obj not in MAKEFILE:
        raise SystemExit(f"AP/fatal entry source gate: restricted flags missing for {obj}")
if "-mgeneral-regs-only" not in MAKEFILE or "filter-out -flto" not in MAKEFILE:
    raise SystemExit("AP/fatal entry source gate: fatal C closure is not restricted")

print("AP/fatal entry source gate: pre-C state and fatal GS contract PASS")
