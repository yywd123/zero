#!/usr/bin/env python3
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
ARCH = ROOT / "src/arch/x86_64"
KERNEL = ARCH / "kernel"
INTEGRATION = ARCH / "integration"

misplaced = sorted(
    path.relative_to(ROOT)
    for path in KERNEL.iterdir()
    if "integration" in path.name
)
if misplaced:
    raise SystemExit(
        "integration layout gate: test-only files remain in architecture kernel: "
        + ", ".join(map(str, misplaced))
    )

required = {
    "entry.c",
    "runner.c",
    "runner.h",
    "guest_loader.c",
    "guest_loader.h",
    "syscall_transport.c",
    "syscall_transport.h",
    "qemu_backend.c",
    "qemu_backend.h",
}
present = {path.name for path in INTEGRATION.iterdir() if path.is_file()}
if present != required:
    missing = sorted(required - present)
    extra = sorted(present - required)
    raise SystemExit(
        f"integration layout gate: architecture adapter mismatch "
        f"missing={missing} extra={extra}"
    )

makefile = (ROOT / "Makefile").read_text()
if "src/arch/$(ARCH)/integration" not in makefile:
    raise SystemExit("integration layout gate: Makefile does not own arch integration directory")
if '! -path "src/integration/user/*"' not in makefile:
    raise SystemExit("integration layout gate: userspace guests are not isolated from kernel sources")
if "src/arch/$(ARCH)/kernel/integration_test" in makefile:
    raise SystemExit("integration layout gate: obsolete architecture kernel paths remain")

for path in ROOT.glob("src/integration/**/*.c"):
    text = path.read_text()
    if "arch/x86_64/kernel/integration_test" in text:
        raise SystemExit(
            f"integration layout gate: obsolete cross-layer include in {path.relative_to(ROOT)}"
        )

print("integration architecture/kernel layout gate: PASS")
