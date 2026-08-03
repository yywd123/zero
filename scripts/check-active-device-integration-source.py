#!/usr/bin/env python3
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[1]
device = (ROOT / "src/integration/tests/device.c").read_text()
regression = (ROOT / "src/integration/tests/device_regression.c").read_text()
catalog = (ROOT / "src/integration/integration_test_catalog.c").read_text()
makefile = (ROOT / "mk/tests.mk").read_text()
container = (ROOT / "src/arch/x86_64/bin/container.S").read_text()

names = (
    "active_epoch1_vga_resident_revoke",
    "active_epoch1_com2_irq_revoke",
    "active_epoch1_owner_death",
)
for name in names:
    if device.count(f'"{name}"') != 2 or catalog.count(f'"{name}"') < 1:
        raise SystemExit(f"active device integration gate: missing suite/catalog entry for {name}")

if "ZERO_DEVICE_V1_REGRESSION" in device or "synthetic_" in device:
    raise SystemExit("active device integration gate: regression workflow leaked device suite")
if "integration_test_device_suite" not in catalog:
    raise SystemExit("active device integration gate: device suite missing from catalog")

required_make = (
    "ZERO_DEVICE_V1_REGRESSION=0",
    "ZERO_QEMU_EXPECTED_TEST_COUNT=54",
    "run-qemu-active-device-integration",
    "QEMU_ACTIVE_DEVICE_ONLY=1 ZERO_DEVICE_V1_REGRESSION=0",
    "ZERO_QEMU_EXPECTED_TEST_COUNT=3",
)
for marker in required_make:
    if marker not in makefile:
        raise SystemExit(f"active device integration gate: missing {marker!r}")

for name in (
    "phase5_synthetic",
    "synthetic_owner_exit",
    "synthetic_proposal_race",
    "synthetic_mmio_revoke",
    "synthetic_wait_death",
):
    if regression.count(f'"{name}"') != 2:
        raise SystemExit(
            f"active device integration gate: malformed Device V1 regression suite {name}"
        )

for artifact in ("ring3_synthetic_wait", "ring3_phase5_synthetic"):
    position = container.find(f"IMPORT_BIN({artifact}")
    guard = container.rfind("#if ZERO_DEVICE_V1_REGRESSION", 0, position)
    end = container.find("#endif", guard)
    if position < 0 or guard < 0 or end < position:
        raise SystemExit(
            f"active device integration gate: regression artifact {artifact} is unguarded"
        )

print("active device integration source/profile gate: PASS")
