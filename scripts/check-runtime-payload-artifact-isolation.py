#!/usr/bin/env python3
from __future__ import annotations

import hashlib
import pathlib
import subprocess
import sys


def fail(message: str) -> None:
    raise RuntimeError(message)


if len(sys.argv) != 10:
    raise SystemExit(
        "usage: check-runtime-payload-artifact-isolation.py REPO MAKE ELF EFI "
        "PAYLOAD BUILD_MODE CC CXX DEVICE_V1"
    )

repo = pathlib.Path(sys.argv[1])
make = sys.argv[2]
elf = pathlib.Path(sys.argv[3])
efi = pathlib.Path(sys.argv[4])
payload = pathlib.Path(sys.argv[5])
mode, cc, cxx, device_v1 = sys.argv[6:10]


def digest(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


original = payload.read_bytes()
if not original:
    raise SystemExit("runtime payload artifact isolation gate: payload is empty")
elf_hash = digest(elf)
efi_hash = digest(efi)
if original in elf.read_bytes() or original in efi.read_bytes():
    raise SystemExit(
        "runtime payload artifact isolation gate: original payload bytes are embedded"
    )
mutated = bytearray(original)
mutated[0] ^= 0xFF
command = [
    make,
    "copy-esp",
    "QEMU_INTEGRATION_TEST=1",
    f"BUILD_MODE={mode}",
    f"CC={cc}",
    f"CXX={cxx}",
    f"ZERO_DEVICE_V1_REGRESSION={device_v1}",
]
try:
    payload.write_bytes(mutated)
    subprocess.run(command, cwd=repo, check=True, stdout=subprocess.DEVNULL)
    if digest(elf) != elf_hash or digest(efi) != efi_hash:
        fail("runtime payload mutation changed kernel ELF/EFI identity")
    if bytes(mutated) in elf.read_bytes() or bytes(mutated) in efi.read_bytes():
        fail("runtime payload bytes are embedded in the kernel artifact")
finally:
    payload.write_bytes(original)
    subprocess.run(command, cwd=repo, check=True, stdout=subprocess.DEVNULL)

print("runtime payload artifact isolation gate: payload mutation preserves kernel ELF/EFI PASS")
