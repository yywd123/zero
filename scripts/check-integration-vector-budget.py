#!/usr/bin/env python3
import re
import tomllib
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
HEADER = (ROOT / "include/kernel/external_vector.h").read_text()
DEVICE = (ROOT / "src/integration/tests/device.c").read_text()
TESTS = (ROOT / "mk/tests.mk").read_text()
MAKEFILE = (ROOT / "Makefile").read_text()
SCAFFOLD = tomllib.loads((ROOT / "scaffold.toml").read_text())


def define(name: str) -> int:
    match = re.search(rf"^#define {name} UINT8_C\((0x[0-9a-fA-F]+)\)$", HEADER,
                      re.MULTILINE)
    if not match:
        raise SystemExit(f"integration vector budget gate: missing {name}")
    return int(match.group(1), 16)


first = define("EXTERNAL_VECTOR_DYNAMIC_FIRST")
last = define("EXTERNAL_VECTOR_DYNAMIC_LAST")
available = last - first + 1
routes_per_iteration = (
    len(re.findall(r"active_device_claim\(false,", DEVICE))
    + len(re.findall(r"active_device_clean_rebind\(false\)", DEVICE))
)
release_run = SCAFFOLD.get("debug", {}).get("qemu-release-guest", {}).get("run", {})
iterations = release_run.get("iterations")
if routes_per_iteration == 0 or not isinstance(iterations, int):
    raise SystemExit("integration vector budget gate: missing active route budget")
safe_iterations = available // routes_per_iteration
if iterations != safe_iterations:
    raise SystemExit(
        "integration vector budget gate: release iterations "
        f"{iterations} != {available}/{routes_per_iteration}={safe_iterations}"
    )
make_default = re.search(r"^QEMU_TEST_ITERATIONS \?= (\d+)$", MAKEFILE,
                         re.MULTILINE)
target_default = re.search(
    r"run-qemu-integration:.*?QEMU_TEST_ITERATIONS=\$\$\{ZERO_TEST_ITERATIONS:-(\d+)\}",
    TESTS, re.DOTALL)
if not make_default or not target_default:
    raise SystemExit("integration vector budget gate: missing default iterations")
for source, value in (
    ("Makefile", int(make_default.group(1))),
    ("run-qemu-integration", int(target_default.group(1))),
):
    if value != safe_iterations:
        raise SystemExit(
            f"integration vector budget gate: {source} default {value} "
            f"!= safe iterations {safe_iterations}"
        )

print(
    "integration vector budget gate: "
    f"{available} vectors / {routes_per_iteration} IRQ routes = "
    f"{safe_iterations} active iterations PASS"
)
