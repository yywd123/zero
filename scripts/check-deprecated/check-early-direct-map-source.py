#!/usr/bin/env python3
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
EARLY = (ROOT / "src/arch/x86_64/boot/early_pagetable.c").read_text()
PAGING = (ROOT / "src/arch/x86_64/kernel/paging.c").read_text()


def require(text: str, needle: str, message: str) -> None:
    if needle not in text:
        raise SystemExit(f"early direct-map source gate: {message}")


require(EARLY, "direct_map_page_flags", "missing per-page firmware presence policy")
require(EARLY, "direct_map_pte_page", "missing partial 2 MiB PTE construction")
require(EARLY, "direct_map_range_present", "missing sparse range prefilter")
require(EARLY, "nr_regions, paddr, MEM_1G", "empty 1 GiB windows allocate PMDs")
require(EARLY, "nr_regions, leaf, MEM_2M", "empty 2 MiB ranges scan every page")
require(EARLY, "end <= region_end", "uniform 2 MiB ranges still scan every 4 KiB page")
require(PAGING, "paging_translate(kernel_pgd, vmem_higher_half(page)",
        "range validation does not inspect direct-map presence")
if "pmd[j] = leaf | direct_map_leaf_flags" in EARLY:
    raise SystemExit("early direct-map source gate: unconditional PMD mapping returned")

print("early direct-map source gate: sparse firmware-present mapping PASS")
