#!/usr/bin/env python3
from pathlib import Path
import hashlib
import re

ROOT = Path(__file__).resolve().parents[1]
SOURCES = sorted(
    path
    for root in (ROOT / "include", ROOT / "src", ROOT / "unittests", ROOT / "regression")
    if root.exists()
    for path in root.rglob("*")
    if path.is_file() and path.suffix in (".c", ".h")
)
ENDPOINT_SOURCES = sorted(
    path
    for root in (ROOT / "src/kernel/endpoint", ROOT / "include/kernel")
    for path in root.rglob("*")
    if path.is_file()
    and path.suffix in (".c", ".h")
    and (root.name == "endpoint" or "endpoint" in path.name)
)
forbidden = (
    "capability_batch_transaction_t",
    "capability_batch_record_t",
    "capability_batch_receive_t",
    "capability_batch_prepare(",
    "capability_batch_commit_send(",
    "capability_batch_receive_prepare(",
    "capability_batch_receive_commit(",
    "capability_batch_receive_commit_phased(",
    "capability_batch_discard(",
)
for path in SOURCES:
    text = path.read_text()
    for token in forbidden:
        if token in text:
            raise SystemExit(f"capability escrow gate: {path}: legacy token {token}")

capability_source = (ROOT / "src/kernel/capability.c").read_text()
for token in ("removed_batch_", "#if 0"):
    if token in capability_source:
        raise SystemExit(f"capability escrow gate: capability.c retains {token}")
if re.search(r"reserved_owner\s*=\s*(?:receive|transaction->active_receive)",
             capability_source):
    raise SystemExit("capability escrow gate: reservation points to receive storage")
if "entry->reserved_owner = escrow;" not in capability_source:
    raise SystemExit("capability escrow gate: IPC reservation owner is not escrow")

for path in ENDPOINT_SOURCES:
    text = path.read_text()
    for token in forbidden:
        if token in text:
            raise SystemExit(f"capability escrow gate: {path}: legacy token {token}")
    for token in (".records[", "->records[", "cap_escrow_record_t",
                  "CAP_ESCROW_PREPARED", "reserved_owner"):
        if token in text:
            raise SystemExit(
                f"capability escrow gate: {path}: escrow private layout {token}"
            )

endpoint = (ROOT / "src/kernel/endpoint/endpoint.c").read_text()
if "cap_escrow_t *escrow;" not in endpoint:
    raise SystemExit("capability escrow gate: endpoint message lacks escrow pointer")
header = (ROOT / "include/kernel/capability.h").read_text()
if "typedef struct cap_escrow cap_escrow_t;" not in header:
    raise SystemExit("capability escrow gate: escrow is not opaque")

abi_path = ROOT / "include/zero/experimental/endpoint.h"
abi_sha256 = hashlib.sha256(abi_path.read_bytes()).hexdigest()
if abi_sha256 != "4cc7391ce26de24dd75f2e5178a1d3cb67b5e6c857ac79d680dbab9d76aa9d84":
    raise SystemExit("capability escrow gate: experimental Endpoint ABI changed")
print("capability escrow source gate: opaque ownership and legacy removal PASS")
