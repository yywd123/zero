from __future__ import annotations

import re
import tomllib
import hashlib
import os
import subprocess
from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

import common


@dataclass(frozen=True)
class CheckContext:
    root: Path
    timeout_seconds: float
    compiler: str = "gcc"


@dataclass(frozen=True)
class CheckResult:
    checker: str
    status: str
    observed: dict[str, object]
    failure_reason: str | None = None


Checker = Callable[[CheckContext], CheckResult]


def _diff(context: CheckContext) -> CheckResult:
    result = subprocess.run(
        ["git", "diff", "--check", "HEAD", "--"], cwd=context.root,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=False,
    )
    observed = {"exit_code": result.returncode, "output": result.stdout}
    return CheckResult("check-diff", "PASS" if result.returncode == 0 else "FAIL", observed,
                       None if result.returncode == 0 else "git diff --check reported whitespace errors")


def _shell_syntax(context: CheckContext) -> CheckResult:
    files = subprocess.run(
        ["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard", "--", "*.sh", "scaffold"],
        cwd=context.root, stdout=subprocess.PIPE, check=True,
    ).stdout.split(b"\0")
    failures: list[str] = []
    for raw in files:
        if not raw:
            continue
        path = context.root / raw.decode()
        if path.is_file() and subprocess.run(["sh", "-n", str(path)], check=False).returncode:
            failures.append(str(path.relative_to(context.root)))
    return CheckResult("check-shell-syntax", "PASS" if not failures else "FAIL", {"failures": failures},
                       None if not failures else "shell syntax errors")


def _scaffold(context: CheckContext) -> CheckResult:
    result = subprocess.run(
        ["python3", "-m", "unittest", "discover", "-s", "tools/scaffold/tests"],
        cwd=context.root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=False,
        timeout=context.timeout_seconds,
    )
    return CheckResult("check-scaffold", "PASS" if result.returncode == 0 else "FAIL",
                       {"exit_code": result.returncode, "output": result.stdout},
                       None if result.returncode == 0 else "Scaffold test suite failed")


def _missing_source_artifacts(context: CheckContext) -> CheckResult:
    root = context.root / "src" / "arch" / "x86_64" / "bin"
    files = sorted(str(path.relative_to(context.root)) for path in root.glob("*.bin")) if root.is_dir() else []
    return CheckResult("check-no-generated-source-artifacts", "FAIL" if files else "PASS", {"files": files},
                       None if not files else "generated binary artifacts are present in source tree")


def _integration_catalog(context: CheckContext) -> CheckResult:
    test_dir = context.root / "src/integration/tests"
    catalog_path = context.root / "src/integration/catalog.c"
    suites: dict[str, list[str]] = {}
    owners: dict[str, str] = {}
    try:
        for path in sorted(test_dir.glob("*.c")):
            text = path.read_text(encoding="utf-8")
            arrays = {
                match.group(1): re.findall(r'\{\s*"([^"]+)"\s*,', match.group(2))
                for match in re.finditer(
                    r"static\s+const\s+integration_test_case_t\s+(\w+)\s*\[\]\s*=\s*\{(.*?)\};",
                    text, re.S,
                )
            }
            for match in re.finditer(
                r"const\s+integration_test_suite_t\s+(integration_test_\w+_suite)\s*=\s*\{"
                r".*?\.tests\s*=\s*(\w+)\s*,.*?\};", text, re.S,
            ):
                symbol, array = match.groups()
                if array not in arrays:
                    return CheckResult("check-integration-catalog", "FAIL", {"file": str(path)},
                                       f"{symbol} references unknown case array {array}")
                suites[symbol] = arrays[array]
                for case in arrays[array]:
                    if case in owners:
                        return CheckResult("check-integration-catalog", "FAIL", {"case": case},
                                           f"duplicate case in {owners[case]} and {symbol}")
                    owners[case] = symbol
        catalog = catalog_path.read_text(encoding="utf-8")
        declared = set(re.findall(
            r"extern\s+const\s+integration_test_suite_t\s+(integration_test_\w+_suite)\s*;", catalog,
        ))
        if declared != set(suites):
            return CheckResult("check-integration-catalog", "FAIL",
                               {"declared": sorted(declared), "defined": sorted(suites)},
                               "suite declarations differ from source definitions")
        references = set(re.findall(r"&(integration_test_\w+_suite)", catalog))
        missing_refs = sorted(set(suites) - references)
        if missing_refs:
            return CheckResult("check-integration-catalog", "FAIL", {"unreferenced": missing_refs},
                               "suite is compiled but not referenced")
        active_match = re.search(r"active_suites\s*\[\]\s*=\s*\{(.*?)\};", catalog, re.S)
        order_match = re.search(r"active_order\s*\[\]\s*=\s*\{(.*?)\};", catalog, re.S)
        if not active_match or not order_match:
            return CheckResult("check-integration-catalog", "FAIL", {}, "active suite declarations are missing")
        active_suites = re.findall(r"&(integration_test_\w+_suite)", active_match.group(1))
        active_cases = [case for symbol in active_suites for case in suites.get(symbol, [])]
        active_order = re.findall(r'"([^"]+)"', order_match.group(1))
        if len(active_order) != len(set(active_order)) or set(active_cases) != set(active_order):
            return CheckResult("check-integration-catalog", "FAIL",
                               {"active_cases": sorted(active_cases), "active_order": active_order},
                               "active_order is duplicated or incomplete")
        return CheckResult("check-integration-catalog", "PASS",
                           {"suite_count": len(suites), "case_count": len(owners), "active_count": len(active_order)})
    except OSError as error:
        return CheckResult("check-integration-catalog", "ERROR", {}, str(error))


def _integration_layout(context: CheckContext) -> CheckResult:
    root = context.root
    arch = root / "src/arch/x86_64"
    kernel = arch / "kernel"
    integration = arch / "integration"
    misplaced = sorted(str(path.relative_to(root)) for path in kernel.iterdir() if "integration" in path.name)
    required = {
        "entry.c", "runner.c", "runner.h", "guest_loader.c", "guest_loader.h",
        "syscall_transport.c", "syscall_transport.h", "qemu_backend.c", "qemu_backend.h",
    }
    present = {path.name for path in integration.iterdir() if path.is_file()}
    missing = sorted(required - present)
    extra = sorted(present - required)
    makefile = (root / "mk/kernel.mk").read_text()
    errors = list(misplaced)
    if missing or extra:
        errors.append(f"adapter mismatch missing={missing} extra={extra}")
    if "src/arch/$(ARCH)/integration" not in makefile:
        errors.append("Makefile does not own arch integration directory")
    if (root / "src/service").exists() or (root / "src/integration/user").exists():
        errors.append("userspace sources live under src/: guests must be isolated from kernel sources")
    if "src/arch/$(ARCH)/kernel/integration_test" in makefile:
        errors.append("obsolete architecture kernel paths remain")
    for path in root.glob("src/integration/**/*.c"):
        if "arch/x86_64/kernel/integration_test" in path.read_text():
            errors.append(f"obsolete cross-layer include in {path.relative_to(root)}")
    return CheckResult("check-integration-layout", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "integration architecture/kernel layout mismatch")


def _integration_vector_budget(context: CheckContext) -> CheckResult:
    root = context.root
    try:
        header = (root / "include/kernel/external_vector.h").read_text()
        device_path = root / "src/integration/tests/device.c"
        device = device_path.read_text() if device_path.exists() else ""
        makefile = (root / "mk/kernel.mk").read_text()
        scaffold = tomllib.loads((root / "scaffold.toml").read_text())
        first = int(re.search(r"^#define EXTERNAL_VECTOR_DYNAMIC_FIRST UINT8_C\((0x[0-9a-fA-F]+)\)$", header, re.M).group(1), 16)
        last = int(re.search(r"^#define EXTERNAL_VECTOR_DYNAMIC_LAST UINT8_C\((0x[0-9a-fA-F]+)\)$", header, re.M).group(1), 16)
    except (OSError, AttributeError, TypeError, ValueError) as error:
        return CheckResult("check-integration-vector-budget", "ERROR", {}, str(error))
    available = last - first + 1
    routes = len(re.findall(r"active_device_claim\(false,", device)) + len(re.findall(r"active_device_clean_rebind\(false\)", device))
    run = scaffold.get("debug", {}).get("qemu-release-guest", {}).get("run", {})
    iterations = run.get("iterations")
    safe = available // routes if routes else 0
    errors = []
    if routes == 0:
        # 没有动态向量消费者时预算约束是空的：迭代次数不再由向量数量决定。
        return CheckResult("check-integration-vector-budget", "PASS",
                           {"available_vectors": available, "routes_per_iteration": 0,
                            "safe_iterations": None})
    if not isinstance(iterations, int):
        errors.append("missing active route budget")
    elif iterations != safe:
        errors.append(f"release iterations {iterations} != safe iterations {safe}")
    if "QEMU_TEST_ITERATIONS" in makefile:
        errors.append("runtime iterations returned to Makefile")
    return CheckResult("check-integration-vector-budget", "FAIL" if errors else "PASS",
                       {"available_vectors": available, "routes_per_iteration": routes, "safe_iterations": safe},
                       None if not errors else "; ".join(errors))


def _early_direct_map(context: CheckContext) -> CheckResult:
    try:
        early = (context.root / "src/arch/x86_64/boot/early_pagetable.c").read_text()
        paging = (context.root / "src/arch/x86_64/kernel/paging.c").read_text()
        efi_environment = (context.root / "src/arch/x86_64/boot/efi/environment.c").read_text()
    except OSError as error:
        return CheckResult("check-early-direct-map-source", "ERROR", {}, str(error))
    requirements = (
        (early, "direct_map_page_flags", "missing per-page firmware presence policy"),
        (early, "direct_map_pte_page", "missing partial 2 MiB PTE construction"),
        (early, "direct_map_range_present", "missing sparse range prefilter"),
        (early, "source_leaf_flags", "firmware leaf attributes are not normalized"),
        (early, "if(ancestor_nx || (entry & PAGE_NX)) flags |= PAGE_NX;",
         "firmware ancestor NX policy is not preserved"),
        (early, "if(entry & pat_flag) flags |= DIRECT_MAP_SOURCE_PAT;",
         "firmware PAT selector is not collected"),
        (early, "if(common_flags & PAGE_PAT_4K) large_flags |= PAGE_PAT_LARGE;",
         "firmware PAT selector is not preserved across leaf sizes"),
        (early, "paging_entry_phys_addr", "firmware entry addresses bypass MAXPHYADDR extraction"),
        (early, "DIRECT_MAP_SOURCE_FLAGS",
         "firmware regions are not normalized to effective direct-map attributes"),
        (early, "g_early_pagetable_workspace", "large early mapping workspace returned to EFI stack"),
        (early, "collect_mapping_ranges", "bootstrap mapping membership is not coalesced"),
        (early, "nr_regions, paddr, MEM_1G", "empty 1 GiB windows allocate PMDs"),
        (early, "nr_regions, leaf, MEM_2M", "empty 2 MiB ranges scan every page"),
        (early, "end <= region_end", "uniform 2 MiB ranges still scan every 4 KiB page"),
        (paging, "paging_translate(kernel_pgd, vmem_higher_half(page)", "range validation omits direct-map presence"),
        (paging, "if(original_pat != X86_PAT_STANDARD)",
         "non-standard firmware PAT is reinterpreted after direct-map projection"),
        (efi_environment, "io_rdmsr(MSR_IA32_PAT) != X86_PAT_STANDARD",
         "EFI bootstrap prerequisites do not reject non-standard PAT"),
    )
    errors = [message for text, token, message in requirements if token not in text]
    if "pmd[j] = leaf | direct_map_leaf_flags" in early:
        errors.append("unconditional PMD mapping returned")
    if "map_region_t *map_regions = g_early_pagetable_workspace.map_regions" not in early:
        errors.append("map region workspace returned to automatic storage")
    if "page_shift" in early:
        errors.append("firmware leaf size still fragments effective mapping regions")
    return CheckResult("check-early-direct-map-source", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "; ".join(errors))


def _interrupt_lifecycle(context: CheckContext) -> CheckResult:
    try:
        apic = (context.root / "src/arch/x86_64/kernel/apic.c").read_text()
        intr = (context.root / "src/arch/x86_64/kernel/intr.c").read_text()
        vector = (context.root / "src/kernel/external_vector.c").read_text()
        grant_irq = (context.root / "src/kernel/resource/resource_grant_irq.c").read_text()
    except OSError as error:
        return CheckResult("check-interrupt-lifecycle-source", "ERROR", {}, str(error))
    errors = [f"xAPIC transaction lacks {token}" for token in
              ("pushfq; popq %0; cli", "xapic_wait_icr_idle", "pushq %0; popfq") if token not in apic]
    if apic.count("xapic_wait_icr_idle(target, ipi_type, vector);") != 2:
        errors.append("xAPIC pre/post pending waits missing")
    if "entry->quarantined = true;" not in intr or "|| entry->quarantined" not in intr:
        errors.append("IRQ slot quarantine missing")
    if "external_vector_quarantined" not in vector:
        errors.append("vector quarantine bitmap missing")
    if "external_vector_retire(" not in grant_irq:
        errors.append("installed device IRQ is not retired")
    if "external_vector_release(" in grant_irq:
        errors.append("ambiguous vector release API returned")
    return CheckResult("check-interrupt-lifecycle-source", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "; ".join(errors))


