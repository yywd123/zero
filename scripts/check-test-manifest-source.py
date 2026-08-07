#!/usr/bin/env python3
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def fail(message: str) -> None:
    raise SystemExit(f"test manifest source gate: {message}")


header = (ROOT / "include/integration/manifest.h").read_text(encoding="utf-8")
efi = (ROOT / "src/arch/x86_64/boot/efi/environment.c").read_text(encoding="utf-8")
makefile = (ROOT / "Makefile").read_text(encoding="utf-8")
runner = (ROOT / "scripts/run-qemu-integration.sh").read_text(encoding="utf-8")
common = (ROOT / "src/integration/tests/common_arch.c").read_text(encoding="utf-8")
hooks = (ROOT / "src/integration/hooks.c").read_text(encoding="utf-8")
cpu = (ROOT / "src/arch/x86_64/kernel/cpu.c").read_text(encoding="utf-8")

for required in (
    "INTEGRATION_TEST_MANIFEST_MAGIC",
    "INTEGRATION_TEST_MANIFEST_VERSION",
    "integration_test_manifest_header_t",
    "static_assert(sizeof(integration_test_manifest_header_t) == 32",
):
    if required not in header:
        fail(f"manifest header lost required contract: {required}")
for required in (
    "EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID",
    "integration_manifest_path",
    "'T', 'E', 'S', 'T', '.', 'M', 'F'",
    "BOOT_PAYLOAD_MAX_BYTES",
    "boot_payload_page_count",
):
    if required not in efi:
        fail(f"EFI fixed manifest loader lost required contract: {required}")
for required in (
    "INTEGRATION_TEST_MANIFEST :=",
    "write-integration-test-manifest.py",
    "copy-esp: $(INTEGRATION_TEST_MANIFEST)",
):
    if required not in makefile:
        fail(f"Make manifest staging lost required contract: {required}")
variant_or_flags = "\n".join(
    line for line in makefile.splitlines()
    if "OBJ_VARIANT" in line or "CFLAGS" in line
)
if any(value in variant_or_flags for value in (
    "QEMU_TEST_SEED", "QEMU_TEST_ITERATIONS", "QEMU_TEST_INJECT_MASK",
    "QEMU_TEST_PROFILE",
)):
    fail("runtime test values returned to CFLAGS or OBJ_VARIANT")
if any(value in makefile for value in (
    "QEMU_ACTIVE_DEVICE_ONLY", "QEMU_ENDPOINT_ONLY",
    "QEMU_WAIT_OPERATION_ONLY", "QEMU_WAITSET_ONLY",
    "QEMU_CALL_COMPLETION_ONLY",
)):
    fail("focused profile returned to compile-time configuration")
if "read-integration-test-manifest.py" not in runner:
    fail("runner does not validate and consume the staged manifest")
if "QEMU_TEST_INJECT_MASK" in cpu:
    fail("AP startup injection returned to compile-time configuration")
for path in (ROOT / "src").rglob("*"):
    if path.is_file() and path.suffix in {".c", ".h", ".S", ".nasm"}:
        source = path.read_text(encoding="utf-8")
        if any(name in source for name in (
                "QEMU_TEST_SEED", "QEMU_TEST_ITERATIONS", "QEMU_TEST_INJECT_MASK",
                "QEMU_ACTIVE_DEVICE_ONLY", "QEMU_ENDPOINT_ONLY",
                "QEMU_WAIT_OPERATION_ONLY", "QEMU_WAITSET_ONLY",
                "QEMU_CALL_COMPLETION_ONLY")):
            fail(f"runtime test value remains compile-time in {path.relative_to(ROOT)}")
for source, required in ((common, "integration_test_runtime_config"),
                         (hooks, "integration_test_runtime_config"),
                         (cpu, "integration_test_injection_enabled")):
    if required not in source:
        fail("integration runtime configuration is not consumed by all owners")

print("test manifest source gate: fixed EFI path, bounded experimental payload and runtime inputs PASS")
