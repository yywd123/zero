#!/usr/bin/env python3
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[1]

discovery_sources = (
    ROOT / "src/arch/x86_64/acpi/dmar.c",
    ROOT / "src/arch/x86_64/kernel/cache.c",
)
vtd_source = ROOT / "src/arch/x86_64/kernel/vtd.c"
dmar = discovery_sources[0].read_text()
discovery_text = "\n".join(path.read_text() for path in discovery_sources)
vtd_text = vtd_source.read_text()
for forbidden in (
    "mmio_write8(",
    "mmio_write16(",
    "mmio_write32(",
    "mmio_write64(",
    "VTD_REG_GLOBAL_COMMAND",
    "VTD_REG_ROOT_TABLE_ADDRESS",
    "VTD_REG_CONTEXT_COMMAND",
):
    if forbidden in discovery_text:
        raise SystemExit(f"VT-d capability gate: discovery write path {forbidden!r}")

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
    "x86_cache_writeback_available()",
):
    if required not in vtd_text:
        raise SystemExit(f"VT-d capability gate: plan misses {required!r}")

main = (ROOT / "src/arch/x86_64/main.c").read_text()
if "device_claim_profile_ahci" in main:
    raise SystemExit("VT-d capability gate: production main publishes retired AHCI")

dump_source = (ROOT / "src/arch/x86_64/kernel/boot_dump.c").read_text()
for required in ("implementation=capability-only", "translation=disabled"):
    if required not in dump_source:
        raise SystemExit(f"VT-d capability gate: boot dump misses {required!r}")

for required in (
    "vtd_production_register_read64(",
    "vtd_production_register_write64(",
    "vtd_production_register_write(",
):
    if required not in vtd_text:
        raise SystemExit(f"VT-d activation gate: missing production register boundary {required!r}")

print("VT-d capability/activation source boundary: read-only discovery and owned whitelist PASS")
