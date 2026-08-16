from __future__ import annotations

import re
import tomllib
import hashlib
import json
import subprocess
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


def _scaffold_architecture(context: CheckContext) -> CheckResult:
    violations: list[str] = []
    for path in sorted((context.root / "tools/scaffold").glob("*.py")):
        if path.name in {"artifact_validation.py", "build.py", "common.py", "checkers.py"}:
            continue
        text = path.read_text(encoding="utf-8")
        if '"make"' in text or "'make'" in text:
            violations.append(f"{path.relative_to(context.root)}: make invocation")
        if "scripts/" in text:
            violations.append(f"{path.relative_to(context.root)}: scripts path")
    config_text = (context.root / "scaffold.toml").read_text(encoding="utf-8")
    for line_number, line in enumerate(config_text.splitlines(), 1):
        if line.lstrip().startswith("runner") or line.lstrip().startswith("argv"):
            violations.append(f"scaffold.toml:{line_number}: command configuration")
    return CheckResult("check-scaffold-architecture", "FAIL" if violations else "PASS",
                       {"violations": violations}, None if not violations else "Scaffold boundary violation")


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


def _active_device_source(context: CheckContext) -> CheckResult:
    try:
        device = (context.root / "src/integration/tests/device.c").read_text()
        catalog = (context.root / "src/integration/catalog.c").read_text()
        scaffold = tomllib.loads((context.root / "scaffold.toml").read_text())
    except (OSError, tomllib.TOMLDecodeError) as error:
        return CheckResult("check-active-device-integration-source", "ERROR", {}, str(error))
    names = (
        "active_epoch1_com2_irq_revoke",
        "active_epoch1_owner_death",
    )
    missing = [name for name in names if device.count(f'"{name}"') != 2 or catalog.count(f'"{name}"') < 1]
    if "integration_test_device_suite" not in catalog:
        missing.append("integration_test_device_suite")
    profile = scaffold.get("debug", {}).get("qemu-active-device", {})
    run = profile.get("run", {}) if isinstance(profile, dict) else {}
    if profile.get("extends") != "qemu-integration":
        missing.append("qemu-active-device extends")
    if run.get("test_profile") != "active-device-only" or run.get("iterations") != 1:
        missing.append("qemu-active-device run profile")
    return CheckResult("check-active-device-integration-source", "FAIL" if missing else "PASS",
                       {"missing": missing}, None if not missing else "active device source/profile contract incomplete")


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
    makefile = (root / "Makefile").read_text()
    errors = list(misplaced)
    if missing or extra:
        errors.append(f"adapter mismatch missing={missing} extra={extra}")
    if "src/arch/$(ARCH)/integration" not in makefile:
        errors.append("Makefile does not own arch integration directory")
    if '! -path "src/integration/user/*"' not in makefile:
        errors.append("userspace guests are not isolated from kernel sources")
    if "src/arch/$(ARCH)/kernel/integration_test" in makefile:
        errors.append("obsolete architecture kernel paths remain")
    for path in root.glob("src/integration/**/*.c"):
        if "arch/x86_64/kernel/integration_test" in path.read_text():
            errors.append(f"obsolete cross-layer include in {path.relative_to(root)}")
    return CheckResult("check-integration-layout", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "integration architecture/kernel layout mismatch")


def _production_profile_source(context: CheckContext) -> CheckResult:
    root = context.root
    try:
        makefile = (root / "Makefile").read_text()
        init = (root / "user/init/production_init.c").read_text()
        nasm = (root / "src/arch/x86_64/bin/production_init.nasm").read_text()
    except OSError as error:
        return CheckResult("check-production-profile-source", "ERROR", {}, str(error))
    errors = [token for token in (
        "PRODUCTION_INIT_PROFILE ?= generic", "-production-$(PRODUCTION_INIT_PROFILE)",
        "PRODUCTION_ACCEPTANCE_COMPLETION ?= 0", "ZERO_PRODUCTION_ACCEPTANCE_COMPLETION",
        "PRODUCTION_SMOKE_INJECT_MASK ?= 0", "ZERO_PRODUCTION_SMOKE_INJECT_MASK",
        "ZERO_PRODUCTION_DEVICE_ACCEPTANCE", "PRODUCTION_ADAPTER_INJECT_MASK",
    ) if token not in makefile]
    if init.count("#if ZERO_PRODUCTION_DEVICE_ACCEPTANCE") < 3:
        errors.append("q35 C control flow is not isolated")
    if "%if ZERO_PRODUCTION_DEVICE_ACCEPTANCE" not in nasm:
        errors.append("q35 child payload is not isolated")
    if "ZERO_PRODUCTION_ADAPTER_INJECT_MASK=0" not in makefile:
        errors.append("adapter injection is not default-off")
    if "#if ZERO_PRODUCTION_ACCEPTANCE_COMPLETION\n\tprocess_exit(0);" not in init:
        errors.append("acceptance completion exit is not artifact-isolated")
    try:
        init_checker = (root / "scripts/check-production-init.py").read_text()
    except OSError as error:
        return CheckResult("check-production-profile-source", "ERROR", {}, str(error))
    errors.extend(profile for profile in ('"generic"', '"device-acceptance"') if profile not in init_checker)
    return CheckResult("check-production-profile-source", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "production profile source contract incomplete")


