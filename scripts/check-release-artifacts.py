#!/usr/bin/env python3
import pathlib
import struct
import subprocess
import sys
import tempfile


def fail(message: str) -> None:
    raise SystemExit(f"release artifact gate: {message}")


if len(sys.argv) not in (5, 6, 8):
    fail(
        "usage: check-release-artifacts.py ARTIFACT_KIND ELF EFI "
        "SOURCE_DATE_EPOCH [IMAGE_BASE] [PRODUCTION_INIT_BIN PROFILE]"
    )

artifact_kind = sys.argv[1]
if artifact_kind not in ("production", "integration"):
    fail("ARTIFACT_KIND must be production or integration")
elf = pathlib.Path(sys.argv[2])
efi = pathlib.Path(sys.argv[3])
epoch = int(sys.argv[4])
expected_image_base = int(sys.argv[5], 0) if len(sys.argv) == 6 else 0x1000000
if len(sys.argv) == 8:
    expected_image_base = int(sys.argv[5], 0)
production_init_bin = pathlib.Path(sys.argv[6]) if len(sys.argv) == 8 else None
production_init_profile = sys.argv[7] if len(sys.argv) == 8 else None
if artifact_kind == "production" and production_init_bin is None:
    fail("production checks require the generated PRODUCTION_INIT_BIN")
if artifact_kind == "integration" and production_init_bin is not None:
    fail("integration checks do not accept PRODUCTION_INIT_BIN")
data = efi.read_bytes()
if len(data) < 0x40 or data[:2] != b"MZ":
    fail(f"{efi} is not a DOS/PE image")
pe = struct.unpack_from("<I", data, 0x3C)[0]
if pe + 24 > len(data) or data[pe:pe + 4] != b"PE\0\0":
    fail(f"{efi} has no valid PE signature")
timestamp = struct.unpack_from("<I", data, pe + 8)[0]
if timestamp != epoch:
    fail(f"PE timestamp {timestamp} does not match SOURCE_DATE_EPOCH {epoch}")
optional = pe + 24
if struct.unpack_from("<H", data, optional)[0] != 0x20B:
    fail("EFI image is not PE32+")
image_base = struct.unpack_from("<Q", data, optional + 24)[0]
if image_base != expected_image_base:
    fail(f"unexpected PE preferred ImageBase 0x{image_base:x}")
directory = optional + 112
reloc_rva, reloc_size = struct.unpack_from("<II", data, directory + 5 * 8)
if reloc_rva == 0 or reloc_size < 12:
    fail("PE Base Relocation Directory is absent")

number_of_sections = struct.unpack_from("<H", data, pe + 6)[0]
optional_size = struct.unpack_from("<H", data, pe + 20)[0]
section_table = optional + optional_size
reloc_offset = None
for index in range(number_of_sections):
    section = section_table + index * 40
    if section + 40 > len(data):
        fail("PE section table is truncated")
    virtual_size, virtual_address, raw_size, raw_offset = struct.unpack_from(
        "<IIII", data, section + 8
    )
    span = max(virtual_size, raw_size)
    if virtual_address <= reloc_rva < virtual_address + span:
        delta = reloc_rva - virtual_address
        if delta + reloc_size > raw_size:
            fail("PE Base Relocation Directory exceeds section raw data")
        reloc_offset = raw_offset + delta
        break
if reloc_offset is None or reloc_offset + reloc_size > len(data):
    fail("PE Base Relocation Directory RVA is not file-backed")

cursor = reloc_offset
reloc_end = reloc_offset + reloc_size
dir64_count = 0
while cursor < reloc_end:
    if cursor + 8 > reloc_end:
        fail("PE relocation block header is truncated")
    page_rva, block_size = struct.unpack_from("<II", data, cursor)
    if page_rva & 0xFFF:
        fail("PE relocation block page RVA is not 4 KiB aligned")
    if block_size < 8 or block_size & 1 or cursor + block_size > reloc_end:
        fail("PE relocation block size is invalid")
    for entry_offset in range(cursor + 8, cursor + block_size, 2):
        entry = struct.unpack_from("<H", data, entry_offset)[0]
        reloc_type = entry >> 12
        if reloc_type == 10:  # IMAGE_REL_BASED_DIR64
            dir64_count += 1
        elif reloc_type != 0:  # IMAGE_REL_BASED_ABSOLUTE padding
            fail(f"unsupported PE base relocation type {reloc_type}")
    cursor += block_size
if cursor != reloc_end or dir64_count == 0:
    fail("PE Base Relocation Directory contains no DIR64 relocation")

program_headers = subprocess.check_output(
    ["readelf", "-W", "-l", str(elf)], text=True
)
for line in program_headers.splitlines():
    if line.lstrip().startswith("LOAD") and "RWE" in line:
        fail("ELF contains an RWX LOAD segment")
for line in program_headers.splitlines():
    if "GNU_STACK" in line and "RWE" in line:
        fail("ELF requests an executable stack")