def _integration_hook_boundary(context: CheckContext) -> CheckResult:
    callers = (
        "src/kernel/syscall/syscall.c", "src/kernel/debug/panic.c", "src/kernel/address_space/address_space.c",
        "src/kernel/capability/capability.c", "src/kernel/process/process.c", "src/arch/x86_64/kernel/intr.c",
        "src/arch/x86_64/kernel/sched.c", "src/arch/x86_64/drv/emergency_serial.c",
    )
    forbidden = (
        "integration_test_inject(", "integration_test_syscall_override(", "integration_test_panic_exit(",
        "qemu_test_sched_commit_hook(", "qemu_test_address_space_last_release_hook(",
        "qemu_test_formal_wait_callback_hook(", "qemu_test_interrupt_eoi_hook(", "qemu_test_thread_create_fault(",
    )
    errors: list[str] = []
    try:
        for relative in callers:
            text = (context.root / relative).read_text()
            if "#include <kernel/integration_test.h>" not in text:
                errors.append(f"{relative} misses common hook header")
            errors.extend(f"direct test hook {token} in {relative}" for token in forbidden if token in text)
        header = (context.root / "include/kernel/integration_test.h").read_text()
        required = (
            "#ifdef QEMU_INTEGRATION_TEST", "void integration_hook_emit(", "uintptr_t integration_hook_query(",
            "#define INTEGRATION_HOOK_EMIT(event, argument0, argument1) ((void)0)",
            "#define INTEGRATION_HOOK_QUERY(query, argument0, argument1) ((uintptr_t)0)",
            "#define INTEGRATION_HOOK_FAULT_ENABLED(point)",
        )
        errors.extend(f"missing {token}" for token in required if token not in header)
        dispatcher = (context.root / "src/integration/hooks.c").read_text()
        errors.extend(f"dispatcher misses {token}" for token in ("integration_hook_emit", "integration_hook_query")
                      if token not in dispatcher)
    except OSError as error:
        return CheckResult("check-integration-hook-boundary", "ERROR", {}, str(error))
    return CheckResult("check-integration-hook-boundary", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "; ".join(errors))


def _efi_relocator_source(context: CheckContext) -> CheckResult:
    root = context.root
    try:
        entry = (root / "src/arch/x86_64/boot/entry.S").read_text()
        relocation = (root / "src/arch/x86_64/boot/relocation.c").read_text()
        provider = (root / "src/arch/x86_64/boot/efi/environment.c").read_text()
        linker = (root / "src/arch/x86_64/linker.ld").read_text()
        makefile = (root / "mk/kernel.mk").read_text()
    except OSError as error:
        return CheckResult("check-efi-relocator-source", "ERROR", {}, str(error))
    errors = [f"missing bounded symbol {symbol}" for symbol in ("__dynamic_end", "__image_link_end")
              if symbol not in linker or symbol not in entry]
    if "__dynamic_begin" not in linker or "_DYNAMIC" not in entry:
        errors.append("missing dynamic table begin")
    errors.extend(f"missing runtime check: {token}" for token in
                  ("dynamic table has no DT_NULL", "RELA table is outside loaded image", "destination is outside loaded image")
                  if token not in relocation)
    errors.extend(f"missing Loaded Image check: {token}" for token in
                  ("loaded_image->image_base", "loaded_image->image_size") if token not in provider)
    if "src/arch/$(ARCH)/linker.ld" not in makefile:
        errors.append("linker script is not a link dependency")
    return CheckResult("check-efi-relocator-source", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "; ".join(errors))


def _vtd_capability_source(context: CheckContext) -> CheckResult:
    root = context.root
    try:
        dmar = (root / "src/arch/x86_64/acpi/dmar.c").read_text()
        cache = (root / "src/arch/x86_64/kernel/cache.c").read_text()
        vtd = (root / "src/arch/x86_64/kernel/vtd.c").read_text()
        main = (root / "src/arch/x86_64/main.c").read_text()
        dump = (root / "src/arch/x86_64/kernel/boot_dump.c").read_text()
    except OSError as error:
        return CheckResult("check-vtd-capability-source", "ERROR", {}, str(error))
    discovery = dmar + "\n" + cache
    errors = [f"discovery write path {token}" for token in (
        "mmio_write8(", "mmio_write16(", "mmio_write32(", "mmio_write64(",
        "VTD_REG_GLOBAL_COMMAND", "VTD_REG_ROOT_TABLE_ADDRESS", "VTD_REG_CONTEXT_COMMAND",
    ) if token in discovery]
    errors.extend(f"discovery misses {token}" for token in (
        "VTD_REG_VERSION", "VTD_REG_CAPABILITY", "VTD_REG_EXTENDED_CAPABILITY", "VTD_REG_GLOBAL_STATUS",
        "VTD_GLOBAL_STATUS_TRANSLATION_ENABLED", "paging_direct_map_set_uc(", "dmar_discover_capabilities(",
    ) if token not in dmar)
    errors.extend(f"activation plan misses {token}" for token in (
        "vtd_interpret_unit_capability(", "vtd_build_activation_plan(", "all_units_translation_disabled = true",
        "fault_handling_required = true", "invalidation_required = true", "x86_cache_writeback_available()",
        "vtd_production_register_read64(", "vtd_production_register_write64(", "vtd_production_register_write(",
    ) if token not in vtd)
    if "device_claim_profile_ahci" in main:
        errors.append("production main publishes retired AHCI")
    errors.extend(f"boot dump misses {token}" for token in ("implementation=capability-only", "translation=disabled")
                  if token not in dump)
    return CheckResult("check-vtd-capability-source", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "; ".join(errors))


MIT_PUBLIC_HEADER_PATHS = (
    "include/zero/base.h",
    "include/zero/abi.h",
    "include/zero/experimental/construction.h",
    "include/zero/experimental/wait.h",
    "include/zero/experimental/memory_slice.h",
    "include/zero/experimental/endpoint.h",
    "include/zero/experimental/call.h",
    "include/zero/experimental/device.h",
    "include/zero/experimental/capability.h",
    "include/zero/experimental/memory_object.h",
    "include/zero/experimental/execution.h",
    "include/zero/experimental/clock.h",
    "include/zero/experimental/x86_64.h",
)

CONFIRMED_THIRD_PARTY_RULES = {
    "musl-upstream": {
        "class": "THIRD_PARTY_UPSTREAM",
        "evidence": "musl",
        "paths": ("include/third-party/musl/COPYRIGHT", "include/third-party/musl/elf.h"),
    },
    "nanoprintf-upstream": {
        "class": "THIRD_PARTY_UPSTREAM",
        "evidence": "nanoprintf",
        "paths": ("include/third-party/nanoprintf.h",),
    },
}

CONFIRMED_THIRD_PARTY_EVIDENCE = {
    "musl": {
        "copyright_holder": "musl contributors named by include/third-party/musl/COPYRIGHT",
        "current_license_expression": "MIT",
        "target_license_expression": "MIT",
        "source_identity": "include/third-party/musl/elf.h and COPYRIGHT",
        "local_modification": "vendored header; preserve local history",
        "relicense_authority": "not applicable; upstream license preserved",
    },
    "nanoprintf": {
        "copyright_holder": "nanoprintf upstream copyright holders",
        "current_license_expression": "0BSD",
        "target_license_expression": "0BSD",
        "source_identity": "include/third-party/nanoprintf.h",
        "local_modification": "NPF_FORCE_INLINE to NPF_NOINLINE local patch recorded separately",
        "relicense_authority": "not applicable; selected upstream 0BSD option preserved",
    },
}

CONFIRMED_PROJECT_THIRD_PARTY_ADAPTERS = {"src/third-party/nanoprintf-impl.c"}


def _confirmed_third_party_rule_violations(
        rules: Sequence[object], paths: list[str],
        evidence: Mapping[str, object] | None = None) -> list[str]:
    violations: list[str] = []
    rules_by_id = {
        rule.get("id"): rule for rule in rules
        if isinstance(rule, dict) and isinstance(rule.get("id"), str)
    }
    confirmed_paths = {
        path for expected in CONFIRMED_THIRD_PARTY_RULES.values()
        for path in expected["paths"]
    }
    for rule_id, expected in CONFIRMED_THIRD_PARTY_RULES.items():
        rule = rules_by_id.get(rule_id)
        if rule is None:
            violations.append(f"confirmed third-party rule is missing: {rule_id}")
            continue
        if rule.get("class") != expected["class"] \
                or rule.get("evidence") != expected["evidence"] \
                or rule.get("paths") != list(expected["paths"]) \
                or rule.get("prefixes") or rule.get("fallback"):
            violations.append(f"confirmed third-party rule changed: {rule_id}")
    if evidence is not None:
        for evidence_id, expected in CONFIRMED_THIRD_PARTY_EVIDENCE.items():
            record = evidence.get(evidence_id)
            if not isinstance(record, dict) or any(
                    record.get(key) != value for key, value in expected.items()):
                violations.append(
                    f"confirmed third-party evidence changed: {evidence_id}")
    for path in paths:
        protected = path == "third-party" or path.startswith("third-party/") \
            or path == "include/third-party" or path.startswith("include/third-party/") \
            or path == "src/third-party" or path.startswith("src/third-party/")
        if protected and path not in confirmed_paths \
                and path not in CONFIRMED_PROJECT_THIRD_PARTY_ADAPTERS:
            violations.append(f"third-party path lacks a confirmed explicit owner: {path}")
    return violations


def _spdx_annotation_violations(
        annotations: list[tuple[str, int, str]],
        expected_expressions: dict[str, str]) -> list[str]:
    violations: list[str] = []
    seen: set[str] = set()
    candidate_re = re.compile(
        r"^\s*(?://|#|;|--|\*|/\*)\s*SPDX-License-Identifier")
    expression_re = re.compile(
        r"^\s*(?:(?://|#|;|--|\*)\s*|/\*\s*)SPDX-License-Identifier:\s*"
        r"([A-Za-z0-9.+-]+(?:\s+(?:AND|OR|WITH)\s+[A-Za-z0-9.+-]+)*)"
        r"\s*(?:\*/)?\s*$")
    for path, line_number, line in annotations:
        if candidate_re.match(line) is None:
            continue
        match = expression_re.fullmatch(line)
        if match is None:
            violations.append(f"malformed SPDX annotation: {path}:{line_number}")
            continue
        if path in seen:
            violations.append(f"duplicate SPDX annotation: {path}")
            continue
        seen.add(path)
        expected = expected_expressions.get(path)
        if expected is None or expected.startswith("not-applicable-"):
            violations.append(f"SPDX annotation has no license inventory owner: {path}")
        elif match.group(1) != expected:
            violations.append(
                f"SPDX annotation disagrees with license inventory: {path}:"
                f" expected {expected}, observed {match.group(1)}")
    return violations


def _public_headers(context: CheckContext) -> CheckResult:
    include_root = context.root / "include"
    headers = sorted((include_root / "zero").rglob("*.h")) + sorted(
        (include_root / "service/experimental").rglob("*.h"))
    failures: list[dict[str, object]] = []
    mit_headers = set(MIT_PUBLIC_HEADER_PATHS)
    mit_realpaths: dict[str, Path] = {}
    canonical_include_root = include_root.resolve()
    for path in MIT_PUBLIC_HEADER_PATHS:
        absolute = context.root / path
        relative = Path(path)
        ancestors = [context.root.joinpath(*relative.parts[:depth])
                     for depth in range(1, len(relative.parts))]
        if not absolute.is_file() or absolute.is_symlink() \
                or any(ancestor.is_symlink() for ancestor in ancestors) \
                or not absolute.resolve().is_relative_to(canonical_include_root):
            failures.append({
                "header": path.removeprefix("include/"), "language": "include-domain",
                "stderr": "MIT public header must be a non-symlink regular file",
            })
            continue
        mit_realpaths[path] = absolute.resolve()
    try:
        notice_text = (context.root / "LICENSE").read_text(encoding="utf-8")
        license_policy = tomllib.loads(
            (context.root / "compliance/license-inventory.toml").read_text(encoding="utf-8"))
        historical_mit_commit = license_policy.get("historical_mit_through_commit")
        historical_mit_boundary = historical_mit_commit \
            if isinstance(historical_mit_commit, str) else ""
        notice_paths = re.findall(
            r"(?m)^include/(?:zero|service)/[^\s]+\.h$",
            notice_text,
        )
        required_notice = (
            "project-owned content in this\nrepository is licensed under the "
            "GNU General Public License version 3 only.",
            "The complete terms are in LICENSES/GPL-3.0-only.txt.",
            "The following public contract headers are licensed under the MIT License.",
            "The complete terms are in LICENSES/MIT.txt.",
        )
        history = re.findall(r"(?m)^Versions through commit ([0-9a-f]{40}) were$",
                             notice_text)
        historical_mit_oid = subprocess.run(
            ["git", "--no-replace-objects", "rev-parse", "--verify",
             f"{historical_mit_boundary}^{{commit}}"],
            cwd=context.root, text=True, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, check=False,
        ) if historical_mit_boundary else None
        historical_mit_ancestor = subprocess.run(
             ["git", "--no-replace-objects", "merge-base", "--is-ancestor",
             historical_mit_boundary, "HEAD"], cwd=context.root,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
        ) if historical_mit_oid is not None and historical_mit_oid.returncode == 0 else None
        if notice_paths != list(MIT_PUBLIC_HEADER_PATHS) \
                or any(item not in notice_text for item in required_notice) \
                or len(history) != 1 or historical_mit_oid is None \
                or historical_mit_oid.returncode != 0 \
                or historical_mit_oid.stdout.strip() != historical_mit_boundary \
                or historical_mit_ancestor is None or historical_mit_ancestor.returncode != 0 \
                or history[0] != historical_mit_boundary:
            failures.append({
                "header": "LICENSE", "language": "license-boundary",
                "stderr": "root licensing notice differs from the confirmed MIT allowlist",
            })
    except (OSError, UnicodeError, tomllib.TOMLDecodeError) as error:
        failures.append({"header": "LICENSE", "language": "license-boundary",
                         "stderr": str(error)})
    compiler_name = Path(context.compiler).name
    cxx = "clang++" if "clang" in compiler_name else "g++"
    project_include = re.compile(r'^\s*#include\s+[<"]([^>"]+)[>"]', re.MULTILINE)
    for header in headers:
        relative = header.relative_to(include_root)
        repository_relative = header.relative_to(context.root).as_posix()
        for include in project_include.findall(header.read_text(encoding="utf-8")):
            include_path = Path(include)
            if repository_relative in mit_headers \
                    and (include_path.is_absolute() or ".." in include_path.parts):
                failures.append({
                    "header": relative.as_posix(), "language": "include-domain",
                    "stderr": f"MIT public header has non-canonical include: {include}",
                })
                continue
            candidate = include_root / include_path
            candidate_relative = f"include/{include}"
            if repository_relative in mit_headers and candidate.exists() \
                    and (candidate_relative not in mit_headers
                         or candidate.is_symlink()
                         or candidate.resolve() != mit_realpaths.get(candidate_relative)):
                failures.append({
                    "header": relative.as_posix(), "language": "include-domain",
                    "stderr": f"MIT public header includes non-MIT project header: {include}",
                })
        assertions = ""
        if relative.as_posix() == "zero/base.h":
            assertions = ("_Static_assert(ZERO_BIT64(0) == UINT64_C(1), \"bit0\");\n"
                          "_Static_assert(ZERO_BIT64(31) == UINT64_C(0x80000000), \"bit31\");\n"
                          "_Static_assert(ZERO_BIT64(32) == UINT64_C(0x100000000), \"bit32\");\n"
                          "_Static_assert(ZERO_BIT64(63) == UINT64_C(0x8000000000000000), \"bit63\");\n")
        source = f"#include <{relative.as_posix()}>\n{assertions}int main(void) {{ return 0; }}\n"
        for language, command in (
                ("c23", [context.compiler, "-std=gnu2x", "-ffreestanding",
                         "-fsyntax-only", "-I", str(include_root), "-x", "c", "-"]),
                ("c++17", [cxx, "-std=gnu++17", "-ffreestanding",
                            "-fsyntax-only", "-I", str(include_root), "-x", "c++", "-"])):
            language_source = source.replace("_Static_assert", "static_assert") \
                if language == "c++17" else source
            result = subprocess.run(command, input=language_source, text=True,
                                    capture_output=True, check=False)
            if result.returncode:
                failures.append({
                    "header": relative.as_posix(), "language": language,
                    "stderr": result.stderr,
                })
    assembler_source = ("#include <zero/base.h>\n"
                        ".if ZERO_BIT64(0) != 1\n.error \"bit0\"\n.endif\n"
                        ".if ZERO_BIT64(31) != 0x80000000\n.error \"bit31\"\n.endif\n"
                        ".if ZERO_BIT64(32) != 0x100000000\n.error \"bit32\"\n.endif\n"
                        ".if ZERO_BIT64(63) != 0x8000000000000000\n.error \"bit63\"\n.endif\n"
                        ".quad ZERO_BIT64(63)\n")
    assembler = subprocess.run(
        [context.compiler, "-ffreestanding", "-c", "-o", "/dev/null", "-I",
         str(include_root), "-x", "assembler-with-cpp", "-"],
        input=assembler_source, text=True, capture_output=True, check=False,
    )
    if assembler.returncode:
        failures.append({
            "header": "zero/base.h", "language": "assembler-with-cpp",
            "stderr": assembler.stderr,
        })
    return CheckResult("check-public-headers", "FAIL" if failures else "PASS",
                       {"header_count": len(headers), "failures": failures},
                       None if not failures else "public header is not standalone")


