#!/usr/bin/env python3
import pathlib
import re


ROOT = pathlib.Path(__file__).resolve().parents[1]
INCLUDE_ROOT = ROOT / "include"
ZERO_ROOT = INCLUDE_ROOT / "zero"
EXPERIMENTAL_ROOT = ZERO_ROOT / "experimental"
SERVICE_EXPERIMENTAL_ROOT = INCLUDE_ROOT / "service" / "experimental"
REGRESSION_ROOT = ROOT / "regression" / "include"
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')
EXPERIMENTAL_SYSCALL_RE = re.compile(
    r"^#define\s+ZERO_EXPERIMENTAL_[A-Z0-9_]+_SYSCALL_[A-Z0-9_]+\s+"
    r"UINT64_C\((0x[0-9a-fA-F]+|[0-9]+)\)$",
    re.MULTILINE,
)
EXPERIMENTAL_SYSCALL_MIN = 0x7F000000
EXPERIMENTAL_SYSCALL_MAX = 0x7F00FFFF
EXPERIMENTAL_AREAS = {
    0x01: "device",
    0x02: "construction",
    0x03: "wait",
    0x04: "memory_slice",
    0x05: "endpoint",
    0x06: "call",
}


def fail(message: str) -> None:
    raise SystemExit(f"ABI namespace gate: {message}")


def is_regression_spelling(spelling: str) -> bool:
    return "regression" in pathlib.PurePosixPath(
        spelling.replace("\\", "/")
    ).parts


def local_includes(header: pathlib.Path) -> list[tuple[str, pathlib.Path]]:
    includes = []
    for line in header.read_text(encoding="utf-8").splitlines():
        match = INCLUDE_RE.match(line)
        if not match:
            continue
        delimiter, spelling = match.groups()
        if is_regression_spelling(spelling):
            fail(
                "stable header uses regression include spelling: "
                f"{header.relative_to(ROOT)} -> {spelling}"
            )
        candidates = []
        if delimiter == '"':
            candidates.append(header.parent / spelling)
        candidates.extend((INCLUDE_ROOT / spelling, REGRESSION_ROOT / spelling))
        for candidate in candidates:
            if candidate.is_file():
                resolved = candidate.resolve()
                if all(resolved != included for _, included in includes):
                    includes.append((spelling, resolved))
    return includes


def check_stable_root(root: pathlib.Path) -> None:
    def visit(header: pathlib.Path, chain: list[pathlib.Path]) -> None:
        if header in chain:
            return
        next_chain = chain + [header]
        if header.is_relative_to(EXPERIMENTAL_ROOT):
            rendered = " -> ".join(
                str(item.relative_to(ROOT)) for item in next_chain
            )
            fail(f"stable header reaches experimental ABI: {rendered}")
        if header.is_relative_to(SERVICE_EXPERIMENTAL_ROOT):
            rendered = " -> ".join(
                str(item.relative_to(ROOT)) for item in next_chain
            )
            fail(f"stable header reaches experimental service: {rendered}")
        if header.is_relative_to(REGRESSION_ROOT):
            rendered = " -> ".join(
                str(item.relative_to(ROOT)) for item in next_chain
            )
            fail(f"stable header reaches regression-only header: {rendered}")
        for _, included in local_includes(header):
            visit(included, next_chain)

    visit(root.resolve(), [])


if not EXPERIMENTAL_ROOT.is_dir():
    fail("include/zero/experimental is missing")

experimental_headers = sorted(EXPERIMENTAL_ROOT.glob("*.h"))
if not experimental_headers:
    fail("include/zero/experimental contains no headers")
for header in experimental_headers:
    if re.search(r"_v[0-9]+\.h$", header.name):
        fail(f"experimental header uses a compatibility version name: {header.name}")
    for spelling, included in local_includes(header):
        if included.is_relative_to(SERVICE_EXPERIMENTAL_ROOT):
            fail(
                "public experimental header reaches service-private API: "
                f"{header.relative_to(ROOT)} -> {spelling}"
            )

schema_headers = [
    EXPERIMENTAL_ROOT / "device.h",
    EXPERIMENTAL_ROOT / "construction.h",
    EXPERIMENTAL_ROOT / "wait.h",
    EXPERIMENTAL_ROOT / "memory_slice.h",
    EXPERIMENTAL_ROOT / "endpoint.h",
    EXPERIMENTAL_ROOT / "call.h",
    EXPERIMENTAL_ROOT / "native_image.h",
    EXPERIMENTAL_ROOT / "registry_wire.h",
]
experimental_syscalls = []
for schema_header in schema_headers:
    if not schema_header.is_file():
        fail(f"experimental schema header is missing: {schema_header.name}")
    schema_text = schema_header.read_text(encoding="utf-8")
    namespace = (
        "REGISTRY" if schema_header.name == "registry_wire.h"
        else schema_header.stem.upper()
    )
    if f"ZERO_EXPERIMENTAL_{namespace}_ABI_EPOCH" not in schema_text:
        fail(f"experimental {namespace} header has no ABI epoch")
    experimental_syscalls.extend(
        int(value, 0) for value in EXPERIMENTAL_SYSCALL_RE.findall(schema_text)
    )

