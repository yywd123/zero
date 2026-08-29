from __future__ import annotations

import re
import tomllib
import hashlib
import json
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


def _strip_c_comments(text: str) -> str:
    text = text.replace("\\\r\n", "").replace("\\\n", "")
    result: list[str] = []
    index = 0
    state = "normal"
    quote = ""
    while index < len(text):
        char = text[index]
        following = text[index + 1] if index + 1 < len(text) else ""
        if state == "normal":
            if char in {'"', "'"}:
                state = "quoted"
                quote = char
                result.append(char)
            elif char == "/" and following == "/":
                state = "line"
                result.append(" ")
                index += 1
            elif char == "/" and following == "*":
                state = "block"
                result.append(" ")
                index += 1
            else:
                result.append(char)
        elif state == "quoted":
            result.append(char)
            if char == "\\" and following:
                result.append(following)
                index += 1
            elif char == quote:
                state = "normal"
        elif state == "line":
            if char == "\\" and following == "\n":
                result.append("\n")
                index += 1
            elif char == "\n":
                result.append("\n")
                state = "normal"
        elif char == "*" and following == "/":
            state = "normal"
            index += 1
        elif char == "\n":
            result.append("\n")
        index += 1
    return "".join(result)


def _strip_c_comments_and_literals(text: str) -> str:
    active = _strip_c_comments(text)
    result: list[str] = []
    index = 0
    quote = ""
    while index < len(active):
        char = active[index]
        following = active[index + 1] if index + 1 < len(active) else ""
        if quote:
            if char == "\\" and following:
                result.extend((" ", " "))
                index += 1
            elif char == quote:
                result.append(" ")
                quote = ""
            else:
                result.append("\n" if char == "\n" else " ")
        elif char in {'"', "'"}:
            quote = char
            result.append(" ")
        else:
            result.append(char)
        index += 1
    return "".join(result)


def _strip_nasm_comments(text: str) -> str:
    result: list[str] = []
    index = 0
    quote = ""
    while index < len(text):
        char = text[index]
        following = text[index + 1] if index + 1 < len(text) else ""
        if quote:
            result.append(char)
            if quote == "`" and char == "\\" and following:
                result.append(following)
                index += 1
            elif char == quote and following == quote:
                result.append(following)
                index += 1
            elif char == quote:
                quote = ""
        elif char in {'"', "'", "`"}:
            quote = char
            result.append(char)
        elif char == ";":
            while index < len(text) and text[index] != "\n":
                index += 1
            if index < len(text):
                result.append("\n")
        else:
            result.append(char)
        index += 1
    return "".join(result)


def _strip_definitely_disabled_preprocessor_regions(text: str, marker: str) -> str:
    marker_pattern = r"(?:#|%:)" if marker == "#" else re.escape(marker)
    directive_re = re.compile(
        rf"^\s*{marker_pattern}\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$",
        re.IGNORECASE,
    )

    def constant_bool(expression: str) -> bool | None:
        compact = re.sub(r"\s+", "", expression)
        while compact.startswith("(") and compact.endswith(")"):
            depth = 0
            encloses_all = True
            for index, char in enumerate(compact):
                depth += char == "("
                depth -= char == ")"
                if depth == 0 and index != len(compact) - 1:
                    encloses_all = False
                    break
            if not encloses_all or depth != 0:
                break
            compact = compact[1:-1]
        match = re.fullmatch(r"([01])(?:[uUlL]+)?", compact)
        return match.group(1) == "1" if match else None

    stack: list[tuple[bool, bool]] = []
    active = True
    result: list[str] = []
    for line in text.splitlines(keepends=True):
        match = directive_re.match(line)
        if match:
            directive = match.group(1).lower()
            expression = match.group(2).strip()
            if directive in {"if", "ifdef", "ifndef"}:
                condition = constant_bool(expression) if directive == "if" else None
                parent_active = active
                branch_active = parent_active and condition is not False
                stack.append((parent_active, condition is True))
                active = branch_active
            elif directive in {"elif", "else"} and stack:
                parent_active, blocked = stack[-1]
                if directive == "else":
                    branch_active = parent_active and not blocked
                    blocked = True
                else:
                    condition = constant_bool(expression)
                    branch_active = parent_active and not blocked and condition is not False
                    blocked = blocked or condition is True
                stack[-1] = (parent_active, blocked)
                active = branch_active
            elif directive == "endif" and stack:
                parent_active, _ = stack.pop()
                active = parent_active
            result.append(line if active or directive == "endif" else "\n")
            continue
        result.append(line if active else "\n")
    return "".join(result)


def _declared_c_symbol_occurrences(text: str, prefix: str) -> list[str]:
    active = _strip_definitely_disabled_preprocessor_regions(
        _strip_c_comments_and_literals(text), "#")
    symbols = re.findall(
        rf"(?m)^\s*(?:#|%:)\s*define\s+({re.escape(prefix)}[A-Z0-9_]+)\b",
        active)
    for body in re.findall(r"\benum(?:\s+[A-Za-z_][A-Za-z0-9_]*)?\s*\{(.*?)\}",
                           active, flags=re.DOTALL):
        for member in body.split(","):
            match = re.match(
                rf"\s*({re.escape(prefix)}[A-Z0-9_]+)\b(?:\s*=.*)?\s*$", member,
                flags=re.DOTALL,
            )
            if match:
                symbols.append(match.group(1))
    return symbols


def _declared_nasm_symbol_occurrences(text: str, prefix: str) -> list[str]:
    return re.findall(
        rf"(?m)^\s*%i?(?:define|xdefine|assign|defalias)\s+({re.escape(prefix)}[A-Z0-9_]+)\b",
        _strip_definitely_disabled_preprocessor_regions(
            _strip_nasm_comments(text), "%"),
    )


def _declared_c_symbols(text: str, prefix: str) -> tuple[set[str], set[str]]:
    symbols = _declared_c_symbol_occurrences(text, prefix)
    seen: set[str] = set()
    duplicates: set[str] = set()
    for symbol in symbols:
        if symbol in seen:
            duplicates.add(symbol)
        seen.add(symbol)
    return seen, duplicates


def _c_symbol_owner_map(texts: dict[Path, str], prefix: str) -> dict[str, list[Path]]:
    owners: dict[str, list[Path]] = {}
    for path, text in texts.items():
        for symbol in _declared_c_symbol_occurrences(text, prefix):
            owners.setdefault(symbol, []).append(path)
    return owners


def _symbol_owner_map(c_texts: dict[Path, str], nasm_texts: dict[Path, str],
                      prefix: str) -> dict[str, list[Path]]:
    owners = _c_symbol_owner_map(c_texts, prefix)
    for path, text in nasm_texts.items():
        for symbol in _declared_nasm_symbol_occurrences(text, prefix):
            owners.setdefault(symbol, []).append(path)
    return owners


def _numeric_symbol_map(text: str, pattern: str) -> tuple[dict[str, int], set[str]]:
    matches = re.findall(pattern, _strip_definitely_disabled_preprocessor_regions(
        _strip_c_comments_and_literals(text), "#"))
    values: dict[str, int] = {}
    duplicates: set[str] = set()
    for symbol, value in matches:
        if symbol in values:
            duplicates.add(symbol)
        values[symbol] = int(value, 0)
    return values, duplicates


def _c_struct_layout_map(text: str, prefix: str) -> tuple[dict[str, tuple[str, ...]], set[str]]:
    layouts: dict[str, tuple[str, ...]] = {}
    duplicates: set[str] = set()
    pattern = re.compile(
        r"typedef\s+struct(?:\s+[A-Za-z_][A-Za-z0-9_]*)?\s*\{(.*?)\}\s*"
        r"([A-Za-z_][A-Za-z0-9_]*)\s*;",
        re.DOTALL,
    )
    active = _strip_definitely_disabled_preprocessor_regions(
        _strip_c_comments_and_literals(text), "#")
    for body, alias in pattern.findall(active):
        if not alias.startswith(prefix):
            continue
        fields = tuple(" ".join(field.split()) for field in body.split(";") if field.strip())
        if alias in layouts:
            duplicates.add(alias)
        layouts[alias] = fields
    return layouts, duplicates


def _c_struct_declarations(text: str, prefix: str) -> tuple[set[tuple[str | None, str]], set[str]]:
    active = _strip_definitely_disabled_preprocessor_regions(
        _strip_c_comments_and_literals(text), "#")
    definitions = re.compile(
        r"typedef\s+struct(?:\s+([A-Za-z_][A-Za-z0-9_]*))?\s*\{.*?\}\s*"
        r"([A-Za-z_][A-Za-z0-9_]*)\s*;",
        re.DOTALL,
    )
    declarations = {
        (tag or None, alias) for tag, alias in definitions.findall(active)
        if (tag and tag.startswith(prefix)) or alias.startswith(prefix)
    }
    forward_aliases = {
        alias for tag, alias in re.findall(
            r"typedef\s+struct\s+([A-Za-z_][A-Za-z0-9_]*)\s+"
            r"([A-Za-z_][A-Za-z0-9_]*)\s*;", active)
        if tag.startswith(prefix) or alias.startswith(prefix)
    }
    return declarations, forward_aliases


def _c_struct_tag_occurrences(text: str, prefix: str) -> list[str]:
    return re.findall(
        rf"\bstruct\s+({re.escape(prefix)}[A-Za-z0-9_]*)\b",
        _strip_definitely_disabled_preprocessor_regions(
            _strip_c_comments_and_literals(text), "#"))


def _c_typedef_alias_occurrences(text: str, prefix: str) -> list[str]:
    active = _strip_definitely_disabled_preprocessor_regions(
        _strip_c_comments_and_literals(text), "#")
    aliases = re.findall(
        rf"\btypedef\b[^;{{}}]*\(\s*\*\s*"
        rf"({re.escape(prefix)}[A-Za-z0-9_]*)\s*\)[^;]*;", active)
    aliases.extend(re.findall(
        rf"\btypedef\b[^;{{}}]*\b({re.escape(prefix)}[A-Za-z0-9_]*)\s*"
        rf"(?:\[[^\]]*\]\s*)?;", active))
    aliases.extend(re.findall(
        rf"\btypedef\s+(?:struct|enum)\b[^{{;]*\{{.*?\}}\s*"
        rf"({re.escape(prefix)}[A-Za-z0-9_]*)\s*;", active, flags=re.DOTALL))
    return aliases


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


def _script_boundary(context: CheckContext) -> CheckResult:
    script_dir = context.root / "scripts"
    allowed = re.compile(r"check-[a-z0-9-]+\.(?:py|sh)$")
    violations: list[str] = []
    for path in sorted(script_dir.iterdir()):
        if path.name == "README.md" or path.is_dir():
            continue
        if not path.is_file() or not allowed.fullmatch(path.name):
            violations.append(f"scripts entry is not an external checker: {path.name}")
    owners = [context.root / "tools/scaffold", context.root / "mk", context.root / "Makefile"]
    owner_text = "\n".join(
        path.read_text(encoding="utf-8")
        for owner in owners
        for path in ([owner] if owner.is_file() else owner.rglob("*"))
        if path.is_file() and path.suffix in {".py", ".mk", ""}
    )
    for path in sorted(script_dir.glob("check-*")):
        if path.is_file() and f"scripts/{path.name}" not in owner_text:
            violations.append(f"external checker has no Scaffold or Make owner: {path.name}")
    return CheckResult("check-script-boundary", "PASS" if not violations else "FAIL",
                       {"violations": violations}, None if not violations else "; ".join(violations))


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


