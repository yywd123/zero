#!/usr/bin/env python3
import pathlib
import subprocess
import sys
import tempfile


MARKER = b"ZERO_INTEGRATION_RING3_SMOKE_SUPERVISOR_V1\0"
REQUIRED_SYMBOLS = (
    "_start",
    "ring3_smoke_supervisor_artifact_v1",
    "ring3_smoke_supervisor_main",
    "integration_smoke_supervisor_build_image",
    "integration_smoke_supervisor_exit_status",
    "integration_smoke_supervisor_export_spawn_result",
    "integration_smoke_supervisor_close_complete",
    "zero_experimental_supervisor_backend_init",
    "zero_experimental_supervisor_process_wait_poll",
    "spawn_transaction_run",
    "spawn_transaction_cleanup_local",
    "supervisor_init",
    "supervisor_runtime_init",
    "supervisor_runtime_start",
    "supervisor_runtime_stop",
    "supervisor_runtime_poll",
)


def fail(message: str) -> None:
    raise SystemExit(f"ring3 smoke supervisor artifact gate: {message}")


if len(sys.argv) != 5:
    fail("usage: check-ring3-smoke-supervisor.py ELF BIN KERNEL-ELF EFI")

elf, flat, kernel, efi = map(pathlib.Path, sys.argv[1:])
for artifact in (elf, flat, kernel, efi):
    if not artifact.is_file():
        fail(f"artifact does not exist: {artifact}")

symbol_text = subprocess.check_output(
    ["readelf", "-W", "-s", str(elf)], text=True
)
defined = set()
undefined = set()
for line in symbol_text.splitlines():
    fields = line.split()
    if len(fields) < 8 or fields[3] in ("FILE", "SECTION"):
        continue
    if fields[6] == "UND":
        undefined.add(fields[7])
    else:
        defined.add(fields[7])
missing = [symbol for symbol in REQUIRED_SYMBOLS if symbol not in defined]
if missing:
    fail("ELF lacks linked implementation symbols: " + ", ".join(missing))
if undefined:
    fail("ELF has unresolved symbols: " + ", ".join(sorted(undefined)))

for artifact in (flat, kernel, efi):
    count = artifact.read_bytes().count(MARKER)
    if count != 1:
        fail(f"{artifact} has marker count {count}, expected 1")
if flat.stat().st_size == 0 or flat.stat().st_size > 256 * 1024:
    fail("flat supervisor binary size is invalid")

with tempfile.TemporaryDirectory() as temporary:
    extracted = pathlib.Path(temporary) / "ring3-smoke-supervisor.bin"
    subprocess.run(
        ["objcopy", "-O", "binary", str(elf), str(extracted)], check=True
    )
    if extracted.read_bytes() != flat.read_bytes():
        fail("flat supervisor binary does not match its ELF")
flat_bytes = flat.read_bytes()
for artifact in (kernel, efi):
    count = artifact.read_bytes().count(flat_bytes)
    if count != 1:
        fail(f"{artifact} embeds supervisor bytes {count} times, expected 1")

print("ring3 smoke supervisor artifact gate: shared supervisor/spawn path and marker PASS")