def _ap_fatal_entry(context: CheckContext) -> CheckResult:
    root = context.root
    paths = {
        "ap": root / "src/arch/x86_64/bin/ap_boot.nasm", "intr": root / "src/arch/x86_64/kernel/intr.S",
        "cpu": root / "src/arch/x86_64/kernel/cpu.c", "cpu_header": root / "include/arch/x86_64/kernel/cpu.h",
        "apic": root / "src/arch/x86_64/kernel/apic.c", "paging": root / "src/arch/x86_64/kernel/paging.c",
        "intr_c": root / "src/arch/x86_64/kernel/intr.c",
        "terminal_dump": root / "src/arch/x86_64/kernel/terminal_dump.c",
        "terminal_dump_header": root / "include/arch/x86_64/kernel/terminal_dump.h",
        "fatal_capture": root / "src/arch/x86_64/kernel/fatal_capture.c",
        "boot_nonce": root / "src/arch/x86_64/kernel/boot_nonce.c",
        "panic": root / "src/kernel/debug/panic.c", "log": root / "src/kernel/debug/log.c",
        "serial": root / "src/arch/x86_64/drv/emergency_serial.c", "makefile": root / "mk/kernel.mk",
        "diagnostic": root / "src/kernel/debug/diagnostic_record.c",
        "diagnostic_header": root / "include/kernel/diagnostic_record.h",
        "messages": root / "src/kernel/debug/formatted_message_record.c",
        "messages_header": root / "include/kernel/formatted_message_record.h",
        "boot_dump": root / "src/arch/x86_64/kernel/boot_dump.c",
        "vtd": root / "src/arch/x86_64/kernel/vtd.c",
        "main": root / "src/arch/x86_64/main.c",
        "qemu_backend": root / "src/arch/x86_64/integration/qemu_backend.c",
        "process": root / "src/kernel/process/process.c",
        "dump_schemas": root / "tools/scaffold/dump_schemas.py",
        "release_artifact_checker": root / "scripts/check-release-artifacts.py",
    }
    try:
        text = {name: path.read_text() for name, path in paths.items()}
    except OSError as error:
        return CheckResult("check-ap-fatal-entry-source", "ERROR", {}, str(error))
    errors: list[str] = []
    ap = text["ap"]
    call = ap.find("call [AP_PARAM_JUMPADDR]")
    for instruction in ("fninit", "ldmxcsr [mxcsr_initial]", "lidt [early_idtr]"):
        if call < 0 or ap.find(instruction) > call:
            errors.append(f"{instruction} occurs after C entry")
    if "CR4_OSFXSR | CR4_OSXMMEXCPT" not in ap:
        errors.append("AP pre-C SSE contract missing")
    errors.extend("RX trampoline GDT accessed bit missing" for descriptor in
                  ("dq 0x00cf9b000000ffff", "dq 0x00af9b000000ffff", "dq 0x00cf93000000ffff")
                  if descriptor not in ap)
    errors.extend("staged long-mode transition missing" for transition in ("bits 32", "jmp 8:protected_mode", "jmp 16:long_mode")
                  if transition not in ap)
    cpu = text["cpu"]
    prepare, wake, finalize = (cpu.find(token) for token in
                               ("paging_ap_bootstrap_prepare_rwx();", "cpu_wakeup_ap(cpu);", "paging_ap_bootstrap_finalize_rx();"))
    if prepare < 0 or wake < 0 or finalize < 0 or prepare > wake or finalize < wake or "\tmb();" not in cpu:
        errors.append("trampoline RWX-to-RX contract missing")
    errors.extend("trampoline permission/TLB contract missing" for token in
                  ("*pte = (*pte | PAGE_RW) & ~PAGE_NX;", "*pte &= ~(PAGE_RW | PAGE_NX);",
                   "paging_tlb_shootdown_kernel(AP_BOOTSTRAP_PADDR);", "paging_tlb_shootdown_kernel(vmem_higher_half(AP_BOOTSTRAP_PADDR));")
                  if token not in text["paging"])
    entry_begin = text["intr"].find(".macro FATAL_IST_ENTRY")
    entry_end = text["intr"].find(".endm", entry_begin)
    entry = text["intr"][entry_begin:entry_end]
    save = entry.find("\tFATAL_SAVE_GPRS")
    normalize = entry.find("\tFATAL_NORMALIZE_GS", save)
    guard = entry.find("%gs:CPU_FATAL_IST_ACTIVE_OFFSET", normalize)
    fatal_call = entry.find("\tcall arch_fatal_ist_entry", guard)
    if min(save, normalize, guard, fatal_call) < 0 or not save < normalize < guard < fatal_call:
        errors.append("capture-before-C IST entry missing")
    if "FATAL_RESTORE_GPRS" not in text["intr"] or "iretq" not in text["intr"]:
        errors.append("resumable owner NMI path missing")
    if "io_wrmsr(MSR_GS_BASE, 0);" not in cpu:
        errors.append("user GS zero invariant missing")
    errors.extend(f"per-CPU {field} state missing" for field in
                  ("fatal_stop_targeted", "fatal_stop_acknowledged", "fatal_ist_active", "crash_slot")
                  if field not in text["cpu_header"])
    if "emergency_serial" in text["apic"]:
        errors.append("APIC stop path writes serial")
    errors.extend(f"missing fatal state {state}" for state in ("APIC_FATAL_STOP_PREPARING", "APIC_FATAL_STOP_STOPPING", "APIC_FATAL_STOP_TERMINAL") if state not in text["apic"])
    for source, label in ((text["intr_c"], "interrupt"), (text["panic"], "panic")):
        stop, seize = source.find("apic_fatal_stop_others()"), source.find("emergency_serial_terminal_seize()")
        if stop < 0 or seize < 0 or stop > seize:
            errors.append(f"{label} serial seizure precedes CPU stop")
    ist_capture = text["intr_c"].find("x86_crash_capture_ist(")
    ist_ack = text["intr_c"].find("apic_fatal_stop_acknowledge()", ist_capture)
    ist_stop = text["intr_c"].find("fatal_begin()", ist_capture)
    if min(ist_capture, ist_ack, ist_stop) < 0 or not ist_capture < ist_ack < ist_stop:
        errors.append("IST capture does not precede ACK/election")
    exception_capture = text["intr_c"].find("x86_crash_capture_exception(")
    exception_stop = text["intr_c"].find("fatal_begin()", exception_capture)
    if min(exception_capture, exception_stop) < 0 or exception_capture > exception_stop:
        errors.append("exception capture does not precede election")
    panic_capture = text["panic"].find("x86_crash_capture_panic(")
    panic_stop = text["panic"].find("apic_fatal_stop_others()", panic_capture)
    if min(panic_capture, panic_stop) < 0 or panic_capture > panic_stop:
        errors.append("panic capture does not precede election")
    if "CPU_DIAG_READY" not in text["apic"] or "CPU_STARTED" in text["apic"]:
        errors.append("fatal stop targets are not diagnostic-ready CPUs")
    for source, label in ((text["cpu"], "AP"), (text["main"], "BSP")):
        if "intr_load_idt();\n\tcpu_mark_diagnostic_ready();" not in source:
            errors.append(f"{label} diagnostic readiness precedes IDT")
    if "apic_fatal_stop_owner_is_self" not in text["apic"] or "fatal_stop_owner" not in text["apic"]:
        errors.append("resumable terminal owner identity missing")
    if "void emergency_serial_terminal_seize(void)" not in text["serial"]:
        errors.append("terminal COM1 seizure missing")
    errors.extend(f"missing dump schema {schema}" for schema in
                   ("zero.dump.envelope.v1", "zero.dump.stack.v1", "zero.dump.stop.v1", "zero.dump.ring.v1",
                    "zero.dump.boot.v1", "zero.dump.sidecar.v1", "zero.dump.capture.v1",
                    "zero.dump.cpus.v1", "zero.dump.messages.v1")
                  if schema not in text["terminal_dump"])
    terminal_header = text["terminal_dump_header"]
    required_terminal_kinds = (
        "X86_TERMINAL_DUMP_ROOT_MAIN_EXIT",
        "X86_TERMINAL_DUMP_FATAL_PANIC",
        "X86_TERMINAL_DUMP_FATAL_KERNEL_EXCEPTION",
        "X86_TERMINAL_DUMP_FATAL_IST",
        "X86_TERMINAL_DUMP_DIAGNOSTIC_NMI_SNAPSHOT",
    )
    errors.extend(f"typed terminal kind missing {kind}" for kind in required_terminal_kinds
                  if kind not in terminal_header)
    integration_kinds = terminal_header[terminal_header.find("#ifdef QEMU_INTEGRATION_TEST"):
                                        terminal_header.find("#endif")]
    for kind in ("X86_TERMINAL_DUMP_COMPLETION_TEST_PASS",
                 "X86_TERMINAL_DUMP_COMPLETION_TEST_FAIL"):
        if kind not in integration_kinds:
            errors.append(f"integration-only terminal kind is not build-bounded: {kind}")
    terminal_classifications = (
        '.kind = "termination", .reason = "root-main-thread-exit"',
        '.kind = "fatal", .reason = "panic", .trigger = "guest"',
        '.reason = "kernel-exception",\n\t\t\t\t.trigger = "guest"',
        '.kind = "fatal", .reason = "ist", .trigger = "guest"',
        '.kind = "diagnostic", .reason = "nmi-snapshot"',
        '.entry = "architectural-nmi", .origin = "unknown"',
        '"terminal-stop incomplete:', '"terminal-stop complete:',
    )
    errors.extend(f"terminal envelope classification missing {token}"
                  for token in terminal_classifications
                  if token not in text["terminal_dump"])
    integration_mapping_begin = text["terminal_dump"].find("#ifdef QEMU_INTEGRATION_TEST")
    integration_mapping_end = text["terminal_dump"].find("#endif", integration_mapping_begin)
    integration_mapping = text["terminal_dump"][integration_mapping_begin:integration_mapping_end]
    for token in ('.kind = "completion", .reason = "test-pass", .trigger = "guest"',
                  '.kind = "completion", .reason = "test-fail", .trigger = "guest"'):
        if token not in integration_mapping:
            errors.append(f"integration-only terminal classification is not build-bounded: {token}")
    if 'b"test-pass"' not in text["release_artifact_checker"] \
            or 'b"test-fail"' not in text["release_artifact_checker"]:
        errors.append("production artifact gate does not reject integration completion strings")
    for source, label in ((text["qemu_backend"], "test completion"),
                          (text["process"], "production completion"),
                          (text["terminal_dump"], "terminal dump producer")):
        if '"fatal-stop' in source or '"fatal dump' in source.lower():
            errors.append(f"{label} emits legacy fatal dump text")
    for legacy_path in (root / "include/arch/x86_64/kernel/fatal_dump.h",
                        root / "src/arch/x86_64/kernel/fatal_dump.c"):
        if legacy_path.exists():
            errors.append(f"legacy terminal dump path remains: {legacy_path.relative_to(root)}")
    for schema, source in (("zero.dump.panic.v1", text["panic"]), ("zero.dump.exception.v1", text["intr_c"]), ("zero.dump.ist.v1", text["intr_c"])):
        if schema not in source:
            errors.append(f"missing dump schema {schema}")
    errors.extend("fatal-safe ring snapshot missing" for token in ("log_fatal_snapshot_tail", "log_commit_generation") if token not in text["log"])
    errors.extend(f"sidecar wire contract missing {token}" for token in
                  ("zero.dump.sidecar.v1 begin status=ok first_sequence=", '" arg0="', '" integrity="')
                   if token not in text["terminal_dump"])
    if "zero.dump.sidecar.v1" not in text["dump_schemas"] or "decode_sidecar" not in text["dump_schemas"]:
        errors.append("sidecar strict decoder missing")
    if '"zero.dump.messages.v1": decode_messages' not in text["dump_schemas"]:
        errors.append("formatted message strict decoder missing")
    if '"zero.dump.capture.v1": decode_capture' not in text["dump_schemas"]:
        errors.append("strict capture decoder is not registered")
    if '"zero.dump.cpus.v1": decode_cpus' not in text["dump_schemas"]:
        errors.append("strict per-CPU decoder is not registered")
    if '"zero.dump.boot.v1": decode_boot' not in text["dump_schemas"]:
        errors.append("strict boot nonce decoder is not registered")
    if '"zero.dump.root-terminal.experimental": decode_root_terminal' not in text["dump_schemas"]:
        errors.append("strict root terminal decoder is not registered")
    errors.extend(f"boot nonce contract missing {token}" for token in
                  ("BOOT_NONCE_ATTEMPTS_PER_WORD 16", "rdseed", "rdrand",
                   "BOOT_NONCE_COMMITTED_AVAILABLE", "__ATOMIC_RELEASE")
                  if token not in text["boot_nonce"])
    if any(token in text["boot_nonce"] for token in
           ("rdtsc", "g_load_option", "apic_id", "host_boot_id")):
        errors.append("boot nonce uses a forbidden identity or pseudo-entropy source")
    if "x86_boot_nonce_init();" not in text["main"] \
            or "x86_boot_nonce_snapshot(&nonce);" not in text["terminal_dump"]:
        errors.append("boot nonce is not initialized once and exported by terminal dump")
    errors.extend("dump-wide UART budget missing" for token in
                  ("SERIAL_DUMP_BYTE_LIMIT", "SERIAL_DUMP_POLL_LIMIT",
                   "serial_dump_budget.polls_remaining--",
                   "EMERGENCY_SERIAL_POLL_BUDGET_EXHAUSTED")
                  if token not in text["serial"])
    errors.extend("UART busy injection seam missing" for token in
                  ("INTEGRATION_TEST_INJECTION_FATAL_UART_BUSY", "INTEGRATION_HOOK_FAULT_ENABLED(",
                   "serial_dump_budget.force_busy", "!serial_dump_budget.force_busy")
                  if token not in text["serial"])
    errors.extend("early serial directly depends on integration implementation" for token in
                  ("integration_test_runtime_config(", "integration_test_injection_enabled(",
                   "integration_hook_query(") if token in text["serial"])
    if "SERIAL_TX_SPIN_LIMIT" in text["serial"]:
        errors.append("per-write UART budget remains")
    if "atomic_store(&log_buf[head]" not in text["log"] or "atomic_load(&log_buf[" not in text["log"]:
        errors.append("ring bytes are not atomically sampled")
    errors.extend(f"restricted flags missing for {obj}" for obj in
                  ("kernel/intr.c.o", "kernel/apic.c.o", "kernel/terminal_dump.c.o", "kernel/fatal_capture.c.o",
                    "kernel/boot_nonce.c.o", "drv/emergency_serial.c.o", "src/kernel/debug/panic.c.o",
                    "src/kernel/debug/log.c.o", "src/kernel/debug/diagnostic_record.c.o",
                    "src/kernel/debug/formatted_message_record.c.o")
                  if obj not in text["makefile"])
    if "-mgeneral-regs-only" not in text["makefile"] or "filter-out -flto" not in text["makefile"]:
        errors.append("fatal C closure is not restricted")
    diagnostic = text["diagnostic"]
    errors.extend(f"diagnostic publisher uses forbidden dependency {token}" for token in
                  ("clocksource", "printk", "emergency_serial", "kmalloc", "spinlock") if token in diagnostic)
    errors.extend(f"diagnostic fixed-slot contract missing {token}" for token in
                  ("DIAGNOSTIC_RECORD_CAPACITY", "begin_commit", "end_commit", "diagnostic_record_integrity")
                  if token not in diagnostic + text["diagnostic_header"])
    capacity = re.search(r"#define DIAGNOSTIC_RECORD_CAPACITY (\d+)U", text["diagnostic_header"])
    decoder_capacity = re.search(r"next_sequence > (\d+)", text["dump_schemas"])
    if capacity is None or decoder_capacity is None or capacity.group(1) != decoder_capacity.group(1):
        errors.append("sidecar producer and decoder capacity mismatch")
    messages = text["messages"]
    errors.extend(f"formatted message publisher uses forbidden dependency {token}" for token in
                  ("clocksource", "printk", "emergency_serial", "kmalloc", "spinlock")
                  if token in messages)
    errors.extend(f"formatted message fixed-slot contract missing {token}" for token in
                  ("FORMATTED_MESSAGE_RECORD_CAPACITY", "begin_commit", "end_commit",
                   "formatted_message_record_integrity")
                  if token not in messages + text["messages_header"])
    message_capacity = re.search(
        r"#define FORMATTED_MESSAGE_RECORD_CAPACITY (\d+)U", text["messages_header"])
    decoder_message_capacity = re.search(
        r'values\["capacity"\] != (\d+)', text["dump_schemas"])
    if message_capacity is None or decoder_message_capacity is None \
            or message_capacity.group(1) != decoder_message_capacity.group(1):
        errors.append("formatted message producer and decoder capacity mismatch")
    errors.extend(f"boot formatted message is not published: {message}" for message in
                  ("FORMATTED_MESSAGE_BOOT_MEMORY_SUMMARY",
                   "FORMATTED_MESSAGE_BOOT_TOPOLOGY_SUMMARY",
                   "FORMATTED_MESSAGE_BOOT_CACHE_SUMMARY",
                   "FORMATTED_MESSAGE_BOOT_PCI_SUMMARY",
                   "FORMATTED_MESSAGE_BOOT_ACPI_TABLE_SUMMARY")
                  if message not in text["boot_dump"])
    errors.extend(f"boot diagnostic event missing {event}" for event in
                  ("DIAGNOSTIC_EVENT_BOOT_KERNEL_ENTER", "DIAGNOSTIC_EVENT_BOOT_MEMORY_READY",
                   "DIAGNOSTIC_EVENT_BOOT_GUARDED_STACK", "DIAGNOSTIC_EVENT_BOOT_BSP_DIAGNOSTIC_READY",
                   "DIAGNOSTIC_EVENT_BOOT_ACPI_READY", "DIAGNOSTIC_EVENT_BOOT_RUNTIME_READY",
                   "DIAGNOSTIC_EVENT_ROOT_IMAGE_BEGIN", "DIAGNOSTIC_EVENT_PRODUCTION_READY")
                  if event not in text["main"])
    errors.extend(f"VT-d diagnostic event missing {event}" for event in
                  ("DIAGNOSTIC_EVENT_VTD_ACTIVATION_BEGIN", "DIAGNOSTIC_EVENT_VTD_PREFLIGHT_COMPLETE",
                   "DIAGNOSTIC_EVENT_VTD_TABLES_PUBLISHED", "DIAGNOSTIC_EVENT_VTD_FAULT_READY",
                   "DIAGNOSTIC_EVENT_VTD_ROOT_COMMITTED", "DIAGNOSTIC_EVENT_VTD_POLL_BEGIN",
                   "DIAGNOSTIC_EVENT_VTD_POLL_COMPLETE", "DIAGNOSTIC_EVENT_VTD_TRANSLATION_COMMAND",
                   "DIAGNOSTIC_EVENT_VTD_ACTIVE", "DIAGNOSTIC_EVENT_VTD_FAILED") if event not in text["vtd"])
    if "iterations < VTD_POLL_MAX_ITERATIONS" not in text["vtd"] or "VTD_POLL_TIMEOUT_NS" not in text["vtd"]:
        errors.append("VT-d poll does not have independent time and iteration bounds")
    return CheckResult("check-ap-fatal-entry-source", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "; ".join(errors))


