#!/usr/bin/env python3
import pathlib
import subprocess
import sys


def fail(message: str) -> None:
    raise SystemExit(f"production init artifact gate: {message}")


if len(sys.argv) not in (4, 5):
    fail("usage: check-production-init.py ELF BIN PROFILE [ADAPTER_INJECT_MASK]")

elf = pathlib.Path(sys.argv[1])
binary = pathlib.Path(sys.argv[2])
profile = sys.argv[3]
adapter_inject_mask = int(sys.argv[4], 0) if len(sys.argv) == 5 else 0
if profile not in ("generic", "q35-acceptance"):
    fail(f"unknown profile {profile}")
program_headers = subprocess.check_output(
    ["readelf", "-W", "-l", str(elf)], text=True
)
load_lines = [
    line.split() for line in program_headers.splitlines()
    if line.lstrip().startswith("LOAD")
]
if len(load_lines) != 1:
    fail("ELF must contain exactly one LOAD segment")
load = load_lines[0]
if int(load[2], 16) != 0x400000 or int(load[3], 16) != 0x400000:
    fail("ELF LOAD segment is not fixed at 0x400000")
if "R" not in load or "E" not in load or "W" in load:
    fail("ELF LOAD segment must be RX")

sections = subprocess.check_output(["objdump", "-h", str(elf)], text=True)
for line in sections.splitlines():
    fields = line.split()
    if len(fields) < 3 or not fields[0].isdigit():
        continue
    name = fields[1]
    size = int(fields[2], 16)
    if size and (name in (".data", ".bss")
                 or name.startswith((".rel.", ".rela."))):
        fail(f"ELF contains non-empty forbidden section {name}")

symbols = subprocess.check_output(
    ["readelf", "-W", "-s", str(elf)], text=True
)
required = (
    "_start",
    "init_main",
    "registry_init",
    "registry_set_owner_assert",
    "registry_enroll",
    "zero_experimental_registry_wire_v1_dispatch_prepare",
    "zero_experimental_registry_wire_v1_dispatch_commit",
    "zero_experimental_registry_wire_v1_dispatch_abort",
    "zero_experimental_registry_actor_process_one",
    "zero_experimental_registry_actor_maintenance",
    "zero_experimental_registry_actor_loop",
    "supervisor_runtime_init",
    "supervisor_runtime_poll",
    "zero_experimental_supervisor_process_wait_poll",
    "zero_experimental_native_image_parse_wire_v1",
    "spawn_transaction_run",
)
for symbol in required:
    if not any(
        len(fields := line.split()) >= 8
        and fields[6] != "UND" and fields[7] == symbol
        for line in symbols.splitlines()
    ):
        fail(f"ELF is missing linked core symbol {symbol}")
undefined = [
    fields[7]
    for line in symbols.splitlines()
    if len(fields := line.split()) >= 8 and fields[6] == "UND"
    and fields[7] != "0"
]
if undefined:
    fail("ELF has unresolved symbols: " + ", ".join(sorted(set(undefined))))

relocations = subprocess.check_output(
    ["readelf", "-W", "-r", str(elf)], text=True
)
if "There are no relocations in this file." not in relocations:
    fail("ELF contains relocations")

entry_line = next(
    (line for line in subprocess.check_output(
        ["readelf", "-W", "-h", str(elf)], text=True
    ).splitlines() if "Entry point address:" in line),
    "",
)
if entry_line.split()[-1:] != ["0x400000"]:
    fail("ELF entry point is not 0x400000")

flat = binary.read_bytes()
if not flat or len(flat) > 128 * 1024:
    fail("flat binary is empty or exceeds 128 KiB")
if flat.count(b"zero: production init ready\n") != 1:
    fail("flat binary must contain exactly one ready marker")
if flat.count(b"zero: production lifecycle verified\n") != 1:
	fail("flat binary must contain exactly one lifecycle marker")
device_markers = (
    b"zero: production experimental device catalog opened\n",
    b"zero: production experimental COM2 claim verified\n",
    b"zero: production experimental COM2 driver READY verified\n",
    b"zero: production experimental COM2 serial service verified\n",
)
expected_device_markers = 1 if profile == "q35-acceptance" else 0
for marker in device_markers:
    if flat.count(marker) != expected_device_markers:
        fail(f"profile {profile} has invalid device acceptance marker count")
vga_marker_count = 0 if adapter_inject_mask & 4 else expected_device_markers
if flat.count(b"zero: production experimental VGA claim verified\n") != vga_marker_count:
    fail(f"profile {profile} has invalid VGA acceptance marker count")
adapter_markers = (
    (b"zero: production adapter injected COM2 pre-start failure\n", 1),
    (b"zero: production adapter injected COM2 post-start failure\n", 2),
    (b"zero: production adapter injected VGA post-start failure\n", 4),
    (b"zero: production adapter VGA cleanup complete\n", 4),
)
for marker, bit in adapter_markers:
    expected = 1 if adapter_inject_mask & bit else 0
    if flat.count(marker) != expected:
        fail(f"profile {profile} has invalid adapter injection marker count")
q35_symbols = (
    "production_experimental_com2_child_start",
    "production_experimental_vga_child_start",
)
for symbol in q35_symbols:
    present = any(
        len(fields := line.split()) >= 8
        and fields[6] != "UND" and fields[7] == symbol
        for line in symbols.splitlines()
    )
    if present != (profile == "q35-acceptance"):
        fail(f"profile {profile} has invalid q35 symbol {symbol}")
if b"zero: production phase5 synthetic" in flat:
	fail("flat binary still contains superseded synthetic Device marker")
if flat.count(b"zero: unauthorized child debug marker\n") != 1:
    fail("flat binary must contain exactly one denied child marker")

print(
    "production init artifact gate: fixed RX flat image, NASM entry, "
    f"registry/supervisor core, profile={profile}, no bss/relocations/undefined PASS"
)
