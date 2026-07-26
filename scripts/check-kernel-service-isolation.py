#!/usr/bin/env python3
import pathlib
import subprocess
import sys


def fail(message: str) -> None:
    raise SystemExit(f"kernel service isolation gate: {message}")


if len(sys.argv) not in (2, 3, 4):
    fail("usage: check-kernel-service-isolation.py ELF [ordinary-symbols] "
         "[userspace-ELF]")

elf = pathlib.Path(sys.argv[1])
if not elf.is_file():
    fail(f"ELF does not exist: {elf}")

symbols = subprocess.check_output(
    ["readelf", "-W", "-s", str(elf)], text=True
)
forbidden_prefixes = (
    "registry_v1_",
    "supervisor_v1_",
    "spawn_v1_",
    "native_image_v1_",
    "zero_registry_",
    "zero_supervisor_",
    "zero_spawn_",
    "zero_native_",
)
if len(sys.argv) >= 3:
    forbidden_prefixes += tuple(
        prefix for prefix in sys.argv[2].split(",") if prefix
    )
forbidden = set()
for line in symbols.splitlines():
    fields = line.split()
    if (len(fields) >= 8 and fields[3] not in ("FILE", "SECTION")
            and fields[6] != "UND"):
        name = fields[7]
        if name.startswith(forbidden_prefixes):
            forbidden.add(name)

if forbidden:
    fail("kernel defines service symbols: " + ", ".join(sorted(forbidden)))

kind = "integration" if len(sys.argv) >= 3 else "production"
if len(sys.argv) == 4:
    userspace_elf = pathlib.Path(sys.argv[3])
    if not userspace_elf.is_file():
        fail(f"userspace ELF does not exist: {userspace_elf}")
    userspace_symbols = subprocess.check_output(
        ["readelf", "-W", "-s", str(userspace_elf)], text=True
    )
    required = (
        "zero_registry_actor_v1_process_one",
        "registry_v1_dispatch_prepare",
        "supervisor_runtime_v1_poll",
    )
    defined_userspace_symbols = set()
    for line in userspace_symbols.splitlines():
        fields = line.split()
        if (len(fields) >= 8 and fields[3] not in ("FILE", "SECTION")
                and fields[6] != "UND"):
            defined_userspace_symbols.add(fields[7])
    missing = [name for name in required if name not in defined_userspace_symbols]
    if missing:
        fail("integration userspace ELF lacks service path: "
             + ", ".join(missing))
print(f"kernel service isolation gate: no service symbols in {kind} kernel PASS")
