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
    "test_active_device_vga_resident_revoke",
    "test_active_device_com2_irq_revoke",
    "test_active_device_owner_death_cleanup",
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