symbols = subprocess.check_output(
    ["readelf", "-W", "-s", str(elf)], text=True
)
test_symbol_markers = (
    "integration_test",
    "paging_test_",
    "slub_test_",
    "ahci_test_",
    "cpu_test_",
    "sched_test_",
    "ring3_",
)
if artifact_kind == "production":
    for marker in test_symbol_markers:
        if marker in symbols:
            fail(f"production ELF contains test symbol marker {marker!r}")
    forbidden_payload_bytes = (
        b"ring3-smoke-flat-v1",
        b"RING3.BIN",
        b"/efi/zero/ring3.bin",
        b"ring3.bin",
        "\\EFI\\ZERO\\RING3.BIN".encode("utf-16-le"),
    )
    elf_data = elf.read_bytes()
    for marker in forbidden_payload_bytes:
        if marker in elf_data or marker in data:
            fail("production artifact contains integration runtime payload identity")
    experimental_symbols = set()
    for line in symbols.splitlines():
        fields = line.split()
        if (len(fields) >= 8
                and fields[3] not in ("FILE", "SECTION")
                and fields[6] != "UND"
                and fields[7].startswith("zero_experimental_")):
            experimental_symbols.add(fields[7])
    if experimental_symbols:
        fail(
            "production ELF contains experimental ABI symbols: "
            + ", ".join(sorted(experimental_symbols))
        )
    retired_device_markers = (
        "device_authority_",
        "synthetic_device_",
        "device_mmio_map_syscall",
        "device_mmio_unmap_syscall",
        "device_pio_read_syscall",
        "device_pio_write_syscall",
        "device_irq_arm_syscall",
        "device_irq_wait_syscall",
        "device_irq_ack_and_unmask_syscall",
        "device_irq_mask_syscall",
        "device_v1_",
    )
    for marker in retired_device_markers:
        if marker in symbols:
            fail(f"production ELF contains retired Device V1 symbol marker {marker!r}")
else:
    defined_names = {
        fields[7]
        for line in symbols.splitlines()
        if len((fields := line.split())) >= 8
        and fields[3] not in ("FILE", "SECTION")
        and fields[6] != "UND"
    }
    if "__ring3_smoke" in defined_names or "__end_ring3_smoke" in defined_names:
        fail("integration ELF still embeds the runtime smoke payload")

section_headers = subprocess.check_output(
    ["readelf", "-W", "-S", str(elf)], text=True
)
production_section_lines = [
    line for line in section_headers.splitlines()
    if "] .production_init " in line
]
production_symbols = (
    "__production_init_start",
    "__production_init_end",
)
if artifact_kind == "production":
    if len(production_section_lines) != 1:
        fail("production ELF must contain exactly one .production_init section")
    fields = production_section_lines[0].split()
    name_index = fields.index(".production_init")
    if len(fields) <= name_index + 7 or fields[name_index + 1] != "PROGBITS":
        fail("production init section is not PROGBITS")
    section_address = int(fields[name_index + 2], 16)
    section_size = int(fields[name_index + 4], 16)
    flags = fields[name_index + 6]
    if "A" not in flags or "W" in flags or "X" in flags:
        fail("production init section must be alloc, read-only, and non-executable")
    for symbol in production_symbols:
        values = {
            int(line.split()[1], 16)
            for line in symbols.splitlines()
            if len(line.split()) >= 8 and line.split()[7] == symbol
        }
        if not values:
            fail(f"production ELF is missing symbol {symbol}")
        expected = section_address + (
            section_size if symbol == "__production_init_end" else 0
        )
        if values != {expected}:
            fail(
                f"{symbol} does not exactly bound .production_init "
                f"(expected 0x{expected:x}, found {sorted(hex(value) for value in values)})"
            )
    generated_blob = production_init_bin.read_bytes()
    production_init_elf = production_init_bin.with_suffix(".elf")
    production_init_checker = pathlib.Path(__file__).with_name(
        "check-production-init.py"
    )
    subprocess.check_call(
         [sys.executable, str(production_init_checker),
         str(production_init_elf), str(production_init_bin),
         production_init_profile]
    )
    if len(generated_blob) != section_size:
        fail("production init section size does not match the generated NASM artifact")
    with tempfile.TemporaryDirectory(prefix="zero-production-init-") as tmp:
        extracted = pathlib.Path(tmp) / "production-init.bin"
        subprocess.check_call(
            [
                "objcopy",
                "--dump-section",
                f".production_init={extracted}",
                str(elf),
            ]
        )
        if extracted.read_bytes() != generated_blob:
            fail("production init section does not exactly match the NASM artifact")
else:
    if production_section_lines:
        fail("integration ELF contains the production init section")
    for symbol in production_symbols:
        if symbol in symbols:
            fail(f"integration ELF contains production init symbol {symbol}")
    if b"zero: production init ready\n" in elf.read_bytes():
        fail("integration ELF contains the production init ready marker")

undefined = []
for line in symbols.splitlines():
    fields = line.split()
    if len(fields) >= 8 and fields[6] == "UND" and fields[7] != "0":
        undefined.append(fields[7])
if undefined:
    fail("ELF has unresolved symbols: " + ", ".join(sorted(set(undefined))))

elf_data = elf.read_bytes()
test_text_markers = (
    b"ahci-test:",
    b"test: triggering",
    b"test: injected",
    b"test: running",
    b"integration-probe",
)
if artifact_kind == "production":
    for marker in test_text_markers:
        if marker in elf_data:
            fail(f"production ELF contains test text marker {marker!r}")

relocations = subprocess.check_output(
    ["readelf", "-W", "-r", str(elf)], text=True
)
types = set()
for line in relocations.splitlines():
    fields = line.split()
    if len(fields) >= 3 and fields[0].rstrip(":").isalnum() and fields[2].startswith("R_X86_64_"):
        types.add(fields[2])
if types - {"R_X86_64_RELATIVE"}:
    fail("unsupported dynamic relocation types: " + ", ".join(sorted(types)))

notes = subprocess.check_output(["readelf", "-n", str(elf)], text=True)
if "Build ID:" not in notes:
    fail("ELF GNU build-id is absent")

print(
    "release artifact gate: PE timestamp/base reloc, ELF W^X/stack/"
    "relocations/symbols/build-id/test/experimental-isolation/production-init PASS"
)
