#!/usr/bin/env python3
import pathlib
import subprocess
import sys

if len(sys.argv) != 3:
    raise SystemExit("usage: check-active-device-integration-artifacts.py ELF EFI")

elf = pathlib.Path(sys.argv[1]).read_bytes()
efi = pathlib.Path(sys.argv[2]).read_bytes()
symbols = subprocess.check_output(
    ["readelf", "-W", "-s", sys.argv[1]], text=True
)
for symbol in (
    "integration_test_case_active_vga_revoke",
    "integration_test_case_active_com2_revoke",
    "integration_test_case_active_owner_death",
):
    if symbol not in symbols:
        raise SystemExit(f"active device artifact gate: missing symbol {symbol}")
for name in (
    b"active_epoch1_vga_resident_revoke",
    b"active_epoch1_com2_irq_revoke",
    b"active_epoch1_owner_death",
):
    if name not in elf:
        raise SystemExit(f"active device artifact gate: missing {name.decode()}")

for obsolete in (
    b"phase5_synthetic",
    b"synthetic_mmio_revoke",
    b"ring3_phase5_synthetic",
    b"ring3_synthetic_wait",
):
    if obsolete in elf or obsolete in efi:
        raise SystemExit(
            f"active device artifact gate: regression artifact leaked: {obsolete.decode()}"
        )

print("active device integration artifact gate: PASS")