def _production_oracle_conditions(context: CheckContext) -> CheckResult:
    """Production evidence tokens must be declared in scaffold.toml conditions.

    The runner may retain runtime judgment (terminal type identification, QMP
    sequencing, bounded waits, exit codes) and the release production-smoke
    path relies on it as its only guard, but every *evidence-content* token the
    runner checks (ring markers, VT-d receipt tokens, panic text fragments,
    production profile strings) must also be declared as a ``record`` in some
    production debug profile's ``conditions`` table.  This keeps the toml
    description authoritative and prevents new hardcoded assertions from being
    added without a matching declarative rule.
    """
    root = context.root
    try:
        runner = (root / "tools/scaffold/production_runner.py").read_text()
        scaffold = tomllib.loads((root / "scaffold.toml").read_text())
    except (OSError, tomllib.TOMLDecodeError) as error:
        return CheckResult("check-production-oracle-conditions", "ERROR", {}, str(error))
    markers = re.findall(r'MARKERS\["[^"]+"\]\s*=\s*"([^"]+)"', runner)
    markers += re.findall(r'"([^"]*zero: production[^"]*)"', runner)
    vtd_tokens = re.findall(r'"((?:guest\.(?:dmar|iommu|vtd_unit|vtd_plan|vtd_receipt|cache))[^"]*)"', runner)
    panic_tokens = re.findall(r'"((?:panic: production)[^"]*)"', runner)
    profile_tokens = [f'profile={profile}' for profile in ('generic', 'device-acceptance')]
    evidence_tokens = sorted(set(markers + vtd_tokens + panic_tokens + profile_tokens))
    declared: set[str] = set()
    debug = scaffold.get("debug", {})
    assert isinstance(debug, dict)
    for profile in debug.values():
        if not isinstance(profile, dict):
            continue
        conditions = profile.get("conditions")
        if not isinstance(conditions, dict):
            continue
        for condition in conditions.values():
            if not isinstance(condition, dict):
                continue
            record = condition.get("record")
            if isinstance(record, str) and record:
                declared.add(record)
            match_data = condition.get("match_data")
            if isinstance(match_data, str) and match_data:
                declared.add(match_data)
    missing = [token for token in evidence_tokens if token not in declared]
    return CheckResult("check-production-oracle-conditions", "FAIL" if missing else "PASS",
                       {"runner_tokens": evidence_tokens, "undeclared": missing},
                       None if not missing else "runner evidence tokens lack toml conditions")


def _integration_vector_budget(context: CheckContext) -> CheckResult:
    root = context.root
    try:
        header = (root / "include/kernel/external_vector.h").read_text()
        device = (root / "src/integration/tests/device.c").read_text()
        makefile = (root / "Makefile").read_text()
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
    if routes == 0 or not isinstance(iterations, int):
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
    except OSError as error:
        return CheckResult("check-early-direct-map-source", "ERROR", {}, str(error))
    requirements = (
        (early, "direct_map_page_flags", "missing per-page firmware presence policy"),
        (early, "direct_map_pte_page", "missing partial 2 MiB PTE construction"),
        (early, "direct_map_range_present", "missing sparse range prefilter"),
        (early, "nr_regions, paddr, MEM_1G", "empty 1 GiB windows allocate PMDs"),
        (early, "nr_regions, leaf, MEM_2M", "empty 2 MiB ranges scan every page"),
        (early, "end <= region_end", "uniform 2 MiB ranges still scan every 4 KiB page"),
        (paging, "paging_translate(kernel_pgd, vmem_higher_half(page)", "range validation omits direct-map presence"),
    )
    errors = [message for text, token, message in requirements if token not in text]
    if "pmd[j] = leaf | direct_map_leaf_flags" in early:
        errors.append("unconditional PMD mapping returned")
    return CheckResult("check-early-direct-map-source", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "; ".join(errors))


def _interrupt_lifecycle(context: CheckContext) -> CheckResult:
    try:
        apic = (context.root / "src/arch/x86_64/kernel/apic.c").read_text()
        intr = (context.root / "src/arch/x86_64/kernel/intr.c").read_text()
        vector = (context.root / "src/kernel/external_vector.c").read_text()
        claim = (context.root / "src/kernel/device/claim_authority.c").read_text()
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
    if "external_vector_retire(irq->vector)" not in claim:
        errors.append("installed device IRQ is not retired")
    if "external_vector_release(" in claim:
        errors.append("ambiguous vector release API returned")
    return CheckResult("check-interrupt-lifecycle-source", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "; ".join(errors))


