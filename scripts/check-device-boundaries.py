#!/usr/bin/env python3
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def fail(message: str) -> None:
    raise SystemExit(f"device boundary gate: {message}")


for path in (
    ROOT / "src/kernel/device/claim.c",
    ROOT / "src/kernel/device/claim_authority.c",
    ROOT / "src/kernel/device/catalog_bootstrap.c",
):
    text = path.read_text()
    for token in ("COM2", "VGA", "Bochs", "0x2f8", "0x1234", "0x1111"):
        if token.lower() in text.lower():
            fail(f"concrete device token {token!r} leaked into {path.relative_to(ROOT)}")

claim = (ROOT / "src/kernel/device/claim.c").read_text()
for token in ("stage_vga", "stage_com2", "prepare_vga", "prepare_com2"):
    if token in claim:
        fail(f"resource-shape dispatch token {token!r} remains in claim core")

service_device = ROOT / "src/service/device"
if service_device.exists() and any(service_device.iterdir()):
    fail("kernel Device implementation remains under src/service/device")

makefile = (ROOT / "Makefile").read_text()
for token in ("KERNEL_DEVICE_SERVICE_SRCS", "ZERO_COM2_PIO_FIXTURE"):
    if token in makefile:
        fail(f"obsolete build coupling {token!r} remains")

print("device mechanism/profile/bootstrap boundary gate: PASS")
