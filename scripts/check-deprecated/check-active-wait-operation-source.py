#!/usr/bin/env python3
import pathlib
import re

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
	"volatile uint32_t participant_lock",
	"uint32_t cleanup_lock",
	"volatile uint32_t lock;\n\tvolatile uint32_t active;",
)

FORBIDDEN_BY_PATH = {
    ROOT / "src/kernel/wait/waitset_core.c": (
        "atomic_compare_exchange_weak(&core->lock",
    ),
    ROOT / "src/kernel/wait/wait_operation.c": (
        "atomic_compare_exchange_weak(&operation->participant_lock",
    ),
    ROOT / "src/kernel/wait/wait.c": (
        "atomic_compare_exchange_weak(&registration->cleanup_lock",
    ),
    ROOT / "src/kernel/call/call_completion.c": (
        "atomic_compare_exchange_weak(&completion->lock",
        "volatile uint32_t lock",
    ),
    ROOT / "src/kernel/device/claim_authority.c": (
        "reap_initialized",
        "reap_init(",
    ),
}

violations = []
for root in ACTIVE_ROOTS:
    for path in root.rglob("*"):
        if path.suffix not in {".c", ".h", ".S", ".nasm"}:
            continue
        text = path.read_text(errors="replace")
        for marker in FORBIDDEN:
            if marker in text:
                violations.append(f"{path.relative_to(ROOT)}: {marker}")

for path, markers in FORBIDDEN_BY_PATH.items():
    text = path.read_text(errors="replace")
    for marker in markers:
        if marker in text:
            violations.append(f"{path.relative_to(ROOT)}: {marker}")

for path in (ROOT / "src").rglob("*.c"):
    text = path.read_text(errors="replace")
    for match in re.finditer(r"sched_wait_operation_finish_current\(([^,]+),", text):
        operation = match.group(1).strip()
        following = text[match.end():match.end() + 6000]
        if "sched_wait_operation_frame_complete(" not in following:
            violations.append(
                f"{path.relative_to(ROOT)}: finish without frame completion for {operation}"
            )
    for match in re.finditer(
        r"static void\s+\w*deadline_expire\([^)]*\)\s*\{(.*?)\n\}",
        text,
        re.DOTALL,
    ):
        if "deadline_participant" in match.group(1) and "participant_settle" in match.group(1):
            violations.append(
                f"{path.relative_to(ROOT)}: deadline expiration settles participant before core detach"
            )

sched_text = (ROOT / "src/arch/x86_64/kernel/sched.c").read_text(errors="replace")
blocked_assignment = sched_text.find("blocked_operation = thread->wait_operation;")
if blocked_assignment != -1:
    following = sched_text[blocked_assignment:blocked_assignment + 500]
    if "wait_operation_get(blocked_operation)" not in following:
        violations.append(
            "src/arch/x86_64/kernel/sched.c: blocked operation escapes sched_lock without a reference"
        )

if violations:
    raise SystemExit(
        "active wait-operation source gate: legacy wait surface found:\n"
        + "\n".join(violations)
    )

print("active wait-operation source gate: PASS")
