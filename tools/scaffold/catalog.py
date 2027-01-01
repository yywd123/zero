from __future__ import annotations

import re
from dataclasses import dataclass
from pathlib import Path


class CatalogError(ValueError):
    pass


@dataclass(frozen=True)
class TestCatalog:
    schema: str
    profile: str
    tests: tuple[str, ...]
    identity: str

    @property
    def discovered_count(self) -> int:
        return len(self.tests)


def discover(root: Path, profile: str) -> TestCatalog:
    test_dir = root / "src/integration/tests"
    catalog_path = root / "src/integration/catalog.c"
    try:
        suites: dict[str, tuple[str, ...]] = {}
        for path in sorted(test_dir.glob("*.c")):
            text = path.read_text(encoding="utf-8")
            arrays = {
                match.group(1): tuple(re.findall(r'\{\s*"([^"]+)"\s*,', match.group(2)))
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
                    raise CatalogError(f"{path.relative_to(root)}: unknown case array {array}")
                suites[symbol] = arrays[array]
        source = catalog_path.read_text(encoding="utf-8")
    except OSError as error:
        raise CatalogError(str(error)) from error

    profile_suites = {
        "active": "active_suites",
        "endpoint-only": "endpoint_suites",
        "wait-operation-only": "wait_operation_suites",
        "phase6-waitset": "waitset_suites",
        "phase6-call-completion": "call_completion_suites",
        "root-bootstrap-only": "root_bootstrap_suites",
        "vtd-fault-only": "vtd_fault_suites",
        "vtd-fault-fatal-only": "vtd_fault_fatal_suites",
        "xhci-probe-only": "xhci_probe_suites",
    }
    profile_orders = {
        "active": "active_order",
        "endpoint-only": "endpoint_order",
        "wait-operation-only": "wait_operation_order",
    }
    suite_symbol = profile_suites.get(profile)
    if suite_symbol is None:
        raise CatalogError(f"unknown integration catalog profile: {profile}")
    suite_match = re.search(rf"{suite_symbol}\s*\[\]\s*=\s*\{{(.*?)\}};", source, re.S)
    if not suite_match:
        raise CatalogError(f"catalog has no suite list for {profile}")
    selected = re.findall(r"&(integration_test_\w+_suite)", suite_match.group(1))
    order_name = profile_orders.get(profile)
    order_match = re.search(rf"{order_name}\s*\[\]\s*=\s*\{{(.*?)\}};", source, re.S) if order_name else None
    if order_match:
        tests = tuple(re.findall(r'"([^"]+)"', order_match.group(1)))
    else:
        tests = tuple(test for symbol in selected for test in suites.get(symbol, ()))
    if not tests or len(tests) != len(set(tests)):
        raise CatalogError(f"invalid or empty test catalog for {profile}")
    import hashlib
    identity = hashlib.sha256("\n".join(tests).encode("utf-8")).hexdigest()
    return TestCatalog("scaffold.test-catalog.v1", profile, tests, identity)


def discover_all(root: Path) -> dict[str, dict[str, object]]:
    profiles = (
        "active", "endpoint-only", "wait-operation-only",
        "phase6-waitset", "phase6-call-completion", "root-bootstrap-only",
        "vtd-fault-only", "vtd-fault-fatal-only", "xhci-probe-only",
    )
    return {
        profile: {
            "schema": catalog.schema,
            "profile": catalog.profile,
            "tests": list(catalog.tests),
            "discovered_count": catalog.discovered_count,
            "identity": catalog.identity,
        }
        for profile in profiles
        for catalog in (discover(root, profile),)
    }
