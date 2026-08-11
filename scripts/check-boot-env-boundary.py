#!/usr/bin/env python3
import pathlib
import re


ROOT = pathlib.Path(__file__).resolve().parents[1]
EFI_DENIED = re.compile(r"efi/.*\.h|g_efi_|efi_pointer|\bEFI_[A-Z0-9_]+")
ALLOCATIONS = re.compile(r"\b(?:allocate_pages|allocate_pool|free_pages|free_pool)\b")


def fail(message: str) -> None:
    raise SystemExit(f"boot-env boundary gate: {message}")


isolated = (
    ROOT / "src/arch/x86_64/acpi",
    ROOT / "src/mm",
    ROOT / "src/arch/x86_64/mm",
    ROOT / "src/arch/x86_64/boot/early_pagetable.c",
)
for path in isolated:
    files = [path] if path.is_file() else path.rglob("*")
    for source in files:
        if not source.is_file() or source.suffix not in {".c", ".h"}:
            continue
        if EFI_DENIED.search(source.read_text(encoding="utf-8")):
            fail(f"EFI dependency escaped provider: {source.relative_to(ROOT)}")

provider = ROOT / "src/arch/x86_64/boot/efi/environment.c"
entry = ROOT / "src/arch/x86_64/boot/efi/entry.c"
early_paging = ROOT / "src/arch/x86_64/boot/early_pagetable.c"
for source in (ROOT / "src").rglob("*.c"):
    if source == provider:
        continue
    if ALLOCATIONS.search(source.read_text(encoding="utf-8")):
        fail(f"Boot Services allocation escaped provider: {source.relative_to(ROOT)}")

for source in ROOT.rglob("*"):
    if not source.is_file() or source.suffix not in {".c", ".h"}:
        continue
    if re.search(r"\bg_efi_[A-Za-z0-9_]+\b", source.read_text(encoding="utf-8")):
        fail(f"global EFI authority: {source.relative_to(ROOT)}")

entry_text = entry.read_text(encoding="utf-8")
for forbidden in ("relocate_kernel", "init_global_list_heads", "probe_machine_features"):
    if forbidden in entry_text:
        fail(f"non-entry responsibility returned to efi_entry.c: {forbidden}")

early_paging_text = early_paging.read_text(encoding="utf-8")
for forbidden in ("g_page_allocator", "g_page_allocator_private"):
    if forbidden in early_paging_text:
        fail(f"early paging retained allocator global: {forbidden}")

provider_text = provider.read_text(encoding="utf-8")
if "efi_pointer_to_physical" in provider_text:
    fail("configuration-table address gained higher-half normalization")
if "v1 = (uintptr_t)entry->table" not in provider_text \
        or "v2 = (uintptr_t)entry->table" not in provider_text:
    fail("configuration-table address is not consumed directly")

for source in ROOT.rglob("*"):
    if not source.is_file() or source.suffix not in {".c", ".h"}:
        continue
    text = source.read_text(encoding="utf-8")
    if re.search(r"\b(?:efi_)?boot_environment_[a-zA-Z0-9_]*\s*\(", text):
        fail(f"long boot_environment function name: {source.relative_to(ROOT)}")

header = (ROOT / "include/boot/environment.h").read_text(
    encoding="utf-8"
)
core = (ROOT / "src/boot/environment.c").read_text(encoding="utf-8")
for forbidden in ("X86", "UEFI", "EFI_", "AP_STARTUP", "AP_TRAMPOLINE",
                  "AP_PARAMETER", "512ULL"):
    if forbidden in header or forbidden in core:
        fail(f"architecture policy escaped into boot-env core: {forbidden}")
if re.search(r"(?m)^[ \t]+boot_environment_t\s+[A-Za-z_]\w*\s*(?:[=;])", core):
    fail("boot_environment_t returned to an automatic stack object")
for name in (
    "boot_env_complete_bootstrap_address_space",
    "boot_env_complete_canonical_physical_mapping",
    "boot_env_complete_all_manageable_memory",
    "boot_env_complete_deferred_reclaim",
):
    pattern = rf"{name}\s*\(\s*boot_completion_consumer_t"
    if not re.search(pattern, header):
        fail(f"completion API lost callback transaction: {name}")

print("boot-env boundary gate: provider isolation, bounded stack, and scoped completion PASS")