def _boot_env_boundary(context: CheckContext) -> CheckResult:
    root = context.root
    efi_denied = re.compile(r"efi/.*\.h|g_efi_|efi_pointer|\bEFI_[A-Z0-9_]+")
    allocations = re.compile(r"\b(?:allocate_pages|allocate_pool|free_pages|free_pool)\b")
    errors: list[str] = []
    try:
        isolated = (root / "src/arch/x86_64/acpi", root / "src/mm", root / "src/arch/x86_64/mm", root / "src/arch/x86_64/boot/early_pagetable.c")
        for path in isolated:
            for source in ([path] if path.is_file() else path.rglob("*")):
                if source.is_file() and source.suffix in {".c", ".h"} and efi_denied.search(source.read_text(encoding="utf-8")):
                    errors.append(f"EFI dependency escaped provider: {source.relative_to(root)}")
        provider = root / "src/arch/x86_64/boot/efi/environment.c"
        entry = root / "src/arch/x86_64/boot/efi/entry.c"
        early = root / "src/arch/x86_64/boot/early_pagetable.c"
        for source in (root / "src").rglob("*.c"):
            if source != provider and allocations.search(source.read_text(encoding="utf-8")):
                errors.append(f"Boot Services allocation escaped provider: {source.relative_to(root)}")
        for source in root.rglob("*"):
            if source.is_file() and source.suffix in {".c", ".h"} and re.search(r"\bg_efi_[A-Za-z0-9_]+\b", source.read_text(encoding="utf-8")):
                errors.append(f"global EFI authority: {source.relative_to(root)}")
        entry_text, early_text, provider_text = entry.read_text(), early.read_text(), provider.read_text()
        errors.extend(f"non-entry responsibility returned: {token}" for token in ("relocate_kernel", "init_global_list_heads", "probe_machine_features") if token in entry_text)
        errors.extend(f"early paging retained allocator global: {token}" for token in ("g_page_allocator", "g_page_allocator_private") if token in early_text)
        if "efi_pointer_to_physical" in provider_text or "v1 = (uintptr_t)entry->table" not in provider_text or "v2 = (uintptr_t)entry->table" not in provider_text:
            errors.append("configuration-table address contract mismatch")
        for source in root.rglob("*"):
            if source.is_file() and source.suffix in {".c", ".h"} and re.search(r"\b(?:efi_)?boot_environment_[a-zA-Z0-9_]*\s*\(", source.read_text(encoding="utf-8")):
                errors.append(f"long boot_environment function name: {source.relative_to(root)}")
        header = (root / "include/boot/environment.h").read_text()
        core = (root / "src/boot/environment.c").read_text()
        errors.extend(f"architecture policy escaped into boot-env core: {token}" for token in
                      ("X86", "UEFI", "EFI_", "AP_STARTUP", "AP_TRAMPOLINE", "AP_PARAMETER", "512ULL") if token in header or token in core)
        if re.search(r"(?m)^[ \t]+boot_environment_t\s+[A-Za-z_]\w*\s*(?:[=;])", core):
            errors.append("boot_environment_t returned to automatic stack object")
        for name in ("boot_env_complete_bootstrap_address_space", "boot_env_complete_canonical_physical_mapping", "boot_env_complete_all_manageable_memory", "boot_env_complete_deferred_reclaim"):
            if not re.search(rf"{name}\s*\(\s*boot_completion_consumer_t", header):
                errors.append(f"completion API lost callback transaction: {name}")
    except OSError as error:
        return CheckResult("check-boot-env-boundary", "ERROR", {}, str(error))
    return CheckResult("check-boot-env-boundary", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "; ".join(errors))