registry_wire_text = (EXPERIMENTAL_ROOT / "registry_wire.h").read_text(
    encoding="utf-8"
)
for private_name in ("registry_t", "registry_dispatch_tx_t", "dispatch_prepare"):
    if private_name in registry_wire_text:
        fail(f"Registry Wire V1 exposes native service name: {private_name}")

for source in sorted((ROOT / "src").rglob("*.c")):
    text = source.read_text(encoding="utf-8")
    if "syscall_descriptor_copy_fixed(" in text and source.name != "syscall_descriptor.c":
        fail(
            "experimental descriptor uses the global ABI version helper: "
            f"{source.relative_to(ROOT)}"
        )
if not experimental_syscalls:
    fail("experimental Device header has no isolated syscall allocation")
if len(experimental_syscalls) != len(set(experimental_syscalls)):
    fail("experimental syscall numbers are not unique")
if any(number < EXPERIMENTAL_SYSCALL_MIN for number in experimental_syscalls):
    fail("experimental syscall overlaps the stable low-number namespace")
if any(number > EXPERIMENTAL_SYSCALL_MAX for number in experimental_syscalls):
    fail("experimental syscall does not use the 0x7f00aaoo encoding")
for number in experimental_syscalls:
    area = (number >> 8) & 0xFF
    if area not in EXPERIMENTAL_AREAS:
        fail(f"experimental syscall uses unregistered area 0x{area:02x}")

abi_text = (ZERO_ROOT / "abi.h").read_text(encoding="utf-8")
retired_wait_names = (
    "SYSCALL_WAIT_TOKEN_CREATE",
    "SYSCALL_WAIT_CANCEL",
    "SYSCALL_FUTEX_WAIT",
    "SYSCALL_FUTEX_WAKE",
    "SYSCALL_PROCESS_WAIT",
    "syscall_wait_token_create_descriptor_t",
    "syscall_process_wait_descriptor_t",
    "syscall_process_exit_record_t",
)
retired_ipc_names = (
    "SYSCALL_MEMORY_SLICE_CREATE",
    "SYSCALL_ENDPOINT_CREATE",
    "SYSCALL_ENDPOINT_SEND",
    "SYSCALL_ENDPOINT_RECEIVE",
    "SYSCALL_ENDPOINT_SHUTDOWN",
    "SYSCALL_ENDPOINT_INSPECT",
    "CAP_RIGHT_MEMORY_CREATE_SLICE",
    "CAP_RIGHT_MEMORY_SLICE_ALL",
    "CAP_RIGHT_ENDPOINT_SEND",
    "CAP_RIGHT_ENDPOINT_RECEIVE",
    "CAP_RIGHT_ENDPOINT_SHUTDOWN",
    "CAP_RIGHT_ENDPOINT_INSPECT",
    "CAP_RIGHT_ENDPOINT_ALL",
    "syscall_memory_slice_create_descriptor_t",
    "syscall_endpoint_",
)
retired_device_names = (
    "CAP_RIGHT_SYNTHETIC_",
    "CAP_RIGHT_DEVICE_PIO_",
    "CAP_RIGHT_DEVICE_MMIO_",
    "CAP_RIGHT_DEVICE_IRQ_",
    "SYSCALL_SYNTHETIC_DEVICE_",
    "SYSCALL_DEVICE_PIO_",
    "SYSCALL_DEVICE_MMIO_",
    "SYSCALL_DEVICE_IRQ_",
    "syscall_synthetic_device_",
    "syscall_device_irq_",
    "syscall_device_mmio_",
)
for retired_name in retired_wait_names + retired_ipc_names + retired_device_names:
    if retired_name in abi_text:
        fail(f"stable ABI retains retired experimental name: {retired_name}")

for stable_header in sorted(ZERO_ROOT.rglob("*.h")):
    if stable_header.is_relative_to(EXPERIMENTAL_ROOT):
        continue
    check_stable_root(stable_header)

if not SERVICE_EXPERIMENTAL_ROOT.is_dir():
    fail("include/service/experimental is missing")
service_experimental_headers = sorted(SERVICE_EXPERIMENTAL_ROOT.glob("*.h"))
if not service_experimental_headers:
    fail("include/service/experimental contains no headers")
