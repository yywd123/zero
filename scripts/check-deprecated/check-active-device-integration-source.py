#!/usr/bin/env python3
import pathlib
import tomllib

ROOT = pathlib.Path(__file__).resolve().parents[1]
device = (ROOT / "src/integration/tests/device.c").read_text()
catalog = (ROOT / "src/integration/catalog.c").read_text()
scaffold = tomllib.loads((ROOT / "scaffold.toml").read_text())

names = (
    "active_epoch1_com2_irq_revoke",
    "active_epoch1_owner_death",
)
for name in names:
    if device.count(f'"{name}"') != 2 or catalog.count(f'"{name}"') < 1:
        raise SystemExit(f"active device integration gate: missing suite/catalog entry for {name}")

if "integration_test_device_suite" not in catalog:
    raise SystemExit("active device integration gate: device suite missing from catalog")

profile = scaffold.get("debug", {}).get("qemu-active-device", {})
run = profile.get("run", {}) if isinstance(profile, dict) else {}
if profile.get("extends") != "qemu-integration":
    raise SystemExit("active device integration gate: profile does not extend qemu-integration")
if run.get("test_profile") != "active-device-only" or run.get("iterations") != 1:
    raise SystemExit("active device integration gate: focused run profile is incomplete")

print("active device integration source/profile gate: PASS")
