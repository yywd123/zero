#!/usr/bin/env python3
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
AP = (ROOT / "src/arch/x86_64/bin/ap_boot.nasm").read_text()
INTR = (ROOT / "src/arch/x86_64/kernel/intr.S").read_text()
CPU = (ROOT / "src/arch/x86_64/kernel/cpu.c").read_text()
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
if "paging_ap_bootstrap_finalize_rx();" not in CPU or "\tmb();" not in CPU:
    raise SystemExit("AP/fatal entry source gate: trampoline RX/publication contract missing")
for entry in ("FATAL_NORMALIZE_GS 8", "FATAL_NORMALIZE_GS 16"):
    if entry not in INTR:
        raise SystemExit("AP/fatal entry source gate: fatal GS normalization missing")
if "io_wrmsr(MSR_GS_BASE, 0);" not in CPU:
    raise SystemExit("AP/fatal entry source gate: user GS zero invariant missing")
for obj in ("kernel/intr.c.o", "kernel/apic.c.o", "drv/early_serial.c.o"):
    if obj not in MAKEFILE:
        raise SystemExit(f"AP/fatal entry source gate: restricted flags missing for {obj}")
if "-mgeneral-regs-only" not in MAKEFILE or "filter-out -flto" not in MAKEFILE:
    raise SystemExit("AP/fatal entry source gate: fatal C closure is not restricted")

print("AP/fatal entry source gate: pre-C state and fatal GS contract PASS")