MIT_PUBLIC_HEADER_PATHS = (
    "include/zero/base.h",
    "include/zero/abi.h",
    "include/zero/experimental/construction.h",
    "include/zero/experimental/wait.h",
    "include/zero/experimental/memory_slice.h",
    "include/zero/experimental/endpoint.h",
    "include/zero/experimental/call.h",
    "include/zero/experimental/device.h",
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
    "uacpi-upstream": {
        "class": "THIRD_PARTY_UPSTREAM",
        "evidence": "uacpi",
        "paths": ("src/third-party/uacpi",),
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
    "uacpi": {
        "copyright_holder": "uACPI upstream copyright holders",
        "current_license_expression": "MIT",
        "target_license_expression": "MIT",
        "source_identity": "src/third-party/uacpi exact gitlink",
        "local_modification": "clean upstream submodule; parent inventory does not recursively relicense members",
        "relicense_authority": "not applicable; upstream license preserved",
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
        "intr_c": root / "src/arch/x86_64/kernel/intr.c",
        "terminal_dump": root / "src/arch/x86_64/kernel/terminal_dump.c",
        "terminal_dump_header": root / "include/arch/x86_64/kernel/terminal_dump.h",
        "fatal_capture": root / "src/arch/x86_64/kernel/fatal_capture.c",
        "boot_nonce": root / "src/arch/x86_64/kernel/boot_nonce.c",
        "panic": root / "src/kernel/panic.c", "log": root / "src/kernel/log.c",
        "serial": root / "src/arch/x86_64/drv/early_serial.c", "makefile": root / "Makefile",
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
                    "zero.dump.cpus.v1", "zero.dump.messages.v1")
                  if schema not in text["terminal_dump"])
    terminal_header = text["terminal_dump_header"]
    required_terminal_kinds = (
        "X86_TERMINAL_DUMP_COMPLETION_PRODUCTION_ACCEPTANCE",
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
        '.reason = "production-acceptance",\n\t\t\t\t.trigger = "guest"',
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
            or "x86_boot_nonce_snapshot(&nonce);" not in text["terminal_dump"]:
        errors.append("boot nonce is not initialized once and exported by terminal dump")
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
                  ("kernel/intr.c.o", "kernel/apic.c.o", "kernel/terminal_dump.c.o", "kernel/fatal_capture.c.o",
                    "drv/early_serial.c.o", "src/kernel/panic.c.o",
                    "src/kernel/log.c.o", "src/kernel/debug/diagnostic_record.c.o",
                    "src/kernel/debug/formatted_message_record.c.o")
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
    messages = text["messages"]
    errors.extend(f"formatted message publisher uses forbidden dependency {token}" for token in
                  ("clocksource", "printk", "early_serial", "kmalloc", "spinlock")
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


def _repository_layout(context: CheckContext) -> CheckResult:
    root = context.root
    required = (
        "include/kernel/memory_capability.h", "include/kernel/memory_slice_capability.h",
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
    syscall_re = re.compile(r"^#define\s+ZERO_EXPERIMENTAL_[A-Z0-9_]+_SYSCALL_[A-Z0-9_]+\s+(?:\\\s*)?UINT64_C\((0x[0-9a-fA-F]+|[0-9]+)\)$", re.M)
    areas = {1, 2, 3, 4, 5, 6}
    errors: list[str] = []
    def local_includes(header: Path) -> list[Path]:
        result: list[Path] = []
        active = _strip_c_comments(header.read_text(encoding="utf-8", errors="replace"))
        for match in include_re.finditer(active):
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
            active_header = _strip_c_comments(header.read_text())
            for spelling, included in ((m.group(2), p) for m in include_re.finditer(active_header) for p in local_includes(header)):
                if included.is_relative_to(service_root):
                    errors.append(f"experimental header reaches service-private API: {header.relative_to(root)} -> {spelling}")
        schema_headers = [experimental_root / name for name in ("device.h", "construction.h", "wait.h", "memory_slice.h", "endpoint.h", "call.h", "native_image.h", "registry_wire.h")]
        numbers: list[int] = []
        for header in schema_headers:
            if not header.is_file():
                errors.append(f"experimental schema header missing: {header.name}")
                continue
            schema = _strip_c_comments_and_literals(header.read_text())
            namespace = header.stem.upper()
            identity = "ZERO_EXPERIMENTAL_REGISTRY_WIRE_FORMAT_VERSION" if header.name == "registry_wire.h" else f"ZERO_EXPERIMENTAL_{namespace}_ABI_EPOCH"
            if identity not in schema:
                errors.append(f"experimental {namespace} header has no contract identity")
            numbers.extend(int(value, 0) for value in syscall_re.findall(schema))
        registry = _strip_c_comments_and_literals(
            (experimental_root / "registry_wire.h").read_text())
        errors.extend(f"Registry Wire exposes native service name: {name}" for name in ("registry_t", "registry_dispatch_tx_t", "dispatch_prepare") if name in registry)
        for source in sorted((root / "src").rglob("*.c")):
            if "syscall_descriptor_copy_fixed(" in _strip_c_comments_and_literals(
                    source.read_text()) and source.name != "syscall_descriptor.c":
                errors.append(f"experimental descriptor uses global ABI helper: {source.relative_to(root)}")
        if len(numbers) != len(set(numbers)):
            errors.append("experimental syscall numbers are not unique")
        errors.extend("experimental syscall outside isolated range" for number in numbers if not 0x7F000000 <= number <= 0x7F00FFFF)
        errors.extend(f"experimental syscall uses unregistered area: 0x{(number >> 8) & 0xff:02x}" for number in numbers if ((number >> 8) & 0xff) not in areas)
        expected_syscall_groups = {
            experimental_root / "device.h": (0x7F000100, (
                "CATALOG_SCAN", "SCAN_NEXT", "VIEW_DESCRIBE", "VIEW_REVALIDATE",
                "CLAIM_PROPOSE", "PROPOSAL_DESCRIBE", "RECEIPT_OPEN",
                "RECEIPT_STATE_READ", "RECEIPT_STATE_WAIT", "RECEIPT_FORGET",
                "CLAIM_COMMIT", "MMIO_MAP", "MMIO_UNMAP", "CATALOG_OPEN",
                "CONTROL_STATE_READ", "CONTROL_REVOKE", "BUNDLE_DESCRIBE",
                "PIO_READ", "PIO_WRITE", "IRQ_ARM", "IRQ_WAIT",
                "IRQ_DELIVERY_READ", "IRQ_ACK", "IRQ_MASK")),
            experimental_root / "construction.h": (0x7F000200, (
                "PROCESS_CREATE", "PROCESS_TERMINATE", "PROCESS_INSPECT",
                "THREAD_CREATE", "THREAD_START", "THREAD_SUSPEND", "THREAD_RESUME",
                "THREAD_TERMINATE", "THREAD_INSPECT", "RESOURCE_DOMAIN_CREATE",
                "MEMORY_MAP_INTO_PROCESS")),
            experimental_root / "wait.h": (0x7F000300, (
                "TOKEN_CREATE", "CANCEL", "FUTEX_WAIT", "FUTEX_WAKE", "PROCESS_WAIT",
                "WAITSET_CREATE", "WAITSET_ADD", "WAITSET_DELETE", "WAITSET_WAIT")),
            experimental_root / "memory_slice.h": (0x7F000400, ("CREATE",)),
            experimental_root / "endpoint.h": (0x7F000500, (
                "CREATE", "SEND", "RECEIVE", "SHUTDOWN", "INSPECT")),
            experimental_root / "call.h": (0x7F000600, (
                "SUBMIT", "RECEIVE", "REPLY", "COMPLETION_READ", "CANCEL")),
        }
        expected_syscalls: dict[str, int] = {}
        for header, (base, suffixes) in expected_syscall_groups.items():
            text = " ".join(_strip_c_comments_and_literals(
                header.read_text()).replace("\\\n", " ").split())
            area = header.stem.upper()
            for offset, suffix in enumerate(suffixes):
                symbol = f"ZERO_EXPERIMENTAL_{area}_SYSCALL_{suffix}"
                expected_syscalls[symbol] = base + offset
                token = f"#define {symbol} UINT64_C(0x{base + offset:08x})"
                if token not in text:
                    errors.append(f"experimental syscall allocation changed: {token}")
        syscall_definition_re = re.compile(
            r"#define\s+(ZERO_EXPERIMENTAL_[A-Z0-9_]+_SYSCALL_[A-Z0-9_]+)\s+"
            r"(?:\\\s*)?UINT64_C\((0x[0-9a-fA-F]+|[0-9]+)\)")
        actual_syscalls, duplicate_syscalls = _numeric_symbol_map(
            "\n".join(header.read_text() for header in schema_headers),
            syscall_definition_re.pattern,
        )
        if actual_syscalls != expected_syscalls or duplicate_syscalls:
            errors.append("experimental syscall allocation inventory is not closed")
        expected_rights = {
            experimental_root / "construction.h": {
                "ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD": 16,
                "ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY": 17,
                "ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE": 19,
                "ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT": 20,
                "ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY": 21,
                "ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT": 38,
                "ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME": 42,
                "ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START": 24,
                "ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_SUSPEND": 25,
                "ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_TERMINATE": 26,
                "ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT": 27,
                "ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_CHILD": 39,
                "ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_PROCESS": 40,
                "ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_ENDPOINT": 41,
                "ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_WAITSET": 18,
            },
            experimental_root / "wait.h": {
                "ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_CONTROL": 7,
                "ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_WAIT": 8,
            },
            experimental_root / "memory_slice.h": {
                "ZERO_EXPERIMENTAL_MEMORY_SLICE_MEMORY_RIGHT_CREATE_SLICE": 7,
            },
            experimental_root / "endpoint.h": {
                "ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND": 32,
                "ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE": 33,
                "ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SHUTDOWN": 34,
                "ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_INSPECT": 35,
                "ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_SUBMIT": 9,
                "ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_RECEIVE": 10,
            },
            experimental_root / "call.h": {
                "ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_READ": 7,
                "ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_CANCEL": 8,
                "ZERO_EXPERIMENTAL_CALL_REPLY_RIGHT_REPLY": 9,
            },
            experimental_root / "device.h": {
                "ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_READ": 0,
                "ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_WRITE": 1,
                "ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP": 0,
                "ZERO_EXPERIMENTAL_DEVICE_MMIO_MAPPING_RIGHT_UNMAP": 0,
                "ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_ARM": 0,
                "ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_WAIT": 1,
                "ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_READ_DELIVERY": 2,
                "ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_ACK": 3,
                "ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK_OPERATION": 4,
                "ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_SCAN": 0,
                "ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_DESCRIBE_HARDWARE": 1,
                "ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_PROPOSE": 2,
                "ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_RECEIPT_OPEN": 3,
                "ZERO_EXPERIMENTAL_DEVICE_SCAN_RIGHT_NEXT": 0,
                "ZERO_EXPERIMENTAL_DEVICE_VIEW_RIGHT_DESCRIBE": 0,
                "ZERO_EXPERIMENTAL_DEVICE_VIEW_RIGHT_PROPOSE": 1,
                "ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_DESCRIBE": 0,
                "ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_COMMIT": 1,
                "ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_READ_STATE": 0,
                "ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_WAIT_STATE": 1,
                "ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_FORGET": 2,
                "ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_READ_STATE": 0,
                "ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_REVOKE": 1,
                "ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_WAIT_STATE": 2,
                "ZERO_EXPERIMENTAL_DEVICE_BUNDLE_RIGHT_DESCRIBE": 0,
            },
        }
        for header, rights in expected_rights.items():
            text = " ".join(_strip_c_comments_and_literals(
                header.read_text()).replace("\\\n", " ").split())
            for symbol, bit in rights.items():
                spellings = (f"#define {symbol} ZERO_ABI_BIT({bit})",
                             f"#define {symbol} (UINT64_C(1) << {bit})")
                if not any(spelling in text for spelling in spellings):
                    errors.append(f"experimental right allocation changed: {symbol}")
        expected_right_inventory = {
            symbol: bit for rights in expected_rights.values() for symbol, bit in rights.items()
        }
        right_re = re.compile(
            r"#define (ZERO_EXPERIMENTAL_[A-Z0-9_]+_RIGHT_[A-Z0-9_]+) "
            r"(?:ZERO_ABI_BIT\(([0-9]+)\)|\(UINT64_C\(1\) << ([0-9]+)\))")
        right_matches = right_re.findall("\n".join(
            " ".join(_strip_c_comments_and_literals(
                header.read_text()).replace("\\\n", " ").split())
            for header in expected_rights))
        actual_right_inventory: dict[str, int] = {}
        duplicate_right_inventory: set[str] = set()
        for symbol, abi_bit, uint_bit in right_matches:
            if symbol in actual_right_inventory:
                duplicate_right_inventory.add(symbol)
            actual_right_inventory[symbol] = int(abi_bit or uint_bit)
        if actual_right_inventory != expected_right_inventory or duplicate_right_inventory:
            errors.append("experimental right allocation inventory is not closed")
        device_text = " ".join(_strip_c_comments_and_literals(
            (experimental_root / "device.h").read_text()).replace("\\\n", " ").split())
        device_records = (
            "DEVICE_SUMMARY", "DEVICE_PROPERTY", "VIEW_RESOURCE", "PIO_DETAIL",
            "MMIO_DETAIL", "IRQ_DETAIL", "IRQ_DELIVERY", "PROFILE_HEADER",
            "PROFILE_RESOURCE_REQUEST", "PROPOSAL_SUMMARY", "PROPOSAL_GROUP_MEMBER",
            "PROPOSAL_RESOURCE", "PROPOSAL_PIO_DETAIL", "PROPOSAL_MMIO_DETAIL",
            "PROPOSAL_IRQ_DETAIL", "PROPOSAL_RISK", "PROPOSAL_INSTALL", "RECEIPT_STATUS",
        )
        for value, suffix in enumerate(device_records, 1):
            token = f"#define ZERO_EXPERIMENTAL_DEVICE_RECORD_{suffix} UINT16_C({value})"
            if token not in device_text:
                errors.append(f"Device record allocation changed: {suffix}")
        actual_device_records, duplicate_device_records = _numeric_symbol_map(
            device_text,
            r"#define (ZERO_EXPERIMENTAL_DEVICE_RECORD_[A-Z0-9_]+) UINT16_C\(([0-9]+)\)",
        )
        expected_device_records = {
            f"ZERO_EXPERIMENTAL_DEVICE_RECORD_{suffix}": value
            for value, suffix in enumerate(device_records, 1)
        }
        if actual_device_records != expected_device_records or duplicate_device_records:
            errors.append("Device record allocation inventory is not closed")
        for token in (
                "#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PLATFORM UINT32_C(1)",
                "#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI UINT32_C(2)",
                "#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PLATFORM_INSTANCE UINT32_C(1)",
                "#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_VENDOR_ID UINT32_C(1)",
                "#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_DEVICE_ID UINT32_C(2)",
                "#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_CLASS UINT32_C(3)",
                "#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_SUBCLASS UINT32_C(4)",
                "#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_PROG_IF UINT32_C(5)",
                "#define ZERO_EXPERIMENTAL_DEVICE_PLATFORM_INSTANCE_COM2 UINT32_C(2)",
                "#define ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_LOW UINT64_C(0x315452415547454c)",
                "#define ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_HIGH UINT64_C(0x454c42495441504d)",
                "#define ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_LOW UINT64_C(0x4147565348434f42)",
                "#define ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_HIGH UINT64_C(0x3144455453455451)"):
            if token not in device_text:
                errors.append(f"Device registered identity changed: {token.split()[1]}")
        expected_device_properties = {
            "ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PLATFORM": 1,
            "ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI": 2,
            "ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PLATFORM_INSTANCE": 1,
            "ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_VENDOR_ID": 1,
            "ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_DEVICE_ID": 2,
            "ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_CLASS": 3,
            "ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_SUBCLASS": 4,
            "ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_PROG_IF": 5,
            "ZERO_EXPERIMENTAL_DEVICE_PROPERTY_VALUE_U32": 1,
        }
        actual_device_properties, duplicate_device_properties = _numeric_symbol_map(
            device_text,
            r"#define (ZERO_EXPERIMENTAL_DEVICE_PROPERTY_[A-Z0-9_]+) UINT32_C\(([0-9]+)\)",
        )
        if actual_device_properties != expected_device_properties or duplicate_device_properties:
            errors.append("Device property allocation inventory is not closed")
        expected_device_classes = {
            "ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_LOW": 0x315452415547454C,
            "ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_HIGH": 0x454C42495441504D,
            "ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_LOW": 0x4147565348434F42,
            "ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_HIGH": 0x3144455453455451,
        }
        actual_device_classes, duplicate_device_classes = _numeric_symbol_map(
            device_text,
            r"#define (ZERO_EXPERIMENTAL_DEVICE_CLASS_[A-Z0-9_]+) UINT64_C\((0x[0-9a-fA-F]+)\)",
        )
        if actual_device_classes != expected_device_classes or duplicate_device_classes:
            errors.append("Device class identity inventory is not closed")
        device_declared_families = (
            ("ZERO_EXPERIMENTAL_DEVICE_RECORD_",
             set(expected_device_records) | {
                 "ZERO_EXPERIMENTAL_DEVICE_RECORD_HEADER_SIZE",
                 "ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL",
                 "ZERO_EXPERIMENTAL_DEVICE_RECORD_PRIVILEGED_DETAIL",
             }),
            ("ZERO_EXPERIMENTAL_DEVICE_PROPERTY_", set(expected_device_properties)),
            ("ZERO_EXPERIMENTAL_DEVICE_CLASS_", set(expected_device_classes)),
            ("ZERO_EXPERIMENTAL_DEVICE_PLATFORM_INSTANCE_", {
                "ZERO_EXPERIMENTAL_DEVICE_PLATFORM_INSTANCE_COM2",
            }),
        )
        for prefix, expected_symbols in device_declared_families:
            symbols, duplicates = _declared_c_symbols(
                (experimental_root / "device.h").read_text(), prefix)
            if symbols != expected_symbols or duplicates:
                errors.append(f"Device public symbol family is not closed: {prefix}")
        construction_text = " ".join(_strip_definitely_disabled_preprocessor_regions(
            _strip_c_comments_and_literals(
                (experimental_root / "construction.h").read_text()), "#").replace(
                    "\\\n", " ").split())
        for token in (
                "#define ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC 0x5a425354U",
                "#define ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE UINT64_C(1)"):
            if token not in construction_text:
                errors.append(f"Construction registered identity changed: {token.split()[1]}")
        abi = _strip_c_comments_and_literals((zero_root / "abi.h").read_text())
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
        service_contracts = {
            "spawn.h": "ZERO_EXPERIMENTAL_SPAWN_API_EPOCH 1U",
            "contract_identity.h": "ZERO_EXPERIMENTAL_CONTRACT_API_EPOCH 1U",
            "registry_api.h": "ZERO_EXPERIMENTAL_REGISTRY_API_EPOCH 1U",
            "registry_protocol.h": "ZERO_EXPERIMENTAL_REGISTRY_PROTOCOL_EPOCH 1U",
        }
        for name, token in service_contracts.items():
            header = service_root / name
            if not header.is_file() or token not in _strip_c_comments_and_literals(
                    header.read_text()):
                errors.append(f"experimental service header lacks {token}: {name}")
        contract_header_digests = {
			service_root / "spawn.h": "12f8410d7762cf9cca3d1eb609c6d7faca02ded9bdc4ee960b71b86d9dd232d9",
            experimental_root / "native_image.h": "2fb16b5c75fe2c6edf1f2bcf8e3ae3671c266be072e7532d358013f904003987",
            service_root / "registry_api.h": "3f4d5ea4d153cdf3d7d19567e89401cd7ac9e4684530b12f32332744f4e92f42",
            service_root / "registry_protocol.h": "d47790aaa412d1ad1aa9ed8c6bd61e39c865a0a2555182c29ee411a5130430fd",
            service_root / "registry.h": "31b4a6e410cc4dfa4f7785dc9a4f74374833be758baa0aea4636d4c716894554",
            service_root / "registry_runtime.h": "c70f01d62c404bde38c3377bdae1e4bcf980eba480ccc2e1e982185115430bcc",
            service_root / "registry_actor.h": "4d9c9b946565959a4ba41aacd7c07a57183f7367b806eaa407a8c6f2a8c0fdf4",
            service_root / "contract_identity.h": "40a02a3f7c6d43d8cee7b7c1adf0d3da548caf0ac9f917de78c7234506526c6a",
            service_root / "registry_worker.h": "6d84361e32fe3ab0f1d675ab25282407fd48807cff76122a7361a2168957b227",
            service_root / "registry_wire_codec.h": "4b1c35ecf6c0b8ce7c6547046ad0339fdcd663a4920d87e2bf3d7740ba63f6fd",
            experimental_root / "registry_wire.h": "1ee967be0db8b88cc968af86c14018793f74314722467b2b6ee81f6884392e57",
            service_root / "serial.h": "a4b1c2b31f2ac45e3897aef1d30d3824f8ddb4b22bc78d26693bbf112746f49b",
        }
        for header, expected_digest in contract_header_digests.items():
            actual_digest = hashlib.sha256(header.read_bytes()).hexdigest()
            if actual_digest != expected_digest:
                errors.append(f"registered contract header digest changed: {header.relative_to(root)}")
        codec_header = service_root / "registry_wire_codec.h"
        codec_active = _strip_definitely_disabled_preprocessor_regions(
            _strip_c_comments_and_literals(codec_header.read_text()), "#")
        expected_codec_functions = {
            "zero_experimental_registry_wire_v1_parse_publish_descriptor",
            "zero_experimental_registry_wire_v1_serialize_publish_descriptor",
            "zero_experimental_registry_wire_v1_parse_connect_descriptor",
            "zero_experimental_registry_wire_v1_serialize_connect_descriptor",
            "zero_experimental_registry_wire_v1_parse_watch_descriptor",
            "zero_experimental_registry_wire_v1_serialize_watch_descriptor",
            "zero_experimental_registry_wire_v1_parse_rescan_descriptor",
            "zero_experimental_registry_wire_v1_serialize_rescan_descriptor",
            "zero_experimental_registry_wire_v1_serialize_watch_event",
            "zero_experimental_registry_wire_v1_dispatch_prepare",
            "zero_experimental_registry_wire_v1_dispatch_commit",
            "zero_experimental_registry_wire_v1_dispatch_abort",
        }
        codec_functions = set(re.findall(
            r"\b(zero_experimental_registry_wire_v1_[a-z0-9_]+)\s*\(", codec_active))
        if codec_functions != expected_codec_functions:
            errors.append("Registry Wire codec public function inventory is not closed")
        wire = experimental_root / "registry_wire.h"
        wire_text = wire.read_text()
        wire_active_text = _strip_c_comments_and_literals(wire_text)
        for token in ("ZERO_EXPERIMENTAL_REGISTRY_WIRE_FORMAT_VERSION 1U", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_MAGIC", "zero_experimental_registry_wire_v1_message_header_t", "zero_experimental_registry_wire_v1_status_t"):
            if token not in wire_active_text:
                errors.append(f"Registry wire header lacks {token}")
        if "ZERO_EXPERIMENTAL_REGISTRY_ABI_EPOCH" in wire_active_text or any(
                "ZERO_EXPERIMENTAL_REGISTRY_ABI_EPOCH" in _strip_c_comments_and_literals(
                    header.read_text())
                for header in service_root.glob("*.h")):
            errors.append("Registry retains ambiguous aggregate ABI epoch")
        identity_owners = {
            "SYSCALL_ABI_VERSION": zero_root / "abi.h",
            "ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH": experimental_root / "device.h",
            "ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH": experimental_root / "construction.h",
            "ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH": experimental_root / "wait.h",
            "ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_VERSION": experimental_root / "wait.h",
            "ZERO_EXPERIMENTAL_MEMORY_SLICE_ABI_EPOCH": experimental_root / "memory_slice.h",
            "ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH": experimental_root / "endpoint.h",
            "ZERO_EXPERIMENTAL_CALL_ABI_EPOCH": experimental_root / "call.h",
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_ABI_EPOCH": experimental_root / "native_image.h",
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_VERSION": experimental_root / "native_image.h",
            "ZERO_EXPERIMENTAL_SPAWN_API_EPOCH": service_root / "spawn.h",
            "ZERO_EXPERIMENTAL_REGISTRY_API_EPOCH": service_root / "registry_api.h",
            "ZERO_EXPERIMENTAL_REGISTRY_PROTOCOL_EPOCH": service_root / "registry_protocol.h",
            "ZERO_EXPERIMENTAL_REGISTRY_WIRE_FORMAT_VERSION": wire,
            "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROTOCOL_VERSION": wire,
            "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_VERSION": wire,
            "ZERO_EXPERIMENTAL_REGISTRY_CHILD_BOOTSTRAP_VERSION": service_root / "registry_actor.h",
            "ZERO_EXPERIMENTAL_SERIAL_TX_V1_VERSION": service_root / "serial.h",
        }
        identity_sources = sorted({
            source
            for header_root in (
                include_root, root / "src", root / "user", regression_root,
                root / "regression/src", root / "regression/user",
                root / "unittests", root / "hosttests")
            if header_root.is_dir()
            for source in header_root.rglob("*")
            if source.is_file() and source.suffix in {".h", ".c", ".S", ".s"}
        })
        identity_nasm_sources = sorted({
            source
            for source_root in (root / "src", root / "user", root / "regression/src",
                                root / "regression/user", root / "unittests",
                                root / "hosttests")
            if source_root.is_dir()
            for source in source_root.rglob("*")
            if source.is_file() and source.suffix in {".asm", ".nasm"}
        })
        identity_source_texts = {source: source.read_text() for source in identity_sources}
        identity_nasm_texts = {source: source.read_text() for source in identity_nasm_sources}
        all_symbol_owner_map = _symbol_owner_map(
            identity_source_texts, identity_nasm_texts, "")

        def owners_with_prefix(prefix: str) -> dict[str, list[Path]]:
            return {
                symbol: owners for symbol, owners in all_symbol_owner_map.items()
                if symbol.startswith(prefix)
            }

        experimental_owner_map = owners_with_prefix("ZERO_EXPERIMENTAL_")
        expected_device_owners = {
            symbol: [experimental_root / "device.h"] for symbol in (
                set(expected_device_records) | set(expected_device_properties)
                | set(expected_device_classes) | {
                    "ZERO_EXPERIMENTAL_DEVICE_PLATFORM_INSTANCE_COM2",
                    "ZERO_EXPERIMENTAL_DEVICE_RECORD_HEADER_SIZE",
                    "ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL",
                    "ZERO_EXPERIMENTAL_DEVICE_RECORD_PRIVILEGED_DETAIL",
                })
        }
        if any(experimental_owner_map.get(symbol) != owners
               for symbol, owners in expected_device_owners.items()):
            errors.append("Device registered symbols lack unique global owners")
        for prefix, expected_symbols in device_declared_families:
            actual_owners = {
                symbol: owners for symbol, owners in experimental_owner_map.items()
                if symbol.startswith(prefix)
            }
            expected_owners = {
                symbol: [experimental_root / "device.h"] for symbol in expected_symbols
            }
            if actual_owners != expected_owners:
                errors.append(f"Device global symbol family is not closed: {prefix}")
        syscall_owner_map = {
            symbol: owners for symbol, owners in experimental_owner_map.items()
            if "_SYSCALL_" in symbol
        }
        expected_syscall_owners = {
            f"ZERO_EXPERIMENTAL_{header.stem.upper()}_SYSCALL_{suffix}": [header]
            for header, (_, suffixes) in expected_syscall_groups.items()
            for suffix in suffixes
        }
        if syscall_owner_map != expected_syscall_owners:
            errors.append("experimental syscall symbols lack unique global owners")
        expected_right_owners = {
            symbol: [header] for header, rights in expected_rights.items() for symbol in rights
        }
        expected_right_masks = {
            experimental_root / "wait.h": {"ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_MASK"},
            experimental_root / "memory_slice.h": {"ZERO_EXPERIMENTAL_MEMORY_SLICE_RIGHT_MASK"},
            experimental_root / "endpoint.h": {"ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_MASK"},
            experimental_root / "device.h": {
                "ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_MASK",
                "ZERO_EXPERIMENTAL_DEVICE_MMIO_MAPPING_RIGHT_MASK",
                "ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK",
                "ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_MASK",
                "ZERO_EXPERIMENTAL_DEVICE_SCAN_RIGHT_MASK",
                "ZERO_EXPERIMENTAL_DEVICE_VIEW_RIGHT_MASK",
                "ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_MASK",
                "ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_MASK",
            },
            experimental_root / "construction.h": {
                "ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MASK",
                "ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_MASK",
                "ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_MASK",
            },
            experimental_root / "call.h": {
                "ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_MASK",
                "ZERO_EXPERIMENTAL_CALL_REPLY_RIGHT_MASK",
            },
        }
        expected_all_right_owners = expected_right_owners | {
            symbol: [header] for header, symbols in expected_right_masks.items()
            for symbol in symbols
        }
        actual_right_symbols = {
            symbol: owners for symbol, owners in experimental_owner_map.items()
            if "_RIGHT_" in symbol
        }
        if actual_right_symbols != expected_all_right_owners:
            errors.append("experimental right symbols lack unique global owners")
        for token, owner in identity_owners.items():
            token_owners = all_symbol_owner_map.get(token, [])
            if token_owners != [owner]:
                errors.append(f"Registry contract identity lacks unique owner: {token}")
        registry_sources = [root / "src/service/registry/registry_wire.c", root / "src/service/registry/registry_worker.c", root / "user/service/registry_actor.c"]
        registry_source_texts = {
            source: _strip_c_comments_and_literals(source.read_text())
            for source in registry_sources
        }
        if any("(zero_experimental_registry_wire_v1_status_t)" in text
               for text in registry_source_texts.values()):
            errors.append("Registry status mapping uses a numeric cast")
        if ".type = event.type" in registry_source_texts[root / "src/service/registry/registry_worker.c"]:
            errors.append("Registry event mapping relies on numeric identity")
        if "REGISTRY_EVENT_" in registry_source_texts[root / "src/service/registry/registry_wire.c"]:
            errors.append("Registry Wire codec depends on protocol event values")
        status_pairs = (
            ("REGISTRY_OK", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK"),
            ("REGISTRY_INVALID_ARGUMENT", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT"),
            ("REGISTRY_NOT_AUTHORIZED", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_AUTHORIZED"),
            ("REGISTRY_NOT_FOUND", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_FOUND"),
            ("REGISTRY_ALREADY_EXISTS", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_ALREADY_EXISTS"),
            ("REGISTRY_NOT_SUPPORTED", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_SUPPORTED"),
            ("REGISTRY_RESOURCE_EXHAUSTED", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED"),
            ("REGISTRY_STALE_GENERATION", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_STALE_GENERATION"),
            ("REGISTRY_PROVIDER_DEAD", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROVIDER_DEAD"),
            ("REGISTRY_OVERFLOW_REQUIRED", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OVERFLOW_REQUIRED"),
            ("REGISTRY_INTERNAL_ERROR", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR"),
        )
        for source in (root / "src/service/registry/registry_wire.c", root / "user/service/registry_actor.c"):
            text = _strip_c_comments_and_literals(source.read_text())
            for protocol, wire_status in status_pairs:
                if f"case {protocol}: return {wire_status};" not in text:
                    errors.append(f"Registry status mapping is incomplete: {source.relative_to(root)} {protocol}")
        worker_text = _strip_c_comments_and_literals(
            (root / "src/service/registry/registry_worker.c").read_text())
        for protocol, wire_event in (
                ("REGISTRY_EVENT_ADDED", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_ADDED"),
                ("REGISTRY_EVENT_REMOVED", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_REMOVED"),
                ("REGISTRY_EVENT_OVERFLOW", "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_OVERFLOW")):
            if f"case {protocol}: return {wire_event};" not in worker_text:
                errors.append(f"Registry event mapping is incomplete: {protocol}")
        spawn_text = (service_root / "spawn.h").read_text()
        spawn_aliases = (
                ("SPAWN_OBJECT_MEMORY", "ZERO_ABI_OBJECT_MEMORY_OBJECT"),
                ("SPAWN_OBJECT_PROCESS", "ZERO_ABI_OBJECT_PROCESS"),
                ("SPAWN_OBJECT_THREAD", "ZERO_ABI_OBJECT_THREAD"),
                ("SPAWN_OBJECT_MEMORY_SLICE", "ZERO_ABI_OBJECT_MEMORY_SLICE"),
                ("SPAWN_OBJECT_ENDPOINT", "ZERO_ABI_OBJECT_ENDPOINT"),
                ("SPAWN_OBJECT_WAIT_TOKEN", "ZERO_ABI_OBJECT_WAIT_TOKEN"),
                ("SPAWN_OBJECT_RESOURCE_DOMAIN", "ZERO_ABI_OBJECT_RESOURCE_DOMAIN"))
        spawn_active_text = _strip_c_comments_and_literals(spawn_text)
        for alias, owner in spawn_aliases:
            if f"#define {alias} {owner}" not in spawn_active_text:
                errors.append(f"Spawn object alias lacks ABI owner: {alias}")
        registered_values = {
            service_root / "spawn.h": {
                "SPAWN_OK": 0, "SPAWN_INVALID_ARGUMENT": 1, "SPAWN_NOT_SUPPORTED": 2,
                "SPAWN_MOVE_REJECTED": 3, "SPAWN_BACKEND_ERROR": 4,
                "SPAWN_ROLLBACK_ERROR": 5, "SPAWN_POST_START_ERROR": 6,
                "SPAWN_BAD_STATE": 7, "SPAWN_IN_PROGRESS": 8,
                "SPAWN_STAGE_NONE": 0, "SPAWN_STAGE_PROCESS": 1,
                "SPAWN_STAGE_SEGMENT": 2, "SPAWN_STAGE_STACK": 3,
                "SPAWN_STAGE_BOOTSTRAP": 4, "SPAWN_STAGE_THREAD": 5,
                "SPAWN_STAGE_START": 6, "SPAWN_STAGE_POST_START": 7,
                "SPAWN_RESOURCE_PROCESS": 1, "SPAWN_RESOURCE_SEGMENT": 2,
                "SPAWN_RESOURCE_STACK": 3, "SPAWN_RESOURCE_BOOTSTRAP": 4,
                "SPAWN_RESOURCE_THREAD": 5, "SPAWN_RESOURCE_CAP_BRANCH": 6,
                "SPAWN_CAP_DERIVE": 1, "SPAWN_CAP_MOVE": 2,
                "SPAWN_CAP_SOURCE_HANDLE": 0, "SPAWN_CAP_SOURCE_PROCESS_SELF": 1,
                "SPAWN_CAP_SOURCE_THREAD_SELF": 2,
                "SPAWN_OPERATION_COMPLETE": 0, "SPAWN_OPERATION_PENDING": 1,
                "SPAWN_TRANSACTION_UNINITIALIZED": 0,
                "SPAWN_TRANSACTION_PROCESS_CREATE": 1,
                "SPAWN_TRANSACTION_SEGMENT_CREATE": 2,
                "SPAWN_TRANSACTION_STACK_CREATE": 3,
                "SPAWN_TRANSACTION_BOOTSTRAP_CREATE": 4,
                "SPAWN_TRANSACTION_THREAD_CREATE": 5,
                "SPAWN_TRANSACTION_PROCESS_INSPECT": 6,
                "SPAWN_TRANSACTION_PREPARE_START": 7,
                "SPAWN_TRANSACTION_CAP_PREPARE": 8,
                "SPAWN_TRANSACTION_CAP_PATCH": 9,
                "SPAWN_TRANSACTION_BOOTSTRAP_FINALIZE": 10,
                "SPAWN_TRANSACTION_THREAD_START": 11,
                "SPAWN_TRANSACTION_PREPARE_COMMIT": 12,
                "SPAWN_TRANSACTION_LOCAL_CLEANUP": 13,
                "SPAWN_TRANSACTION_ROLLBACK_PREPARE_ABORT": 14,
                "SPAWN_TRANSACTION_ROLLBACK_LOCAL_CLEANUP": 15,
                "SPAWN_TRANSACTION_ROLLBACK_TERMINATE": 16,
                "SPAWN_TRANSACTION_ROLLBACK_WAIT": 17,
                "SPAWN_TRANSACTION_ROLLBACK_PROCESS_CLOSE": 18,
                "SPAWN_TRANSACTION_COMPLETE": 19, "SPAWN_TRANSACTION_FAILED": 20,
            },
            service_root / "registry.h": {
                "REGISTRY_OK": 0, "REGISTRY_INVALID_ARGUMENT": 1,
                "REGISTRY_NOT_AUTHORIZED": 2, "REGISTRY_NOT_FOUND": 3,
                "REGISTRY_ALREADY_EXISTS": 4, "REGISTRY_NOT_SUPPORTED": 5,
                "REGISTRY_RESOURCE_EXHAUSTED": 6, "REGISTRY_STALE_GENERATION": 7,
                "REGISTRY_PROVIDER_DEAD": 8, "REGISTRY_OVERFLOW_REQUIRED": 9,
                "REGISTRY_INTERNAL_ERROR": 10, "REGISTRY_PUBLICATION_FREE": 0,
                "REGISTRY_PUBLICATION_PREPARED": 1, "REGISTRY_PUBLICATION_LIVE": 2,
                "REGISTRY_PUBLICATION_REMOVING": 3, "REGISTRY_EVENT_ADDED": 1,
                "REGISTRY_EVENT_REMOVED": 2, "REGISTRY_EVENT_OVERFLOW": 3,
            },
            service_root / "registry_actor.h": {
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_BOOTSTRAP_MAGIC": 0x5a524342,
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_BOOTSTRAP_VERSION": 1,
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER": 1,
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_CLIENT": 2,
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER_RESTART": 3,
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_CLIENT_NEW": 4,
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_CLIENT": 5,
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_STALE_CLIENT": 6,
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_CLIENT_SECOND": 7,
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_MALFORMED": 8,
            },
            wire: {
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_FORMAT_VERSION": 1,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX": 96,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX": 8,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_KEY_MAX": 24,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_VALUE_MAX": 32,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX": 256,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_MAX": 4096,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_MAGIC": 0x5a524547,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROTOCOL_VERSION": 1,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_VERSION": 1,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_SNAPSHOT_RECORD_STRIDE": 192,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX": 5632,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH": 1,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH_REPLY": 2,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_UNPUBLISH": 3,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_UNPUBLISH_REPLY": 4,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT": 5,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT_REPLY": 6,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_CREATE": 7,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_REPLY": 8,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_EVENT": 9,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESCAN": 10,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESCAN_REPLY": 11,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK": 0,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT": 1,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_AUTHORIZED": 2,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_FOUND": 3,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_ALREADY_EXISTS": 4,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_SUPPORTED": 5,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED": 6,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_STALE_GENERATION": 7,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROVIDER_DEAD": 8,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OVERFLOW_REQUIRED": 9,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR": 10,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_ADDED": 1,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_REMOVED": 2,
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_OVERFLOW": 3,
            },
        }
        for header, values in registered_values.items():
            text = header.read_text()
            actual_values, duplicate_values = _numeric_symbol_map(
                text,
                r"(?m)^\s*(?:#define\s+)?([A-Z][A-Z0-9_]+)\s*(?:=\s*|\s+)"
                r"(0x[0-9a-fA-F]+|[0-9]+)U?\s*,?\s*$",
            )
            if header == service_root / "spawn.h":
                actual_values = {
                    symbol: value for symbol, value in actual_values.items()
                    if symbol.startswith("SPAWN_") and not symbol.startswith("SPAWN_MAX_")
                }
            elif header == service_root / "registry.h":
                excluded_registry_prefixes = (
                    "REGISTRY_MAX_", "REGISTRY_DISPATCH_", "REGISTRY_PROPERTY_",
                )
                excluded_registry_symbols = {
                    "REGISTRY_WATCH_QUEUE_DEPTH", "REGISTRY_RESCAN_PAGE", "REGISTRY_NAME_MAX",
                }
                actual_values = {
                    symbol: value for symbol, value in actual_values.items()
                    if symbol.startswith("REGISTRY_")
                    and not symbol.startswith(excluded_registry_prefixes)
                    and symbol not in excluded_registry_symbols
                }
            elif header == service_root / "registry_actor.h":
                actual_values = {
                    symbol: value for symbol, value in actual_values.items()
                    if symbol.startswith("ZERO_EXPERIMENTAL_REGISTRY_CHILD_")
                }
            elif header == wire:
                actual_values = {
                    symbol: value for symbol, value in actual_values.items()
                    if symbol.startswith("ZERO_EXPERIMENTAL_REGISTRY_WIRE_")
                }
            duplicate_values.intersection_update(actual_values)
            if duplicate_values:
                errors.append(f"registered value family has duplicate symbols: {header.relative_to(root)}")
            if actual_values != values:
                errors.append(f"registered value inventory is not closed: {header.relative_to(root)}")
        expected_declared_families = {
            service_root / "spawn.h": (
                "SPAWN_",
                set(registered_values[service_root / "spawn.h"])
                | {alias for alias, _ in spawn_aliases}
                | {"SPAWN_MAX_CAP_INSTALLS", "SPAWN_LEDGER_CAPACITY"},
            ),
            service_root / "registry.h": (
                "REGISTRY_",
                set(registered_values[service_root / "registry.h"])
                | {
                    "REGISTRY_MAX_ENROLLMENTS", "REGISTRY_MAX_PUBLICATIONS",
                    "REGISTRY_MAX_WATCHES", "REGISTRY_WATCH_QUEUE_DEPTH",
                    "REGISTRY_MAX_CURSORS", "REGISTRY_RESCAN_PAGE", "REGISTRY_NAME_MAX",
                    "REGISTRY_PROPERTY_MAX", "REGISTRY_PROPERTY_KEY_MAX",
                    "REGISTRY_PROPERTY_VALUE_MAX", "REGISTRY_DISPATCH_NONE",
                    "REGISTRY_DISPATCH_COMMIT_AFTER_REPLY", "REGISTRY_DISPATCH_ROLLBACK",
                },
            ),
            service_root / "registry_actor.h": (
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_",
                set(registered_values[service_root / "registry_actor.h"]),
            ),
            wire: (
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_",
                set(registered_values[wire])
                | {"ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_INCLUDE_EXISTING"},
            ),
        }
        registry_worker = service_root / "registry_worker.h"
        expected_registry_worker_values = {
            "REGISTRY_WORKER_OK": 0, "REGISTRY_WORKER_AGAIN": 1,
            "REGISTRY_WORKER_CLOSED": 2, "REGISTRY_WORKER_FAILED": 3,
        }
        registry_worker_values, duplicate_registry_worker_values = _numeric_symbol_map(
            registry_worker.read_text(), r"(REGISTRY_WORKER_[A-Z0-9_]+)\s*=\s*([0-9]+)")
        registry_worker_symbols, duplicate_registry_worker_symbols = _declared_c_symbols(
            registry_worker.read_text(), "REGISTRY_WORKER_")
        if (registry_worker_values != expected_registry_worker_values
                or duplicate_registry_worker_values
                or registry_worker_symbols != set(expected_registry_worker_values)
                or duplicate_registry_worker_symbols):
            errors.append("Registry Worker internal symbol family is not closed")
        expected_registry_worker_layouts = {
            "registry_worker_backend_t": (
                "int (*endpoint_send)(void *context, uint64_t endpoint_handle, const void *inline_bytes, uint32_t inline_size)",
                "int (*capability_close)(void *context, uint64_t target_install_capability, uint64_t handle)",
                "int (*capability_branch_prepare)(void *context, uint64_t source_handle, uint64_t target_install_capability, uint64_t rights, uint32_t flags, uint64_t *out_branch, uint64_t *out_target_handle)",
                "int (*capability_branch_commit)(void *context, uint64_t branch)",
                "int (*capability_branch_rollback)(void *context, uint64_t branch)",
                "int (*result_slice_create)(void *context, const void *bytes, size_t size, uint64_t *out_source_handle)",
                "int (*result_slice_seal)(void *context, uint64_t source_handle)",
                "int (*result_slice_install_prepare)(void *context, uint64_t source_handle, uint64_t target_install_capability, uint64_t *out_branch, uint64_t *out_target_handle)",
            ),
            "registry_worker_rescan_result_t": (
                "uint64_t client_handle", "uint64_t snapshot_sequence",
                "uint64_t next_cursor", "uint64_t epoch", "uint32_t record_count",
                "uint32_t wire_size",
            ),
            "registry_worker_rescan_tx_t": (
                "registry_rescan_tx_t cursor", "uint64_t capability_branch",
                "uint64_t source_handle",
                "registry_status_t cleanup_status", "bool cursor_committed",
                "bool rollback_pending", "bool active",
            ),
        }
        registry_worker_layouts, duplicate_registry_worker_layouts = _c_struct_layout_map(
            registry_worker.read_text(), "registry_worker_")
        if (registry_worker_layouts != expected_registry_worker_layouts
                or duplicate_registry_worker_layouts):
            errors.append("Registry Worker public layout inventory is not closed")
        for header, (prefix, expected_symbols) in expected_declared_families.items():
            declared_symbols, duplicate_symbols = _declared_c_symbols(header.read_text(), prefix)
            if declared_symbols != expected_symbols or duplicate_symbols:
                errors.append(f"registered symbol family is not closed: {header.relative_to(root)}")
            owner_map = owners_with_prefix(prefix)
            global_expected_symbols = expected_symbols
            if prefix == "REGISTRY_":
                global_expected_symbols = (
                    expected_symbols | set(expected_registry_worker_values) | {"REGISTRY_PRIVATE"})
            if set(owner_map) != global_expected_symbols or any(
                    len(owners) != 1 for owners in owner_map.values()):
                errors.append(f"registered global symbol family is not closed: {prefix}")
            for symbol in expected_symbols:
                if owner_map.get(symbol) != [header]:
                    errors.append(f"registered symbol lacks one owner: {symbol}")
            if prefix == "REGISTRY_" and any(
                    owner_map.get(symbol) != [registry_worker]
                    for symbol in expected_registry_worker_values):
                errors.append("Registry Worker internal symbols lack designated owners")
            if prefix == "REGISTRY_" and owner_map.get("REGISTRY_PRIVATE") != [
                    root / "src/service/registry/registry_internal.h"]:
                errors.append("Registry private helper marker lacks designated owner")
        wire_bits, duplicate_wire_bits = _numeric_symbol_map(
            wire_text,
            r"(?m)^\s*#define\s+(ZERO_EXPERIMENTAL_REGISTRY_WIRE_[A-Z0-9_]+)\s+ZERO_BIT64\(([0-9]+)\)\s*$",
        )
        expected_wire_bits = {"ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_INCLUDE_EXISTING": 0}
        if wire_bits != expected_wire_bits or duplicate_wire_bits:
            errors.append("Registry Wire bit allocation inventory is not closed")
        expected_registry_wire_layouts = {
            "zero_experimental_registry_wire_v1_message_header_t": (
                "uint32_t magic", "uint16_t version", "uint16_t opcode", "uint32_t size",
                "uint32_t flags", "uint64_t request_id", "uint64_t descriptor_handle",
            ),
            "zero_experimental_registry_wire_v1_descriptor_header_t": (
                "uint32_t size", "uint16_t version", "uint16_t flags", "uint64_t reserved0",
            ),
            "zero_experimental_registry_wire_v1_property_record_t": (
                "uint8_t key_length", "uint8_t value_length", "uint16_t flags",
                "uint8_t key[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_KEY_MAX]",
                "uint8_t value[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_VALUE_MAX]",
                "uint32_t reserved",
            ),
            "zero_experimental_registry_wire_v1_publish_descriptor_t": (
                "zero_experimental_registry_wire_v1_descriptor_header_t header",
                "uint8_t name_length", "uint8_t property_count", "uint16_t major",
                "uint16_t minor", "uint16_t reserved1", "uint8_t interface_id[16]",
                "uint8_t name[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX]",
                "uint32_t listener_queue_depth", "uint32_t maximum_inline_bytes",
                "uint32_t maximum_queued_inline_bytes", "uint32_t reserved2",
                "uint64_t provider_nonce", "uint64_t expected_previous_generation",
                "uint32_t properties_offset", "uint32_t reserved3", "uint64_t reserved4[2]",
            ),
            "zero_experimental_registry_wire_v1_connect_descriptor_t": (
                "zero_experimental_registry_wire_v1_descriptor_header_t header",
                "uint8_t name_length", "uint8_t property_count", "uint16_t major",
                "uint16_t minimum_minor", "uint16_t reserved1", "uint8_t interface_id[16]",
                "uint8_t name[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX]",
                "uint64_t requested_endpoint_rights", "uint32_t requested_capability_flags",
                "uint32_t reserved2", "uint64_t minimum_generation", "uint64_t reserved3",
                "uint32_t properties_offset", "uint32_t reserved4", "uint64_t reserved5[2]",
            ),
            "zero_experimental_registry_wire_v1_watch_descriptor_t": (
                "zero_experimental_registry_wire_v1_descriptor_header_t header",
                "uint8_t prefix_length", "uint8_t interface_present", "uint16_t reserved1",
                "uint8_t interface_id[16]",
                "uint8_t prefix[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX]",
                "uint32_t watch_flags", "uint8_t reserved2[24]",
            ),
            "zero_experimental_registry_wire_v1_rescan_descriptor_t": (
                "zero_experimental_registry_wire_v1_descriptor_header_t header",
                "uint64_t watch_identity", "uint64_t snapshot_cursor",
                "uint64_t expected_registry_epoch", "uint64_t reserved1",
            ),
            "zero_experimental_registry_wire_v1_unpublish_request_t": (
                "zero_experimental_registry_wire_v1_message_header_t header",
                "uint8_t name_length", "uint8_t reserved0[7]", "uint8_t interface_id[16]",
                "uint8_t name[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX]",
                "uint64_t generation",
            ),
            "zero_experimental_registry_wire_v1_event_t": (
                "uint8_t name_length", "uint8_t interface_id[16]",
                "char name[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX]",
                "uint64_t generation", "uint64_t sequence", "uint16_t type",
                "uint16_t remove_reason", "uint16_t major", "uint16_t minor",
            ),
        }
        registry_wire_layouts, duplicate_registry_wire_layouts = _c_struct_layout_map(
            wire_text, "zero_experimental_registry_wire_v1_")
        wire_type_prefix = "zero_experimental_registry_wire_v1_"
        registry_wire_structs, registry_wire_forward_aliases = _c_struct_declarations(
            wire_text, wire_type_prefix)
        expected_registry_wire_structs = {
            (alias.removesuffix("_t"), alias) for alias in expected_registry_wire_layouts
        }
        registry_wire_struct_tags = _c_struct_tag_occurrences(wire_text, wire_type_prefix)
        expected_registry_wire_struct_tags = {
            alias.removesuffix("_t") for alias in expected_registry_wire_layouts
        }
        registry_wire_typedef_aliases = _c_typedef_alias_occurrences(
            wire_text, wire_type_prefix)
        expected_registry_wire_typedef_aliases = set(expected_registry_wire_layouts) | {
            "zero_experimental_registry_wire_v1_opcode_t",
            "zero_experimental_registry_wire_v1_status_t",
            "zero_experimental_registry_wire_v1_event_type_t",
        }
        if (registry_wire_layouts != expected_registry_wire_layouts
                or duplicate_registry_wire_layouts
                or registry_wire_structs != expected_registry_wire_structs
                or registry_wire_forward_aliases
                or set(registry_wire_struct_tags) != expected_registry_wire_struct_tags
                or len(registry_wire_struct_tags) != len(expected_registry_wire_struct_tags)
                or set(registry_wire_typedef_aliases) != expected_registry_wire_typedef_aliases
                or len(registry_wire_typedef_aliases) != len(expected_registry_wire_typedef_aliases)):
            errors.append("Registry Wire public layout inventory is not closed")
        exact_contract_tokens = {
            service_root / "spawn.h": (
                "SPAWN_OPERATION_COMPLETE = 0", "SPAWN_OPERATION_PENDING = 1",
                "SPAWN_STAGE_NONE = 0", "SPAWN_STAGE_POST_START = 7",
                "SPAWN_RESOURCE_PROCESS = 1", "SPAWN_RESOURCE_CAP_BRANCH = 6",
                "SPAWN_CAP_DERIVE = 1", "SPAWN_CAP_MOVE = 2",
                "SPAWN_CAP_SOURCE_HANDLE = 0", "SPAWN_CAP_SOURCE_THREAD_SELF = 2",
                "SPAWN_TRANSACTION_UNINITIALIZED = 0", "SPAWN_TRANSACTION_FAILED = 20",
            ),
            service_root / "registry_actor.h": (
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_BOOTSTRAP_MAGIC 0x5a524342U",
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_BOOTSTRAP_VERSION 1U",
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER 1U",
                "ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_MALFORMED 8U",
            ),
            wire: (
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_FORMAT_VERSION 1U",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_MAGIC 0x5a524547U",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROTOCOL_VERSION 1U",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_VERSION 1U",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH = 1",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESCAN_REPLY = 11",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK = 0",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR = 10",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_ADDED = 1",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_OVERFLOW = 3",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_INCLUDE_EXISTING ZERO_BIT64(0)",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX 96U",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX 8U",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_KEY_MAX 24U",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_VALUE_MAX 32U",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX 256U",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_MAX 4096U",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_SNAPSHOT_RECORD_STRIDE 192U",
                "ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX 5632U",
            ),
        }
        for header, tokens in exact_contract_tokens.items():
            text = _strip_c_comments_and_literals(header.read_text())
            for token in tokens:
                if token not in text:
                    errors.append(f"registered contract token changed: {header.relative_to(root)} {token}")
        abi_text = (include_root / "zero/abi.h").read_text()
        abi_active_text = _strip_c_comments_and_literals(abi_text)
        actual_object_symbols, duplicate_object_symbols = _numeric_symbol_map(
            abi_text, r"#define\s+(ZERO_ABI_OBJECT_[A-Z0-9_]+)\s+([0-9]+)U")
        if duplicate_object_symbols:
            errors.append("public object allocation inventory has duplicate symbols")
        object_values = list(actual_object_symbols.values())
        if any(8 <= value <= 14 for value in object_values):
            errors.append("currently unused object allocation 8..14 was reused")
        expected_objects = {1, 2, 3, 4, 5, 6, 7, *range(15, 29)}
        if set(object_values) != expected_objects:
            errors.append("public object allocation set changed")
        expected_object_symbols = {
            symbol: value for symbol, value in {
                "ZERO_ABI_OBJECT_MEMORY_OBJECT": 1, "ZERO_ABI_OBJECT_PROCESS": 2,
                "ZERO_ABI_OBJECT_THREAD": 3, "ZERO_ABI_OBJECT_MEMORY_SLICE": 4,
                "ZERO_ABI_OBJECT_ENDPOINT": 5, "ZERO_ABI_OBJECT_WAIT_TOKEN": 6,
                "ZERO_ABI_OBJECT_RESOURCE_DOMAIN": 7,
                "ZERO_ABI_OBJECT_DEVICE_DISCOVERY_CATALOG": 15,
                "ZERO_ABI_OBJECT_DEVICE_DISCOVERY_SCAN": 16,
                "ZERO_ABI_OBJECT_DEVICE_DISCOVERY_VIEW": 17,
                "ZERO_ABI_OBJECT_DEVICE_CLAIM_PROPOSAL": 18,
                "ZERO_ABI_OBJECT_DEVICE_CLAIM_RECEIPT": 19,
                "ZERO_ABI_OBJECT_DEVICE_CLAIM_CONTROL": 20,
                "ZERO_ABI_OBJECT_DEVICE_RESOURCE_BUNDLE": 21,
                "ZERO_ABI_OBJECT_DEVICE_PIO_RESOURCE": 22,
                "ZERO_ABI_OBJECT_DEVICE_CLAIM_MMIO_RESOURCE": 23,
                "ZERO_ABI_OBJECT_DEVICE_CLAIM_MMIO_MAPPING": 24,
                "ZERO_ABI_OBJECT_DEVICE_CLAIM_IRQ_RESOURCE": 25,
                "ZERO_ABI_OBJECT_DEVICE_CLAIM_PIO_RESOURCE": 26,
                "ZERO_ABI_OBJECT_WAITSET": 27,
                "ZERO_ABI_OBJECT_CALL_COMPLETION": 28,
            }.items()
        }
        if actual_object_symbols != expected_object_symbols:
            errors.append("public object allocation inventory is not closed")
        syscall_block = abi_active_text.split("enum syscall_number {", 1)[1].split("};", 1)[0]
        syscall_values = {int(value) for value in re.findall(r"SYSCALL_[A-Z0-9_]+\s*=\s*([0-9]+)", syscall_block)}
        syscall_tombstones = {*range(9, 15), *range(20, 38), 39}
        if syscall_values & syscall_tombstones:
            errors.append("reserved syscall tombstone was reused")
        expected_low_core_syscalls = {
            "SYSCALL_DEBUG_WRITE": 0, "SYSCALL_THREAD_YIELD": 1,
            "SYSCALL_THREAD_EXIT": 2, "SYSCALL_PROCESS_EXIT": 3,
            "SYSCALL_CAP_CLOSE": 4, "SYSCALL_CAP_DUPLICATE": 5,
            "SYSCALL_CAP_REVOKE": 6, "SYSCALL_MEMORY_CREATE": 7,
            "SYSCALL_MEMORY_MAP": 8, "SYSCALL_MEMORY_UNMAP": 15,
            "SYSCALL_MEMORY_PROTECT": 16, "SYSCALL_MEMORY_SEAL": 17,
            "SYSCALL_CAP_DERIVE": 18, "SYSCALL_CAP_MOVE": 19,
            "SYSCALL_CLOCK_MONOTONIC": 38,
        }
        actual_low_core_syscalls, duplicate_syscalls = _numeric_symbol_map(
            syscall_block, r"(SYSCALL_[A-Z0-9_]+)\s*=\s*([0-9]+)")
        if duplicate_syscalls:
            errors.append("low-core syscall allocation inventory has duplicate symbols")
        if actual_low_core_syscalls != expected_low_core_syscalls:
            errors.append("low-core syscall allocation inventory is not closed")
        expected_syscall_metadata = {
            "SYSCALL_ABI_VERSION": 1,
            "SYSCALL_DESCRIPTOR_MAX_SIZE": 4096,
        }
        actual_syscall_metadata, duplicate_syscall_metadata = _numeric_symbol_map(
            abi_text, r"#define\s+(SYSCALL_(?:ABI_VERSION|DESCRIPTOR_MAX_SIZE))\s+([0-9]+)U")
        if duplicate_syscall_metadata:
            errors.append("low-core syscall metadata inventory has duplicate symbols")
        if actual_syscall_metadata != expected_syscall_metadata:
            errors.append("low-core syscall metadata inventory is not closed")
        errno_block = abi_active_text.split("enum syscall_error_number {", 1)[1].split("};", 1)[0]
        expected_syscall_errors = {
            "SYSCALL_EPERM": 1, "SYSCALL_ENOENT": 2, "SYSCALL_ESRCH": 3,
            "SYSCALL_EIO": 5, "SYSCALL_E2BIG": 7, "SYSCALL_EBADF": 9,
            "SYSCALL_EAGAIN": 11, "SYSCALL_ENOMEM": 12, "SYSCALL_EFAULT": 14,
            "SYSCALL_EBUSY": 16, "SYSCALL_EEXIST": 17, "SYSCALL_ENODEV": 19,
            "SYSCALL_EINVAL": 22, "SYSCALL_ENOSPC": 28, "SYSCALL_EPIPE": 32,
            "SYSCALL_ERANGE": 34, "SYSCALL_EDEADLK": 35, "SYSCALL_ENOSYS": 38,
            "SYSCALL_ELOOP": 40, "SYSCALL_EOVERFLOW": 75, "SYSCALL_EMSGSIZE": 90,
            "SYSCALL_EPROTONOSUPPORT": 93, "SYSCALL_ENOTSUP": 95,
            "SYSCALL_ETIMEDOUT": 110, "SYSCALL_EALREADY": 114,
            "SYSCALL_EINPROGRESS": 115, "SYSCALL_ESTALE": 116,
            "SYSCALL_EDQUOT": 122, "SYSCALL_ECANCELED": 125,
            "SYSCALL_EKEYREVOKED": 128,
        }
        actual_syscall_errors, duplicate_syscall_errors = _numeric_symbol_map(
            errno_block, r"(SYSCALL_E[A-Z0-9_]+)\s*=\s*([0-9]+)")
        if duplicate_syscall_errors:
            errors.append("low-core syscall errno inventory has duplicate symbols")
        if actual_syscall_errors != expected_syscall_errors:
            errors.append("low-core syscall errno inventory is not closed")
        expected_syscall_symbols = (
            set(expected_syscall_metadata) | set(expected_low_core_syscalls)
            | set(expected_syscall_errors)
        )
        declared_syscall_symbols, duplicate_declared_syscalls = _declared_c_symbols(
            abi_text, "SYSCALL_")
        if (declared_syscall_symbols != expected_syscall_symbols
                or duplicate_declared_syscalls):
            errors.append("low-core syscall public symbol family is not closed")
        syscall_owner_map = owners_with_prefix("SYSCALL_")
        if any(syscall_owner_map.get(symbol) != [include_root / "zero/abi.h"]
               for symbol in expected_syscall_symbols):
            errors.append("low-core syscall public symbol family lacks unique global owners")
        exact_abi_values = {
            "ZERO_ABI_OBJECT_MEMORY_OBJECT": 1, "ZERO_ABI_OBJECT_PROCESS": 2,
            "ZERO_ABI_OBJECT_THREAD": 3, "ZERO_ABI_OBJECT_MEMORY_SLICE": 4,
            "ZERO_ABI_OBJECT_ENDPOINT": 5, "ZERO_ABI_OBJECT_WAIT_TOKEN": 6,
            "ZERO_ABI_OBJECT_RESOURCE_DOMAIN": 7,
            "ZERO_ABI_OBJECT_DEVICE_DISCOVERY_CATALOG": 15,
            "ZERO_ABI_OBJECT_DEVICE_DISCOVERY_SCAN": 16,
            "ZERO_ABI_OBJECT_DEVICE_DISCOVERY_VIEW": 17,
            "ZERO_ABI_OBJECT_DEVICE_CLAIM_PROPOSAL": 18,
            "ZERO_ABI_OBJECT_DEVICE_CLAIM_RECEIPT": 19,
            "ZERO_ABI_OBJECT_DEVICE_CLAIM_CONTROL": 20,
            "ZERO_ABI_OBJECT_DEVICE_RESOURCE_BUNDLE": 21,
            "ZERO_ABI_OBJECT_DEVICE_PIO_RESOURCE": 22,
            "ZERO_ABI_OBJECT_DEVICE_CLAIM_MMIO_RESOURCE": 23,
            "ZERO_ABI_OBJECT_DEVICE_CLAIM_MMIO_MAPPING": 24,
            "ZERO_ABI_OBJECT_DEVICE_CLAIM_IRQ_RESOURCE": 25,
            "ZERO_ABI_OBJECT_DEVICE_CLAIM_PIO_RESOURCE": 26,
            "ZERO_ABI_OBJECT_WAITSET": 27, "ZERO_ABI_OBJECT_CALL_COMPLETION": 28,
            "SYSCALL_DEBUG_WRITE": 0, "SYSCALL_THREAD_YIELD": 1,
            "SYSCALL_THREAD_EXIT": 2, "SYSCALL_PROCESS_EXIT": 3,
            "SYSCALL_CAP_CLOSE": 4, "SYSCALL_CAP_DUPLICATE": 5,
            "SYSCALL_CAP_REVOKE": 6, "SYSCALL_MEMORY_CREATE": 7,
            "SYSCALL_MEMORY_MAP": 8, "SYSCALL_MEMORY_UNMAP": 15,
            "SYSCALL_MEMORY_PROTECT": 16, "SYSCALL_MEMORY_SEAL": 17,
            "SYSCALL_CAP_DERIVE": 18, "SYSCALL_CAP_MOVE": 19,
            "SYSCALL_CLOCK_MONOTONIC": 38,
        }
        for symbol, value in exact_abi_values.items():
            if not re.search(rf"\b{symbol}\s+(?:=\s*)?{value}(?:U)?\b", abi_active_text):
                errors.append(f"public ABI symbol changed value: {symbol}")
        expected_low_core_rights = {
            "CAP_RIGHT_MEMORY_MAP": 0, "CAP_RIGHT_MEMORY_PROTECT": 1,
            "CAP_RIGHT_MEMORY_SEAL": 2, "CAP_RIGHT_DUPLICATE": 3,
            "CAP_RIGHT_TRANSFER": 4, "CAP_RIGHT_CLOSE": 5,
            "CAP_RIGHT_REVOKE": 6, "CAP_RIGHT_WAIT_BIND": 36,
            "CAP_RIGHT_WAIT_CANCEL": 37,
        }
        actual_low_core_rights, duplicate_low_core_rights = _numeric_symbol_map(
            abi_text, r"#define\s+(CAP_RIGHT_[A-Z0-9_]+)\s+ZERO_ABI_BIT\(([0-9]+)\)")
        if duplicate_low_core_rights:
            errors.append("low-core right allocation inventory has duplicate symbols")
        if actual_low_core_rights != expected_low_core_rights:
            errors.append("low-core right allocation inventory is not closed")
        declared_object_symbols, duplicate_declared_objects = _declared_c_symbols(
            abi_text, "ZERO_ABI_OBJECT_")
        if (declared_object_symbols != set(expected_object_symbols)
                or duplicate_declared_objects):
            errors.append("public object symbol family is not closed")
        object_owner_map = owners_with_prefix("ZERO_ABI_OBJECT_")
        if set(object_owner_map) != set(expected_object_symbols) or any(
                owners != [include_root / "zero/abi.h"] for owners in object_owner_map.values()):
            errors.append("public object symbol family lacks unique global owners")
        declared_right_symbols, duplicate_declared_rights = _declared_c_symbols(
            abi_text, "CAP_RIGHT_")
        expected_right_symbols = set(expected_low_core_rights) | {
            "CAP_RIGHT_MEMORY_OBJECT_ALL", "CAP_RIGHT_WAIT_TOKEN_ALL", "CAP_RIGHT_MEMORY_ALL",
        }
        if declared_right_symbols != expected_right_symbols or duplicate_declared_rights:
            errors.append("low-core right public symbol family is not closed")
        right_owner_map = owners_with_prefix("CAP_RIGHT_")
        if set(right_owner_map) != expected_right_symbols or any(
                owners != [include_root / "zero/abi.h"] for owners in right_owner_map.values()):
            errors.append("low-core right public symbol family lacks unique global owners")
        api_includes = {
            service_root / "registry.h": "#include <service/experimental/registry_api.h>",
            service_root / "registry_runtime.h": "#include <service/experimental/registry_api.h>",
            service_root / "registry_worker.h": "#include <service/experimental/registry_api.h>",
            service_root / "registry_actor.h": "#include <service/experimental/registry_runtime.h>",
        }
        for header, include in api_includes.items():
            if include not in _strip_c_comments(header.read_text()):
                errors.append(f"Registry API surface lost epoch owner: {header.name}")
        native_image_text = (experimental_root / "native_image.h").read_text()
        expected_native_image_values = {
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_ABI_EPOCH": 1,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_MAGIC": 0x56494e5a,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_VERSION": 1,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE": 40,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_SEGMENT_RECORD_SIZE": 40,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_MAX_SEGMENTS": 8,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_R": 1,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_RW": 3,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_RX": 5,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_MAX_SEGMENTS": 8,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_OK": 0,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_INVALID_ARGUMENT": 1,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_FORMAT": 2,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_NOT_SUPPORTED": 3,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_TOO_MANY_SEGMENTS": 4,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_OVERFLOW": 5,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_OVERLAP": 6,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_ENTRY": 7,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_R": 1,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RW": 3,
            "ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RX": 5,
        }
        actual_native_image_values, duplicate_native_image_values = _numeric_symbol_map(
            native_image_text,
            r"(?m)^\s*(?:#define\s+)?(ZERO_EXPERIMENTAL_NATIVE_IMAGE_[A-Z0-9_]+)"
            r"\s*(?:=\s*|\s+)(0x[0-9a-fA-F]+|[0-9]+)U?\s*,?\s*$",
        )
        if actual_native_image_values != expected_native_image_values or duplicate_native_image_values:
            errors.append("Native Image value inventory is not closed")
        declared_native_image_symbols, duplicate_declared_native_image_symbols = _declared_c_symbols(
            native_image_text, "ZERO_EXPERIMENTAL_NATIVE_IMAGE_")
        if (declared_native_image_symbols != set(expected_native_image_values)
                or duplicate_declared_native_image_symbols):
            errors.append("Native Image public symbol family is not closed")
        native_image_owner_map = owners_with_prefix("ZERO_EXPERIMENTAL_NATIVE_IMAGE_")
        if set(native_image_owner_map) != set(expected_native_image_values) or any(
                owners != [experimental_root / "native_image.h"]
                for owners in native_image_owner_map.values()):
            errors.append("Native Image public symbol family lacks unique global owners")
        native_image_parser = _strip_c_comments_and_literals(
            (root / "src/service/native_image.c").read_text())
        for wire_value, api_value in (
                ("ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_R", "ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_R"),
                ("ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_RW", "ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RW"),
                ("ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_RX", "ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RX")):
            mapping = re.compile(
                rf"case\s+{wire_value}:\s*segment->protection\s*=\s*{api_value};\s*break;")
            if not mapping.search(native_image_parser):
                errors.append(f"Native Image Wire/API mapping is incomplete: {wire_value}")
        if not re.search(
                r"count\s*>\s*ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_MAX_SEGMENTS\s*"
                r"\|\|\s*count\s*>\s*ZERO_EXPERIMENTAL_NATIVE_IMAGE_MAX_SEGMENTS",
                native_image_parser):
            errors.append("Native Image parser does not enforce independent Wire/API capacities")
        serial_text = (service_root / "serial.h").read_text()
        serial_values, duplicate_serial_values = _numeric_symbol_map(
            serial_text,
            r"(?m)^\s*#define\s+(ZERO_EXPERIMENTAL_SERIAL_TX_V1_[A-Z0-9_]+)\s+"
            r"(0x[0-9a-fA-F]+|[0-9]+)U\s*$",
        )
        expected_serial_values = {
            "ZERO_EXPERIMENTAL_SERIAL_TX_V1_MAGIC": 0x5854535a,
            "ZERO_EXPERIMENTAL_SERIAL_TX_V1_VERSION": 1,
            "ZERO_EXPERIMENTAL_SERIAL_TX_V1_OPCODE": 1,
            "ZERO_EXPERIMENTAL_SERIAL_TX_V1_MAX_PAYLOAD": 16,
        }
        if serial_values != expected_serial_values or duplicate_serial_values:
            errors.append("Serial contract value inventory is not closed")
        declared_serial_symbols, duplicate_declared_serial_symbols = _declared_c_symbols(
            serial_text, "ZERO_EXPERIMENTAL_SERIAL_TX_V1_")
        if declared_serial_symbols != set(expected_serial_values) or duplicate_declared_serial_symbols:
            errors.append("Serial contract symbol family is not closed")
        serial_owner_map = owners_with_prefix("ZERO_EXPERIMENTAL_SERIAL_TX_V1_")
        if set(serial_owner_map) != set(expected_serial_values) or any(
                owners != [service_root / "serial.h"] for owners in serial_owner_map.values()):
            errors.append("Serial contract symbol family lacks unique global owners")
        for header in (
                service_root / "supervisor.h", service_root / "supervisor_runtime.h",
                service_root / "supervisor_backend.h", service_root / "device_claim_spawn.h"):
            if "Package-internal" not in header.read_text() or "not independently versioned" not in header.read_text():
                errors.append(f"Spawn package helper lost lifecycle classification: {header.name}")
        production_nasm = _strip_definitely_disabled_preprocessor_regions(
            _strip_nasm_comments(
                (root / "src/arch/x86_64/bin/production_init.nasm").read_text()), "%")
        registry_broker_path = root / "src/arch/x86_64/bin/integration/registry/ring3_registry_broker.nasm"
        registry_broker_nasm = _strip_definitely_disabled_preprocessor_regions(
            _strip_nasm_comments(registry_broker_path.read_text()), "%")
        if hashlib.sha256(registry_broker_path.read_bytes()).hexdigest() != \
                "e993457b44c390495ee8776af9997277269d1025b1a54e7d08a04bc8e0116ea9":
            errors.append("Registry broker NASM contract digest changed")
        for token in (
                "%define BROKER_CHILD_ROLE_PROVIDER 0x101",
                "%define BROKER_CHILD_ROLE_CLIENT 0x102",
                "%define BROKER_CHILD_ROLE_ROLLBACK 0x103",
                "cmp rdi, BROKER_CHILD_ROLE_PROVIDER", "cmp rdi, BROKER_CHILD_ROLE_CLIENT",
                "cmp rdi, BROKER_CHILD_ROLE_ROLLBACK", "jmp .wait_watch",
                "mov eax, 0x7f000501", "mov eax, 0x7f000502", "mov dword [rsp + 44], 88",
                "mov dword [rsp + 68], 80", "imul eax, 192", "imul edx, 512",
                "add edx, 1536", "cmp dword [0x720000 + rax + 144], 8",
                "cmp dword [0x720000 + rax + 148], edx", "cmp qword [0x600000 + 224], 8",
                "cmp qword [0x600000 + 256], 6"):
            if token not in registry_broker_nasm:
                errors.append(f"Registry broker NASM contract value drifted: {token}")
        registry_child_nasm = production_nasm.split(
            "production_registry_child_start:", 1)[1].split(
                "production_registry_child_end:", 1)[0]
        bootstrap_field_tokens = (
            "cmp dword [rdi], CHILD_MAGIC",
            "cmp word [rdi + 4], 1",
            "movzx r12d, word [rdi + 6]",
            "mov r13, [rdi + 8]",
            "mov r14, [rdi + 16]",
            "mov r15, [rdi + 24]",
            "mov rbx, [rdi + 32]",
            "mov r10, [rdi + 40]",
            "mov r11, [rdi + 48]",
            "mov r9, [rdi + 56]",
        )
        for token in bootstrap_field_tokens:
            if registry_child_nasm.count(token) != 1:
                errors.append(f"Registry child bootstrap field mapping drifted: {token}")
        for role, target in (
                (1, ".registry_provider"), (2, ".registry_client"),
                (4, ".registry_client"), (5, ".registry_client"),
                (6, ".registry_client"), (7, ".registry_client"),
                (8, ".registry_client")):
            if len(re.findall(
                    rf"cmp\s+r12d,\s*{role}\s+je\s+{re.escape(target)}",
                    registry_child_nasm)) != 1:
                errors.append(f"Registry child role mapping drifted: role={role}")
        if len(re.findall(
                r"cmp\s+r12d,\s*3\s+jne\s+\.registry_bad", registry_child_nasm)) != 1:
            errors.append("Registry child role mapping drifted: role=3")
        secondary_role_patterns = {
            5: r"cmp\s+r12d,\s*5\s+jne\s+\.registry_serial_payload_ready\s+mov\s+byte\s+\[rbp\s*\+\s*102\],\s*'3'",
            6: r"cmp\s+r12d,\s*6\s+jne\s+\.registry_exit_ok\s+\.registry_serial_wait_closed:\s+call\s+\.registry_serial_probe.*?\.registry_serial_yield_closed:\s+mov\s+eax,\s*CHILD_SYSCALL_YIELD\s+int\s+0x80\s+jmp\s+\.registry_serial_wait_closed",
            7: r"cmp\s+r12d,\s*7\s+jne\s+\.registry_serial_payload_final.*?cmp\s+r12d,\s*7\s+je\s+\.registry_serial_send",
            8: r"cmp\s+r12d,\s*8\s+jne\s+\.registry_serial_magic_ready\s+inc\s+dword\s+\[rbp\s*\+\s*80\s*\+\s*SERIAL_TX_MAGIC_OFFSET\]",
        }
        for role, pattern in secondary_role_patterns.items():
            if len(re.findall(pattern, registry_child_nasm, re.DOTALL)) != 1:
                errors.append(f"Registry child secondary role mapping drifted: role={role}")
        for token in (
                "%define CHILD_MAGIC 0x5a524342", "%define CHILD_REGISTRY_MAGIC 0x5a524547",
                "%define SERIAL_TX_MAGIC 0x5854535a", "cmp word [rdi + 4], 1",
                "cmp r12d, 1", "cmp r12d, 8", "mov ax, 1", "mov ax, 5",
                "%define SERIAL_TX_HEADER_SIZE 16", "%define SERIAL_TX_MAGIC_OFFSET 0",
                "%define SERIAL_TX_VERSION 1", "%define SERIAL_TX_OPCODE 1",
                "%define SERIAL_TX_MAX_PAYLOAD 16",
                "%define SERIAL_TX_VERSION_OFFSET 4", "%define SERIAL_TX_FLAGS_OFFSET 6",
                "%define SERIAL_TX_PAYLOAD_LENGTH_OFFSET 8",
                "%define SERIAL_TX_RESERVED_OFFSET 12", "%define SERIAL_TX_PAYLOAD_OFFSET 16",
                "[rsp + 88 + SERIAL_TX_MAGIC_OFFSET]", "[rsp + 88 + SERIAL_TX_VERSION_OFFSET]",
                "[rsp + 88 + SERIAL_TX_FLAGS_OFFSET]",
                "[rsp + 88 + SERIAL_TX_PAYLOAD_LENGTH_OFFSET]",
                "[rsp + 88 + SERIAL_TX_RESERVED_OFFSET]", "[rsp + 88 + SERIAL_TX_PAYLOAD_OFFSET]"):
            if token not in production_nasm:
                errors.append(f"production init NASM contract value drifted: {token}")
        for token in (
                "mov dword [rbp + 48], SERIAL_TX_OPCODE",
                "mov word [rbp + 80 + SERIAL_TX_VERSION_OFFSET], SERIAL_TX_VERSION",
                "cmp dword [rsp + 64], SERIAL_TX_OPCODE",
                "cmp word [rsp + 88 + SERIAL_TX_VERSION_OFFSET], SERIAL_TX_VERSION"):
            if token not in production_nasm:
                errors.append(f"Serial NASM producer/consumer lost contract symbol: {token}")
        if production_nasm.count("mov dword [rbp + 48], SERIAL_TX_OPCODE") != 2:
            errors.append("Serial NASM producers do not both bind the opcode owner")
        if production_nasm.count("mov word [rbp + 80 + SERIAL_TX_VERSION_OFFSET], SERIAL_TX_VERSION") != 2:
            errors.append("Serial NASM producers do not both bind the version owner")
        if production_nasm.count("cmp dword [rsp + 64], SERIAL_TX_OPCODE") != 1 \
                or production_nasm.count("cmp word [rsp + 88 + SERIAL_TX_VERSION_OFFSET], SERIAL_TX_VERSION") != 1:
            errors.append("Serial NASM consumer does not bind the opcode/version owners")
        old_registry = re.compile(r"\b(?:registry_v1(?:_[A-Za-z0-9_]+)?|REGISTRY_V1_[A-Z0-9_]+|zero_registry_[A-Za-z0-9_]+|ZERO_REGISTRY_[A-Z0-9_]+)\b")
        old_native = re.compile(r"\b(?:native_image_v1(?:_[A-Za-z0-9_]+)?|NATIVE_IMAGE_V1_[A-Z0-9_]+)\b")
        exempt = (root / "doc/abi/checkpoints", root / "doc/archive", root / "output", root / "scripts/check-deprecated")
        for path in root.rglob("*"):
            if not path.is_file() or path.is_relative_to(root / ".git") or any(path.is_relative_to(item) for item in exempt) or path == context.root / "tools/scaffold/checkers.py":
                continue
            relative = path.relative_to(root).as_posix()
            try:
                source = path.read_text(encoding="utf-8")
            except (OSError, UnicodeError):
                continue
            if path.suffix in {".c", ".h", ".S"}:
                source = _strip_c_comments_and_literals(source)
            elif path.suffix in {".asm", ".nasm"}:
                source = _strip_nasm_comments(source)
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
    "check-script-boundary": _script_boundary,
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
    "check-license-inventory": _license_inventory,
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
