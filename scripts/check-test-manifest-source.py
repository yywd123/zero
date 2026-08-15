#!/usr/bin/env python3
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[1]


def fail(message: str) -> None:
    raise SystemExit(f"test manifest source gate: {message}")


header = (ROOT / "include/integration/manifest.h").read_text(encoding="utf-8")
hook_header = (ROOT / "include/kernel/integration_test.h").read_text(encoding="utf-8")
efi = (ROOT / "src/arch/x86_64/boot/efi/environment.c").read_text(encoding="utf-8")
makefile = (ROOT / "Makefile").read_text(encoding="utf-8")
runner = (ROOT / "tools/scaffold/integration_runner.py").read_text(encoding="utf-8")
image_builder = (ROOT / "tools/scaffold/image.py").read_text(encoding="utf-8")
manifest = (ROOT / "src/integration/manifest.c").read_text(encoding="utf-8")
writer = (ROOT / "tools/scaffold/integration_manifest.py").read_text(encoding="utf-8")
parser_header = (ROOT / "include/utils/boot_cmdline.h").read_text(encoding="utf-8")
parser_source = (ROOT / "src/utils/boot_cmdline.c").read_text(encoding="utf-8")
common = (ROOT / "src/integration/tests/common_arch.c").read_text(encoding="utf-8")
common_suite = (ROOT / "src/integration/tests/common.c").read_text(encoding="utf-8")
container = (ROOT / "src/arch/x86_64/bin/container.S").read_text(encoding="utf-8")
hooks = (ROOT / "src/integration/hooks.c").read_text(encoding="utf-8")
cpu = (ROOT / "src/arch/x86_64/kernel/cpu.c").read_text(encoding="utf-8")


def require_qemu_integration_only(source: str, symbols: tuple[str, ...]) -> None:
    qemu_integration_depth = 0
    conditional_depth = 0
    seen = {symbol: False for symbol in symbols}
    for line in source.splitlines():
        stripped = line.strip()
        if stripped.startswith("#ifdef QEMU_INTEGRATION_TEST"):
            conditional_depth += 1
            qemu_integration_depth = conditional_depth
        elif stripped.startswith(("#if", "#ifdef", "#ifndef")):
            conditional_depth += 1
        elif stripped.startswith("#endif"):
            if conditional_depth == qemu_integration_depth:
                qemu_integration_depth = 0
            conditional_depth -= 1
        for symbol in symbols:
            if symbol in line:
                seen[symbol] = True
                if qemu_integration_depth == 0:
                    fail(f"EFI integration-only symbol escaped its guard: {symbol}")
    for symbol, present in seen.items():
        if not present:
            fail(f"EFI integration-only contract missing: {symbol}")

for required in (
    "INTEGRATION_TEST_MANIFEST_MAX_ITERATIONS",
    "integration_test_injection_set_t",
    "integration_test_profile_id",
    "integration_test_runtime_config_t",
):
    if required not in header:
        fail(f"manifest header lost required contract: {required}")
if "integration_test_injection_id" not in hook_header:
    fail("kernel integration hook header lost typed injection ID contract")
if any(forbidden in header for forbidden in (
        "MANIFEST_MAGIC", "MANIFEST_VERSION", "manifest_header",
        "inject_mask", "INTEGRATION_TEST_ALLOWED_INJECT_MASK")):
    fail("fixed binary manifest contract returned")
for injection_id in (
        "BOUNDARY", "SCHED_PREPARE", "SCHED_COMMIT", "AP_PARTIAL_START_FATAL",
        "FATAL_OWNER_NMI", "FATAL_UART_BUSY", "FATAL_STOP"):
    if f"INTEGRATION_TEST_INJECTION_{injection_id}" not in hook_header:
        fail(f"typed integration injection ID missing: {injection_id}")
for injection_name in (
        '"boundary"', '"sched-prepare"', '"sched-commit"',
        '"ap-partial-start-fatal"', '"fatal-owner-nmi"',
        '"fatal-uart-busy"', '"fatal-stop"'):
    if injection_name not in manifest:
        fail(f"canonical integration injection name missing: {injection_name}")
if "phase4-" in manifest:
    fail("phase4 fault bitmap names returned to manifest parsing")
for path in (ROOT / "include", ROOT / "src", ROOT / "unittests"):
    for source_path in path.rglob("*"):
        if source_path.is_file() and source_path.suffix in {".c", ".h", ".S", ".nasm"}:
            source = source_path.read_text(encoding="utf-8")
            if "inject_mask" in source or "INTEGRATION_TEST_ALLOWED_INJECT_MASK" in source:
                fail(f"legacy integration injection mask remains in {source_path.relative_to(ROOT)}")
for required in (
    "EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID",
    "integration_manifest_path",
    "'T', 'E', 'S', 'T', '.', 'M', 'F'",
    "BOOT_PAYLOAD_MAX_BYTES",
    "boot_payload_page_count",
    "efi_capture_fixed_file",
    "integration_runtime_payload_path",
    "'R', 'I', 'N', 'G', '3', '.', 'B', 'I', 'N'",
    "RUNTIME_PAYLOAD_MAX_BYTES",
    "efi_capture_integration_runtime_payload",
    "runtime_payload_page_count",
):
    if required not in efi:
        fail(f"EFI fixed manifest loader lost required contract: {required}")
