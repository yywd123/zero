#!/usr/bin/env python3
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[1]
device = (ROOT / "src/integration/tests/device.c").read_text()
catalog = (ROOT / "src/integration/catalog.c").read_text()
makefile = (ROOT / "mk/tests.mk").read_text()

names = (
    "active_epoch1_vga_resident_revoke",
    "active_epoch1_com2_irq_revoke",
    "active_epoch1_owner_death",
)
for name in names:
    if device.count(f'"{name}"') != 2 or catalog.count(f'"{name}"') < 1:
        raise SystemExit(f"active device integration gate: missing suite/catalog entry for {name}")

if "integration_test_device_suite" not in catalog:
    raise SystemExit("active device integration gate: device suite missing from catalog")

required_make = (
    "ZERO_QEMU_EXPECTED_TEST_COUNT=54",
    "run-qemu-active-device-integration",
    "QEMU_TEST_PROFILE=active-device-only",
    "ZERO_QEMU_EXPECTED_TEST_COUNT=3",
)
for marker in required_make:
    if marker not in makefile:
        raise SystemExit(f"active device integration gate: missing {marker!r}")

print("active device integration source/profile gate: PASS")
