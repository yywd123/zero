#!/usr/bin/env python3
import pathlib
import subprocess
import sys


def fail(message: str) -> None:
    raise SystemExit(f"synthetic driver V1 artifact gate: {message}")


if len(sys.argv) != 3:
    fail("usage: check-synthetic-driver-v1.py ELF BIN")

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
for symbol in ("_start", "synthetic_driver_v1_main", "zero_synthetic_read",
               "zero_synthetic_write", "zero_synthetic_wait",
               "zero_synthetic_ack"):
    if not any(
        len(fields := line.split()) >= 8
        and fields[6] != "UND" and fields[7] == symbol
        for line in symbols.splitlines()
    ):
        fail(f"ELF is missing linked symbol {symbol}")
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
if not flat or len(flat) > 64 * 1024:
    fail("flat binary is empty or exceeds 64 KiB")

print(
    "synthetic driver V1 artifact gate: fixed RX flat image, "
    "no bss/relocations/undefined PASS"
)