def _production_includes(context: CheckContext) -> CheckResult:
    root = context.root
    source_roots = tuple(root / relative for relative in (
        "include", "src", "user", "regression/include", "regression/src", "regression/user"))
    excluded_roots = (root / "include/third-party", root / "src/third-party")
    suffixes = {".c", ".h", ".S"}
    include_re = re.compile(r"^\s*#\s*include\s*<([^>]+)>", re.M)
    compiler_headers = {"float.h", "limits.h", "stdarg.h", "stdbool.h", "stddef.h", "stdint.h"}
    project_prefixes = ("arch/", "acpi/", "boot/", "drv/", "efi/", "kernel/", "mm/", "service/", "third-party/", "utils/", "zero/")
    denied_headers = {"cpuid.h", "elf.h", "errno.h", "immintrin.h", "intrin.h", "pthread.h", "stdio.h", "stdlib.h", "stdatomic.h", "string.h", "unistd.h", "x86intrin.h"}
    denied_prefixes = ("asm/", "linux/", "sys/", "Library/")
    licenses = (root / "include/third-party/musl/COPYRIGHT",)
    violations: list[dict[str, str]] = []
    checked = 0
    for path in licenses:
        if not path.is_file():
            violations.append({"path": str(path.relative_to(root)), "include": "license", "reason": "required license missing"})
    nanoprintf = root / "include/third-party/nanoprintf.h"
    if not nanoprintf.is_file() or "Zero-Clause BSD" not in nanoprintf.read_text(encoding="utf-8", errors="replace"):
        violations.append({"path": str(nanoprintf.relative_to(root)), "include": "embedded license", "reason": "license text missing"})
    def is_excluded(path: Path) -> bool:
        return any(path.is_relative_to(item) for item in excluded_roots)
    def integration_owned(path: Path) -> bool:
        relative = path.relative_to(root)
        parts = relative.parts
        return (relative.is_relative_to(Path("include/integration"))
                or relative.is_relative_to(Path("src/integration"))
                or relative.is_relative_to(Path("user/integration"))
                or (len(parts) >= 4 and parts[0] == "src" and parts[1] == "arch"
                    and parts[3] == "integration"))
    def service_consumer_owned(path: Path) -> bool:
        # <service/...> 是 userspace policy ABI：只有用户态实现、它自己的头，以及驱动它们的
        # 测试 owner 可以包含。Kernel 闭包出现它就说明"内核认识了某个用户态协议"。
        relative = path.relative_to(root)
        return (relative.is_relative_to(Path("user"))
                or relative.is_relative_to(Path("include/service"))
                or integration_owned(path))
    for base in source_roots:
        if not base.exists():
            continue
        for path in base.rglob("*"):
            if not path.is_file() or path.suffix not in suffixes or is_excluded(path):
                continue
            checked += 1
            for include in include_re.findall(path.read_text(encoding="utf-8", errors="replace")):
                if include in denied_headers or include.startswith(denied_prefixes):
                    violations.append({"path": str(path.relative_to(root)), "include": include, "reason": "denied host/compiler header"})
                elif include.startswith("integration/") and not integration_owned(path):
                    violations.append({"path": str(path.relative_to(root)), "include": include, "reason": "integration header outside owner"})
                elif include.startswith("integration/"):
                    continue
                elif include.startswith("service/") and not service_consumer_owned(path):
                    violations.append({"path": str(path.relative_to(root)), "include": include, "reason": "service header outside userspace/test owner"})
                elif include not in compiler_headers and not include.startswith(project_prefixes):
                    violations.append({"path": str(path.relative_to(root)), "include": include, "reason": "not in production allowlist"})
    return CheckResult("check-production-includes", "FAIL" if violations else "PASS",
                       {"checked_files": checked, "violations": violations},
                       None if not violations else "production include allowlist violation")


def _path_set_digest(paths: list[str]) -> str:
    digest = hashlib.sha256()
    for path in sorted(paths):
        digest.update(path.encode("utf-8"))
        digest.update(b"\0")
    return digest.hexdigest()


def _inventory_identity_digest(paths: list[str], identities: dict[str, str]) -> str:
    digest = hashlib.sha256()
    for path in sorted(paths):
        digest.update(path.encode("utf-8"))
        digest.update(b"\0")
        digest.update(identities[path].encode("ascii"))
        digest.update(b"\0")
    return digest.hexdigest()


def _supporting_path_digest(root: Path, paths: list[str]) -> str:
    digest = hashlib.sha256()
    for path in sorted(paths):
        absolute = root / path
        digest.update(path.encode("utf-8"))
        digest.update(b"\0")
        if absolute.is_symlink():
            identity = "symlink:" + hashlib.sha256(
                os.readlink(absolute).encode("utf-8")).hexdigest()
        else:
            identity = "file:" + common.sha256_file(absolute)
        digest.update(identity.encode("ascii"))
        digest.update(b"\0")
    return digest.hexdigest()


def _index_supporting_path_digest(
        root: Path, paths: list[str], staged_entries: dict[str, tuple[str, str]]) -> str:
    digest = hashlib.sha256()
    gitlinks = {path: object_id for path, (mode, object_id) in staged_entries.items()
                if mode == "160000"}
    for path in sorted(paths):
        digest.update(path.encode("utf-8"))
        digest.update(b"\0")
        if path in staged_entries and staged_entries[path][0] != "160000":
            mode, object_id = staged_entries[path]
            identity = f"index:{mode}:{object_id}"
        else:
            owners = [owner for owner in gitlinks if path.startswith(owner + "/")]
            if len(owners) != 1:
                raise ValueError(f"supporting path is outside index snapshot: {path}")
            owner = owners[0]
            relative = path[len(owner) + 1:]
            object_id = gitlinks[owner]
            member = subprocess.run(
                ["git", "--no-replace-objects", "-C", str(root / owner),
                 "show", f"{object_id}:{relative}"],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
            )
            if member.returncode != 0:
                raise ValueError(f"gitlink supporting object is unavailable: {path}")
            identity = (f"gitlink-member:{object_id}:"
                        f"{hashlib.sha256(member.stdout).hexdigest()}")
        digest.update(identity.encode("ascii"))
        digest.update(b"\0")
    return digest.hexdigest()


def _post_cutover_history_violations(
        root: Path, historical_commit: str, cutover_commit: str,
        head_commit: str, timeout_seconds: int) -> list[str]:
    violations: list[str] = []

    def run_git(*args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            ["git", "--no-replace-objects", *args], cwd=root,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
            check=False, timeout=timeout_seconds,
        )

    historical = run_git("rev-parse", "--verify", f"{historical_commit}^{{commit}}")
    cutover = run_git("rev-parse", "--verify", f"{cutover_commit}^{{commit}}")
    if historical.returncode != 0:
        violations.append("post-cutover index historical MIT commit is invalid")
    elif historical.stdout.strip() != historical_commit:
        violations.append("post-cutover index historical MIT commit is not canonical")
    if cutover.returncode != 0:
        violations.append("post-cutover index license cutover commit is invalid")
    elif cutover.stdout.strip() != cutover_commit:
        violations.append("post-cutover index license cutover commit is not canonical")
    if historical.returncode != 0 or cutover.returncode != 0:
        return violations

    parents = run_git("rev-list", "--parents", "-n", "1", cutover_commit)
    history = parents.stdout.strip().split()
    if parents.returncode != 0:
        violations.append("post-cutover index license cutover parent is unavailable")
    elif len(history) != 2 or history[1] != historical_commit:
        violations.append(
            "post-cutover index license cutover parent is not the historical MIT commit")
    ancestor = run_git("merge-base", "--is-ancestor", cutover_commit, head_commit)
    if ancestor.returncode != 0:
        violations.append("post-cutover index license cutover commit is not an ancestor of HEAD")
    return violations