def _integration_hook_boundary(context: CheckContext) -> CheckResult:
    callers = (
        "src/kernel/syscall.c", "src/kernel/panic.c", "src/kernel/address_space/address_space.c",
        "src/kernel/capability.c", "src/kernel/process/process.c", "src/arch/x86_64/kernel/intr.c",
        "src/arch/x86_64/kernel/sched.c", "src/arch/x86_64/drv/early_serial.c",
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


def _device_boundaries(context: CheckContext) -> CheckResult:
    errors: list[str] = []
    try:
        paths = (
            context.root / "src/kernel/device/claim.c",
            context.root / "src/kernel/device/claim_authority.c",
            context.root / "src/kernel/device/catalog_bootstrap.c",
        )
        for path in paths:
            text = path.read_text()
            errors.extend(f"concrete device token {token} leaked into {path.relative_to(context.root)}"
                          for token in ("COM2", "VGA", "Bochs", "0x2f8", "0x1234", "0x1111")
                          if token.lower() in text.lower())
        claim = paths[0].read_text()
        errors.extend(f"resource-shape dispatch token {token} remains" for token in
                      ("stage_vga", "stage_com2", "prepare_vga", "prepare_com2") if token in claim)
        service_device = context.root / "src/service/device"
        if service_device.exists() and any(service_device.iterdir()):
            errors.append("kernel Device implementation remains under src/service/device")
        makefile = (context.root / "Makefile").read_text()
        errors.extend(f"obsolete build coupling {token} remains" for token in
                      ("KERNEL_DEVICE_SERVICE_SRCS", "ZERO_COM2_PIO_FIXTURE") if token in makefile)
    except OSError as error:
        return CheckResult("check-device-boundaries", "ERROR", {}, str(error))
    return CheckResult("check-device-boundaries", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "; ".join(errors))


def _efi_relocator_source(context: CheckContext) -> CheckResult:
    root = context.root
    try:
        entry = (root / "src/arch/x86_64/boot/entry.S").read_text()
        relocation = (root / "src/arch/x86_64/boot/relocation.c").read_text()
        provider = (root / "src/arch/x86_64/boot/efi/environment.c").read_text()
        linker = (root / "src/arch/x86_64/linker.ld").read_text()
        makefile = (root / "Makefile").read_text()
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


def _capability_escrow_source(context: CheckContext) -> CheckResult:
    root = context.root
    sources = sorted(path for base in (root / "include", root / "src", root / "unittests", root / "regression")
                     if base.exists() for path in base.rglob("*") if path.is_file() and path.suffix in (".c", ".h"))
    endpoint_sources = sorted(path for base in (root / "src/kernel/endpoint", root / "include/kernel")
                              for path in base.rglob("*") if path.is_file() and path.suffix in (".c", ".h")
                              and (base.name == "endpoint" or "endpoint" in path.name))
    forbidden = (
        "capability_batch_transaction_t", "capability_batch_record_t", "capability_batch_receive_t",
        "capability_batch_prepare(", "capability_batch_commit_send(", "capability_batch_receive_prepare(",
        "capability_batch_receive_commit(", "capability_batch_receive_commit_phased(", "capability_batch_discard(",
    )
    errors: list[str] = []
    try:
        for path in sources:
            text = path.read_text()
            errors.extend(f"{path.relative_to(root)} retains {token}" for token in forbidden if token in text)
        capability = (root / "src/kernel/capability.c").read_text()
        errors.extend(f"capability.c retains {token}" for token in ("removed_batch_", "#if 0") if token in capability)
        if re.search(r"reserved_owner\s*=\s*(?:receive|transaction->active_receive)", capability):
            errors.append("reservation points to receive storage")
        if "entry->reserved_owner = escrow;" not in capability:
            errors.append("IPC reservation owner is not escrow")
        for path in endpoint_sources:
            text = path.read_text()
            errors.extend(f"{path.relative_to(root)} exposes {token}" for token in forbidden if token in text)
            errors.extend(f"{path.relative_to(root)} exposes escrow layout {token}" for token in
                          (".records[", "->records[", "cap_escrow_record_t", "CAP_ESCROW_PREPARED", "reserved_owner")
                          if token in text)
        if "cap_escrow_t *escrow;" not in (root / "src/kernel/endpoint/endpoint.c").read_text():
            errors.append("endpoint message lacks escrow pointer")
        if "typedef struct cap_escrow cap_escrow_t;" not in (root / "include/kernel/capability.h").read_text():
            errors.append("escrow is not opaque")
        abi_path = root / "include/zero/experimental/endpoint.h"
        digest = hashlib.sha256(abi_path.read_bytes()).hexdigest()
        expected = "4cc7391ce26de24dd75f2e5178a1d3cb67b5e6c857ac79d680dbab9d76aa9d84"
        if digest != expected:
            errors.append("experimental Endpoint ABI changed")
    except OSError as error:
        return CheckResult("check-capability-escrow-source", "ERROR", {}, str(error))
    return CheckResult("check-capability-escrow-source", "FAIL" if errors else "PASS",
                       {"errors": errors, "abi_sha256": digest}, None if not errors else "; ".join(errors))


def _public_headers(context: CheckContext) -> CheckResult:
    headers = sorted((context.root / "include/zero").rglob("*.h"))
    failures: list[dict[str, object]] = []
    for header in headers:
        relative = header.relative_to(context.root / "include")
        source = f"#include <{relative.as_posix()}>\nint main(void) {{ return 0; }}\n"
        result = subprocess.run(
            [context.compiler, "-std=gnu2x", "-ffreestanding", "-fsyntax-only", "-I", str(context.root / "include"), "-x", "c", "-"],
            input=source, text=True, capture_output=True, check=False,
        )
        if result.returncode:
            failures.append({"header": relative.as_posix(), "stderr": result.stderr})
    return CheckResult("check-public-headers", "FAIL" if failures else "PASS",
                       {"header_count": len(headers), "failures": failures},
                       None if not failures else "public header is not standalone")


def _compile_commands(context: CheckContext) -> CheckResult:
    database = context.root / "compile_commands.json"
    if not database.exists():
        ignored = subprocess.run(["git", "check-ignore", "--quiet", "--", database.name], cwd=context.root, check=False)
        if ignored.returncode == 0:
            return CheckResult("check-compile-commands", "SKIP", {"reason": "ignored database absent"})
        return CheckResult("check-compile-commands", "FAIL", {}, "compile_commands.json is absent and not ignored")
    if not database.is_file():
        return CheckResult("check-compile-commands", "FAIL", {}, "compile_commands.json is not a regular file")
    try:
        entries = json.loads(database.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as error:
        return CheckResult("check-compile-commands", "ERROR", {}, f"cannot parse database: {error}")
    if not isinstance(entries, list):
        return CheckResult("check-compile-commands", "FAIL", {}, "database root is not an array")
    missing: list[str] = []
    obsolete: list[str] = []
    for index, entry in enumerate(entries):
        if not isinstance(entry, dict):
            return CheckResult("check-compile-commands", "FAIL", {"entry": index}, "entry is not an object")
        directory, source = entry.get("directory"), entry.get("file")
        if not isinstance(directory, str) or not directory or not isinstance(source, str) or not source:
            return CheckResult("check-compile-commands", "FAIL", {"entry": index}, "entry has invalid directory or file")
        source_path = Path(source)
        if not source_path.is_absolute():
            source_path = (Path(directory) if Path(directory).is_absolute() else context.root / directory) / source_path
        if not source_path.is_file():
            missing.append(f"entry {index}: {source_path}")
        try:
            relative = source_path.resolve().relative_to(context.root).as_posix()
        except ValueError:
            relative = ""
        if relative and any(marker in relative for marker in (
            "device_v1", "device_authority", "synthetic_driver_v1", "synthetic_manager_v1",
            "integration_phase5_synthetic", "ring3_phase5_synthetic", "ring3_synthetic_wait",
        )):
            obsolete.append(f"entry {index}: {relative}")
    errors = missing + obsolete
    return CheckResult("check-compile-commands", "FAIL" if errors else "PASS",
                       {"entry_count": len(entries), "missing": missing, "obsolete": obsolete},
                       None if not errors else "compile command database contains invalid source paths")


def _active_wait_operation(context: CheckContext) -> CheckResult:
    root = context.root
    forbidden = (
        "sched_wait_prepare_current", "sched_wait_abort_current", "sched_wait_link_token_current",
        "sched_wait_set_cleanup_current", "sched_wait_arm_and_block_locked", "sched_wait_block_current",
        "sched_wait_finish_current", "sched_wait_win(", "sched_wait_wake(", "wait_cleanup_context",
        "volatile uint32_t participant_lock", "uint32_t cleanup_lock", "volatile uint32_t lock;\n\tvolatile uint32_t active;",
    )
    by_path = {
        root / "src/kernel/wait/waitset_core.c": ("atomic_compare_exchange_weak(&core->lock",),
        root / "src/kernel/wait/wait_operation.c": ("atomic_compare_exchange_weak(&operation->participant_lock",),
        root / "src/kernel/wait/wait.c": ("atomic_compare_exchange_weak(&registration->cleanup_lock",),
        root / "src/kernel/call/call_completion.c": ("atomic_compare_exchange_weak(&completion->lock", "volatile uint32_t lock"),
        root / "src/kernel/device/claim_authority.c": ("reap_initialized", "reap_init("),
    }
    errors: list[str] = []
    try:
        for base in (root / "include", root / "src", root / "user"):
            for path in base.rglob("*"):
                if path.suffix not in {".c", ".h", ".S", ".nasm"}:
                    continue
                text = path.read_text(errors="replace")
                errors.extend(f"{path.relative_to(root)}: {marker}" for marker in forbidden if marker in text)
        for path, markers in by_path.items():
            text = path.read_text(errors="replace")
            errors.extend(f"{path.relative_to(root)}: {marker}" for marker in markers if marker in text)
        for path in (root / "src").rglob("*.c"):
            text = path.read_text(errors="replace")
            for match in re.finditer(r"sched_wait_operation_finish_current\(([^,]+),", text):
                if "sched_wait_operation_frame_complete(" not in text[match.end():match.end() + 6000]:
                    errors.append(f"{path.relative_to(root)}: finish without frame completion")
            for match in re.finditer(r"static void\s+\w*deadline_expire\([^)]*\)\s*\{(.*?)\n\}", text, re.S):
                if "deadline_participant" in match.group(1) and "participant_settle" in match.group(1):
                    errors.append(f"{path.relative_to(root)}: deadline settles participant before core detach")
        sched = (root / "src/arch/x86_64/kernel/sched.c").read_text(errors="replace")
        assignment = sched.find("blocked_operation = thread->wait_operation;")
        if assignment != -1 and "wait_operation_get(blocked_operation)" not in sched[assignment:assignment + 500]:
            errors.append("sched.c: blocked operation escapes sched_lock without a reference")
    except OSError as error:
        return CheckResult("check-active-wait-operation-source", "ERROR", {}, str(error))
    return CheckResult("check-active-wait-operation-source", "FAIL" if errors else "PASS", {"violations": errors},
                       None if not errors else "legacy wait surface found")


def _ap_fatal_entry(context: CheckContext) -> CheckResult:
    root = context.root
    paths = {
        "ap": root / "src/arch/x86_64/bin/ap_boot.nasm", "intr": root / "src/arch/x86_64/kernel/intr.S",
        "cpu": root / "src/arch/x86_64/kernel/cpu.c", "cpu_header": root / "include/arch/x86_64/kernel/cpu.h",
        "apic": root / "src/arch/x86_64/kernel/apic.c", "paging": root / "src/arch/x86_64/kernel/paging.c",
        "intr_c": root / "src/arch/x86_64/kernel/intr.c", "fatal_dump": root / "src/arch/x86_64/kernel/fatal_dump.c",
        "fatal_capture": root / "src/arch/x86_64/kernel/fatal_capture.c",
        "boot_nonce": root / "src/arch/x86_64/kernel/boot_nonce.c",
        "panic": root / "src/kernel/panic.c", "log": root / "src/kernel/log.c",
        "serial": root / "src/arch/x86_64/drv/early_serial.c", "makefile": root / "Makefile",
        "diagnostic": root / "src/kernel/diagnostic_record.c",
        "diagnostic_header": root / "include/kernel/diagnostic_record.h",
        "vtd": root / "src/arch/x86_64/kernel/vtd.c",
        "main": root / "src/arch/x86_64/main.c",
        "dump_schemas": root / "tools/scaffold/dump_schemas.py",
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
    if "early_serial" in text["apic"]:
        errors.append("APIC stop path writes serial")
    errors.extend(f"missing fatal state {state}" for state in ("APIC_FATAL_STOP_PREPARING", "APIC_FATAL_STOP_STOPPING", "APIC_FATAL_STOP_TERMINAL") if state not in text["apic"])
    for source, label in ((text["intr_c"], "interrupt"), (text["panic"], "panic")):
        stop, seize = source.find("apic_fatal_stop_others()"), source.find("early_serial_terminal_seize()")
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
    if "void early_serial_terminal_seize(void)" not in text["serial"]:
        errors.append("terminal COM1 seizure missing")
    errors.extend(f"missing dump schema {schema}" for schema in
                   ("zero.dump.envelope.v1", "zero.dump.stack.v1", "zero.dump.stop.v1", "zero.dump.ring.v1",
                    "zero.dump.boot.v1", "zero.dump.sidecar.v1", "zero.dump.capture.v1",
                    "zero.dump.cpus.v1") if schema not in text["fatal_dump"])
    for schema, source in (("zero.dump.panic.v1", text["panic"]), ("zero.dump.exception.v1", text["intr_c"]), ("zero.dump.ist.v1", text["intr_c"])):
        if schema not in source:
            errors.append(f"missing dump schema {schema}")
    errors.extend("fatal-safe ring snapshot missing" for token in ("log_fatal_snapshot_tail", "log_commit_generation") if token not in text["log"])
    errors.extend(f"sidecar wire contract missing {token}" for token in
                  ("zero.dump.sidecar.v1 begin status=ok first_sequence=", '" arg0="', '" integrity="')
                  if token not in text["fatal_dump"])
    if "zero.dump.sidecar.v1" not in text["dump_schemas"] or "decode_sidecar" not in text["dump_schemas"]:
        errors.append("sidecar strict decoder missing")
    if '"zero.dump.capture.v1": decode_capture' not in text["dump_schemas"]:
        errors.append("strict capture decoder is not registered")
    if '"zero.dump.cpus.v1": decode_cpus' not in text["dump_schemas"]:
        errors.append("strict per-CPU decoder is not registered")
    if '"zero.dump.boot.v1": decode_boot' not in text["dump_schemas"]:
        errors.append("strict boot nonce decoder is not registered")
    if '"zero.dump.production.v1": decode_production' not in text["dump_schemas"]:
        errors.append("strict production completion decoder is not registered")
    errors.extend(f"boot nonce contract missing {token}" for token in
                  ("BOOT_NONCE_ATTEMPTS_PER_WORD 16", "rdseed", "rdrand",
                   "BOOT_NONCE_COMMITTED_AVAILABLE", "__ATOMIC_RELEASE")
                  if token not in text["boot_nonce"])
    if any(token in text["boot_nonce"] for token in
           ("rdtsc", "g_load_option", "apic_id", "host_boot_id")):
        errors.append("boot nonce uses a forbidden identity or pseudo-entropy source")
    if "x86_boot_nonce_init();" not in text["main"] \
            or "x86_boot_nonce_snapshot(&nonce);" not in text["fatal_dump"]:
        errors.append("boot nonce is not initialized once and exported by fatal dump")
    errors.extend("dump-wide UART budget missing" for token in
                  ("SERIAL_DUMP_BYTE_LIMIT", "SERIAL_DUMP_POLL_LIMIT",
                   "serial_dump_budget.polls_remaining--",
                   "EARLY_SERIAL_EMERGENCY_POLL_BUDGET_EXHAUSTED")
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
                  ("kernel/intr.c.o", "kernel/apic.c.o", "kernel/fatal_dump.c.o", "kernel/fatal_capture.c.o",
                   "drv/early_serial.c.o", "src/kernel/panic.c.o",
                   "src/kernel/log.c.o", "src/kernel/diagnostic_record.c.o")
                  if obj not in text["makefile"])
    if "-mgeneral-regs-only" not in text["makefile"] or "filter-out -flto" not in text["makefile"]:
        errors.append("fatal C closure is not restricted")
    diagnostic = text["diagnostic"]
    errors.extend(f"diagnostic publisher uses forbidden dependency {token}" for token in
                  ("clocksource", "printk", "early_serial", "kmalloc", "spinlock") if token in diagnostic)
    errors.extend(f"diagnostic fixed-slot contract missing {token}" for token in
                  ("DIAGNOSTIC_RECORD_CAPACITY", "begin_commit", "end_commit", "diagnostic_record_integrity")
                  if token not in diagnostic + text["diagnostic_header"])
    capacity = re.search(r"#define DIAGNOSTIC_RECORD_CAPACITY (\d+)U", text["diagnostic_header"])
    decoder_capacity = re.search(r"next_sequence > (\d+)", text["dump_schemas"])
    if capacity is None or decoder_capacity is None or capacity.group(1) != decoder_capacity.group(1):
        errors.append("sidecar producer and decoder capacity mismatch")
    errors.extend(f"boot diagnostic event missing {event}" for event in
                  ("DIAGNOSTIC_EVENT_BOOT_KERNEL_ENTER", "DIAGNOSTIC_EVENT_BOOT_MEMORY_READY",
                   "DIAGNOSTIC_EVENT_BOOT_GUARDED_STACK", "DIAGNOSTIC_EVENT_BOOT_BSP_DIAGNOSTIC_READY",
                   "DIAGNOSTIC_EVENT_BOOT_ACPI_READY", "DIAGNOSTIC_EVENT_BOOT_RUNTIME_READY",
                   "DIAGNOSTIC_EVENT_PRODUCTION_INIT_BEGIN", "DIAGNOSTIC_EVENT_PRODUCTION_READY")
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
    project_prefixes = ("arch/", "acpi/", "boot/", "drv/", "efi/", "kernel/", "mm/", "service/", "third-party/", "uacpi/", "utils/", "zero/")
    denied_headers = {"cpuid.h", "elf.h", "errno.h", "immintrin.h", "intrin.h", "pthread.h", "stdio.h", "stdlib.h", "stdatomic.h", "string.h", "unistd.h", "x86intrin.h"}
    denied_prefixes = ("asm/", "linux/", "sys/", "Library/")
    licenses = (root / "include/third-party/musl/COPYRIGHT", root / "src/third-party/uacpi/LICENSE")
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
        return relative.is_relative_to(Path("include/integration")) or relative.is_relative_to(Path("src/integration")) or (
            len(parts) >= 4 and parts[0] == "src" and parts[1] == "arch" and parts[3] == "integration")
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
                elif include not in compiler_headers and not include.startswith(project_prefixes):
                    violations.append({"path": str(path.relative_to(root)), "include": include, "reason": "not in production allowlist"})
    return CheckResult("check-production-includes", "FAIL" if violations else "PASS",
                       {"checked_files": checked, "violations": violations},
                       None if not violations else "production include allowlist violation")


def _repository_layout(context: CheckContext) -> CheckResult:
    root = context.root
    required = (
        "include/kernel/memory_capability.h", "include/kernel/memory_slice_capability.h", "include/kernel/device_resource.h",
        "include/kernel/meta.h", "include/arch/x86_64/kernel/meta.h", "src/kernel/address_space/address_space.c",
        "src/kernel/address_space/address_space_mapping.c", "src/kernel/call/call_capability.c", "src/kernel/call/call_completion.c",
        "src/kernel/endpoint/endpoint.c", "src/kernel/endpoint/endpoint_capability.c", "src/kernel/memory/memory_capability.c",
        "src/kernel/memory/memory_slice_capability.c", "src/kernel/process/process.c", "src/kernel/process/process_wait.c",
        "src/kernel/resource/resource_account.c", "src/kernel/resource/resource_domain.c", "src/kernel/wait/wait.c",
        "src/kernel/wait/wait_operation.c", "src/kernel/wait/wait_token.c", "src/kernel/wait/wait_token_capability.c",
        "src/kernel/wait/waitset_capability.c", "src/kernel/wait/waitset_core.c", "src/kernel/wait/waitset_private.c",
        "src/mm/memory/memory_object.c", "src/mm/memory/memory_slice.c", "src/service/registry/registry.c",
        "src/service/registry/registry_internal.h", "src/service/registry/registry_wire.c", "src/service/registry/registry_worker.c",
        "src/service/supervisor/supervisor.c", "src/service/supervisor/supervisor_runtime.c", "src/kernel/meta.c", "include/kernel/panic.h",
        "src/kernel/panic.c", "include/kernel/string_alloc.h", "src/kernel/string_alloc.c", "src/integration/user/registry_broker.c",
        "src/arch/x86_64/bin/integration/registry/ring3_registry_broker.nasm", "user/init/production_init.c", "user/runtime/runtime.c",
        "user/service/registry_backend.c", "user/service/registry_actor.c", "user/service/supervisor_backend.c",
    )
    retired = (
        "include/mm/memory_capability.h", "include/mm/memory_slice_capability.h", "include/mm/resource.h", "include/kernel_meta.h",
        "include/arch/x86_64/kernel_meta.h", "src/mm/memory_capability.c", "src/mm/memory_slice_capability.c", "src/kernel/address_space.c",
        "src/kernel/address_space_mapping.c", "src/kernel/call_capability.c", "src/kernel/call_completion.c", "src/kernel/endpoint.c",
        "src/kernel/endpoint_capability.c", "src/kernel/memory_capability.c", "src/kernel/memory_slice_capability.c", "src/kernel/process.c",
        "src/kernel/process_wait.c", "src/kernel/resource_account.c", "src/kernel/resource_domain.c", "src/kernel/wait.c",
        "src/kernel/wait_operation.c", "src/kernel/wait_token.c", "src/kernel/wait_token_capability.c", "src/kernel/waitset_capability.c",
        "src/kernel/waitset_core.c", "src/kernel/waitset_private.c", "src/mm/memory_object.c", "src/mm/memory_slice.c", "src/service/registry.c",
        "src/service/registry_internal.h", "src/service/registry_wire.c", "src/service/registry_worker.c", "src/service/supervisor.c",
        "src/service/supervisor_runtime.c", "src/kernel_meta.c", "src/utils/debug.c", "user/integration_phase4.c", "user/production_init.c",
        "user/runtime.c", "user/registry_backend.c", "user/registry_actor.c", "user/supervisor_backend.c",
    )
    errors = [f"required owner path missing: {item}" for item in required if not (root / item).is_file()]
    errors.extend(f"retired owner path remains: {item}" for item in retired if (root / item).exists())
    spellings = ("mm/memory_capability.h", "mm/memory_slice_capability.h", "mm/resource.h", "kernel_meta.h", "user/integration_phase4.c", "INTEGRATION_PHASE4", "user/production_init.c", "user/runtime.c", "user/registry_backend.c", "user/registry_actor.c", "user/supervisor_backend.c")
    active_roots = (root / "Makefile", root / "mk", root / "scripts", root / "src", root / "include", root / "user", root / "unittests", root / "hosttests", root / "doc/engineering", root / "doc/implementation", root / "doc/learning", root / "doc/roadmap", root / "doc/status")
    deprecated = root / "scripts/check-deprecated"
    for base in active_roots:
        paths = (base,) if base.is_file() else base.rglob("*")
        for path in paths:
            if not path.is_file() or path.is_relative_to(deprecated) \
                    or path.suffix not in {".c", ".h", ".S", ".md", ".mk", ".nasm", ".py", ""}:
                continue
            text = path.read_text(encoding="utf-8", errors="ignore")
            errors.extend(f"retired spelling {spelling!r} in {path.relative_to(root)}" for spelling in spellings if spelling in text)
    return CheckResult("check-repository-layout", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "repository layout ownership violation")


def _test_manifest_source(context: CheckContext) -> CheckResult:
    root = context.root
    files = {
        "header": root / "include/integration/manifest.h", "efi": root / "src/arch/x86_64/boot/efi/environment.c",
        "makefile": root / "Makefile", "runner": root / "tools/scaffold/integration_runner.py",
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
    for source, token in ((text["suite"], "integration_test_runtime_payload"), (text["suite"], "integration_test_platform_run_supervised_smoke"), (text["common"], "integration_test_platform_run_supervised_smoke"), (text["common"], "&__ring3_smoke_supervisor")):
        require(source, token, f"runtime smoke supervisor contract missing {token}")
    if "integration_test_platform_run_smoke_guest" in text["common"] or "integration_test_runtime_payload" in text["common"]:
        errors.append("kernel direct runtime smoke helper remains")
    if not re.search(r"integration_test_map_readonly_guest_data\s*\([^;]*\bpayload\b", text["common"], re.DOTALL):
        errors.append("runtime payload is not transported as readonly supervisor data")
    return CheckResult("check-test-manifest-source", "FAIL" if errors else "PASS", {"errors": errors},
                       None if not errors else "; ".join(errors))


def _abi_namespace(context: CheckContext) -> CheckResult:
    root = context.root
    include_root = root / "include"
    zero_root = include_root / "zero"
    experimental_root = zero_root / "experimental"
    service_root = include_root / "service/experimental"
    regression_root = root / "regression/include"
    include_re = re.compile(r"^\s*#\s*include\s*([<\"])([^>\"]+)[>\"]")
    syscall_re = re.compile(r"^#define\s+ZERO_EXPERIMENTAL_[A-Z0-9_]+_SYSCALL_[A-Z0-9_]+\s+UINT64_C\((0x[0-9a-fA-F]+|[0-9]+)\)$", re.M)
    areas = {1, 2, 3, 4, 5, 6}
    errors: list[str] = []
    def local_includes(header: Path) -> list[Path]:
        result: list[Path] = []
        for match in include_re.finditer(header.read_text(encoding="utf-8", errors="replace")):
            delimiter, spelling = match.groups()
            if "regression" in Path(spelling.replace("\\", "/")).parts:
                errors.append(f"stable header uses regression include spelling: {header.relative_to(root)} -> {spelling}")
            candidates = ([header.parent / spelling] if delimiter == '"' else []) + [include_root / spelling, regression_root / spelling]
            for candidate in candidates:
                if candidate.is_file() and candidate.resolve() not in result:
                    result.append(candidate.resolve())
        return result
    def visit(header: Path, chain: list[Path]) -> None:
        if header in chain:
            return
        next_chain = chain + [header]
        if header.is_relative_to(experimental_root) or header.is_relative_to(service_root) or header.is_relative_to(regression_root):
            rendered = " -> ".join(str(item.relative_to(root)) for item in next_chain)
            errors.append(f"stable header reaches private ABI: {rendered}")
        for child in local_includes(header):
            visit(child, next_chain)
    try:
        if not experimental_root.is_dir():
            errors.append("include/zero/experimental is missing")
        experimental_headers = sorted(experimental_root.glob("*.h"))
        if not experimental_headers:
            errors.append("experimental namespace contains no headers")
        for header in experimental_headers:
            if re.search(r"_v[0-9]+\.h$", header.name):
                errors.append(f"experimental header uses compatibility version name: {header.name}")
            for spelling, included in ((m.group(2), p) for m in include_re.finditer(header.read_text()) for p in local_includes(header)):
                if included.is_relative_to(service_root):
                    errors.append(f"experimental header reaches service-private API: {header.relative_to(root)} -> {spelling}")
        schema_headers = [experimental_root / name for name in ("device.h", "construction.h", "wait.h", "memory_slice.h", "endpoint.h", "call.h", "native_image.h", "registry_wire.h")]
        numbers: list[int] = []
        for header in schema_headers:
            if not header.is_file():
                errors.append(f"experimental schema header missing: {header.name}")
                continue
            schema = header.read_text()
            namespace = "REGISTRY" if header.name == "registry_wire.h" else header.stem.upper()
            if f"ZERO_EXPERIMENTAL_{namespace}_ABI_EPOCH" not in schema:
                errors.append(f"experimental {namespace} header has no ABI epoch")
            numbers.extend(int(value, 0) for value in syscall_re.findall(schema))
        registry = (experimental_root / "registry_wire.h").read_text()
        errors.extend(f"Registry Wire exposes native service name: {name}" for name in ("registry_t", "registry_dispatch_tx_t", "dispatch_prepare") if name in registry)
        for source in sorted((root / "src").rglob("*.c")):
            if "syscall_descriptor_copy_fixed(" in source.read_text() and source.name != "syscall_descriptor.c":
                errors.append(f"experimental descriptor uses global ABI helper: {source.relative_to(root)}")
        if len(numbers) != len(set(numbers)):
            errors.append("experimental syscall numbers are not unique")
        errors.extend("experimental syscall outside isolated range" for number in numbers if not 0x7F000000 <= number <= 0x7F00FFFF)
        errors.extend(f"experimental syscall uses unregistered area: 0x{(number >> 8) & 0xff:02x}" for number in numbers if ((number >> 8) & 0xff) not in areas)
        abi = (zero_root / "abi.h").read_text()
        retired = ("SYSCALL_WAIT_TOKEN_CREATE", "SYSCALL_WAIT_CANCEL", "SYSCALL_FUTEX_WAIT", "SYSCALL_FUTEX_WAKE", "SYSCALL_PROCESS_WAIT", "syscall_wait_token_create_descriptor_t", "syscall_process_wait_descriptor_t", "syscall_process_exit_record_t", "SYSCALL_MEMORY_SLICE_CREATE", "SYSCALL_ENDPOINT_CREATE", "SYSCALL_ENDPOINT_SEND", "SYSCALL_ENDPOINT_RECEIVE", "SYSCALL_ENDPOINT_SHUTDOWN", "SYSCALL_ENDPOINT_INSPECT", "CAP_RIGHT_MEMORY_CREATE_SLICE", "CAP_RIGHT_MEMORY_SLICE_ALL", "CAP_RIGHT_ENDPOINT_SEND", "CAP_RIGHT_ENDPOINT_RECEIVE", "CAP_RIGHT_ENDPOINT_SHUTDOWN", "CAP_RIGHT_ENDPOINT_INSPECT", "CAP_RIGHT_ENDPOINT_ALL", "syscall_memory_slice_create_descriptor_t", "syscall_endpoint_", "CAP_RIGHT_SYNTHETIC_", "CAP_RIGHT_DEVICE_PIO_", "CAP_RIGHT_DEVICE_MMIO_", "CAP_RIGHT_DEVICE_IRQ_", "SYSCALL_SYNTHETIC_DEVICE_", "SYSCALL_DEVICE_PIO_", "SYSCALL_DEVICE_MMIO_", "SYSCALL_DEVICE_IRQ_", "syscall_synthetic_device_", "syscall_device_irq_", "syscall_device_mmio_")
        errors.extend(f"stable ABI retains retired name: {name}" for name in retired if name in abi)
        for header in sorted(zero_root.rglob("*.h")):
            if not header.is_relative_to(experimental_root):
                visit(header, [])
        if not service_root.is_dir() or not list(service_root.glob("*.h")):
            errors.append("service experimental namespace is missing or empty")
        for header in service_root.glob("*.h"):
            if re.search(r"_v[0-9]+\.h$", header.name):
                errors.append(f"service experimental header uses compatibility version name: {header.name}")
        if (include_root / "service/spawn.h").exists():
            errors.append("stable service retains unpromoted spawn header")
        wire = experimental_root / "registry_wire.h"
        wire_text = wire.read_text()
        for token in ("ZERO_EXPERIMENTAL_REGISTRY_ABI_EPOCH 1U", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_MAGIC", "zero_experimental_registry_wire_v1_message_header_t", "zero_experimental_registry_wire_v1_status_t"):
            if token not in wire_text:
                errors.append(f"Registry wire header lacks {token}")
        old_registry = re.compile(r"\b(?:registry_v1(?:_[A-Za-z0-9_]+)?|REGISTRY_V1_[A-Z0-9_]+|zero_registry_[A-Za-z0-9_]+|ZERO_REGISTRY_[A-Z0-9_]+)\b")
        old_native = re.compile(r"\b(?:native_image_v1(?:_[A-Za-z0-9_]+)?|NATIVE_IMAGE_V1_[A-Z0-9_]+)\b")
        exempt = (root / "doc/abi/checkpoints", root / "doc/archive", root / "milestone-snapshots", root / "output", root / "scripts/check-deprecated")
        for path in root.rglob("*"):
            if not path.is_file() or path.is_relative_to(root / ".git") or any(path.is_relative_to(item) for item in exempt) or path == context.root / "tools/scaffold/checkers.py":
                continue
            relative = path.relative_to(root).as_posix()
            try:
                source = path.read_text(encoding="utf-8")
            except (OSError, UnicodeError):
                continue
            if re.search(r"(?:registry_v1(?:_wire|_test)?\.(?:c|h)|include/zero/registry(?:_actor)?\.h)$", relative) or old_registry.search(source) or old_native.search(source) or re.search(r"native_image_v1(?:_test)?\.(?:c|h)$", path.name):
                errors.append(f"retired ABI spelling/path remains: {relative}")
        for name in ("synthetic_manager_v1.h", "synthetic_driver_v1.h", "synthetic_uart_v1.h"):
            if (zero_root / name).exists():
                errors.append(f"retired Device V1 header remains: {name}")
    except OSError as error:
        return CheckResult("check-abi-namespace", "ERROR", {}, str(error))
    return CheckResult("check-abi-namespace", "FAIL" if errors else "PASS", {"errors": errors, "syscall_count": len(numbers)},
                       None if not errors else "; ".join(errors))


REGISTRY: dict[str, Checker] = {
    "check-diff": _diff,
    "check-shell-syntax": _shell_syntax,
    "check-scaffold": _scaffold,
    "check-no-generated-source-artifacts": _missing_source_artifacts,
    "check-integration-catalog": _integration_catalog,
    "check-active-device-integration-source": _active_device_source,
    "check-integration-layout": _integration_layout,
    "check-production-profile-source": _production_profile_source,
    "check-production-oracle-conditions": _production_oracle_conditions,
    "check-integration-vector-budget": _integration_vector_budget,
    "check-early-direct-map-source": _early_direct_map,
    "check-interrupt-lifecycle-source": _interrupt_lifecycle,
    "check-integration-hook-boundary": _integration_hook_boundary,
    "check-device-boundaries": _device_boundaries,
    "check-efi-relocator-source": _efi_relocator_source,
    "check-vtd-capability-source": _vtd_capability_source,
    "check-capability-escrow-source": _capability_escrow_source,
    "check-public-headers": _public_headers,
    "check-compile-commands": _compile_commands,
    "check-active-wait-operation-source": _active_wait_operation,
    "check-ap-fatal-entry-source": _ap_fatal_entry,
    "check-boot-env-boundary": _boot_env_boundary,
    "check-production-includes": _production_includes,
    "check-repository-layout": _repository_layout,
    "check-test-manifest-source": _test_manifest_source,
    "check-abi-namespace": _abi_namespace,
    "check-scaffold-architecture": _scaffold_architecture,
}


def run(checker: str, context: CheckContext) -> CheckResult:
    implementation = REGISTRY.get(checker)
    if implementation is None:
        return CheckResult(checker, "ERROR", {}, "unknown checker ID")
    return implementation(context)