for header in service_experimental_headers:
    if re.search(r"_v[0-9]+\.h$", header.name):
        fail(
            "experimental service header uses a compatibility version name: "
            f"{header.name}"
        )
if (INCLUDE_ROOT / "service" / "spawn.h").exists():
    fail("stable service retains unpromoted spawn header: service/spawn.h")

registry_wire = EXPERIMENTAL_ROOT / "registry_wire.h"
registry_wire_text = registry_wire.read_text(encoding="utf-8")
if "ZERO_EXPERIMENTAL_REGISTRY_ABI_EPOCH 1U" not in registry_wire_text:
    fail("experimental Registry wire header has no epoch 1 classification")
for required_registry_wire_name in (
    "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_MAGIC",
    "zero_experimental_registry_wire_v1_message_header_t",
    "zero_experimental_registry_wire_v1_status_t",
):
    if required_registry_wire_name not in registry_wire_text:
        fail(f"Registry wire header lacks Wire V1 name: {required_registry_wire_name}")

old_registry_re = re.compile(
    r"\b(?:registry_v1(?:_[A-Za-z0-9_]+)?|REGISTRY_V1_[A-Z0-9_]+|"
    r"zero_registry_[A-Za-z0-9_]+|ZERO_REGISTRY_[A-Z0-9_]+)\b"
)
old_registry_path_re = re.compile(
    r"(?:registry_v1(?:_wire|_test)?\.(?:c|h)|"
    r"include/zero/registry(?:_actor)?\.h)$"
)
old_registry_exempt_roots = (
    ROOT / "doc" / "abi" / "checkpoints",
    ROOT / "doc" / "archive",
    ROOT / "milestone-snapshots",
)
for path in ROOT.rglob("*"):
    if not path.is_file() or path.is_relative_to(ROOT / ".git"):
        continue
    if path.resolve() == pathlib.Path(__file__).resolve():
        continue
    if any(path.is_relative_to(root) for root in old_registry_exempt_roots):
        continue
    if path.is_relative_to(ROOT / "output"):
        continue
    relative = path.relative_to(ROOT).as_posix()
    if old_registry_path_re.search(relative):
        fail(f"project retains retired Registry path: {relative}")
    try:
        text = path.read_text(encoding="utf-8")
    except (UnicodeError, OSError):
        continue
    match = old_registry_re.search(text)
    if match:
        fail(
            "project retains retired Registry symbol: "
            f"{relative}: {match.group(0)}"
        )

old_native_image_re = re.compile(
    r"\b(?:native_image_v1(?:_[A-Za-z0-9_]+)?|NATIVE_IMAGE_V1_[A-Z0-9_]+)\b"
)
old_native_image_path_re = re.compile(r"native_image_v1(?:_test)?\.(?:c|h)$")
old_native_image_exempt_roots = (
    ROOT / "doc" / "abi" / "checkpoints",
    ROOT / "doc" / "archive",
    ROOT / "milestone-snapshots",
)
for path in ROOT.rglob("*"):
    if not path.is_file() or path.is_relative_to(ROOT / ".git"):
        continue
    if path.resolve() == pathlib.Path(__file__).resolve():
        continue
    if any(path.is_relative_to(root) for root in old_native_image_exempt_roots):
        continue
    if path.is_relative_to(ROOT / "output"):
        continue
    if old_native_image_path_re.search(path.name):
        fail(f"project retains retired Native Image V1 path: {path.relative_to(ROOT)}")
    try:
        text = path.read_text(encoding="utf-8")
    except (UnicodeError, OSError):
        continue
    match = old_native_image_re.search(text)
    if match:
        fail(
            "project retains retired Native Image V1 symbol: "
            f"{path.relative_to(ROOT)}: {match.group(0)}"
        )

for retired_header in (
    "synthetic_manager_v1.h",
    "synthetic_driver_v1.h",
    "synthetic_uart_v1.h",
):
    if (ZERO_ROOT / retired_header).exists():
        fail(f"public include retains Device V1 header: {retired_header}")

private_abi = REGRESSION_ROOT / "zero" / "device_v1" / "abi.h"
private_runtime = REGRESSION_ROOT / "zero" / "device_v1" / "runtime.h"
if not private_abi.is_file() or not private_runtime.is_file():
    fail("private Device V1 regression ABI/runtime headers are missing")
for header in REGRESSION_ROOT.rglob("*.h"):
    text = header.read_text(encoding="utf-8")
    if "ZERO_DEVICE_V1_REGRESSION" not in text and any(
        marker in text for marker in ("device_v1", "synthetic_device")
    ):
        fail(f"private Device V1 header lacks regression guard: {header}")

print(
    "ABI namespace gate: experimental ABI/service, Registry epoch/Wire V1, "
    "retired Native Image V1, and private Device V1 isolation PASS"
)
