"""独立 Kernel closure 记录的内容身份与 ELF/EFI 绑定验证。"""
from __future__ import annotations

import common


def validate(record: object, artifacts: list[dict[str, object]]) -> dict[str, object]:
    if not isinstance(record, dict) or record.get("owner") != "Kernel" \
            or record.get("scope") != "actual-build-closure":
        raise ValueError("Kernel closure missing or invalid owner")
    body = dict(record)
    identity = body.pop("identity", None)
    if identity != common.value_identity(body):
        raise ValueError("Kernel closure content identity mismatch")
    bindings = record.get("artifacts")
    if not isinstance(bindings, dict) or set(bindings) != {"symbols", "efi"}:
        raise ValueError("Kernel closure artifact binding missing")
    roles = {item.get("role"): item for item in artifacts}
    for role in ("symbols", "efi"):
        bound = bindings[role]
        observed = roles.get(role)
        if not isinstance(bound, dict) or not isinstance(observed, dict) \
                or any(bound.get(key) != observed.get(key) for key in ("bytes", "sha256")):
            raise ValueError("Kernel closure artifact binding mismatch: " + role)
    if record.get("coverage") not in {"PARTIAL", "COMPLETE"}:
        raise ValueError("Kernel closure coverage missing")
    if record["coverage"] == "PARTIAL" and not record.get("uncovered"):
        raise ValueError("Kernel closure partial coverage has no exclusions")
    return record
