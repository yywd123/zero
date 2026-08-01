#!/usr/bin/env python3
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TEST_DIR = ROOT / "src/integration/tests"
CATALOG = ROOT / "src/integration/integration_test_catalog.c"


def fail(message: str) -> None:
    print(f"integration catalog gate: {message}", file=sys.stderr)
    raise SystemExit(1)


suites: dict[str, list[str]] = {}
case_owners: dict[str, str] = {}
for path in sorted(TEST_DIR.glob("*.c")):
    text = path.read_text(encoding="utf-8")
    arrays = {
        match.group(1): re.findall(r'\{\s*"([^"]+)"\s*,', match.group(2))
        for match in re.finditer(
            r"static\s+const\s+integration_test_case_t\s+(\w+)\s*\[\]\s*=\s*\{(.*?)\};",
            text,
            re.S,
        )
    }
    for match in re.finditer(
        r"const\s+integration_test_suite_t\s+(integration_test_\w+_suite)\s*=\s*\{"
        r".*?\.tests\s*=\s*(\w+)\s*,.*?\};",
        text,
        re.S,
    ):
        symbol, array = match.groups()
        if array not in arrays:
            fail(f"{path.relative_to(ROOT)} exports {symbol} with unknown case array {array}")
        suites[symbol] = arrays[array]
        for case in arrays[array]:
            prior = case_owners.get(case)
            if prior:
                fail(f'duplicate case name "{case}" in {prior} and {symbol}')
            case_owners[case] = symbol

catalog = CATALOG.read_text(encoding="utf-8")
declared = set(re.findall(
    r"extern\s+const\s+integration_test_suite_t\s+(integration_test_\w+_suite)\s*;",
    catalog,
))
if declared != set(suites):
    missing = sorted(set(suites) - declared)
    stale = sorted(declared - set(suites))
    fail(f"suite declarations differ: missing={missing} stale={stale}")

references = re.findall(r"&(integration_test_\w+_suite)", catalog)
for symbol in suites:
    if symbol not in references:
        fail(f"suite {symbol} is compiled but not referenced by any profile")

active_match = re.search(
    r"active_suites\s*\[\]\s*=\s*\{(.*?)\};", catalog, re.S
)
order_match = re.search(
    r"active_order\s*\[\]\s*=\s*\{(.*?)\};", catalog, re.S
)
if not active_match or not order_match:
    fail("active_suites or active_order is missing")
active_suites = re.findall(r"&(integration_test_\w+_suite)", active_match.group(1))
active_cases = [case for symbol in active_suites for case in suites.get(symbol, [])]
active_order = re.findall(r'"([^"]+)"', order_match.group(1))
if len(active_order) != len(set(active_order)):
    fail("active_order contains duplicate names")
if set(active_cases) != set(active_order):
    missing = sorted(set(active_cases) - set(active_order))
    stale = sorted(set(active_order) - set(active_cases))
    fail(f"active_order is incomplete: missing={missing} stale={stale}")

print(
    f"integration catalog gate: {len(suites)} suites, "
    f"{len(case_owners)} cases, {len(active_order)} active PASS"
)
