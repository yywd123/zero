#!/usr/bin/env python3
import pathlib
import sys

if len(sys.argv) != 5:
    raise SystemExit(
        "usage: check-device-v1-regression-artifacts.py KERNEL_ELF EFI "
        "MANAGER_ELF DRIVER_ELF"
    )

kernel = pathlib.Path(sys.argv[1]).read_bytes()
efi = pathlib.Path(sys.argv[2]).read_bytes()
manager = pathlib.Path(sys.argv[3]).read_bytes()
driver = pathlib.Path(sys.argv[4]).read_bytes()

for marker in (
    b"phase5_synthetic",
    b"synthetic_owner_exit",
    b"synthetic_proposal_race",
    b"synthetic_mmio_revoke",
    b"synthetic_wait_death",
):
    if marker not in kernel or marker not in efi:
        raise SystemExit(
            f"Device V1 regression artifact gate: missing {marker.decode()}"
        )

for marker, artifact in (
    (b"zero_synthetic_manager_v1_verify_lifecycle", manager),
    (b"zero_device_pio_read", manager),
    (b"synthetic_driver_v1_main", driver),
):
    if marker not in artifact:
        raise SystemExit(
            f"Device V1 regression artifact gate: missing {marker.decode()}"
        )

print("Device V1 regression artifact gate: isolated obsolete mechanism artifacts PASS")
