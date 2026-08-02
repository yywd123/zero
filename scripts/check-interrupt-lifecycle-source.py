#!/usr/bin/env python3
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
APIC = (ROOT / "src/arch/x86_64/kernel/apic.c").read_text()
INTR = (ROOT / "src/arch/x86_64/kernel/intr.c").read_text()
VECTOR = (ROOT / "src/kernel/external_vector.c").read_text()
CLAIM = (ROOT / "src/kernel/device/claim_authority.c").read_text()


for token in ("pushfq; popq %0; cli", "xapic_wait_icr_idle", "pushq %0; popfq"):
    if token not in APIC:
        raise SystemExit(f"interrupt lifecycle source gate: xAPIC transaction lacks {token}")
if APIC.count("xapic_wait_icr_idle(target, ipi_type, vector);") != 2:
    raise SystemExit("interrupt lifecycle source gate: xAPIC pre/post pending waits missing")
if "entry->quarantined = true;" not in INTR or "|| entry->quarantined" not in INTR:
    raise SystemExit("interrupt lifecycle source gate: IRQ slot quarantine missing")
if "external_vector_quarantined" not in VECTOR:
    raise SystemExit("interrupt lifecycle source gate: vector quarantine bitmap missing")
if "external_vector_retire(irq->vector)" not in CLAIM:
    raise SystemExit("interrupt lifecycle source gate: installed device IRQ is not retired")
if "external_vector_release(" in CLAIM:
    raise SystemExit("interrupt lifecycle source gate: ambiguous vector release API returned")

print("interrupt lifecycle source gate: xAPIC serialization and vector quarantine PASS")
