#!/usr/bin/env python3
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
ENTRY = (ROOT / "src/arch/x86_64/boot/entry.S").read_text()
RELOCATION = (ROOT / "src/arch/x86_64/boot/relocation.c").read_text()
EFI_PROVIDER = (ROOT / "src/arch/x86_64/boot/efi/environment.c").read_text()
LINKER = (ROOT / "src/arch/x86_64/linker.ld").read_text()
MAKEFILE = (ROOT / "Makefile").read_text()


for symbol in ("__dynamic_end", "__image_link_end"):
    if symbol not in LINKER or symbol not in ENTRY:
        raise SystemExit(f"EFI relocator source gate: missing bounded symbol {symbol}")
if "__dynamic_begin" not in LINKER or "_DYNAMIC" not in ENTRY:
    raise SystemExit("EFI relocator source gate: missing dynamic table begin")
for check in ("dynamic table has no DT_NULL", "RELA table is outside loaded image",
              "destination is outside loaded image"):
    if check not in RELOCATION:
        raise SystemExit(f"EFI relocator source gate: missing runtime check: {check}")
for check in ("loaded_image->image_base", "loaded_image->image_size"):
    if check not in EFI_PROVIDER:
        raise SystemExit(f"EFI relocator source gate: missing Loaded Image check: {check}")
if "src/arch/$(ARCH)/linker.ld" not in MAKEFILE:
    raise SystemExit("EFI relocator source gate: linker script is not a link dependency")

print("EFI relocator source gate: bounded dynamic/RELA/image contract PASS")
