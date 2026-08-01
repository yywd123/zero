#!/usr/bin/env python3
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parents[1]
MAKEFILE = (ROOT / "Makefile").read_text(encoding="utf-8")
TESTS = (ROOT / "mk/tests.mk").read_text(encoding="utf-8")
MANIFEST_PATH = ROOT / "mk/device_v1_regression.mk"
MANIFEST = MANIFEST_PATH.read_text(encoding="utf-8")

EXPECTED = {
    "regression/src/service/device_v1.c",
    "regression/src/kernel/device_authority.c",
    "regression/src/kernel/device_authority_internal.h",
    "regression/src/kernel/device_authority_irq.c",
    "regression/src/kernel/device_authority_mmio.c",
    "regression/src/kernel/device_authority_pio.c",
    "regression/src/kernel/device_v1_regression_hook.c",
    "regression/user/device_v1_regression_runtime.c",
    "regression/user/synthetic_manager_v1.c",
    "regression/user/synthetic_driver_v1.c",
    "regression/user/integration_phase5_synthetic.c",
    "regression/src/arch/x86_64/bin/synthetic_driver_v1.nasm",
    "regression/src/arch/x86_64/bin/ring3_phase5_synthetic.nasm",
    "regression/src/arch/x86_64/bin/ring3_synthetic_wait.nasm",
    "regression/unittests/main.c",
    "regression/unittests/device_v1_abi_test.c",
    "regression/unittests/device_v1_test.c",
    "regression/unittests/synthetic_device_test.c",
    "regression/unittests/synthetic_uart_v1_test.c",
}

for path in EXPECTED:
    if not (ROOT / path).is_file():
        raise SystemExit(f"Device V1 source manifest gate: missing {path}")
    if path.endswith("device_authority_internal.h"):
        continue
    if path not in MANIFEST:
        raise SystemExit(f"Device V1 source manifest gate: unlisted {path}")

for marker in (
    "ZERO_DEVICE_V1_REGRESSION ?= 0",
    "-DZERO_DEVICE_V1_REGRESSION=$(ZERO_DEVICE_V1_REGRESSION)",
    "include mk/device_v1_regression.mk",
    "C_SRCS += $(DEVICE_V1_REGRESSION_KERNEL_SRCS)",
):
    if marker not in MAKEFILE:
        raise SystemExit(f"Device V1 source manifest gate: missing {marker!r}")

for marker in (
    "run-device-v1-regression-unittest",
    "ZERO_DEVICE_V1_REGRESSION=1",
    "$(DEVICE_V1_REGRESSION_UNITTEST_SRCS)",
):
    if marker not in TESTS:
        raise SystemExit(f"Device V1 source manifest gate: missing host marker {marker!r}")

active_roots = (ROOT / "src", ROOT / "user", ROOT / "unittests")
retired_paths = re.compile(
    r"(^|/)(device_v1|device_authority(?:_internal|_irq|_mmio|_pio)?|"
    r"synthetic_(?:driver_v1|manager_v1|uart_v1|device)|"
    r"integration_phase5_synthetic|ring3_(?:phase5_synthetic|synthetic_wait))(?:[._/]|$)"
)
for root in active_roots:
    for path in root.rglob("*"):
        if path.is_file() and retired_paths.search(path.relative_to(ROOT).as_posix()):
            raise SystemExit(
                f"Device V1 source manifest gate: retired source outside regression: "
                f"{path.relative_to(ROOT)}"
            )

for path in (ROOT / "include").rglob("*.h"):
    text = path.read_text(encoding="utf-8")
    if any(marker in text for marker in (
        "<kernel/device_authority.h>",
        "<kernel/synthetic_device.h>",
        "<service/device_v1.h>",
        "<zero/device_v1/",
        "CAP_RIGHT_SYNTHETIC_",
        "SYSCALL_SYNTHETIC_DEVICE_",
    )):
        raise SystemExit(
            f"Device V1 source manifest gate: public header leak in {path.relative_to(ROOT)}"
        )

print("Device V1 source manifest gate: explicit manifest/physical quarantine PASS")
