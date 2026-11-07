from __future__ import annotations

import argparse
import builtins
import contextlib
import dataclasses
import io
import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import common
import build_output
import config
import debug
import catalog
import prepare_model
import prepare_store
import prepare_transaction
import prepared_input


def arguments(**overrides: object) -> argparse.Namespace:
    values: dict[str, object] = {
        "accel": None,
        "cpu": None,
        "smp": None,
        "qemu_timeout": None,
        "image_result": None,
        "launch_gdb_on_fault": False,
    }
    values.update(overrides)
    return argparse.Namespace(**values)


class DebugRunSpecTests(unittest.TestCase):
    def test_build_output_failure_publishes_terminal_error(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            discovered = mock.Mock(discovered_count=1)
            with mock.patch("debug.common.make_result_dir", return_value=result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="build-output-error"), \
                    mock.patch("debug.catalog.discover", return_value=discovered), \
                    mock.patch.object(Path, "is_file", return_value=True), \
                    mock.patch(
                        "debug._build_result_is_reusable",
                        side_effect=build_output.BuildOutputError("unsafe consumer lock"),
                    ), \
                    mock.patch("debug.common.print_result_path"):
                status = debug.run(arguments(
                    profile="qemu-integration", output="quiet", build_policy="reuse",
                ))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        self.assertEqual(status, 1)
        self.assertEqual(manifest["status"], "ERROR")
        self.assertIn("unsafe consumer lock", manifest["build_output_error"])
    def test_integration_run_spec_uses_discovered_catalog_count(self) -> None:
        profile = config.debug_profile("qemu-endpoint")
        resolved, _ = debug.resolve_run_spec("qemu-endpoint", profile, arguments(), discovered_count=2)
        assert isinstance(resolved, dict)
        self.assertEqual(resolved["discovered_test_count"], 2)
        self.assertIsInstance(resolved["seed"], int)
        self.assertGreaterEqual(resolved["seed"], 0)

    def test_explicit_seed_is_preserved(self) -> None:
        profile = config.debug_profile("qemu-endpoint")
        resolved, _ = debug.resolve_run_spec(
            "qemu-endpoint", profile, arguments(seed=1234), discovered_count=2,
        )
        assert isinstance(resolved, dict)
        self.assertEqual(resolved["seed"], 1234)

    def test_fault_reclaim_has_independent_process_consumer(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        self.assertIn("fault_dead_reclaim", active.tests)
        self.assertNotIn("kernel_half_fault", active.tests)
        source = (common.REPO_ROOT / "src/integration/tests/process.c").read_text()
        self.assertIn('{ "fault_dead_reclaim", test_fault_dead_reclaim, 1 }', source)

    def test_mapped_exit_retains_unobserved_last_reference_path(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        self.assertIn("mapped_cap_exit", active.tests)
        source = (common.REPO_ROOT / "src/integration/tests/memory.c").read_text()
        self.assertIn("retain_probe < 2", source)
        self.assertIn("retained_refs == 1", source)
        self.assertIn("integration_test_platform_drain_reclaim(baseline)", source)

    def test_sealed_fault_has_independent_reclaim_consumer(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        self.assertIn("sealed_fault_reclaim", active.tests)
        self.assertNotIn("sealed_write", active.tests)
        source = (common.REPO_ROOT / "src/integration/tests/memory.c").read_text()
        self.assertIn('{ "sealed_fault_reclaim", test_sealed_fault_reclaim, 1 }', source)
        self.assertNotIn("static int64_t test_sealed_write(", source)

    def test_nx_fault_has_independent_reclaim_consumer(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        self.assertIn("nx_fault_reclaim", active.tests)
        self.assertNotIn("nx_stack_exec", active.tests)
        source = (common.REPO_ROOT / "src/integration/tests/memory.c").read_text()
        self.assertIn('{ "nx_fault_reclaim", test_nx_fault_reclaim, 1 }', source)
        self.assertNotIn("static int64_t test_nx_stack_exec(", source)

    def test_self_return_has_independent_reclaim_consumers(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        for name in ("self_unmap_reclaim", "self_stack_reclaim"):
            self.assertIn(name, active.tests)
        for name in ("self_unmap_return", "self_stack_return"):
            self.assertNotIn(name, active.tests)
        source = (common.REPO_ROOT / "src/integration/tests/memory.c").read_text()
        self.assertNotIn("static int64_t run_self_caps(", source)
        self.assertIn("static int64_t run_self_return_reclaim(", source)

    def test_copyout_has_independent_reclaim_consumer(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        self.assertIn("copyout_reclaim", active.tests)
        self.assertNotIn("copy_to_user", active.tests)
        source = (common.REPO_ROOT / "src/integration/tests/memory.c").read_text()
        self.assertNotIn("static int64_t test_copy_to_user(", source)
        self.assertIn("static int64_t test_copyout_reclaim(", source)

    def test_instruction_faults_have_independent_reclaim_consumers(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        for name in ("ud_fault_reclaim", "gp_fault_reclaim"):
            self.assertIn(name, active.tests)
        for name in ("ud", "gp"):
            self.assertNotIn(name, active.tests)
        source = (common.REPO_ROOT / "src/integration/tests/common.c").read_text()
        self.assertNotIn("integration_test_platform_run_guest(", source)
        self.assertIn("static int64_t run_instruction_fault_reclaim(", source)

    def test_early_wake_retires_generic_guest_runner(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        self.assertIn("wait_early_wake", active.tests)
        paths = ("src/integration/tests/wait_operation.c",
                 "src/integration/tests/common_arch.c", "include/integration/platform.h")
        for path in paths:
            source = (common.REPO_ROOT / path).read_text()
            self.assertNotIn("integration_test_platform_run_guest(", source)
            self.assertNotIn("do_test_ring3(", source)
        source = (common.REPO_ROOT / paths[0]).read_text()
        self.assertIn("integration_test_platform_drain_reclaim_quiescent(baseline)", source)

    def test_syscall_frame_has_private_consumer_outside_smoke(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        self.assertIn("syscall_frame_reclaim", active.tests)
        smoke = (common.REPO_ROOT / "src/arch/x86_64/bin/integration/common/ring3_smoke.nasm").read_text()
        self.assertNotIn("QEMU_SYSCALL_ABI_PROBE", smoke)
        frame = (common.REPO_ROOT / "src/arch/x86_64/bin/integration/common/ring3_syscall_frame.nasm").read_text()
        for value in ("0x1111111111111111", "0x2222222222222222", "0x3333333333333333",
                      "0x4444444444444444", "0x5555555555555555", "0x6666666666666666"):
            self.assertIn(value, frame)

    def test_ownership_reclaim_has_independent_guest(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        self.assertIn("ownership_reclaim", active.tests)
        smoke = (common.REPO_ROOT / "src/arch/x86_64/bin/integration/common/ring3_smoke.nasm").read_text()
        self.assertNotIn("SYSCALL_CAP_DERIVE", smoke)
        self.assertNotIn("SYSCALL_CAP_MOVE", smoke)
        source = (common.REPO_ROOT / "src/integration/tests/common.c").read_text()
        self.assertIn("incbin_extern(ring3_ownership);", source)
        ownership = source.split("static int64_t test_ownership_reclaim(void) {", 1)[1].split("static int64_t test_syscall_frame_reclaim", 1)[0]
        self.assertIn("run_supervisor_reclaim", ownership)
        self.assertIn("integration_test_platform_drain_reclaim(baseline)", ownership)

    def test_thread_control_and_debug_write_have_separate_consumers(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        self.assertNotIn("smoke", active.tests)
        for name in ("thread_control_reclaim", "debug_write_reclaim"):
            self.assertIn(name, active.tests)
        guest = (common.REPO_ROOT / "src/arch/x86_64/bin/integration/common/ring3_smoke.nasm").read_text()
        self.assertNotIn("SYSCALL_DEBUG_WRITE", guest)
        source = (common.REPO_ROOT / "src/integration/tests/common.c").read_text()
        self.assertIn("incbin_extern(ring3_debug_write);", source)
        for name in ("thread_control", "debug_write"):
            consumer = source.split("static int64_t test_" + name + "_reclaim(void) {", 1)[1].split("\n}", 1)[0]
            self.assertIn("run_supervisor_reclaim", consumer)
            self.assertIn("integration_test_platform_drain_reclaim(baseline)", consumer)

    def test_smoke_runnable_state_check_is_external(self) -> None:
        smoke = (common.REPO_ROOT / "src/arch/x86_64/bin/integration/common/ring3_smoke.nasm").read_text()
        self.assertNotIn("ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT", smoke)
        self.assertNotIn("%define THREAD_READY", smoke)
        self.assertNotIn("%define THREAD_RUNNING", smoke)
        self.assertIn("mov qword [rsi], CHILD_PROGRESS_VALUE", smoke)
        for operation in ("THREAD_SUSPEND", "THREAD_RESUME", "THREAD_TERMINATE"):
            self.assertIn("ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_" + operation, smoke)
        fixture = (common.REPO_ROOT / "user/integration/root_bundle/thread_lifecycle.c").read_text()
        self.assertIn("state != ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_RUNNABLE", fixture)
        self.assertIn("&& state != ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_RUNNING) finish(153)", fixture)

    def test_cross_process_thread_control_has_public_consumer(self) -> None:
        fixture = (common.REPO_ROOT / "user/integration/root_bundle/thread_lifecycle.c").read_text()
        self.assertIn("cross_process_thread_control(facts.root_resource_domain);", fixture)
        self.assertIn(".process = child_process", fixture)
        self.assertIn(".initial_argument1 = CHILD_STACK", fixture)
        self.assertIn("ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT", fixture)
        self.assertIn("ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_LAST_THREAD", fixture)
        self.assertIn("__atomic_load_n(progress, __ATOMIC_ACQUIRE)", fixture)
        private = (common.REPO_ROOT / "src/integration/tests/common.c").read_text()
        self.assertIn("test_thread_control_reclaim", private)
        self.assertIn("integration_test_platform_drain_reclaim(baseline)", private)

    def test_cross_process_thread_control_smp2_keeps_public_oracle(self) -> None:
        single = config.debug_profile("root-thread-lifecycle")
        dual = config.debug_profile("root-thread-lifecycle-smp2")
        self.assertEqual(single["conditions"], dual["conditions"])
        single_environment = single["environment"]
        dual_environment = dual["environment"]
        assert isinstance(single_environment, dict) and isinstance(dual_environment, dict)
        single_environment, dual_environment = dict(single_environment), dict(dual_environment)
        self.assertEqual(single_environment.pop("ZERO_QEMU_SMP"), "1")
        self.assertEqual(dual_environment.pop("ZERO_QEMU_SMP"), "2")
        self.assertEqual(single_environment, dual_environment)

    def test_smoke_observes_cross_process_worker_execution(self) -> None:
        smoke = (common.REPO_ROOT / "src/arch/x86_64/bin/integration/common/ring3_smoke.nasm").read_text()
        self.assertIn("mov qword [rsi], CHILD_PROGRESS_VALUE", smoke)
        self.assertRegex(smoke, r"mov rax, \[CHILD_PROGRESS_PARENT\]\s+cmp rax, CHILD_PROGRESS_VALUE\s+je .child_progress_observed\s+test rax, rax")
        self.assertIn("mov [rsp + 80], rax", smoke)
        self.assertIn("SYSCALL_CLOCK_MONOTONIC", smoke)
        self.assertIn("jae child_progress_failed", smoke)
        failure = smoke.split("child_progress_failed:", 1)[1].split("failed:", 1)[0]
        self.assertIn("ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_TERMINATE", failure)
        self.assertRegex(smoke, r"SYSCALL_MEMORY_MAP\s+mov rdi, r14\s+mov rsi, CHILD_PROGRESS_PARENT\s+mov rdx, MEMORY_PROT_READ\s+int 0x80")
        self.assertRegex(smoke, r"SYSCALL_MEMORY_UNMAP\s+mov rdi, r14\s+int 0x80")
        teardown = smoke.split(".child_ran:", 1)[1]
        self.assertLess(teardown.index("SYSCALL_MEMORY_UNMAP"), teardown.index("ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_TERMINATE"))

    def test_thread_control_has_case_local_reclaim_consumer(self) -> None:
        source = (common.REPO_ROOT / "src/integration/tests/common.c").read_text()
        smoke = source.split("static int64_t test_thread_control_reclaim(void) {", 1)[1].split("static int64_t test_debug_write_reclaim", 1)[0]
        self.assertIn("uint64_t baseline = buddy_allocated_pages();", smoke)
        self.assertIn("integration_test_platform_drain_reclaim(baseline)", smoke)
        self.assertIn("return status;", smoke)
        supervisor = source.split("static int64_t run_supervisor_reclaim", 1)[1].split("static int64_t test_thread_control_reclaim", 1)[0]
        self.assertIn("bool dead_valid = process_state_load(process) == PROCESS_DEAD", supervisor)
        self.assertIn("!process->address_space.pgd && !process->resource_account", supervisor)
        self.assertIn("status == 0 && dead_valid", supervisor)

    def test_supervisor_reclaim_is_owned_by_common_consumer(self) -> None:
        source = (common.REPO_ROOT / "src/integration/tests/common.c").read_text()
        self.assertIn("static int64_t run_supervisor_reclaim(", source)
        observer = source.split("static int64_t run_supervisor_reclaim(", 1)[1].split("static int64_t test_thread_control_reclaim", 1)[0]
        self.assertIn("integration_test_platform_start_supervised_smoke(payload,", observer)
        self.assertIn("integration_test_platform_wait_process_death(process)", observer)
        for assertion in ("PROCESS_DEAD", "ADDRESS_SPACE_DEAD", "process->thread_count",
                          "process->address_space.active_refs", "!process->address_space.pgd",
                          "!process->resource_account", "list_empty(&process->address_space.mappings)"):
            self.assertIn(assertion, observer)
        self.assertLess(observer.index("bool dead_valid"), observer.index("kobject_put(&process->object)"))
        for name in ("thread_control", "debug_write", "ownership"):
            consumer = source.split("static int64_t test_" + name + "_reclaim(void) {", 1)[1].split("\n}", 1)[0]
            self.assertIn("run_supervisor_reclaim(", consumer)
            self.assertLess(consumer.index("run_supervisor_reclaim("), consumer.index("integration_test_platform_drain_reclaim(baseline)"))
        arch = (common.REPO_ROOT / "src/integration/tests/common_arch.c").read_text()
        launcher = arch.split("process_t *integration_test_platform_start_supervised_smoke(", 1)[1].split("static memory_object_t *test_map_control_page", 1)[0]
        self.assertIn("return process;", launcher)
        self.assertNotIn("dead_valid", launcher)
        self.assertNotIn("kobject_put(&process->object)", launcher)

    def test_supervisor_child_fault_has_private_reclaim_consumer(self) -> None:
        source = (common.REPO_ROOT / "src/integration/tests/common.c").read_text()
        self.assertIn("static int64_t test_supervisor_child_fault_reclaim(void)", source)
        consumer = source.split("static int64_t test_supervisor_child_fault_reclaim(void)", 1)[1].split("static int64_t test_syscall_frame_reclaim", 1)[0]
        self.assertIn("&__ring3_ud, incbin_sizeof(ring3_ud)", consumer)
        self.assertIn("status == 121", consumer)
        self.assertIn("PROCESS_DEAD", consumer)
        self.assertIn("ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL", consumer)
        self.assertLess(consumer.index("bool dead_valid"), consumer.index("kobject_put(&process->object)"))
        self.assertLess(consumer.index("kobject_put(&process->object)"), consumer.index("integration_test_platform_drain_reclaim(baseline)"))
        self.assertIn("supervisor_child_fault_reclaim", catalog.discover(common.REPO_ROOT, "active").tests)

    def test_debug_write_uses_production_authorization(self) -> None:
        transport = (common.REPO_ROOT / "src/arch/x86_64/integration/syscall_transport.c").read_text()
        self.assertNotIn("SYSCALL_DEBUG_WRITE", transport)
        self.assertNotIn("integration_test_debug_write", transport)
        for probe in ("QEMU_COPY_TO_USER_PROBE", "QEMU_SYSCALL_ABI_PROBE"):
            self.assertIn(probe, transport)
        worker = (common.REPO_ROOT / "src/arch/x86_64/bin/integration/thread/ring3_thread_exit.nasm").read_text()
        self.assertIn("cmp rax, -SYSCALL_EPERM", worker)
        self.assertIn("jne debug_authorization_failed", worker)

    def test_remote_stop_has_private_last_thread_reclaim_consumer(self) -> None:
        source = (common.REPO_ROOT / "src/integration/tests/thread.c").read_text()
        consumer = source.split("static int64_t test_remote_stop(void)", 1)[1].split("static int64_t test_thread_reap_while_address_space_resident", 1)[0]
        self.assertIn("bool dead_valid", consumer)
        for value in ("PROCESS_DEAD", "ADDRESS_SPACE_DEAD", "process->thread_count",
                      "process->address_space.active_refs", "!process->address_space.pgd",
                      "!process->resource_account", "list_empty(&process->address_space.mappings)",
                      "thread_resume(thread, token_a) != -ESTALE", "thread_resume(thread, token_b)"):
            self.assertIn(value, consumer)
        self.assertLess(consumer.index("bool dead_valid"), consumer.index("kobject_put(&process->object)"))
        self.assertLess(consumer.index("kobject_put(&process->object)"), consumer.index("integration_test_platform_drain_reclaim(baseline)"))

    def test_thread_create_rejections_are_external_to_smoke(self) -> None:
        smoke = (common.REPO_ROOT / "src/arch/x86_64/bin/integration/common/ring3_smoke.nasm").read_text()
        self.assertNotIn("mov dword [rsp + 0], 95", smoke)
        self.assertNotIn("mov word [rsp + 4], 3", smoke)
        self.assertNotIn("mov word [rsp + 6], 1", smoke)
        self.assertNotRegex(smoke, r"mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE\s+mov rdi, 0x500000")
        fixture = (common.REPO_ROOT / "user/integration/root_bundle/thread_lifecycle.c").read_text()
        for check in ("0x500000, 0) != pointer_error", "request.size = sizeof(request) - 1;",
                      "request.version = UINT16_MAX;", "request.flags = 1;"):
            self.assertIn(check, fixture)
        self.assertIn("ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND", smoke)
        self.assertIn("ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_TERMINATE", smoke)

    def test_smoke_keeps_dual_tokens_without_public_suspended_assertions(self) -> None:
        smoke = (common.REPO_ROOT / "src/arch/x86_64/bin/integration/common/ring3_smoke.nasm").read_text()
        control = smoke.split("\tmov r15, 34\n", 1)[1].split("\tmov r15, 35\n", 1)[0]
        self.assertNotIn("ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT", control)
        self.assertEqual(control.count("mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND"), 2)
        self.assertEqual(control.count("mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME"), 2)
        for operation in ("mov rbp, rax", "mov r10, rax", "mov rsi, rbp", "mov rsi, r10"):
            self.assertIn(operation, control)
        fixture = (common.REPO_ROOT / "user/integration/root_bundle/thread_lifecycle.c").read_text()
        self.assertIn("ZERO_THREAD_LIFECYCLE_BAD_EXPECTATION", fixture)
        self.assertIn("!= expected) finish(151)", fixture)
        self.assertIn("first == second", fixture)
        self.assertIn("__atomic_load_n(&ran, __ATOMIC_ACQUIRE) != 0", fixture)

    def test_smoke_memory_prefix_only_prepares_its_readonly_source(self) -> None:
        smoke = (common.REPO_ROOT / "src/arch/x86_64/bin/integration/common/ring3_ownership.nasm").read_text()
        prefix = smoke.split("\tmov r15, 20\n", 1)[0]
        self.assertNotIn("SYSCALL_MEMORY_PROTECT", prefix)
        self.assertIn("SYSCALL_MEMORY_SEAL", prefix)
        self.assertIn("mov r10, MEMORY_SEAL_NO_WRITE", prefix)
        self.assertRegex(prefix, r"mov rax, SYSCALL_MEMORY_MAP\s+mov rdi, r12\s+mov rsi, 0x700000\s+mov rdx, MEMORY_PROT_READ\s+int 0x80")
        fixture = (common.REPO_ROOT / "user/integration/root_bundle/memory_object.c").read_text()
        self.assertIn("ZERO_MEMORY_OBJECT_BAD_EXPECTATION", fixture)
        self.assertIn("MEMORY_SEAL_NO_WRITE", fixture)
        self.assertIn("!= expected) finish(137)", fixture)
        self.assertIn("SYSCALL_CAP_DERIVE", smoke)
        self.assertIn("SYSCALL_CAP_MOVE", smoke)

    def test_smoke_does_not_exhaust_the_shared_domain_quota(self) -> None:
        smoke = (common.REPO_ROOT / "src/arch/x86_64/bin/integration/common/ring3_ownership.nasm").read_text()
        self.assertNotIn(".fill_cap_quota:", smoke)
        self.assertNotIn(".close_cap_fillers:", smoke)
        self.assertIn("SYSCALL_CAP_MOVE", smoke)
        transfer = smoke.split("\tmov r15, 25\n", 1)[1].split("\tmov r15, 26\n", 1)[0]
        for operation in ("mov rax, SYSCALL_CAP_DUPLICATE", "mov rbx, rax",
                          "mov rax, SYSCALL_CAP_MOVE", "mov rax, SYSCALL_CAP_CLOSE", "mov rdi, rbx"):
            self.assertIn(operation, transfer)
        self.assertIn("ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE", smoke)
        fixture = (common.REPO_ROOT / "user/integration/root_bundle/cap_quota_move.c").read_text()
        for check in (".cap_entry_quota = 8", "ZERO_CAP_QUOTA_MOVE_BAD_EXPECTATION",
                      "ZERO_CAP_QUOTA_CLOSE_BAD_EXPECTATION", "RESTORED_ACCEPT"):
            self.assertIn(check, fixture)

    def test_wait_fixture_is_independent_of_syscall_transport(self) -> None:
        wait = (common.REPO_ROOT / "src/integration/tests/wait_operation.c").read_text()
        self.assertNotIn("syscall_transport", wait)
        self.assertNotIn("integration_test_wait_syscall_override", wait)
        for path in ("src/arch/x86_64/integration/syscall_transport.c",
                     "src/arch/x86_64/integration/syscall_transport.h"):
            self.assertNotIn("yield_override", (common.REPO_ROOT / path).read_text())
        hooks = (common.REPO_ROOT / "src/integration/hooks.c").read_text()
        self.assertIn("integration_test_wait_yield_override", hooks)
        self.assertIn("integration_test_syscall_transport_dispatch", hooks)

    def test_catalog_discovers_profile_specific_counts(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        endpoint = catalog.discover(common.REPO_ROOT, "endpoint-only")
        # 公共ABI case逐片转为外置bundle consumer；此处核对剩余内部active集合。
        self.assertEqual(active.discovered_count, 52)
        self.assertEqual(endpoint.discovered_count, 2)
        self.assertNotEqual(active.identity, endpoint.identity)

    def test_build_result_catalog_entry_is_required_shape(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        self.assertEqual(active.schema, "scaffold.test-catalog.v1")
        self.assertEqual(active.discovered_count, len(active.tests))

    def test_resolves_and_records_typed_overrides(self) -> None:
        profile = config.debug_profile("qemu-topology")
        original = profile["run"]
        resolved, overrides = debug.resolve_run_spec(
            "qemu-topology", profile,
            arguments(accel="kvm", cpu="max", smp=8, qemu_timeout=45),
        )
        assert isinstance(original, dict)
        assert isinstance(resolved, dict)
        self.assertEqual(overrides, {
            "qemu_accel": "kvm",
            "qemu_cpu": "max",
            "qemu_smp": 8,
            "qemu_timeout_seconds": 45,
        })
        self.assertEqual(resolved["qemu_accel"], "kvm")
        self.assertEqual(resolved["qemu_smp"], 8)
        self.assertEqual(original["qemu_smp"], 4)
        self.assertNotEqual(common.value_identity(original), common.value_identity(resolved))

    def test_fatal_target_count_follows_smp_override(self) -> None:
        profile = config.debug_profile("qemu-release-fatal-stop")
        resolved, _ = debug.resolve_run_spec(
            "qemu-release-fatal-stop", profile, arguments(smp=8),
        )
        assert isinstance(resolved, dict)
        self.assertEqual(resolved["fatal_target_policy"], "all-remote")
        self.assertEqual(resolved["expected_fatal_targets"], 7)

    def test_rejects_overrides_for_non_integration_profile(self) -> None:
        profile = config.debug_profile("production-isolation-reject-smoke")
        with self.assertRaisesRegex(config.ConfigError, "does not accept"):
            debug.resolve_run_spec(
                "production-isolation-reject-smoke", profile, arguments(smp=8),
            )

    def test_rejects_invalid_override_after_resolution(self) -> None:
        profile = config.debug_profile("qemu-topology")
        with self.assertRaisesRegex(config.ConfigError, "must be positive"):
            debug.resolve_run_spec(
                "qemu-topology", profile, arguments(smp=0),
            )
        with self.assertRaisesRegex(config.ConfigError, r"\[1, 256\]"):
            debug.resolve_run_spec(
                "qemu-topology", profile, arguments(smp=257),
            )

    def test_rejects_impossible_fixed_fatal_target_count(self) -> None:
        profile = config.debug_profile("qemu-partial-ap-fatal-stop")
        with self.assertRaisesRegex(config.ConfigError, "fewer than qemu_smp"):
            debug.resolve_run_spec(
                "qemu-partial-ap-fatal-stop", profile, arguments(smp=1),
            )

    def test_host_identity_has_stable_top_level_shape(self) -> None:
        identity = common.host_identity()
        self.assertEqual(
            set(identity), {"system", "release", "machine", "cpu", "kvm_modules"},
        )

    def test_rerun_argv_preserves_explicit_overrides(self) -> None:
        argv = ["./scaffold", "debug", "qemu-topology"]
        debug.append_run_overrides(argv, {
            "qemu_accel": "kvm",
            "qemu_cpu": "max,-vmx",
            "qemu_smp": 8,
            "qemu_timeout_seconds": 60,
        })
        self.assertEqual(argv, [
            "./scaffold", "debug", "qemu-topology",
            "--accel", "kvm", "--cpu", "max,-vmx",
            "--smp", "8", "--qemu-timeout", "60",
        ])

    def test_rerun_argv_preserves_prepare_overrides_in_source_order(self) -> None:
        argv = ["./scaffold", "debug", "qemu-integration-auto-prepare"]
        debug.append_prepare_overrides(argv, arguments(
            network_policy="deny",
            add_source=[
                "ovmf=project:cache/first.fd",
                "ovmf=file:///tmp/second.fd",
            ],
        ))
        self.assertEqual(argv[-6:], [
            "--network-policy", "deny",
            "--add-source", "ovmf=project:cache/first.fd",
            "--add-source", "ovmf=file:///tmp/second.fd",
        ])

    def test_resolves_runtime_test_overrides(self) -> None:
        profile = config.debug_profile("qemu-integration")
        resolved, overrides = debug.resolve_run_spec(
            "qemu-integration", profile,
            arguments(seed=9, iterations=3, inject="boundary,sched-commit"),
        )
        assert isinstance(resolved, dict)
        self.assertEqual(resolved["seed"], 9)
        self.assertEqual(resolved["iterations"], 3)
        self.assertEqual(resolved["inject"], ["boundary", "sched-commit"])
        self.assertEqual(overrides["inject"], ["boundary", "sched-commit"])

    def test_issued_diagnostic_intent_taints_unless_no_pass_outcome(self) -> None:
        issued = {"diagnostic_intent": {"status": "issued"}}
        self.assertTrue(debug._diagnostic_tainted(issued))
        not_issued = {"diagnostic_intent": {"status": "not-issued"}}
        self.assertFalse(debug._diagnostic_tainted(not_issued))
        self.assertFalse(debug._diagnostic_tainted(None))

    def test_declared_no_pass_diagnostic_outcome_is_not_tainted(self) -> None:
        capture = {
            "runner_receipt": {"expected_outcome": "deadline-nmi"},
            "diagnostic_intent": {"status": "issued"},
        }
        self.assertFalse(debug._diagnostic_tainted(capture))

    def test_unexpected_outcome_with_issued_intent_is_tainted(self) -> None:
        capture = {
            "runner_receipt": {"expected_outcome": "pass"},
            "diagnostic_intent": {"status": "issued"},
        }
        self.assertTrue(debug._diagnostic_tainted(capture))


class DebugAutoPrepareTests(unittest.TestCase):
    def test_condition_failure_keeps_runner_receipt_classification(self) -> None:
        receipt = {"runner_timed_out": False, "runner_receipt": {}}
        cases = (
            (0, False, "FAIL", receipt, "FAIL", "condition-failure"),
            (3, False, "FAIL", receipt, "FAIL", "runner-failure"),
            (3, False, "PASS", None, "FAIL", "runner-failure"),
            (0, True, "PASS", receipt, "TIMEOUT", "timeout"),
            (0, False, "ERROR", receipt, "ERROR", "protocol-error"),
            (0, False, "PASS", receipt, "PASS", None),
        )
        for exit_code, timed_out, condition_status, capture, expected_status, signal in cases:
            with self.subTest(exit_code=exit_code, condition=condition_status,
                              timed_out=timed_out, receipt=capture is not None), \
                    tempfile.TemporaryDirectory(dir=common.REPO_ROOT / "output") as directory:
                result_dir = Path(directory) / "result"
                result_dir.mkdir()
                output = io.StringIO()
                command_result = common.CommandResult(["runner"], exit_code, 0.1, timed_out)
                with mock.patch("debug.config.debug_profile",
                                return_value=self._minimal_auto_profile()), \
                        mock.patch("debug.common.make_result_dir", return_value=result_dir), \
                        mock.patch("debug.common.new_run_id", return_value="terminal-reporting"), \
                        mock.patch("debug.common.git_identity", return_value={}), \
                        mock.patch("debug.common.print_result_path"), \
                        mock.patch("debug._run_backend", return_value=command_result), \
                        mock.patch("debug._finalize_evidence", return_value=capture), \
                        mock.patch("debug.conditions.evaluate", return_value=[{
                            "condition_id": "main_status", "status": condition_status,
                            "required": True,
                        }]), contextlib.redirect_stdout(output):
                    status = debug.run(arguments(profile="host-unittest", output="quiet"))
                manifest = json.loads((result_dir / "manifest.json").read_text())
                self.assertEqual(status, 0 if expected_status == "PASS" else 1)
                self.assertEqual(manifest["status"], expected_status)
                self.assertEqual(manifest["initial_signal"], signal)
                self.assertEqual(manifest["receipt_preserved"], capture is not None)
                self.assertFalse(manifest["evidence_preserved"])
                if capture is not None:
                    self.assertIn("runner receipt retained", output.getvalue())
                    self.assertNotIn("evidence: unavailable", output.getvalue())
                else:
                    self.assertIn("no preserved runner receipt or bulk evidence", output.getvalue())
                self.assertNotIn("runner failed before creating", output.getvalue())

    @staticmethod
    def _minimal_auto_profile() -> dict[str, object]:
        return {
            "kind": "host",
            "backend": "host-unittest",
            "compiler": "gcc",
            "build_mode": "debug",
            "build": "",
            "build_policy": "ensure",
            "timeout_seconds": 1,
            "prepare_policy": "ensure",
            "network_policy": "allow-https",
            "execution_inputs": {
                "firmware": {
                    "input_owner": "prepared-resource",
                    "resource": "ovmf",
                    "consumer_role": "qemu-pflash-code",
                },
            },
        }

    def _run_auto_prepare_failure(
        self, failure: BaseException,
    ) -> tuple[int, dict[str, object], prepare_transaction.ResolvedPreparePlan]:
        profile_name = "qemu-integration-auto-prepare"
        profile = config.debug_profile(profile_name)
        plan = debug._resolve_auto_prepare_plan(profile_name, profile)
        assert plan is not None
        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("debug.config.debug_profile",
                            return_value=self._minimal_auto_profile()), \
                    mock.patch("debug.common.make_result_dir", return_value=result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="auto-terminal"), \
                    mock.patch("debug.common.git_identity", return_value={}), \
                    mock.patch("debug._resolve_auto_prepare_plan", return_value=plan), \
                    mock.patch("debug._execute_auto_prepare", side_effect=failure), \
                    mock.patch("debug.common.print_result_path"):
                status = debug.run(arguments(profile=profile_name, output="quiet"))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        return status, manifest, plan

    def test_interactive_overrides_prepend_sources_and_change_plan_identity(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        profile = config.debug_profile(profile_name)
        default = debug._resolve_auto_prepare_plan(profile_name, profile)
        overridden = debug._resolve_auto_prepare_plan(
            profile_name, profile, "deny", [
                "ovmf=project:cache/first.fd",
                "ovmf=file:///tmp/second.fd",
            ],
        )
        assert default is not None and overridden is not None
        self.assertEqual(overridden.network_policy, "deny")
        self.assertEqual(
            [source.locator for source in overridden.sources[:2]],
            ["project:cache/first.fd", "file:///tmp/second.fd"],
        )
        self.assertNotEqual(default.identity, overridden.identity)

    def test_noninteractive_profiles_reject_prepare_overrides(self) -> None:
        for profile_name in (
            "qemu-integration", "qemu-integration-auto-prepare-offline",
            "host-unittest",
        ):
            with self.subTest(profile=profile_name), self.assertRaisesRegex(
                config.ConfigError, "does not accept Prepare overrides",
            ):
                debug._resolve_auto_prepare_plan(
                    profile_name, config.debug_profile(profile_name), "deny", [],
                )

    def test_manual_override_is_rejected_before_result_initialization(self) -> None:
        with mock.patch("debug.common.make_result_dir") as make_result_dir, \
                mock.patch("debug.catalog.discover") as discover:
            status = debug.run(arguments(
                profile="qemu-integration", network_policy="deny", add_source=[],
            ))
        self.assertEqual(status, 1)
        make_result_dir.assert_not_called()
        discover.assert_not_called()

    def test_interactive_rejects_wrong_resource_selector(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        with self.assertRaisesRegex(config.ConfigError, "must use ovmf"):
            debug._resolve_auto_prepare_plan(
                profile_name, config.debug_profile(profile_name), None,
                ["other=project:cache/OVMF.fd"],
            )

    def _run_auto_prepare_after_handoff(
        self, failure_site: str | None,
    ) -> tuple[int | None, mock.Mock, mock.Mock, dict[str, object] | None]:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )
        typed = mock.Mock(spec=prepared_input.PreparedInput)
        typed.record_identity = "a" * 64
        typed.close.side_effect = prepared_input.PreparedInputError("injected close") \
            if failure_site is not None else None
        backend = mock.Mock(return_value=common.CommandResult(["runner"], 0, 0.1, False))

        class BrokenEnvironmentKeys:
            def __iter__(self):
                raise RuntimeError("environment construction failed")

        def write_json(_path: Path, value: object) -> None:
            if failure_site == "manifest" and isinstance(value, dict):
                terminal = value.get("prepare_terminal")
                if isinstance(terminal, dict) and terminal.get("kind") == "RESULT":
                    raise RuntimeError("manifest write failed")
            real_write_json(_path, value)

        print_effect = RuntimeError("print failed") if failure_site == "print" else None
        real_write_json = common.write_json
        with tempfile.TemporaryDirectory(dir=common.REPO_ROOT / "output") as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("debug.config.debug_profile",
                            return_value=self._minimal_auto_profile()), \
                    mock.patch("debug.common.make_result_dir", return_value=result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="auto-ownership"), \
                    mock.patch("debug.common.git_identity", return_value={}), \
                    mock.patch("debug.common.write_json", side_effect=write_json), \
                    mock.patch("debug.common.print_result_path"), \
                    mock.patch("debug._resolve_auto_prepare_plan", return_value=plan), \
                    mock.patch("debug._execute_auto_prepare", return_value=(result, typed)), \
                    mock.patch("debug._run_backend", backend), \
                    mock.patch("debug._finalize_evidence", return_value=None), \
                    mock.patch("debug.conditions.evaluate", return_value=[]), \
                    mock.patch(
                        "debug.DEBUG_ENV_KEYS",
                        BrokenEnvironmentKeys() if failure_site == "environment"
                        else debug.DEBUG_ENV_KEYS,
                    ), mock.patch("builtins.print", side_effect=print_effect):
                if failure_site is None:
                    status = debug.run(arguments(profile=profile_name, output="quiet"))
                    manifest = json.loads((result_dir / "manifest.json").read_text())
                    return status, typed, backend, manifest
                with self.assertRaisesRegex(RuntimeError, failure_site):
                    debug.run(arguments(profile=profile_name, output="quiet"))
        return None, typed, backend, None

    def test_auto_prepare_interrupts_publish_frozen_terminal(self) -> None:
        late_interrupt = KeyboardInterrupt()
        late_interrupt.__context__ = prepare_transaction.PrepareInterrupted(
            "HOST_TERMINATION",
        )
        cases = (
            (prepare_transaction.PrepareInterrupted("HOST_TERMINATION"),
             "HOST_TERMINATION"),
            (common.HostTerminationInterrupt(), "HOST_TERMINATION"),
            (KeyboardInterrupt(), "USER_INTERRUPT"),
            (late_interrupt, "HOST_TERMINATION"),
        )
        for failure, reason in cases:
            with self.subTest(reason=reason):
                status, manifest, plan = self._run_auto_prepare_failure(failure)
                self.assertEqual(status, 130)
                self.assertEqual(manifest["status"], "INTERRUPTED")
                self.assertEqual(manifest["initial_signal"], "host-signal")
                self.assertEqual(manifest["prepare_terminal"], {
                    "kind": "INTERRUPTED",
                    "plan_identity": plan.identity,
                    "result_identity": None,
                    "reason": reason,
                    "cas_postcondition": "REVALIDATION_REQUIRED",
                })

    def test_auto_prepare_effect_failures_publish_exact_closed_reason(self) -> None:
        cases = (
            (prepare_store.PrepareStoreInitError("init"),
             "NOT_STARTED", "STORE_INIT_FAILED", "UNOBSERVED"),
            (prepare_store.PrepareLockUnavailable("lock"),
             "NOT_STARTED", "LOCK_UNAVAILABLE", "UNOBSERVED"),
            (prepare_store.PrepareStoreInvalid("store"),
             "NOT_STARTED", "STORE_INVALID", "UNOBSERVED"),
            (debug.PrepareResultPublicationError("records"),
             "RESULT_ERROR", "RESULT_PUBLICATION_FAILED", "REVALIDATION_REQUIRED"),
            (prepare_store.PrepareStagingCleanupError("cleanup"),
             "RESULT_ERROR", "STAGING_CLEANUP_FAILED", "REVALIDATION_REQUIRED"),
            (prepare_transaction.PrepareInterruptQuiesceError("quiesce"),
             "RESULT_ERROR", "INTERRUPT_QUIESCE_FAILED", "REVALIDATION_REQUIRED"),
            (prepare_store.PrepareUnlockError("unlock"),
             "RESULT_ERROR", "UNLOCK_FAILED", "REVALIDATION_REQUIRED"),
        )
        for failure, kind, reason, postcondition in cases:
            with self.subTest(reason=reason):
                status, manifest, plan = self._run_auto_prepare_failure(failure)
                self.assertEqual(status, 1)
                self.assertEqual(manifest["status"], "ERROR")
                self.assertEqual(manifest["prepare_terminal"], {
                    "kind": kind,
                    "plan_identity": plan.identity,
                    "result_identity": None,
                    "reason": reason,
                    "cas_postcondition": postcondition,
                })

    def test_auto_prepare_real_store_error_is_not_forged_as_result_publication(self) -> None:
        status, manifest, _plan = self._run_auto_prepare_failure(
            prepare_store.PreparePublicationError("CAS write failed"),
        )
        self.assertEqual(status, 1)
        self.assertEqual(manifest["status"], "ERROR")
        self.assertIsNone(manifest["prepare_terminal"])
        self.assertNotEqual(
            manifest.get("prepare_terminal"),
            {"reason": "RESULT_PUBLICATION_FAILED"},
        )

    def test_auto_ensure_cas_symlink_publishes_result_and_never_runs_consumer(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        profile = self._minimal_auto_profile()
        resource = config.prepare_resources()["ovmf"]
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            result_dir = root / "result"
            result_dir.mkdir()
            managed = prepare_store.PrepareStore(root).ensure_resource(
                "ovmf", prepare_model.encode_resource_identity(resource.identity),
            )
            managed.object_path.symlink_to(root / "outside.fd")
            with mock.patch("debug.config.debug_profile", return_value=profile), \
                    mock.patch("debug.config.prepare_resources",
                               return_value={"ovmf": resource}), \
                    mock.patch("debug.common.REPO_ROOT", root), \
                    mock.patch("debug.common.make_result_dir", return_value=result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="cas-symlink"), \
                    mock.patch("debug.common.git_identity", return_value={}), \
                    mock.patch("debug.common.print_result_path"), \
                    mock.patch("debug._run_backend") as backend:
                status = debug.run(arguments(profile=profile_name, output="quiet"))
            manifest = json.loads((result_dir / "manifest.json").read_text())
            result = json.loads((result_dir / "result.json").read_text())
        self.assertEqual(status, 1)
        self.assertEqual(manifest["prepare_terminal"]["kind"], "RESULT")
        self.assertEqual(result["resolution"], "PUBLICATION_ERROR")
        self.assertFalse(result["consumer_allowed"])
        backend.assert_not_called()

    def test_auto_prepared_input_closes_on_pre_backend_failures(self) -> None:
        for failure_site in ("manifest", "environment", "print"):
            with self.subTest(failure_site=failure_site):
                status, typed, backend, _manifest = self._run_auto_prepare_after_handoff(
                    failure_site,
                )
                self.assertIsNone(status)
                typed.close.assert_called_once_with()
                backend.assert_not_called()

    def test_auto_prepared_input_closes_once_after_normal_backend(self) -> None:
        status, typed, backend, manifest = self._run_auto_prepare_after_handoff(None)
        self.assertEqual(status, 0)
        typed.close.assert_called_once_with()
        backend.assert_called_once()
        assert manifest is not None
        self.assertNotIn("prepared_input_cleanup_error", manifest)

    def test_backend_terminal_survives_prepared_input_cleanup_failure(self) -> None:
        for exit_code in (0, 9):
            with self.subTest(exit_code=exit_code):
                profile_name = "qemu-integration-auto-prepare"
                plan = debug._resolve_auto_prepare_plan(
                    profile_name, config.debug_profile(profile_name),
                )
                assert plan is not None
                result = prepare_transaction._make_result(
                    plan, "REUSED", {"kind": "CAS"}, False,
                    "EXACT", (), Path("object"),
                )
                typed = mock.Mock(spec=prepared_input.PreparedInput)
                typed.record_identity = "a" * 64
                typed.close.side_effect = prepared_input.PreparedInputError("injected close")
                command_result = common.CommandResult(["runner"], exit_code, 0.25, False)
                capture = {"runner_timed_out": False, "runner_receipt": {}}
                with tempfile.TemporaryDirectory(
                    dir=common.REPO_ROOT / "output",
                ) as directory:
                    result_dir = Path(directory) / "result"
                    result_dir.mkdir()
                    with mock.patch("debug.config.debug_profile",
                                    return_value=self._minimal_auto_profile()), \
                            mock.patch("debug.common.make_result_dir",
                                       return_value=result_dir), \
                            mock.patch("debug.common.new_run_id",
                                       return_value="cleanup-terminal"), \
                            mock.patch("debug.common.git_identity", return_value={}), \
                            mock.patch("debug.common.print_result_path"), \
                            mock.patch("debug._resolve_auto_prepare_plan",
                                       return_value=plan), \
                            mock.patch("debug._execute_auto_prepare",
                                       return_value=(result, typed)), \
                            mock.patch("debug._run_backend",
                                       return_value=command_result), \
                            mock.patch("debug._finalize_evidence",
                                       return_value=capture) as finalize, \
                            mock.patch("debug.conditions.evaluate",
                                       return_value=[]) as evaluate:
                        status = debug.run(arguments(profile=profile_name, output="quiet"))
                    manifest = json.loads((result_dir / "manifest.json").read_text())
                self.assertEqual(status, 1)
                self.assertEqual(manifest["status"], "ERROR")
                self.assertEqual(manifest["exit_code"], exit_code)
                self.assertEqual(manifest["capture"], capture)
                self.assertEqual(manifest["prepared_input_cleanup_error"], {
                    "type": "PreparedInputError",
                    "message": "injected close",
                })
                self.assertNotIn("launch_error", manifest)
                finalize.assert_called_once()
                evaluate.assert_called_once()

    def test_backend_exception_remains_primary_after_cleanup_failure(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )
        typed = mock.Mock(spec=prepared_input.PreparedInput)
        typed.record_identity = "a" * 64
        typed.close.side_effect = prepared_input.PreparedInputError("injected close")
        with tempfile.TemporaryDirectory(dir=common.REPO_ROOT / "output") as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("debug.config.debug_profile",
                            return_value=self._minimal_auto_profile()), \
                    mock.patch("debug.common.make_result_dir", return_value=result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="backend-primary"), \
                    mock.patch("debug.common.git_identity", return_value={}), \
                    mock.patch("debug.common.print_result_path"), \
                    mock.patch("debug._resolve_auto_prepare_plan", return_value=plan), \
                    mock.patch("debug._execute_auto_prepare", return_value=(result, typed)), \
                    mock.patch("debug._run_backend", side_effect=RuntimeError("backend failed")), \
                    mock.patch("debug._finalize_evidence") as finalize:
                status = debug.run(arguments(profile=profile_name, output="quiet"))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        self.assertEqual(status, 1)
        self.assertEqual(manifest["launch_error"], "backend failed")
        self.assertNotIn("prepared_input_cleanup_error", manifest)
        finalize.assert_not_called()
        typed.close.assert_called_once_with()

    def test_running_manifest_exists_before_build_effect(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            result_dir = root / "result"

            def make_result_dir(_kind: str, _run_id: str) -> Path:
                result_dir.mkdir()
                return result_dir

            def fail_build(_arguments: argparse.Namespace) -> int:
                manifest = json.loads((result_dir / "manifest.json").read_text())
                self.assertEqual(manifest["status"], "RUNNING")
                self.assertIsNone(manifest["prepare_terminal"])
                return 7

            with mock.patch("debug.common.make_result_dir", side_effect=make_result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="debug-test"), \
                    mock.patch("debug.common.git_identity", return_value={}), \
                    mock.patch("debug.build.run", side_effect=fail_build):
                status = debug.run(arguments(
                    profile="qemu-integration-auto-prepare", output="quiet",
                    build_policy="ensure",
                ))
            self.assertEqual(status, 7)

    def test_manual_profile_does_not_resolve_prepare(self) -> None:
        profile = config.debug_profile("qemu-integration")
        with mock.patch("debug.config.prepare_resources") as resources, \
                mock.patch.object(prepare_transaction, "resolve_prepare_plan") as resolve:
            self.assertIsNone(debug._resolve_auto_prepare_plan(
                "qemu-integration", profile,
            ))
        resources.assert_not_called()
        resolve.assert_not_called()

    def test_manual_running_manifest_has_no_auto_fields(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"

            def make_result_dir(_kind: str, _run_id: str) -> Path:
                result_dir.mkdir()
                return result_dir

            def fail_build(_arguments: argparse.Namespace) -> int:
                manifest = json.loads((result_dir / "manifest.json").read_text())
                self.assertNotIn("prepare_terminal", manifest)
                self.assertNotIn("prepared_input_edge", manifest)
                return 3

            with mock.patch("debug.common.make_result_dir", side_effect=make_result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="manual-debug-test"), \
                    mock.patch("debug.common.git_identity", return_value={}), \
                    mock.patch("debug.build.run", side_effect=fail_build), \
                    mock.patch("debug._execute_auto_prepare") as execute_prepare:
                status = debug.run(arguments(
                    profile="qemu-integration", output="quiet", build_policy="ensure",
                ))
            self.assertEqual(status, 3)
            execute_prepare.assert_not_called()

    def test_offline_unsatisfied_does_not_initialize_or_prepare_input(self) -> None:
        profile = config.debug_profile("qemu-integration-auto-prepare-offline")
        plan = debug._resolve_auto_prepare_plan(
            "qemu-integration-auto-prepare-offline", profile,
        )
        assert plan is not None

        class MissingResource:
            @contextlib.contextmanager
            def lock(self, *, exclusive: bool):
                self.assertFalse(exclusive)
                yield

            def open_object_locked(self) -> int:
                raise FileNotFoundError

            def assertFalse(self, value: bool) -> None:
                self_test.assertFalse(value)

        class ReadOnlyStore:
            repository_anchor = (
                common.REPO_ROOT.stat().st_dev, common.REPO_ROOT.stat().st_ino,
            )

            def reuse_resource(self, _name: str, _identity: str) -> MissingResource:
                return MissingResource()

            def ensure_resource(self, _name: str, _identity: str) -> object:
                raise AssertionError("offline reuse initialized the Prepare store")

        self_test = self
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=ReadOnlyStore()), \
                mock.patch.object(prepared_input, "prepare_file_v1") as prepare_file:
            result, prepared = debug._execute_auto_prepare(plan, Path(directory))
        self.assertEqual(result.resolution, "UNSATISFIED")
        self.assertFalse(result.network_attempted)
        self.assertIsNone(prepared)
        prepare_file.assert_not_called()

    def test_publisher_precedes_shared_lock_and_typed_handoff(self) -> None:
        profile = config.debug_profile("qemu-integration-auto-prepare")
        plan = debug._resolve_auto_prepare_plan(
            "qemu-integration-auto-prepare", profile,
        )
        assert plan is not None
        events: list[str] = []

        class Resource:
            @contextlib.contextmanager
            def lock(self, *, exclusive: bool):
                self_test.assertFalse(exclusive)
                events.append("shared-lock")
                yield

            def open_object_locked(self) -> int:
                events.append("open-cas")
                return os.open(__file__, os.O_RDONLY | os.O_CLOEXEC)

        class Store:
            repository_anchor = (
                common.REPO_ROOT.stat().st_dev, common.REPO_ROOT.stat().st_ino,
            )

            def reuse_resource(self, _name: str, _identity: str) -> Resource:
                events.append("reopen-resource")
                return Resource()

        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )

        def execute(
            _plan: prepare_transaction.ResolvedPreparePlan,
            _store: object,
            *, project_root_fd: int,
            result_publisher: object,
        ) -> prepare_transaction.PrepareResult:
            self.assertGreaterEqual(project_root_fd, 0)
            events.append("execute")
            assert callable(result_publisher)
            result_publisher(plan, result)
            events.append("published")
            return result

        typed = mock.Mock(spec=prepared_input.PreparedInput)
        typed.record_identity = "a" * 64
        self_test = self
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=Store()), \
                mock.patch.object(prepare_transaction, "execute_prepare_plan", side_effect=execute), \
                mock.patch.object(prepared_input, "prepare_file_v1", return_value=typed) as prepare_file:
            published, observed = debug._execute_auto_prepare(plan, Path(directory))
        self.assertIs(published, result)
        self.assertIs(observed, typed)
        self.assertEqual(events, [
            "execute", "published", "reopen-resource", "shared-lock", "open-cas",
        ])
        self.assertIsInstance(prepare_file.call_args.args[1], type(plan.resource_spec.identity))

    def test_result_record_write_interrupt_is_publication_failure(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        profile = config.debug_profile(profile_name)
        plan = debug._resolve_auto_prepare_plan(profile_name, profile)
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "ACQUISITION_FAILED", None, False,
            "NO_EXACT_OBJECT_PUBLISHED", (), None,
        )
        metadata = common.REPO_ROOT.stat()
        store = mock.Mock(repository_anchor=(metadata.st_dev, metadata.st_ino))

        def execute(_plan: object, _store: object, **kwargs: object
                    ) -> prepare_transaction.PrepareResult:
            publisher = kwargs["result_publisher"]
            assert callable(publisher)
            publisher(plan, result)
            return result

        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=store), \
                mock.patch.object(prepare_transaction, "execute_prepare_plan",
                                  side_effect=execute), \
                mock.patch("debug._write_prepare_record", side_effect=KeyboardInterrupt):
            with self.assertRaises(debug.PrepareResultPublicationError) as raised:
                debug._execute_auto_prepare(plan, Path(directory))
        self.assertIsInstance(raised.exception.__cause__, KeyboardInterrupt)

    def test_sealed_input_creation_failure_carries_durable_result(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )

        class Resource:
            @contextlib.contextmanager
            def lock(self, *, exclusive: bool):
                self_test.assertFalse(exclusive)
                yield

            def open_object_locked(self) -> int:
                return os.open(__file__, os.O_RDONLY | os.O_CLOEXEC)

        store = mock.Mock(
            repository_anchor=(common.REPO_ROOT.stat().st_dev, common.REPO_ROOT.stat().st_ino),
        )
        store.reuse_resource.return_value = Resource()
        self_test = self

        def execute(_plan: object, _store: object, **kwargs: object
                    ) -> prepare_transaction.PrepareResult:
            publisher = kwargs["result_publisher"]
            assert callable(publisher)
            publisher(plan, result)
            return result

        failure = prepared_input.PreparedInputError("injected sealed creation failure")
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=store), \
                mock.patch.object(prepare_transaction, "execute_prepare_plan",
                                  side_effect=execute), \
                mock.patch.object(prepared_input, "prepare_file_v1", side_effect=failure):
            with self.assertRaises(debug.AutoPrepareHandoffError) as raised:
                debug._execute_auto_prepare(plan, Path(directory))
        self.assertIs(raised.exception.result, result)
        self.assertIs(raised.exception.__cause__, failure)

    def test_post_result_handoff_failure_preserves_result_terminal_without_edge(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )
        cause = prepared_input.PreparedInputError("injected sealed creation failure")
        failure = debug.AutoPrepareHandoffError(result)
        failure.__cause__ = cause
        status, manifest, observed_plan = self._run_auto_prepare_failure(failure)
        self.assertEqual(status, 1)
        self.assertEqual(manifest["status"], "ERROR")
        self.assertEqual(manifest["prepare_terminal"], {
            "kind": "RESULT",
            "plan_identity": observed_plan.identity,
            "result_identity": result.identity,
            "reason": None,
            "cas_postcondition": "EXACT",
        })
        self.assertEqual(manifest["prepare_handoff_error"], {
            "type": "PreparedInputError",
            "message": "injected sealed creation failure",
        })
        self.assertIsNone(manifest["prepared_input_edge"])

    def test_auto_prepare_readback_is_bounded_before_decode(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "plan.json"
            path.write_bytes(b"{" + b" " * prepare_transaction.MAX_RECORD_BYTES)
            with mock.patch.object(
                Path, "read_bytes", side_effect=AssertionError("unbounded read used"),
            ), mock.patch.object(
                prepare_transaction, "parse_canonical_record",
                side_effect=AssertionError("oversized bytes reached decoder"),
            ), self.assertRaisesRegex(
                prepare_transaction.PrepareTransactionError, "exceeds 16384",
            ):
                debug._read_prepare_record(path, prepare_transaction)

    def test_auto_publisher_rejects_mismatched_result_diagnostics_pair(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "ACQUISITION_FAILED", None, False,
            "NO_EXACT_OBJECT_PUBLISHED", (), None,
        )
        inconsistent = prepare_transaction.PrepareDiagnostics(plan.identity, (
            prepare_transaction.DiagnosticAttempt(
                0, plan.sources[0].kind, "HASH_MISMATCH",
                plan.resource_spec.identity.size, "1" * 64, None,
            ),
        ))
        result = dataclasses.replace(result, diagnostics=inconsistent)
        metadata = common.REPO_ROOT.stat()
        store = mock.Mock(repository_anchor=(metadata.st_dev, metadata.st_ino))

        def execute(_plan: object, _store: object, **kwargs: object
                    ) -> prepare_transaction.PrepareResult:
            publisher = kwargs["result_publisher"]
            assert callable(publisher)
            publisher(plan, result)
            return result

        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=store), \
                mock.patch.object(prepare_transaction, "execute_prepare_plan",
                                  side_effect=execute):
            with self.assertRaises(debug.PrepareResultPublicationError):
                debug._execute_auto_prepare(plan, Path(directory))

    def test_typed_input_closes_if_shared_lock_exit_fails(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )

        class Resource:
            @contextlib.contextmanager
            def lock(self, *, exclusive: bool):
                self_test.assertFalse(exclusive)
                yield
                raise prepare_store.PrepareUnlockError("injected unlock")

            def open_object_locked(self) -> int:
                return os.open(__file__, os.O_RDONLY | os.O_CLOEXEC)

        store = mock.Mock(
            repository_anchor=(common.REPO_ROOT.stat().st_dev, common.REPO_ROOT.stat().st_ino),
        )
        store.reuse_resource.return_value = Resource()
        typed = mock.Mock(spec=prepared_input.PreparedInput)
        typed.close.side_effect = prepared_input.PreparedInputError("injected close")
        self_test = self

        def execute(_plan: object, _store: object, **kwargs: object
                    ) -> prepare_transaction.PrepareResult:
            publisher = kwargs["result_publisher"]
            assert callable(publisher)
            publisher(plan, result)
            return result

        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=store), \
                mock.patch.object(prepare_transaction, "execute_prepare_plan",
                                  side_effect=execute), \
                mock.patch.object(prepared_input, "prepare_file_v1", return_value=typed):
            with self.assertRaises(debug.AutoPrepareHandoffError) as raised:
                debug._execute_auto_prepare(plan, Path(directory))
        self.assertIsInstance(raised.exception.__cause__, prepare_store.PrepareUnlockError)
        typed.close.assert_called_once_with()

    def test_typed_input_closes_if_source_close_fails(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )
        source_fd = os.open(__file__, os.O_RDONLY | os.O_CLOEXEC)

        class Resource:
            @contextlib.contextmanager
            def lock(self, *, exclusive: bool):
                self_test.assertFalse(exclusive)
                yield

            def open_object_locked(self) -> int:
                return source_fd

        store = mock.Mock(
            repository_anchor=(common.REPO_ROOT.stat().st_dev, common.REPO_ROOT.stat().st_ino),
        )
        store.reuse_resource.return_value = Resource()
        typed = mock.Mock(spec=prepared_input.PreparedInput)
        self_test = self
        real_close = os.close

        def close(descriptor: int) -> None:
            if descriptor == source_fd:
                real_close(descriptor)
                raise OSError("injected source close")
            real_close(descriptor)

        def execute(_plan: object, _store: object, **kwargs: object
                    ) -> prepare_transaction.PrepareResult:
            publisher = kwargs["result_publisher"]
            assert callable(publisher)
            publisher(plan, result)
            return result

        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=store), \
                mock.patch.object(prepare_transaction, "execute_prepare_plan",
                                  side_effect=execute), \
                mock.patch.object(prepared_input, "prepare_file_v1", return_value=typed), \
                mock.patch("debug.os.close", side_effect=close):
            with self.assertRaises(debug.AutoPrepareHandoffError) as raised:
                debug._execute_auto_prepare(plan, Path(directory))
        self.assertIsInstance(raised.exception.__cause__, prepare_store.PrepareUnlockError)
        typed.close.assert_called_once_with()

    def test_auto_project_descriptor_closes_when_fstat_fails(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        metadata = common.REPO_ROOT.stat()
        store = mock.Mock(repository_anchor=(metadata.st_dev, metadata.st_ino))
        project_fd = os.open(
            common.REPO_ROOT, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC,
        )
        real_close = os.close

        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=store), \
                mock.patch("debug.os.open", return_value=project_fd), \
                mock.patch("debug.os.close", wraps=real_close) as close_fd, \
                mock.patch("debug.os.fstat", side_effect=OSError("injected")):
            with self.assertRaises(OSError):
                debug._execute_auto_prepare(plan, Path(directory))
        close_fd.assert_any_call(project_fd)

    def test_backend_receives_typed_prepared_input_without_manual_path(self) -> None:
        profile = config.debug_profile("qemu-integration-auto-prepare")
        typed = object.__new__(prepared_input.PreparedInput)
        command_result = common.CommandResult(["runner"], 0, 0.1, False)
        with mock.patch("debug.integration_runner.run_internal", return_value=command_result) as runner:
            observed = debug._run_backend(
                "integration-qemu", profile,
                {"discovered_test_count": 1}, ["internal"], Path("debug.log"),
                "quiet", {}, Path("esp"), Path("zero.efi"), Path("zero.sym"), typed,
            )
        self.assertIs(observed, command_result)
        self.assertIsNone(runner.call_args.kwargs["ovmf"])
        self.assertIs(runner.call_args.kwargs["prepared_firmware"], typed)

    def test_production_backend_receives_typed_input_without_manual_path(self) -> None:
        profile = config.debug_profile("production-isolation-reject-smoke")
        typed = object.__new__(prepared_input.PreparedInput)
        command_result = common.CommandResult(["runner"], 0, 0.1, False)
        with mock.patch("debug.common.sha256_file", return_value="a" * 64), \
                mock.patch("debug.production_runner.run_internal",
                        return_value=command_result) as runner:
            observed = debug._run_backend(
                "production-efi-ready", profile, None, ["internal"],
                Path("debug.log"), "quiet", {}, Path("esp"),
                Path("zero.efi"), Path("zero.sym"), typed,
            )
        self.assertIs(observed, command_result)
        self.assertIsNone(runner.call_args.kwargs["ovmf"])
        self.assertIs(runner.call_args.kwargs["prepared_firmware"], typed)

    def test_prepared_edge_uses_typed_record_and_verified_qemu_identity(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        profile = config.debug_profile(profile_name)
        plan = debug._resolve_auto_prepare_plan(profile_name, profile)
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )
        preparation_identity = "a" * 64
        qemu_identity = "b" * 64
        capture: dict[str, object] = {"runner_receipt": {
            "firmware_owner": "prepared-resource",
            "firmware_identity": result.resource_identity,
            "firmware_preparation_identity": preparation_identity,
            "qemu_argv_identity": qemu_identity,
        }}
        edge = debug._prepared_input_edge(
            profile_name, plan, result, preparation_identity, capture,
        )
        assert edge is not None
        self.assertEqual(edge["preparation_record_identity"], preparation_identity)
        self.assertEqual(edge["qemu_argv_identity"], qemu_identity)
        self.assertIsNone(debug._prepared_input_edge(
            profile_name, plan, result, "c" * 64, capture,
        ))

    def test_auto_prepare_reports_missing_effect_module_without_building(self) -> None:
        original_import = builtins.__import__

        def blocked_import(name, globals=None, locals=None, fromlist=(), level=0):
            if name == "prepare_transaction":
                raise ImportError("blocked prepare_transaction")
            return original_import(name, globals, locals, fromlist, level)

        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("builtins.__import__", side_effect=blocked_import), \
                    mock.patch("debug.common.make_result_dir", return_value=result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="auto-import-failure"), \
                    mock.patch("debug.common.git_identity", return_value={}), \
                    mock.patch("debug.build.run") as run_build:
                status = debug.run(arguments(
                    profile="qemu-integration-auto-prepare", output="quiet",
                    build_policy="ensure",
                ))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        self.assertEqual(status, 1)
        self.assertEqual(manifest["prepare_terminal"]["reason"], "REJECTED")
        self.assertIn("blocked prepare_transaction", manifest["prepare_error"])
        run_build.assert_not_called()


if __name__ == "__main__":
    unittest.main()
