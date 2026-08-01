#!/usr/bin/env python3
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[1]
ACTIVE_ROOTS = (ROOT / "include", ROOT / "src", ROOT / "user")
FORBIDDEN = (
    "sched_wait_prepare_current",
    "sched_wait_abort_current",
    "sched_wait_link_token_current",
    "sched_wait_set_cleanup_current",
    "sched_wait_arm_and_block_locked",
    "sched_wait_block_current",
    "sched_wait_finish_current",
    "sched_wait_win(",
    "sched_wait_wake(",
    "wait_cleanup_context",
)

violations = []
for root in ACTIVE_ROOTS:
    for path in root.rglob("*"):
        if path.suffix not in {".c", ".h", ".S", ".nasm"}:
            continue
        text = path.read_text(errors="replace")
        for marker in FORBIDDEN:
            if marker in text:
                violations.append(f"{path.relative_to(ROOT)}: {marker}")

if violations:
    raise SystemExit(
        "active wait-operation source gate: legacy wait surface found:\n"
        + "\n".join(violations)
    )

print("active wait-operation source gate: PASS")