require_qemu_integration_only(efi, (
    "integration_runtime_payload_path",
    "efi_capture_integration_runtime_payload",
))
for required in (
    "INTEGRATION_TEST_MANIFEST :=",
    "INTEGRATION_TEST_RUNTIME_PAYLOAD :=",
    "INTEGRATION_RUNTIME_PAYLOAD_BIN :=",
    "$(filter-out $(INTEGRATION_RUNTIME_PAYLOAD_BIN),$(BIN_OBJS))",
    "INTEGRATION_TEST_RUNTIME_PAYLOAD",
    "copy-esp: $(INTEGRATION_TEST_RUNTIME_PAYLOAD) $(INTEGRATION_TEST_MANIFEST)",
):
    if required not in makefile:
        fail(f"Make manifest staging lost required contract: {required}")
for source, required in ((parser_header, "boot_cmdline_next_kv"),
                         (parser_header, "boot_cmdline_parse_uint"),
                         (parser_source, "boot_cmdline_is_key_char")):
     if required not in source:
        fail(f"bounded KV parser lost required contract: {required}")
for source, required in ((manifest, "boot_cmdline_next_kv"),
                         (manifest, '"cfg."'),
                         (writer, 'f"profile='),
                         (writer, 'f"iterations=')):
     if required not in source:
        fail(f"dynamic KV manifest lost required contract: {required}")
variant_or_flags = "\n".join(
    line for line in makefile.splitlines()
    if "OBJ_VARIANT" in line or "CFLAGS" in line
)
if any(value in variant_or_flags for value in (
    "QEMU_TEST_SEED", "QEMU_TEST_ITERATIONS", "QEMU_TEST_INJECT",
    "QEMU_TEST_PROFILE",
)):
    fail("runtime test values returned to CFLAGS or OBJ_VARIANT")
if any(value in makefile for value in (
    "QEMU_ACTIVE_DEVICE_ONLY", "QEMU_ENDPOINT_ONLY",
    "QEMU_WAIT_OPERATION_ONLY", "QEMU_WAITSET_ONLY",
    "QEMU_CALL_COMPLETION_ONLY",
)):
    fail("focused profile returned to compile-time configuration")
if "integration_manifest.parse" not in runner:
    fail("runner does not validate and consume the staged manifest")
if runner.count("integration_oracle.main") != 1:
    fail("runner must invoke the Python integration oracle exactly once")
if any(legacy in runner for legacy in (
        "ZERO_LEGACY_SHELL_ORACLE", "serial_settle", "complete_line=",
        "guest_dump_begin=", "expected_skips=")):
    fail("legacy shell integration oracle returned")
if "--timeout-seconds" not in runner:
    fail("Python integration oracle timeout contract is missing")
for required in (
        "payload_source_sha256", "payload_sha256", "ZERO_TEST_PAYLOAD_SHA256",
        "ZERO_TEST_ESP_IMAGE_SHA256", "image_spec_identity", "image_result_identity",
        "esp_image_sha256", "readonly=on"):
    if required not in runner:
        fail(f"runner runtime payload identity contract missing: {required}")
for required in (
        "scaffold.image-spec.v1", "scaffold.image-result.v1", "test-boot-media",
        "not-release", "mkfs.vfat", '"mcopy", "-s"', "source member changed"):
    if required not in image_builder:
        fail(f"Python image identity contract missing: {required}")
if "file=fat:rw:$esp_dir" in runner or "file=fat:ro:$esp_dir" in runner:
    fail("integration runner exposes the private ESP as writable")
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
                         (hooks, "integration_test_injection_enabled"),
                         (cpu, "integration_test_injection_enabled")):
    if required not in source:
        fail("integration runtime configuration is not consumed by all owners")
if re.search(r"\bring3_smoke(?!_supervisor)\b", container):
    fail("runtime smoke payload returned to kernel container")
for source, required in (
        (common_suite, "integration_test_runtime_payload"),
        (common_suite, "integration_test_platform_run_supervised_smoke"),
        (common, "integration_test_platform_run_supervised_smoke"),
        (common, "&__ring3_smoke_supervisor"),
):
    if required not in source:
        fail(f"runtime smoke supervisor contract missing: {required}")
if "integration_test_platform_run_smoke_guest" in common:
    fail("kernel direct runtime smoke helper remains")
if "integration_test_runtime_payload" in common:
    fail("kernel architecture code consumes the runtime payload accessor")
if re.search(r"integration_test_load_flat_guest_image\s*\([^;]*\bpayload\b",
        common, re.DOTALL):
    fail("runtime payload is still loaded as a kernel-selected executable")
if not re.search(r"integration_test_map_readonly_guest_data\s*\([^;]*\bpayload\b",
        common, re.DOTALL):
    fail("runtime payload is not transported as readonly supervisor data")

print("test manifest source gate: fixed manifest/runtime payload, bounded inputs, and artifact isolation PASS")
