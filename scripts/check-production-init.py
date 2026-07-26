#!/usr/bin/env python3
import pathlib
import subprocess
import sys


def fail(message: str) -> None:
    raise SystemExit(f"production init artifact gate: {message}")


if len(sys.argv) != 3:
    fail("usage: check-production-init.py ELF BIN")

elf = pathlib.Path(sys.argv[1])
binary = pathlib.Path(sys.argv[2])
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
    "registry_v1_init",
    "registry_v1_set_owner_assert",
    "registry_v1_enroll",
    "registry_v1_dispatch_prepare",
    "registry_v1_dispatch_commit",
    "registry_v1_dispatch_abort",
    "zero_registry_actor_v1_process_one",
    "zero_registry_actor_v1_maintenance",
    "zero_registry_actor_v1_loop",
    "supervisor_runtime_v1_init",
    "supervisor_runtime_v1_poll",
    "zero_supervisor_v1_process_wait_poll",
    "native_image_v1_parse",
    "spawn_v1_transaction_run",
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
if flat.count(b"zero: unauthorized child debug marker\n") != 1:
    fail("flat binary must contain exactly one denied child marker")

print(
    "production init artifact gate: fixed RX flat image, NASM entry, "
    "registry/supervisor core, no bss/relocations/undefined PASS"
)
