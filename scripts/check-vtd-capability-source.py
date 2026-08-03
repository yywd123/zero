#!/usr/bin/env python3
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[1]

vtd_sources = (
    ROOT / "src/arch/x86_64/acpi/dmar.c",
    ROOT / "src/arch/x86_64/kernel/cache.c",
    ROOT / "src/arch/x86_64/kernel/vtd.c",
)
dmar = vtd_sources[0].read_text()
vtd_text = "\n".join(path.read_text() for path in vtd_sources)
for forbidden in (
    "mmio_write8(",
    "mmio_write16(",
    "mmio_write32(",
    "mmio_write64(",
    "VTD_REG_GLOBAL_COMMAND",
    "VTD_REG_ROOT_TABLE_ADDRESS",
    "VTD_REG_CONTEXT_COMMAND",
):
    if forbidden in vtd_text:
        raise SystemExit(f"VT-d capability gate: forbidden write path {forbidden!r}")

for required in (
    "VTD_REG_VERSION",
    "VTD_REG_CAPABILITY",
    "VTD_REG_EXTENDED_CAPABILITY",
    "VTD_REG_GLOBAL_STATUS",
    "VTD_GLOBAL_STATUS_TRANSLATION_ENABLED",
    "paging_direct_map_set_uc(",
    "dmar_discover_capabilities(",
):
    if required not in dmar:
        raise SystemExit(f"VT-d capability gate: missing {required!r}")

for required in (
    "vtd_interpret_unit_capability(",
    "vtd_build_activation_plan(",
    "all_units_translation_disabled = true",
    "fault_handling_required = true",
    "invalidation_required = true",
    "bus_master_quiesce_required = true",
    "x86_cache_writeback_available()",
):
    if required not in vtd_text:
        raise SystemExit(f"VT-d capability gate: plan misses {required!r}")

backend = (ROOT / "src/kernel/device/claim_profile_backend.c").read_text()
if "static int prepare_ahci_unsupported" not in backend or "return -ENOTSUP;" not in backend:
    raise SystemExit("VT-d capability gate: AHCI prepare is no longer unsupported")
guarded_publication = (
    "#ifdef ZERO_HOST_TEST\n"
    "void device_claim_profile_ahci_test_publication"
)
if guarded_publication not in backend:
    raise SystemExit("VT-d capability gate: AHCI fixture escaped host-test guard")

main = (ROOT / "src/arch/x86_64/main.c").read_text()
if "device_claim_profile_ahci" in main:
    raise SystemExit("VT-d capability gate: production main publishes AHCI")

evidence = (ROOT / "src/arch/x86_64/kernel/machine_evidence.c").read_text()
for required in ("implementation=capability-only", "translation=disabled"):
    if required not in evidence:
        raise SystemExit(f"VT-d capability gate: evidence misses {required!r}")

print("VT-d capability gate: read-only discovery and AHCI quarantine PASS")
