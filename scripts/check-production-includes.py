#!/usr/bin/env python3
import pathlib
import re


ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCE_ROOTS = (
    ROOT / "include",
    ROOT / "src",
    ROOT / "user",
    ROOT / "regression" / "include",
    ROOT / "regression" / "src",
    ROOT / "regression" / "user",
)
EXCLUDED_ROOTS = (
	ROOT / "include" / "third-party",
	ROOT / "src" / "third-party",
)
SOURCE_SUFFIXES = {".c", ".h", ".S"}
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*<([^>]+)>', re.MULTILINE)

COMPILER_HEADERS = {
    "float.h",
    "limits.h",
    "stdarg.h",
    "stdbool.h",
    "stddef.h",
    "stdint.h",
}
PROJECT_PREFIXES = (
	"arch/",
	"acpi/",
	"boot/",
    "drv/",
    "efi/",
    "kernel/",
    "mm/",
    "service/",
    "third-party/",
    "uacpi/",
    "utils/",
    "zero/",
)
DENIED_HEADERS = {
    "cpuid.h",
    "elf.h",
    "errno.h",
    "immintrin.h",
    "intrin.h",
    "pthread.h",
    "stdio.h",
    "stdlib.h",
    "stdatomic.h",
    "string.h",
    "unistd.h",
    "x86intrin.h",
}
DENIED_PREFIXES = ("asm/", "linux/", "sys/", "Library/")

REQUIRED_THIRD_PARTY_LICENSES = (
    ROOT / "include" / "third-party" / "musl" / "COPYRIGHT",
    ROOT / "src" / "third-party" / "uacpi" / "LICENSE",
)


def excluded(path: pathlib.Path) -> bool:
    return any(path.is_relative_to(root) for root in EXCLUDED_ROOTS)


def integration_owned(path: pathlib.Path) -> bool:
    relative = path.relative_to(ROOT)
    parts = relative.parts
    return (
        relative.is_relative_to(pathlib.Path("include/integration"))
        or relative.is_relative_to(pathlib.Path("src/integration"))
        or (len(parts) >= 5 and parts[0] == "src" and parts[1] == "arch"
            and parts[3] == "integration")
    )


violations = []
checked = 0
for license_path in REQUIRED_THIRD_PARTY_LICENSES:
    if not license_path.is_file():
        violations.append((license_path, "license", "required third-party license is missing"))

nanoprintf = ROOT / "include" / "third-party" / "nanoprintf.h"
if not nanoprintf.is_file() or "Zero-Clause BSD" not in nanoprintf.read_text(
        encoding="utf-8", errors="replace"):
    violations.append((nanoprintf, "embedded license", "nanoprintf license text is missing"))

for source_root in SOURCE_ROOTS:
    if not source_root.exists():
        continue
    for path in source_root.rglob("*"):
        if not path.is_file() or path.suffix not in SOURCE_SUFFIXES or excluded(path):
            continue
        checked += 1
        text = path.read_text(encoding="utf-8", errors="replace")
        for include in INCLUDE_RE.findall(text):
            if include in DENIED_HEADERS or include.startswith(DENIED_PREFIXES):
                violations.append((path, include, "denied host/compiler header"))
                continue
            if include.startswith("integration/"):
                if integration_owned(path):
                    continue
                violations.append((path, include, "integration header outside integration owner"))
                continue
            if include in COMPILER_HEADERS or include.startswith(PROJECT_PREFIXES):
                continue
            violations.append((path, include, "not in production allowlist"))

if violations:
    for path, include, reason in violations:
        print(
            f"production include gate: {path.relative_to(ROOT)}: "
            f"{include}: {reason}"
        )
    raise SystemExit(1)

print(f"production include gate: {checked} files use owned/vendored or freestanding headers PASS")