def _license_inventory(context: CheckContext) -> CheckResult:
    policy_path = context.root / "compliance/license-inventory.toml"
    classes = {
        "ZERO_GPL_OWNED", "ZERO_MIT_PUBLIC", "THIRD_PARTY_UPSTREAM",
        "GENERATED_OR_DERIVED", "BINARY_OR_DATA_PROVENANCE_REQUIRED",
        "COMPLIANCE_METADATA", "RETIRED_NOT_DISTRIBUTED",
    }
    required_evidence = {
        "git_origin", "copyright_holder", "current_license_expression",
        "target_license_expression", "source_identity", "local_modification",
        "build_distribution_role", "relicense_authority", "evidence",
    }
    violations: list[str] = []
    try:
        policy_bytes = policy_path.read_bytes()
        policy = tomllib.loads(policy_bytes.decode("utf-8"))
    except OSError as error:
        return CheckResult("check-license-inventory", "ERROR", {}, str(error))
    except (UnicodeError, tomllib.TOMLDecodeError) as error:
        return CheckResult("check-license-inventory", "FAIL", {}, str(error))
    if policy.get("schema") != "zero.license-inventory-policy.v1":
        violations.append("license inventory schema mismatch")
    worktree_snapshot_semantics = policy.get("snapshot_semantics")
    index_policy_oid: str | None = None
    try:
        staged_policy = subprocess.run(
            ["git", "--no-replace-objects", "show",
             ":compliance/license-inventory.toml"], cwd=context.root,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
            timeout=context.timeout_seconds,
        )
        staged_policy_oid = subprocess.run(
            ["git", "--no-replace-objects", "rev-parse",
             ":compliance/license-inventory.toml"], cwd=context.root,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=False,
            timeout=context.timeout_seconds,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        return CheckResult("check-license-inventory", "ERROR", {}, str(error))
    index_policy: dict[str, object] | None = None
    if staged_policy.returncode == 0 and staged_policy_oid.returncode == 0:
        try:
            index_policy = tomllib.loads(staged_policy.stdout.decode("utf-8"))
            index_policy_oid = staged_policy_oid.stdout.strip()
        except (UnicodeError, tomllib.TOMLDecodeError) as error:
            return CheckResult("check-license-inventory", "FAIL", {}, str(error))
    index_snapshot_semantics = index_policy.get("snapshot_semantics") \
        if isinstance(index_policy, dict) else None
    index_snapshot_modes = {"index-anchor", "index-cutover", "index-post-cutover"}
    requested_index_modes = ({worktree_snapshot_semantics, index_snapshot_semantics}
                             & index_snapshot_modes)
    index_snapshot_label = "index snapshot"
    if index_snapshot_semantics == "index-anchor":
        index_snapshot_label = "index anchor"
    elif index_snapshot_semantics == "index-cutover":
        index_snapshot_label = "index cutover"
    elif index_snapshot_semantics == "index-post-cutover":
        index_snapshot_label = "post-cutover index"
    if requested_index_modes:
        if index_snapshot_semantics not in index_snapshot_modes or index_policy is None:
            violations.append("index snapshot policy is not staged")
        else:
            policy = index_policy
            if staged_policy.stdout != policy_bytes:
                violations.append(f"{index_snapshot_label} policy differs from worktree")
    snapshot_semantics = policy.get("snapshot_semantics")
    if snapshot_semantics not in {
            "working-tree-candidate", "index-anchor", "index-cutover", "index-post-cutover"}:
        violations.append("license inventory snapshot semantics mismatch")
    if snapshot_semantics in {"index-cutover", "index-post-cutover"} \
            and policy.get("annotation_kind") != "inventory-projection":
        violations.append("confirmed license inventory annotation kind changed")
    deletion_base_commit = policy.get("deletion_base_commit")
    if snapshot_semantics == "index-anchor" \
            and (not isinstance(deletion_base_commit, str) or not deletion_base_commit):
        violations.append("index anchor deletion base commit is missing")
    historical_mit_through_commit = policy.get("historical_mit_through_commit")
    if snapshot_semantics in {"index-cutover", "index-post-cutover"} \
            and (not isinstance(historical_mit_through_commit, str)
                 or not historical_mit_through_commit):
        violations.append(f"{index_snapshot_label} historical MIT commit is missing")
    license_cutover_commit = policy.get("license_cutover_commit")
    if snapshot_semantics == "index-post-cutover" \
            and (not isinstance(license_cutover_commit, str) or not license_cutover_commit):
        violations.append("post-cutover index license cutover commit is missing")
    evidence = policy.get("evidence")
    if not isinstance(evidence, dict):
        evidence = {}
        violations.append("license inventory evidence table is missing")
    rules = policy.get("rules")
    if not isinstance(rules, list) or not rules:
        return CheckResult("check-license-inventory", "FAIL", {"violations": violations},
                           "license inventory rules are missing")

    try:
        tracked = subprocess.run(
            ["git", "ls-files", "--stage", "-z"],
            cwd=context.root, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            check=False, timeout=context.timeout_seconds,
        )
        untracked = subprocess.run(
            ["git", "ls-files", "--others", "--exclude-standard", "-z"],
            cwd=context.root, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            check=False, timeout=context.timeout_seconds,
        )
        head_oid = subprocess.run(
            ["git", "--no-replace-objects", "rev-parse", "HEAD"], cwd=context.root,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
            timeout=context.timeout_seconds,
        )
        deletion_base_oid = subprocess.run(
            ["git", "--no-replace-objects", "rev-parse", "--verify",
             f"{deletion_base_commit}^{{commit}}"], cwd=context.root,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
            timeout=context.timeout_seconds,
        ) if isinstance(deletion_base_commit, str) and deletion_base_commit else None
        head = subprocess.run(
            ["git", "--no-replace-objects", "ls-tree", "-r", "-z",
             deletion_base_oid.stdout.strip() if deletion_base_oid is not None
             and deletion_base_oid.returncode == 0 else head_oid.stdout.strip()],
            cwd=context.root, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            check=False, timeout=context.timeout_seconds,
        )
        deletion_base_ancestor = subprocess.run(
            ["git", "--no-replace-objects", "merge-base", "--is-ancestor",
             deletion_base_oid.stdout.strip(), head_oid.stdout.strip()], cwd=context.root,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
            timeout=context.timeout_seconds,
        ) if deletion_base_oid is not None and deletion_base_oid.returncode == 0 else None
        historical_mit_oid = subprocess.run(
            ["git", "--no-replace-objects", "rev-parse", "--verify",
             f"{historical_mit_through_commit}^{{commit}}"], cwd=context.root,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
            timeout=context.timeout_seconds,
        ) if isinstance(historical_mit_through_commit, str) \
            and historical_mit_through_commit else None
        historical_mit_ancestor = subprocess.run(
            ["git", "--no-replace-objects", "merge-base", "--is-ancestor",
             historical_mit_oid.stdout.strip(), head_oid.stdout.strip()], cwd=context.root,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
            timeout=context.timeout_seconds,
        ) if historical_mit_oid is not None and historical_mit_oid.returncode == 0 else None
        index_flags = subprocess.run(
            ["git", "ls-files", "-v", "-z"], cwd=context.root,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
            timeout=context.timeout_seconds,
        )
        unstaged = subprocess.run(
            ["git", "diff", "--quiet", "--"], cwd=context.root,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
            timeout=context.timeout_seconds,
        )
        replace_refs = subprocess.run(
            ["git", "--no-replace-objects", "for-each-ref", "--format=%(refname):%(objectname)",
             "refs/replace"], cwd=context.root,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
            timeout=context.timeout_seconds,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        return CheckResult("check-license-inventory", "ERROR", {}, str(error))
    if tracked.returncode != 0 or untracked.returncode != 0 or head_oid.returncode != 0 \
            or head.returncode != 0 or index_flags.returncode != 0 \
            or unstaged.returncode not in {0, 1} or replace_refs.returncode != 0:
        return CheckResult("check-license-inventory", "ERROR", {},
                           (tracked.stderr + untracked.stderr + head_oid.stderr + head.stderr
                             + index_flags.stderr + unstaged.stderr + replace_refs.stderr).decode(
                               "utf-8", errors="replace").strip())
    if snapshot_semantics == "index-anchor":
        if deletion_base_oid is None or deletion_base_oid.returncode != 0:
            violations.append("index anchor deletion base commit is invalid")
        elif deletion_base_oid.stdout.strip().decode("ascii") != deletion_base_commit:
            violations.append("index anchor deletion base commit is not canonical")
        if deletion_base_ancestor is None or deletion_base_ancestor.returncode != 0:
            violations.append("index anchor deletion base commit is not an ancestor of HEAD")
        if replace_refs.stdout:
            violations.append("index anchor has active replace refs")
    if snapshot_semantics == "index-cutover":
        if historical_mit_oid is None or historical_mit_oid.returncode != 0:
            violations.append("index cutover historical MIT commit is invalid")
        elif historical_mit_oid.stdout.strip().decode("ascii") != historical_mit_through_commit:
            violations.append("index cutover historical MIT commit is not canonical")
        if historical_mit_ancestor is None or historical_mit_ancestor.returncode != 0:
            violations.append("index cutover historical MIT commit is not an ancestor of HEAD")
        elif historical_mit_oid is not None \
                and historical_mit_oid.stdout.strip() != head_oid.stdout.strip():
            violations.append("index cutover historical MIT commit is not HEAD")
        if replace_refs.stdout:
            violations.append("index cutover has active replace refs")
    if snapshot_semantics == "index-post-cutover":
        if isinstance(historical_mit_through_commit, str) \
                and isinstance(license_cutover_commit, str):
            try:
                violations.extend(_post_cutover_history_violations(
                    context.root, historical_mit_through_commit, license_cutover_commit,
                    head_oid.stdout.strip().decode("ascii"), context.timeout_seconds))
            except (OSError, subprocess.TimeoutExpired, UnicodeError) as error:
                return CheckResult("check-license-inventory", "ERROR", {}, str(error))
        if replace_refs.stdout:
            violations.append("post-cutover index has active replace refs")
    identities: dict[str, str] = {}
    try:
        staged_entries: dict[str, tuple[str, str]] = {}
        for record in (raw for raw in tracked.stdout.split(b"\0") if raw):
            metadata, separator, raw_path = record.partition(b"\t")
            fields = metadata.split()
            if not separator or len(fields) != 3 or fields[2] != b"0":
                violations.append("invalid staged Git inventory record")
                continue
            mode, object_id = fields[0].decode("ascii"), fields[1].decode("ascii")
            path = raw_path.decode("utf-8")
            staged_entries[path] = (mode, object_id)
        if snapshot_semantics in index_snapshot_modes \
                and (index_policy_oid is None
                     or staged_entries.get("compliance/license-inventory.toml", (None, None))[1]
                     != index_policy_oid):
            violations.append(
                f"{index_snapshot_label} policy object changed during validation")
        head_entries: dict[str, tuple[str, str]] = {}
        for record in (raw for raw in head.stdout.split(b"\0") if raw):
            metadata, separator, raw_path = record.partition(b"\t")
            fields = metadata.split()
            if not separator or len(fields) != 3:
                violations.append("invalid HEAD inventory record")
                continue
            mode, object_id = fields[0].decode("ascii"), fields[2].decode("ascii")
            head_entries[raw_path.decode("utf-8")] = (mode, object_id)

        if snapshot_semantics in index_snapshot_modes:
            hidden_flags = [record.decode("utf-8", errors="replace")
                            for record in index_flags.stdout.split(b"\0") if record
                            and not record.startswith(b"H ")]
            if hidden_flags:
                violations.append(f"{index_snapshot_label} has hidden index flags: "
                                  + ", ".join(hidden_flags))
            if untracked.stdout:
                violations.append(f"{index_snapshot_label} contains untracked paths")
            if unstaged.returncode == 1:
                violations.append(f"{index_snapshot_label} has unstaged changes")
            snapshot_paths = (set(head_entries) | set(staged_entries)) \
                if snapshot_semantics == "index-anchor" else set(staged_entries)
            for path in sorted(snapshot_paths):
                if path in staged_entries:
                    mode, object_id = staged_entries[path]
                    identities[path] = f"index:{mode}:{object_id}"
                else:
                    mode, object_id = head_entries[path]
                    identities[path] = f"deleted:{mode}:{object_id}"
        else:
            for path, (mode, object_id) in staged_entries.items():
                absolute = context.root / path
                if mode == "160000":
                    identities[path] = f"gitlink:{object_id}"
                elif absolute.is_symlink():
                    target = os.readlink(absolute).encode("utf-8")
                    identities[path] = "symlink:" + hashlib.sha256(target).hexdigest()
                elif absolute.is_file():
                    identities[path] = "file:" + common.sha256_file(absolute)
                elif absolute.exists():
                    identities[path] = f"unsupported:{mode}:{object_id}"
                    violations.append(f"tracked path has unsupported type: {path}")
                else:
                    identities[path] = f"deleted:{mode}:{object_id}"
            for raw_path in (raw for raw in untracked.stdout.split(b"\0") if raw):
                path = raw_path.decode("utf-8")
                absolute = context.root / path
                if absolute.is_symlink():
                    target = os.readlink(absolute).encode("utf-8")
                    identities[path] = "untracked-symlink:" + hashlib.sha256(target).hexdigest()
                elif absolute.is_file():
                    identities[path] = "untracked-file:" + common.sha256_file(absolute)
                else:
                    violations.append(f"untracked path is not a regular file or symlink: {path}")
    except (OSError, UnicodeError) as error:
        return CheckResult("check-license-inventory", "FAIL", {}, str(error))
    paths = sorted(identities)
    explicit_owners: dict[str, list[int]] = {path: [] for path in paths}
    fallback_indices: list[int] = []
    rule_paths: list[list[str]] = [[] for _ in rules]
    rule_ids: set[str] = set()

    for index, rule in enumerate(rules):
        if not isinstance(rule, dict):
            violations.append(f"rule {index} is not a table")
            continue
        rule_id = rule.get("id")
        if not isinstance(rule_id, str) or not rule_id or rule_id in rule_ids:
            violations.append(f"rule {index} has invalid or duplicate id")
        else:
            rule_ids.add(rule_id)
        class_name = rule.get("class")
        if class_name not in classes:
            violations.append(f"rule {rule_id or index} has unknown class")
        evidence_id = rule.get("evidence")
        record = evidence.get(evidence_id) if isinstance(evidence_id, str) else None
        if not isinstance(record, dict) or set(record) != required_evidence | {
                "supporting_paths", "supporting_digest"} \
                or any(not isinstance(record.get(field), str) or not record[field]
                       for field in required_evidence):
            violations.append(f"rule {rule_id or index} has invalid evidence record")
        else:
            supporting_paths = record.get("supporting_paths")
            if not isinstance(supporting_paths, list) or not supporting_paths \
                    or not all(isinstance(item, str) and item for item in supporting_paths):
                violations.append(f"rule {rule_id or index} has invalid supporting paths")
            else:
                supporting_valid = True
                for supporting in supporting_paths:
                    relative = Path(supporting)
                    if relative.is_absolute() or ".." in relative.parts \
                            or not (context.root / relative).is_file():
                        supporting_valid = False
                        violations.append(
                            f"rule {rule_id or index} has missing supporting path: {supporting}")
                if supporting_valid:
                    actual_supporting_digest = (_index_supporting_path_digest(
                        context.root, supporting_paths, staged_entries)
                        if snapshot_semantics in index_snapshot_modes
                        else _supporting_path_digest(context.root, supporting_paths))
                    if record.get("supporting_digest") != actual_supporting_digest:
                        violations.append(
                            f"rule {rule_id or index} supporting evidence changed: "
                            f"{actual_supporting_digest}")
        exact = rule.get("paths", [])
        prefixes = rule.get("prefixes", [])
        fallback = rule.get("fallback", False)
        if not isinstance(exact, list) or not all(isinstance(item, str) and item for item in exact):
            violations.append(f"rule {rule_id or index} has invalid paths")
            exact = []
        if not isinstance(prefixes, list) or not all(isinstance(item, str) and item for item in prefixes):
            violations.append(f"rule {rule_id or index} has invalid prefixes")
            prefixes = []
        selectors = [*exact, *prefixes]
        if any(Path(item).is_absolute() or ".." in Path(item).parts for item in selectors):
            violations.append(f"rule {rule_id or index} has escaping selector")
        if not isinstance(fallback, bool) or (fallback and selectors) or (not fallback and not selectors):
            violations.append(f"rule {rule_id or index} has invalid selector mode")
            fallback = False
        if fallback:
            fallback_indices.append(index)
            continue
        exact_set = set(exact)
        for path in paths:
            if path in exact_set or any(path == prefix or path.startswith(prefix + "/")
                                        for prefix in prefixes):
                explicit_owners[path].append(index)

    if len(fallback_indices) != 1:
        violations.append("license inventory must contain exactly one fallback rule")
    fallback_index = fallback_indices[0] if len(fallback_indices) == 1 else None
    unclassified: list[str] = []
    overlaps: list[str] = []
    for path, owners in explicit_owners.items():
        if len(owners) > 1:
            overlaps.append(path)
        elif len(owners) == 1:
            rule_paths[owners[0]].append(path)
        elif fallback_index is not None:
            rule_paths[fallback_index].append(path)
        else:
            unclassified.append(path)
    if overlaps:
        violations.append("overlapping paths: " + ", ".join(overlaps))
    if unclassified:
        violations.append("unclassified paths: " + ", ".join(unclassified))
    if snapshot_semantics in {"index-cutover", "index-post-cutover"}:
        violations.extend(_confirmed_third_party_rule_violations(rules, paths, evidence))
        mit_rule_indices = [index for index, rule in enumerate(rules)
                            if isinstance(rule, dict)
                            and rule.get("id") == "zero-mit-public"]
        if len(mit_rule_indices) != 1:
            violations.append("license inventory must contain exactly one zero-mit-public rule")
        else:
            mit_rule = rules[mit_rule_indices[0]]
            if mit_rule.get("class") != "ZERO_MIT_PUBLIC" \
                    or mit_rule.get("evidence") != "zero-public" \
                    or mit_rule.get("paths") != list(MIT_PUBLIC_HEADER_PATHS) \
                    or mit_rule.get("prefixes"):
                violations.append(
                    "zero-mit-public rule differs from the confirmed exact allowlist")

        expected_expressions: dict[str, str] = {}
        for path, owners in explicit_owners.items():
            owner_index = owners[0] if len(owners) == 1 else fallback_index
            if owner_index is None or not isinstance(rules[owner_index], dict):
                continue
            evidence_id = rules[owner_index].get("evidence")
            record = evidence.get(evidence_id) if isinstance(evidence_id, str) else None
            expression = record.get("current_license_expression") \
                if isinstance(record, dict) else None
            if isinstance(expression, str):
                expected_expressions[path] = expression
        try:
            spdx = subprocess.run(
                ["git", "grep", "--cached", "-I", "-n", "-e",
                 "SPDX-License-Identifier", "--"],
                cwd=context.root, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                text=True, check=False, timeout=context.timeout_seconds,
            )
        except (OSError, subprocess.TimeoutExpired) as error:
            return CheckResult("check-license-inventory", "ERROR", {}, str(error))
        if spdx.returncode not in {0, 1}:
            violations.append("failed to inspect staged SPDX annotations")
        else:
            annotations: list[tuple[str, int, str]] = []
            for line in spdx.stdout.splitlines():
                path, separator, remainder = line.partition(":")
                line_number, second_separator, content = remainder.partition(":")
                if not separator or not second_separator or not line_number.isdecimal():
                    violations.append("invalid staged SPDX grep record")
                    continue
                annotations.append((path, int(line_number), content))
            violations.extend(_spdx_annotation_violations(
                annotations, expected_expressions))

    observed_rules: list[dict[str, object]] = []
    class_counts = {name: 0 for name in sorted(classes)}
    for index, rule in enumerate(rules):
        if not isinstance(rule, dict):
            continue
        actual = sorted(rule_paths[index])
        actual_count = len(actual)
        actual_digest = _path_set_digest(actual)
        actual_identity_digest = _inventory_identity_digest(actual, identities)
        rule_id = rule.get("id", index)
        if rule.get("expected_path_count") != actual_count:
            violations.append(f"rule {rule_id} path count changed: {actual_count}")
        if rule.get("expected_path_digest") != actual_digest:
            violations.append(f"rule {rule_id} path digest changed: {actual_digest}")
        expected_identity_digest = rule.get("expected_identity_digest")
        if rule.get("class") in {"THIRD_PARTY_UPSTREAM", "GENERATED_OR_DERIVED",
                                 "BINARY_OR_DATA_PROVENANCE_REQUIRED",
                                 "RETIRED_NOT_DISTRIBUTED"}:
            if expected_identity_digest != actual_identity_digest:
                violations.append(
                    f"rule {rule_id} content identity changed: {actual_identity_digest}")
        elif expected_identity_digest is not None:
            violations.append(f"rule {rule_id} has unexpected content identity constraint")
        if rule.get("class") in class_counts:
            class_counts[rule["class"]] += actual_count
        observed_rules.append({"id": rule_id, "path_count": actual_count,
                               "path_digest": actual_digest,
                               "identity_digest": actual_identity_digest})
    total_digest = _path_set_digest(paths)
    if policy.get("expected_path_count") != len(paths):
        violations.append(f"total path count changed: {len(paths)}")
    if policy.get("expected_path_digest") != total_digest:
        violations.append(f"total path digest changed: {total_digest}")
    repository = common.git_identity(context.root)
    if repository.get("commit") == "unknown" or repository.get("content_identity") == "unavailable":
        violations.append("repository identity is unavailable")
    if snapshot_semantics in index_snapshot_modes:
        try:
            final_tracked = subprocess.run(
                ["git", "ls-files", "--stage", "-z"], cwd=context.root,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
                timeout=context.timeout_seconds,
            )
            final_head = subprocess.run(
                ["git", "--no-replace-objects", "ls-tree", "-r", "-z",
                 deletion_base_oid.stdout.strip() if deletion_base_oid is not None
                 and deletion_base_oid.returncode == 0 else head_oid.stdout.strip()],
                cwd=context.root,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
                timeout=context.timeout_seconds,
            )
            final_head_oid = subprocess.run(
                ["git", "--no-replace-objects", "rev-parse", "HEAD"], cwd=context.root,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
                timeout=context.timeout_seconds,
            )
            final_index_flags = subprocess.run(
                ["git", "ls-files", "-v", "-z"], cwd=context.root,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
                timeout=context.timeout_seconds,
            )
            final_untracked = subprocess.run(
                ["git", "ls-files", "--others", "--exclude-standard", "-z"],
                cwd=context.root, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                check=False, timeout=context.timeout_seconds,
            )
            final_unstaged = subprocess.run(
                ["git", "diff", "--quiet", "--"], cwd=context.root,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
                timeout=context.timeout_seconds,
            )
            final_replace_refs = subprocess.run(
                ["git", "--no-replace-objects", "for-each-ref",
                 "--format=%(refname):%(objectname)", "refs/replace"], cwd=context.root,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
                timeout=context.timeout_seconds,
            )
        except (OSError, subprocess.TimeoutExpired) as error:
            return CheckResult("check-license-inventory", "ERROR", {}, str(error))
        if final_tracked.returncode != 0 or final_head.returncode != 0 \
                or final_head_oid.returncode != 0 or final_index_flags.returncode != 0 \
                or final_untracked.returncode != 0 or final_unstaged.returncode not in {0, 1} \
                or final_replace_refs.returncode != 0:
            return CheckResult("check-license-inventory", "ERROR", {},
                               "could not revalidate index snapshot")
        if final_tracked.stdout != tracked.stdout or final_head.stdout != head.stdout \
                or final_head_oid.stdout != head_oid.stdout \
                or final_index_flags.stdout != index_flags.stdout \
                or final_replace_refs.stdout != replace_refs.stdout:
            violations.append("index snapshot changed during validation")
        if final_untracked.stdout or final_unstaged.returncode == 1:
            violations.append("index snapshot worktree changed during validation")
    observed = {"path_count": len(paths), "path_digest": total_digest,
                "class_counts": class_counts, "rules": observed_rules,
                "repository": repository,
                "snapshot_semantics": snapshot_semantics,
                "violations": violations}
    return CheckResult("check-license-inventory", "FAIL" if violations else "PASS", observed,
                       None if not violations else "; ".join(violations))


def _third_party_receipts(context: CheckContext) -> CheckResult:
    receipt_root = context.root / "third-party"
    ovmf_root = (receipt_root / "ovmf").resolve()
    receipts = sorted(receipt_root.rglob("receipt.toml")) if receipt_root.is_dir() else []
    violations: list[dict[str, str]] = []
    observed: list[dict[str, object]] = []
    artifact_owners: dict[Path, Path] = {}
    artifact_roles: dict[Path, str] = {}
    role_owners: dict[tuple[str, str], Path] = {}
    version_owners: dict[tuple[str, str], Path] = {}
    verification_bindings: list[tuple[Path, str, Path]] = []
    has_ovmf = False

    def violation(receipt: Path, reason: str) -> None:
        violations.append({"receipt": str(receipt.relative_to(context.root)), "reason": reason})

    if not receipts:
        violations.append({"receipt": "third-party", "reason": "no third-party receipt found"})
    for receipt in receipts:
        package = receipt.parent.resolve()
        try:
            value = tomllib.loads(receipt.read_text(encoding="utf-8"))
        except (OSError, UnicodeError, tomllib.TOMLDecodeError) as error:
            violation(receipt, f"could not parse receipt: {error}")
            continue
        allowed_top = {
            "schema", "name", "version", "role", "upstream", "tag", "commit",
            "checkout", "submodule_command", "submodule_scope", "artifact", "build",
            "distribution", "verification", "submodules", "licenses",
        }
        unknown_top = set(value) - allowed_top
        if unknown_top:
            violation(receipt, f"unknown top-level keys: {sorted(unknown_top)}")
        for key in ("name", "version", "role", "upstream", "tag", "checkout",
                    "submodule_command", "submodule_scope"):
            if not isinstance(value.get(key), str) or not value[key]:
                violation(receipt, f"{key} must be a non-empty string")
        is_ovmf = package.parent == ovmf_root
        if is_ovmf:
            has_ovmf = True
            if value.get("name") != "edk2-ovmf":
                violation(receipt, "receipt under third-party/ovmf must be named edk2-ovmf")
        elif value.get("name") == "edk2-ovmf":
            violation(receipt, "edk2-ovmf receipt must be under third-party/ovmf")
        if value.get("version") != receipt.parent.name:
            violation(receipt, "version must match its package directory")
        if isinstance(value.get("name"), str) and isinstance(value.get("version"), str):
            version_key = (value["name"], value["version"])
            if version_key in version_owners:
                violation(receipt, f"duplicate component version: {version_key}")
            else:
                version_owners[version_key] = receipt
        if value.get("schema") != "zero.third-party-receipt.v1":
            violation(receipt, "unsupported receipt schema")
        commit = value.get("commit")
        if not isinstance(commit, str) or re.fullmatch(r"[0-9a-f]{40}", commit) is None:
            violation(receipt, "commit must be a lowercase 40-hex object ID")
        if value.get("role") not in {"baseline", "forward", "support"}:
            violation(receipt, "role must be baseline, forward, or support")
        elif isinstance(value.get("name"), str):
            role_key = (value["name"], value["role"])
            if role_key in role_owners:
                violation(receipt, f"duplicate component role: {role_key}")
            else:
                role_owners[role_key] = receipt

        artifact = value.get("artifact")
        artifact_path: Path | None = None
        if not isinstance(artifact, dict):
            violation(receipt, "artifact table is required")
        else:
            if set(artifact) - {"path", "size", "sha256"}:
                violation(receipt, "artifact table contains unknown keys")
            relative = artifact.get("path")
            expected_size = artifact.get("size")
            expected_hash = artifact.get("sha256")
            if not isinstance(relative, str) or not relative:
                violation(receipt, "artifact.path must be a non-empty string")
            else:
                artifact_path = (package / relative).resolve()
                if not artifact_path.is_relative_to(package):
                    violation(receipt, "artifact.path escapes its package")
                    artifact_path = None
                elif artifact_path in artifact_owners:
                    violation(receipt, "artifact is owned by more than one receipt")
                else:
                    artifact_owners[artifact_path] = receipt
                    if isinstance(value.get("role"), str):
                        artifact_roles[artifact_path] = value["role"]
            if not isinstance(expected_size, int) or expected_size <= 0:
                violation(receipt, "artifact.size must be a positive integer")
            if not isinstance(expected_hash, str) or re.fullmatch(r"[0-9a-f]{64}", expected_hash) is None:
                violation(receipt, "artifact.sha256 must be a lowercase SHA-256")
            if artifact_path is not None:
                try:
                    data = artifact_path.read_bytes()
                except OSError as error:
                    violation(receipt, f"could not read artifact: {error}")
                else:
                    if isinstance(expected_size, int) and len(data) != expected_size:
                        violation(receipt, "artifact size does not match receipt")
                    if isinstance(expected_hash, str) and hashlib.sha256(data).hexdigest() != expected_hash:
                        violation(receipt, "artifact SHA-256 does not match receipt")

        build = value.get("build")
        if not isinstance(build, dict) or not isinstance(build.get("command"), str) or not build["command"]:
            violation(receipt, "build.command must be a non-empty string")
        elif set(build) - {"command", "gcc", "make", "nasm", "iasl", "python"}:
            violation(receipt, "build table contains unknown keys")
        distribution = value.get("distribution")
        if is_ovmf:
            required_distribution = {
                "artifact_origin", "source_derived", "reproducible",
                "artifact_license_coverage", "notice_coverage", "limitation",
            }
            if not isinstance(distribution, dict) or set(distribution) != required_distribution:
                violation(receipt, "OVMF distribution table has invalid fields")
            else:
                if distribution.get("artifact_origin") != "binary-origin-unverified":
                    violation(receipt, "OVMF artifact origin must be binary-origin-unverified")
                if distribution.get("source_derived") is not False:
                    violation(receipt, "OVMF source-derived claim must remain false")
                if distribution.get("reproducible") is not False:
                    violation(receipt, "OVMF reproducibility claim must remain false")
                if distribution.get("artifact_license_coverage") != "incomplete":
                    violation(receipt, "OVMF artifact license coverage must remain incomplete")
                if distribution.get("notice_coverage") != "incomplete":
                    violation(receipt, "OVMF NOTICE coverage must remain incomplete")
                if not isinstance(distribution.get("limitation"), str) \
                        or not distribution["limitation"]:
                    violation(receipt, "OVMF distribution limitation must be non-empty")
        elif distribution is not None:
            violation(receipt, "distribution table is only supported for OVMF")
        submodules = value.get("submodules")
        if not isinstance(submodules, dict) or not submodules:
            violation(receipt, "submodules must be a non-empty table")
        elif any(not isinstance(path, str) or not path or not isinstance(object_id, str)
                 or re.fullmatch(r"[0-9a-f]{40}", object_id) is None
                 for path, object_id in submodules.items()):
            violation(receipt, "submodules must map paths to lowercase 40-hex object IDs")
        verification = value.get("verification")
        if not isinstance(verification, dict) \
                or verification.get("evidence_grade") != "unbound-local-observation":
            violation(receipt, "verification.evidence_grade must be unbound-local-observation")
        elif set(verification) - {
                "profile", "evidence_grade", "verified_at", "environment", "evidence_scope",
                "resolved_failure", "resolution"}:
            violation(receipt, "verification table contains unknown keys")
        elif any(not isinstance(verification.get(key), str) or not verification[key]
                 for key in ("profile", "verified_at", "environment", "evidence_scope")):
            violation(receipt, "verification must bind profile, date, environment, and evidence scope")
        elif artifact_path is not None:
            verification_bindings.append((receipt, verification["profile"], artifact_path))
        licenses = value.get("licenses")
        if not isinstance(licenses, dict) or set(licenses) != {"scope", "components", "notices"}:
            violation(receipt, "licenses must contain only scope, components, and notices")
        else:
            if not isinstance(licenses["scope"], str) or not licenses["scope"]:
                violation(receipt, "licenses.scope must be a non-empty string")
            components = licenses["components"]
            declared_license_paths: dict[Path, str] = {}

            def claim_license_file(relative: str, expected_hash: str, owner: str) -> None:
                relative_path = Path(relative)
                if relative_path.is_absolute() or ".." in relative_path.parts \
                        or relative_path.as_posix() != relative \
                        or not relative_path.parts or relative_path.parts[0] != "licenses":
                    violation(receipt, f"license path must be canonical under licenses/: {relative}")
                    return
                license_path = package / relative_path
                if license_path == artifact_path:
                    violation(receipt, f"artifact and license roles overlap: {relative}")
                    return
                if license_path in declared_license_paths:
                    violation(receipt, f"license file has multiple owners: {relative}")
                    return
                declared_license_paths[license_path] = owner
                if license_path.is_symlink():
                    violation(receipt, f"declared license must not be a symlink: {relative}")
                elif not license_path.is_file():
                    violation(receipt, f"declared license is missing: {relative}")
                elif hashlib.sha256(license_path.read_bytes()).hexdigest() != expected_hash:
                    violation(receipt, f"declared license hash differs: {relative}")

            if not isinstance(components, dict) or not components:
                violation(receipt, "licenses.components must be a non-empty table")
            else:
                covered_submodules: set[str] = set()
                for component, record in components.items():
                    allowed = {"expression", "selected", "source", "source_paths", "files",
                               "sha256", "applicability"}
                    if not isinstance(component, str) or not component or not isinstance(record, dict):
                        violation(receipt, "license component record is invalid")
                        continue
                    if set(record) - allowed or any(
                            not isinstance(record.get(key), str) or not record[key]
                            for key in ("expression", "source", "applicability")):
                        violation(receipt, f"license component metadata is invalid: {component}")
                    expression = record.get("expression")
                    selected = record.get("selected")
                    if selected is not None and (not isinstance(selected, str) or not selected):
                        violation(receipt, f"license selection is invalid: {component}")
                    if isinstance(expression, str) and " OR " in expression:
                        choices = {choice.strip("() ") for choice in expression.split(" OR ")}
                        if selected not in choices:
                            violation(receipt, f"license selection does not match expression: {component}")
                    source_paths = record.get("source_paths", [])
                    if not isinstance(source_paths, list) or not all(
                            isinstance(path, str) and path for path in source_paths):
                        violation(receipt, f"license source_paths is invalid: {component}")
                    else:
                        for source_path in source_paths:
                            if not isinstance(submodules, dict) or source_path not in submodules:
                                violation(receipt, f"license source_path is not a declared submodule: {source_path}")
                            elif source_path in covered_submodules:
                                violation(receipt, f"submodule has multiple license owners: {source_path}")
                            else:
                                covered_submodules.add(source_path)
                    files = record.get("files")
                    hashes = record.get("sha256")
                    if not isinstance(files, list) or not files or not all(
                            isinstance(path, str) and path for path in files) \
                            or not isinstance(hashes, list) or len(files) != len(hashes) \
                            or not all(isinstance(digest, str) and re.fullmatch(
                                r"[0-9a-f]{64}", digest) for digest in hashes):
                        violation(receipt, f"license component file/hash list is invalid: {component}")
                        continue
                    for relative, expected_hash in zip(files, hashes):
                        claim_license_file(relative, expected_hash, f"component:{component}")
                if isinstance(submodules, dict):
                    for source_path in set(submodules) - covered_submodules:
                        violation(receipt, f"submodule lacks license component coverage: {source_path}")
            notices = licenses["notices"]
            if not isinstance(notices, dict):
                violation(receipt, "licenses.notices must be a table")
            else:
                for notice, record in notices.items():
                    if not isinstance(notice, str) or not isinstance(record, dict) \
                            or set(record) != {"source", "file", "sha256"} \
                            or any(not isinstance(record.get(key), str) or not record[key]
                                   for key in ("source", "file", "sha256")):
                        violation(receipt, f"license notice metadata is invalid: {notice}")
                        continue
                    claim_license_file(record["file"], record["sha256"], f"notice:{notice}")
            license_root = package / "licenses"
            if license_root.is_symlink():
                violation(receipt, "licenses directory must not be a symlink")
            elif not license_root.is_dir():
                violation(receipt, "licenses directory is missing")
            else:
                actual_license_paths: set[Path] = set()
                for path in license_root.rglob("*"):
                    if path.is_symlink():
                        violation(receipt, "license directory contains a symlink: "
                                  f"{path.relative_to(package)}")
                    elif path.is_dir():
                        continue
                    elif path.is_file():
                        actual_license_paths.add(path)
                    else:
                        violation(receipt, "license directory contains a non-regular entry: "
                                  f"{path.relative_to(package)}")
                for undeclared in sorted(actual_license_paths - set(declared_license_paths)):
                    violation(receipt, "license directory file is not declared: "
                              f"{undeclared.relative_to(package)}")
        observed.append({
            "receipt": str(receipt.relative_to(context.root)),
            "version": value.get("version"),
            "role": value.get("role"),
            "artifact_origin": distribution.get("artifact_origin")
                if isinstance(distribution, dict) else None,
            "artifact": str(artifact_path.relative_to(context.root)) if artifact_path is not None else None,
        })
    if has_ovmf:
        try:
            scaffold = tomllib.loads((context.root / "scaffold.toml").read_text(encoding="utf-8"))
            runtime_path = (context.root / scaffold["runtime"]["ovmf_path"]).resolve()
            if artifact_roles.get(runtime_path) != "baseline":
                violations.append({"receipt": "scaffold.toml", "reason": "runtime OVMF is not receipt-owned baseline"})
            def profile_ovmf(profile: str, active: set[str] | None = None) -> Path:
                active = set() if active is None else active
                if profile in active:
                    raise ValueError(f"debug profile inheritance cycle: {profile}")
                active.add(profile)
                spec = scaffold["debug"][profile]
                if "ovmf_path" in spec:
                    return (context.root / spec["ovmf_path"]).resolve()
                parent = spec.get("extends")
                if isinstance(parent, str):
                    return profile_ovmf(parent, active)
                return runtime_path
            forward_profiles = {
                profile for _, profile, artifact_path in verification_bindings
                if artifact_roles.get(artifact_path) == "forward"
            }
            for profile in scaffold["debug"]:
                profile_path = profile_ovmf(profile)
                role = artifact_roles.get(profile_path)
                if role is None:
                    violations.append({"receipt": "scaffold.toml", "reason": f"{profile} selects receipt-unowned OVMF"})
                elif role == "forward" and profile not in forward_profiles:
                    violations.append({"receipt": "scaffold.toml", "reason": f"{profile} is not the receipt-declared forward lane"})
            for receipt, profile, artifact_path in verification_bindings:
                try:
                    configured = profile_ovmf(profile)
                except (KeyError, TypeError, ValueError) as error:
                    violation(receipt, f"verification profile cannot be resolved: {error}")
                else:
                    if configured != artifact_path:
                        violation(receipt, "verification profile does not select receipt artifact")
        except (OSError, KeyError, TypeError, tomllib.TOMLDecodeError) as error:
            violations.append({"receipt": "scaffold.toml", "reason": f"cannot bind OVMF roles: {error}"})
    return CheckResult(
        "check-third-party-receipts", "FAIL" if violations else "PASS",
        {"receipts": observed, "violations": violations},
        None if not violations else "third-party receipt validation failed",
    )


def _test_manifest_source(context: CheckContext) -> CheckResult:
    root = context.root
    files = {
        "header": root / "include/integration/manifest.h", "efi": root / "src/arch/x86_64/boot/efi/environment.c",
        "makefile": root / "mk/kernel.mk", "runner": root / "tools/scaffold/integration_runner.py",
        "image": root / "tools/scaffold/image.py", "manifest": root / "src/integration/manifest.c",
        "writer": root / "tools/scaffold/integration_manifest.py", "parser_header": root / "include/utils/boot_cmdline.h",
        "parser_source": root / "src/utils/boot_cmdline.c", "common": root / "src/integration/tests/common_arch.c",
        "suite": root / "src/integration/tests/common.c", "container": root / "src/arch/x86_64/bin/container.S",
        "hooks": root / "src/integration/hooks.c", "cpu": root / "src/arch/x86_64/kernel/cpu.c",
    }
    try:
        text = {name: path.read_text(encoding="utf-8") for name, path in files.items()}
    except OSError as error:
        return CheckResult("check-test-manifest-source", "ERROR", {}, str(error))
    errors: list[str] = []
    def require(source: str, token: str, message: str) -> None:
        if token not in source:
            errors.append(message)
    for token in ("INTEGRATION_TEST_MANIFEST_MAX_ITERATIONS", "integration_test_profile_id", "integration_test_runtime_config_t"):
        require(text["header"], token, f"manifest header lost {token}")
    if any(token in text["header"] for token in ("MANIFEST_MAGIC", "MANIFEST_VERSION", "manifest_header")):
        errors.append("fixed binary manifest contract returned")
    for token in ("EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID", "integration_manifest_path", "'T', 'E', 'S', 'T', '.', 'M', 'F'", "BOOT_PAYLOAD_MAX_BYTES", "boot_payload_page_count", "efi_capture_fixed_file", "integration_runtime_payload_path", "'R', 'I', 'N', 'G', '3', '.', 'B', 'I', 'N'", "RUNTIME_PAYLOAD_MAX_BYTES", "efi_capture_integration_runtime_payload", "runtime_payload_page_count"):
        require(text["efi"], token, f"EFI manifest loader lost {token}")
    for token in ("integration_runtime_payload_path", "efi_capture_integration_runtime_payload"):
        require(text["efi"], token, f"EFI integration-only contract missing {token}")
    for token in ("INTEGRATION_RUNTIME_PAYLOAD_BIN :=", "$(filter-out $(INTEGRATION_RUNTIME_PAYLOAD_BIN),$(BIN_OBJS))", "QEMU_INTEGRATION_TEST ?= 0", "filter run-only build-run copy-esp"):
        require(text["makefile"], token, f"integration build-only contract lost {token}")
    makefile_texts = {"Makefile": text["makefile"]}
    for path in sorted((root / "mk").glob("*.mk")):
        makefile_texts[str(path.relative_to(root))] = path.read_text(encoding="utf-8")
    for name, source in makefile_texts.items():
        for token in ("INTEGRATION_TEST_MANIFEST", "INTEGRATION_TEST_RUNTIME_PAYLOAD",
                      "TEST-PAYLOAD", "TEST-MANIFEST", "QEMU_TEST_SEED", "QEMU_TEST_ITERATIONS",
                      "QEMU_TEST_INJECT", "QEMU_TEST_PROFILE", "QEMU_TERMINAL_POLICY"):
            if token in source:
                errors.append(f"integration run staging returned to {name}: {token}")
    for source, token in ((text["parser_header"], "boot_cmdline_next_kv"), (text["parser_header"], "boot_cmdline_parse_uint"), (text["parser_source"], "boot_cmdline_is_key_char"), (text["manifest"], "boot_cmdline_next_kv"), (text["manifest"], '"cfg."'), (text["writer"], 'f"profile='), (text["writer"], 'f"iterations=')):
        require(source, token, f"dynamic KV manifest contract lost {token}")
    if any(token in text["makefile"] for token in ("QEMU_ACTIVE_DEVICE_ONLY", "QEMU_ENDPOINT_ONLY", "QEMU_WAIT_OPERATION_ONLY", "QEMU_WAITSET_ONLY", "QEMU_CALL_COMPLETION_ONLY")):
        errors.append("focused profile returned to compile-time configuration")
    require(text["runner"], "integration_manifest.parse", "runner does not consume staged manifest")
    if text["runner"].count("integration_oracle.main") != 1:
        errors.append("runner must invoke integration oracle exactly once")
    if any(token in text["runner"] for token in ("ZERO_LEGACY_SHELL_ORACLE", "serial_settle", "complete_line=", "guest_dump_begin=", "expected_skips=")):
        errors.append("legacy shell integration oracle returned")
    require(text["runner"], "--timeout-seconds", "integration oracle timeout contract missing")
    for token in ("payload_source_sha256", "payload_sha256", "ZERO_TEST_PAYLOAD_SHA256", "ZERO_TEST_ESP_IMAGE_SHA256", "image_spec_identity", "image_result_identity", "esp_image_sha256", "readonly=on"):
        require(text["runner"], token, f"payload identity contract missing {token}")
    for token in ("scaffold.image-spec.v1", "scaffold.image-result.v1", "test-boot-media", "not-release", "mkfs.vfat", '"mcopy", "-s"', "source member changed"):
        require(text["image"], token, f"image identity contract missing {token}")
    if "file=fat:rw:$esp_dir" in text["runner"] or "file=fat:ro:$esp_dir" in text["runner"]:
        errors.append("integration runner exposes private ESP as writable")
    if "QEMU_TEST_INJECT_MASK" in text["cpu"]:
        errors.append("AP startup injection returned to compile-time configuration")
    for path in (root / "src").rglob("*"):
        if path.is_file() and path.suffix in {".c", ".h", ".S", ".nasm"}:
            source = path.read_text(encoding="utf-8")
            if any(token in source for token in ("QEMU_TEST_SEED", "QEMU_TEST_ITERATIONS", "QEMU_TEST_INJECT_MASK", "QEMU_ACTIVE_DEVICE_ONLY", "QEMU_ENDPOINT_ONLY", "QEMU_WAIT_OPERATION_ONLY", "QEMU_WAITSET_ONLY", "QEMU_CALL_COMPLETION_ONLY")):
                errors.append(f"runtime test value remains compile-time in {path.relative_to(root)}")
    for source, token in ((text["common"], "integration_test_runtime_config"), (text["hooks"], "integration_test_injection_enabled"), (text["cpu"], "integration_test_injection_enabled")):
        require(source, token, f"runtime configuration owner missing {token}")
    if re.search(r"\bring3_smoke(?!_supervisor)\b", text["container"]):
        errors.append("runtime smoke payload returned to kernel container")
    for source, token in ((text["suite"], "integration_test_runtime_payload"), (text["suite"], "integration_test_platform_start_supervised_smoke"), (text["common"], "integration_test_platform_start_supervised_smoke"), (text["common"], "&__ring3_smoke_supervisor")):
        require(source, token, f"runtime smoke supervisor contract missing {token}")
    if "integration_test_platform_run_smoke_guest" in text["common"] or "integration_test_runtime_payload" in text["common"]:
        errors.append("kernel direct runtime smoke helper remains")
    if not re.search(r"integration_test_map_readonly_guest_data\s*\([^;]*\bpayload\b", text["common"], re.DOTALL):
        errors.append("runtime payload is not transported as readonly supervisor data")
    return CheckResult("check-test-manifest-source", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "; ".join(errors))


# user/ 目录的角色登记：新目录必须在这里出现，否则 check-userspace-scope 红。
# 判据与理由见 doc/roadmap/root-role-tree.md 的 R-ROOT-6 / C-ROOT-5。
USERSPACE_SCOPE = {
    # ABI 证人：证明某条内核契约在 ring 3 可用；runtime 是 syscall 的可执行形状。
    "init": "abi-witness",
    "root_template": "abi-witness",
    "runtime": "abi-witness",
    "integration": "functional-test",
    # 策略层实例：只修 bug，新需求进 ones（同一职责两份实现即视为 bug）。
    "service": "frozen-policy",
}


def _userspace_scope(context: CheckContext) -> CheckResult:
    directory = context.root / "user"
    if not directory.is_dir():
        errors = ["user/ is missing"]
        return CheckResult("check-userspace-scope", "FAIL", {"errors": errors},
                           "; ".join(errors))
    present = {entry.name for entry in directory.iterdir() if entry.is_dir()}
    errors = [f"user/{name} is not registered in USERSPACE_SCOPE"
              for name in sorted(present - USERSPACE_SCOPE.keys())]
    errors += [f"USERSPACE_SCOPE registers missing user/{name}"
               for name in sorted(USERSPACE_SCOPE.keys() - present)]
    return CheckResult("check-userspace-scope", "FAIL" if errors else "PASS",
                       {"directories": sorted(present), "roles": dict(USERSPACE_SCOPE)},
                       None if not errors else "; ".join(errors))


REGISTRY: dict[str, Checker] = {
    "check-userspace-scope": _userspace_scope,
    "check-diff": _diff,
    "check-shell-syntax": _shell_syntax,
    "check-scaffold": _scaffold,
    "check-no-generated-source-artifacts": _missing_source_artifacts,
    "check-integration-catalog": _integration_catalog,
    "check-integration-layout": _integration_layout,
    "check-integration-vector-budget": _integration_vector_budget,
    "check-early-direct-map-source": _early_direct_map,
    "check-interrupt-lifecycle-source": _interrupt_lifecycle,
    "check-integration-hook-boundary": _integration_hook_boundary,
    "check-efi-relocator-source": _efi_relocator_source,
    "check-vtd-capability-source": _vtd_capability_source,
    "check-public-headers": _public_headers,
    "check-ap-fatal-entry-source": _ap_fatal_entry,
    "check-boot-env-boundary": _boot_env_boundary,
    "check-production-includes": _production_includes,
    "check-license-inventory": _license_inventory,
    "check-test-manifest-source": _test_manifest_source,
}


def run(checker: str, context: CheckContext) -> CheckResult:
    implementation = REGISTRY.get(checker)
    if implementation is None:
        return CheckResult(checker, "ERROR", {}, "unknown checker ID")
    return implementation(context)
