#!/usr/bin/env python3
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def fail(message: str) -> None:
    raise SystemExit(f"repository layout gate: {message}")


required = (
    "include/kernel/memory_capability.h",
    "include/kernel/memory_slice_capability.h",
    "include/kernel/device_resource.h",
    "include/kernel/meta.h",
    "include/arch/x86_64/kernel/meta.h",
    "src/kernel/address_space/address_space.c",
    "src/kernel/address_space/address_space_mapping.c",
    "src/kernel/call/call_capability.c",
    "src/kernel/call/call_completion.c",
    "src/kernel/endpoint/endpoint.c",
    "src/kernel/endpoint/endpoint_capability.c",
    "src/kernel/memory/memory_capability.c",
    "src/kernel/memory/memory_slice_capability.c",
    "src/kernel/process/process.c",
    "src/kernel/process/process_wait.c",
    "src/kernel/resource/resource_account.c",
    "src/kernel/resource/resource_domain.c",
    "src/kernel/wait/wait.c",
    "src/kernel/wait/wait_operation.c",
    "src/kernel/wait/wait_token.c",
    "src/kernel/wait/wait_token_capability.c",
    "src/kernel/wait/waitset_capability.c",
    "src/kernel/wait/waitset_core.c",
    "src/kernel/wait/waitset_private.c",
    "src/mm/memory/memory_object.c",
    "src/mm/memory/memory_slice.c",
    "src/service/registry/registry.c",
    "src/service/registry/registry_internal.h",
    "src/service/registry/registry_wire.c",
    "src/service/registry/registry_worker.c",
    "src/service/supervisor/supervisor.c",
    "src/service/supervisor/supervisor_runtime.c",
    "src/kernel/meta.c",
    "include/kernel/panic.h",
    "src/kernel/panic.c",
    "include/kernel/string_alloc.h",
    "src/kernel/string_alloc.c",
    "src/integration/user/registry_broker.c",
    "src/arch/x86_64/bin/integration/registry/ring3_registry_broker.nasm",
    "user/init/production_init.c",
    "user/runtime/runtime.c",
    "user/service/registry_backend.c",
    "user/service/registry_actor.c",
    "user/service/supervisor_backend.c",
)
for relative in required:
    if not (ROOT / relative).is_file():
        fail(f"required owner path is missing: {relative}")

retired = (
    "include/mm/memory_capability.h",
    "include/mm/memory_slice_capability.h",
    "include/mm/resource.h",
    "include/kernel_meta.h",
    "include/arch/x86_64/kernel_meta.h",
    "src/mm/memory_capability.c",
    "src/mm/memory_slice_capability.c",
    "src/kernel/address_space.c",
    "src/kernel/address_space_mapping.c",
    "src/kernel/call_capability.c",
    "src/kernel/call_completion.c",
    "src/kernel/endpoint.c",
    "src/kernel/endpoint_capability.c",
    "src/kernel/memory_capability.c",
    "src/kernel/memory_slice_capability.c",
    "src/kernel/process.c",
    "src/kernel/process_wait.c",
    "src/kernel/resource_account.c",
    "src/kernel/resource_domain.c",
    "src/kernel/wait.c",
    "src/kernel/wait_operation.c",
    "src/kernel/wait_token.c",
    "src/kernel/wait_token_capability.c",
    "src/kernel/waitset_capability.c",
    "src/kernel/waitset_core.c",
    "src/kernel/waitset_private.c",
    "src/mm/memory_object.c",
    "src/mm/memory_slice.c",
    "src/service/registry.c",
    "src/service/registry_internal.h",
    "src/service/registry_wire.c",
    "src/service/registry_worker.c",
    "src/service/supervisor.c",
    "src/service/supervisor_runtime.c",
    "src/kernel_meta.c",
    "src/utils/debug.c",
    "user/integration_phase4.c",
    "src/arch/x86_64/bin/integration/registry/ring3_phase4_broker.nasm",
    "user/production_init.c",
    "user/runtime.c",
    "user/registry_backend.c",
    "user/registry_actor.c",
    "user/supervisor_backend.c",
)
for relative in retired:
    if (ROOT / relative).exists():
        fail(f"retired owner path remains: {relative}")

active_roots = (
    ROOT / "Makefile",
    ROOT / "mk",
    ROOT / "scripts",
    ROOT / "src",
    ROOT / "include",
    ROOT / "user",
    ROOT / "unittests",
    ROOT / "hosttests",
    ROOT / "doc" / "engineering",
    ROOT / "doc" / "implementation",
    ROOT / "doc" / "learning",
    ROOT / "doc" / "roadmap",
    ROOT / "doc" / "status",
)
retired_spellings = (
    "mm/memory_capability.h",
    "mm/memory_slice_capability.h",
    "mm/resource.h",
    "kernel_meta.h",
    "user/integration_phase4.c",
    "ring3_phase4_broker",
    "INTEGRATION_PHASE4",
    "user/production_init.c",
    "user/runtime.c",
    "user/registry_backend.c",
    "user/registry_actor.c",
    "user/supervisor_backend.c",
    "src/kernel/address_space.c",
    "src/kernel/address_space_mapping.c",
    "src/kernel/call_capability.c",
    "src/kernel/call_completion.c",
    "src/kernel/endpoint.c",
    "src/kernel/endpoint_capability.c",
    "src/kernel/memory_capability.c",
    "src/kernel/memory_slice_capability.c",
    "src/kernel/process.c",
    "src/kernel/process_wait.c",
    "src/kernel/resource_account.c",
    "src/kernel/resource_domain.c",
    "src/kernel/wait.c",
    "src/kernel/wait_operation.c",
    "src/kernel/wait_token.c",
    "src/kernel/wait_token_capability.c",
    "src/kernel/waitset_capability.c",
    "src/kernel/waitset_core.c",
    "src/kernel/waitset_private.c",
    "src/mm/memory_object.c",
    "src/mm/memory_slice.c",
    "src/service/registry.c",
    "src/service/registry_internal.h",
    "src/service/registry_wire.c",
    "src/service/registry_worker.c",
    "src/service/supervisor.c",
    "src/service/supervisor_runtime.c",
)
for root in active_roots:
    paths = (root,) if root.is_file() else root.rglob("*")
    for path in paths:
        if path == Path(__file__).resolve():
            continue
        if not path.is_file() or path.suffix not in {
            ".c", ".h", ".S", ".md", ".mk", ".nasm", ".py", ""
        }:
            continue
        text = path.read_text(encoding="utf-8", errors="ignore")
        for spelling in retired_spellings:
            if spelling in text:
                fail(
                    f"retired owner spelling {spelling!r} remains in "
                    f"{path.relative_to(ROOT)}"
                )

print("repository layout gate: module prefix ownership PASS")
