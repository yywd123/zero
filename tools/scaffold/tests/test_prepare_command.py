from __future__ import annotations

import argparse
import dataclasses
import hashlib
import os
import sys
import tempfile
import unittest
from pathlib import Path
from typing import cast
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import prepare_command
import common
import prepare_model
import prepare_store
import prepare_transaction


CONTENT = b"command result"


def resource() -> prepare_model.ResourceSpec:
    return prepare_model.parse_resource_spec("ovmf", {
        "identity": "zero+resource:v1/file/v1?sha256="
                    + hashlib.sha256(CONTENT).hexdigest() + f"&size={len(CONTENT)}",
        "dynamic_source_kinds": ["project", "file"],
        "sources": [{"locator": "project:missing.fd"}],
    })


class PrepareCommandTests(unittest.TestCase):
    def arguments(self) -> argparse.Namespace:
        return argparse.Namespace(resource="ovmf", add_source=[], network_policy="deny")

    def test_command_record_is_closed_canonical_and_identity_checked(self) -> None:
        plan = prepare_transaction.resolve_prepare_plan(
            resource(), prepare_policy="ensure", network_policy="deny",
        )
        result = prepare_transaction._make_result(
            plan, "ACQUISITION_FAILED", None, False,
            "NO_EXACT_OBJECT_PUBLISHED", (), None,
        )
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            terminal = prepare_command._terminal(
                "RESULT", plan, result, None, result.cas_postcondition,
            )
            prepare_command._publish_command(root, terminal)
            encoded = (root / "command.json").read_bytes()
            self.assertFalse(encoded.endswith(b"\n"))
            parsed = prepare_command._read_record(root / "command.json")
            self.assertEqual(prepare_command._parse_command_record(parsed), parsed)
            forged = dict(cast(dict[str, object], parsed))
            forged["extra"] = None
            with self.assertRaises(ValueError):
                prepare_command._parse_command_record(forged)

    def test_run_uses_exact_closed_reason_for_each_effect_stage(self) -> None:
        cases = (
            (prepare_store.PrepareStoreInitError("init"), "STORE_INIT_FAILED"),
            (prepare_store.PrepareLockUnavailable("lock"), "LOCK_UNAVAILABLE"),
            (prepare_store.PrepareStoreInvalid("store"), "STORE_INVALID"),
            (prepare_store.PrepareStagingCleanupError("cleanup"), "STAGING_CLEANUP_FAILED"),
            (prepare_transaction.PrepareInterruptQuiesceError("quiesce"),
             "INTERRUPT_QUIESCE_FAILED"),
            (prepare_store.PrepareUnlockError("unlock"), "UNLOCK_FAILED"),
        )
        for failure, reason in cases:
            with self.subTest(reason=reason), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                result_dir = root / "result"
                result_dir.mkdir()
                metadata = root.stat()
                store = mock.Mock(repository_anchor=(metadata.st_dev, metadata.st_ino))
                with mock.patch("prepare_command.common.make_result_dir", return_value=result_dir), \
                        mock.patch("prepare_command.common.REPO_ROOT", root), \
                        mock.patch("prepare_command.config.prepare_resources",
                                   return_value={"ovmf": resource()}), \
                        mock.patch("prepare_command.prepare_store.PrepareStore",
                                   return_value=store), \
                        mock.patch("prepare_command.prepare_transaction.execute_prepare_plan",
                                   side_effect=failure):
                    self.assertEqual(prepare_command.run(self.arguments()), 1)
                command = prepare_command._read_record(result_dir / "command.json")
                self.assertEqual(command["prepare_terminal"]["reason"], reason)  # type: ignore[index]

    def test_result_publication_failure_is_not_reclassified_as_not_started(self) -> None:
        plan = prepare_transaction.resolve_prepare_plan(
            resource(), prepare_policy="ensure", network_policy="deny",
        )
        result = prepare_transaction._make_result(
            plan, "ACQUISITION_FAILED", None, False,
            "NO_EXACT_OBJECT_PUBLISHED", (), None,
        )
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            result_dir = root / "result"
            result_dir.mkdir()
            metadata = root.stat()
            store = mock.Mock(repository_anchor=(metadata.st_dev, metadata.st_ino))
            original = prepare_command._write_record
            failed = False

            def write(path: Path, value: object) -> None:
                nonlocal failed
                if path.name == "plan.json" and not failed:
                    failed = True
                    raise OSError("injected result publication failure")
                original(path, value)

            def execute(_plan: object, _store: object, **kwargs: object
                        ) -> prepare_transaction.PrepareResult:
                publisher = kwargs["result_publisher"]
                assert callable(publisher)
                publisher(plan, result)
                return result

            with mock.patch("prepare_command.common.make_result_dir", return_value=result_dir), \
                    mock.patch("prepare_command.common.REPO_ROOT", root), \
                    mock.patch("prepare_command.config.prepare_resources",
                               return_value={"ovmf": resource()}), \
                    mock.patch("prepare_command.prepare_store.PrepareStore", return_value=store), \
                    mock.patch("prepare_command.prepare_transaction.execute_prepare_plan",
                               side_effect=execute), \
                    mock.patch("prepare_command._write_record", side_effect=write):
                self.assertEqual(prepare_command.run(self.arguments()), 1)
            command = prepare_command._read_record(result_dir / "command.json")
            self.assertEqual(
                command["prepare_terminal"]["reason"],  # type: ignore[index]
                "RESULT_PUBLICATION_FAILED",
            )

    def test_file_readback_rejects_all_oversized_record_kinds_before_decode(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in ("command.json", "plan.json", "result.json", "diagnostics.json"):
                with self.subTest(name=name):
                    path = root / name
                    path.write_bytes(b"{" + b" " * prepare_transaction.MAX_RECORD_BYTES)
                    with mock.patch.object(
                        prepare_transaction, "parse_canonical_record",
                        side_effect=AssertionError("oversized bytes reached decoder"),
                    ), self.assertRaisesRegex(
                        prepare_transaction.PrepareTransactionError, "exceeds 16384",
                    ):
                        prepare_command._read_record(path)

    def test_command_and_prepare_schema_parsers_enforce_record_budget(self) -> None:
        plan = prepare_transaction.resolve_prepare_plan(
            resource(), prepare_policy="ensure", network_policy="deny",
        )
        result = prepare_transaction._make_result(
            plan, "ACQUISITION_FAILED", None, False,
            "NO_EXACT_OBJECT_PUBLISHED", (), None,
        )
        huge = "x" * (prepare_transaction.MAX_RECORD_BYTES + 1)
        records = (
            (prepare_transaction.parse_plan_record, {**plan.record, "identity": huge}),
            (lambda value: prepare_transaction.parse_result_record(value, plan),
             {**result.record, "identity": huge}),
            (lambda value: prepare_transaction.parse_diagnostics(value, plan), {
                **result.diagnostics.record, "plan_identity": huge,
            }),
            (prepare_command._parse_command_record, {
                "schema": prepare_command.COMMAND_SCHEMA,
                "prepare_terminal": prepare_command._terminal(
                    "RESULT", plan, result, None, result.cas_postcondition,
                ),
                "identity": huge,
            }),
        )
        for parser, record in records:
            with self.subTest(parser=parser), self.assertRaisesRegex(
                (prepare_transaction.PrepareTransactionError, ValueError), "exceeds 16384",
            ):
                parser(record)

    def test_publisher_readback_rejects_mismatched_result_diagnostics_pair(self) -> None:
        plan = prepare_transaction.resolve_prepare_plan(
            resource(), prepare_policy="ensure", network_policy="deny",
        )
        result = prepare_transaction._make_result(
            plan, "ACQUISITION_FAILED", None, False,
            "NO_EXACT_OBJECT_PUBLISHED", (), None,
        )
        diagnostics = prepare_transaction.PrepareDiagnostics(plan.identity, (
            prepare_transaction.DiagnosticAttempt(
                0, "project", "SUCCESS", len(CONTENT),
                hashlib.sha256(CONTENT).hexdigest(), None,
            ),
        ))
        inconsistent = dataclasses.replace(result, diagnostics=diagnostics)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            result_dir = root / "result"
            result_dir.mkdir()
            metadata = root.stat()
            store = mock.Mock(repository_anchor=(metadata.st_dev, metadata.st_ino))

            def execute(_plan: object, _store: object, **kwargs: object
                        ) -> prepare_transaction.PrepareResult:
                publisher = kwargs["result_publisher"]
                assert callable(publisher)
                publisher(plan, inconsistent)
                return inconsistent

            with mock.patch("prepare_command.common.make_result_dir", return_value=result_dir), \
                    mock.patch("prepare_command.common.REPO_ROOT", root), \
                    mock.patch("prepare_command.config.prepare_resources",
                               return_value={"ovmf": resource()}), \
                    mock.patch("prepare_command.prepare_store.PrepareStore", return_value=store), \
                    mock.patch("prepare_command.prepare_transaction.execute_prepare_plan",
                               side_effect=execute):
                self.assertEqual(prepare_command.run(self.arguments()), 1)
            command = prepare_command._read_record(result_dir / "command.json")
            self.assertEqual(
                command["prepare_terminal"]["reason"],  # type: ignore[index]
                "RESULT_PUBLICATION_FAILED",
            )

    def test_project_descriptor_closes_when_fstat_fails(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            result_dir = root / "result"
            result_dir.mkdir()
            real_open = os.open
            real_close = os.close
            project_fds: list[int] = []
            metadata = root.stat()
            store = mock.Mock(repository_anchor=(metadata.st_dev, metadata.st_ino))

            def open_path(path: object, flags: int, *args: object, **kwargs: object) -> int:
                descriptor = real_open(path, flags, *args, **kwargs)  # type: ignore[arg-type]
                if path == root and flags & os.O_NOFOLLOW:
                    project_fds.append(descriptor)
                return descriptor

            with mock.patch("prepare_command.common.make_result_dir", return_value=result_dir), \
                    mock.patch("prepare_command.common.REPO_ROOT", root), \
                    mock.patch("prepare_command.config.prepare_resources",
                               return_value={"ovmf": resource()}), \
                     mock.patch("prepare_command.prepare_store.PrepareStore",
                                return_value=store), \
                     mock.patch("prepare_command.os.open", side_effect=open_path), \
                     mock.patch("prepare_command.os.close", wraps=real_close) as close_fd, \
                     mock.patch("prepare_command.os.fstat", side_effect=OSError("injected")), \
                     mock.patch(
                         "prepare_command.prepare_transaction.execute_prepare_plan",
                     ) as execute:
                self.assertEqual(prepare_command.run(self.arguments()), 1)
            self.assertEqual(len(project_fds), 1)
            close_fd.assert_any_call(project_fds[0])
            execute.assert_not_called()
            command = prepare_command._read_record(result_dir / "command.json")
            self.assertEqual(command["prepare_terminal"], {  # type: ignore[index]
                "kind": "NOT_STARTED",
                "plan_identity": mock.ANY,
                "result_identity": None,
                "reason": "REJECTED",
                "cas_postcondition": "UNOBSERVED",
            })

    def test_explicit_prepare_distinguishes_host_and_user_interrupts(self) -> None:
        cases = (
            (common.HostTerminationInterrupt(), "HOST_TERMINATION"),
            (KeyboardInterrupt(), "USER_INTERRUPT"),
        )
        for failure, reason in cases:
            with self.subTest(reason=reason), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                result_dir = root / "result"
                result_dir.mkdir()
                metadata = root.stat()
                store = mock.Mock(repository_anchor=(metadata.st_dev, metadata.st_ino))
                with mock.patch("prepare_command.common.make_result_dir", return_value=result_dir), \
                        mock.patch("prepare_command.common.REPO_ROOT", root), \
                        mock.patch("prepare_command.config.prepare_resources",
                                   return_value={"ovmf": resource()}), \
                        mock.patch("prepare_command.prepare_store.PrepareStore",
                                   return_value=store), \
                        mock.patch(
                            "prepare_command.prepare_transaction.execute_prepare_plan",
                            side_effect=failure,
                        ):
                    self.assertEqual(prepare_command.run(self.arguments()), 130)
                command = prepare_command._read_record(result_dir / "command.json")
                self.assertEqual(
                    command["prepare_terminal"]["reason"],  # type: ignore[index]
                    reason,
                )

    def test_late_interrupt_preserves_published_result_terminal(self) -> None:
        plan = prepare_transaction.resolve_prepare_plan(
            resource(), prepare_policy="ensure", network_policy="deny",
        )
        result = prepare_transaction._make_result(
            plan, "ACQUISITION_FAILED", None, False,
            "NO_EXACT_OBJECT_PUBLISHED", (), None,
        )
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            result_dir = root / "result"
            result_dir.mkdir()
            metadata = root.stat()
            store = mock.Mock(repository_anchor=(metadata.st_dev, metadata.st_ino))

            def execute(_plan: object, _store: object, **kwargs: object
                        ) -> prepare_transaction.PrepareResult:
                publisher = kwargs["result_publisher"]
                assert callable(publisher)
                publisher(plan, result)
                raise common.HostTerminationInterrupt()

            with mock.patch("prepare_command.common.make_result_dir", return_value=result_dir), \
                    mock.patch("prepare_command.common.REPO_ROOT", root), \
                    mock.patch("prepare_command.config.prepare_resources",
                               return_value={"ovmf": resource()}), \
                    mock.patch("prepare_command.prepare_store.PrepareStore", return_value=store), \
                    mock.patch("prepare_command.prepare_transaction.execute_prepare_plan",
                               side_effect=execute):
                self.assertEqual(prepare_command.run(self.arguments()), 130)
            command = prepare_command._read_record(result_dir / "command.json")
            self.assertEqual(command["prepare_terminal"], {  # type: ignore[index]
                "kind": "RESULT",
                "plan_identity": plan.identity,
                "result_identity": result.identity,
                "reason": None,
                "cas_postcondition": result.cas_postcondition,
            })

    def test_cas_symlink_publishes_closed_result_without_authorizing_consumer(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            result_dir = root / "result"
            result_dir.mkdir()
            managed = prepare_store.PrepareStore(root).ensure_resource(
                "ovmf", prepare_model.encode_resource_identity(resource().identity),
            )
            managed.object_path.symlink_to(root / "outside.fd")
            with mock.patch("prepare_command.common.make_result_dir", return_value=result_dir), \
                    mock.patch("prepare_command.common.REPO_ROOT", root), \
                    mock.patch("prepare_command.config.prepare_resources",
                               return_value={"ovmf": resource()}):
                self.assertEqual(prepare_command.run(self.arguments()), 1)
            command = prepare_command._read_record(result_dir / "command.json")
            result = prepare_command._read_record(result_dir / "result.json")
            self.assertEqual(command["prepare_terminal"]["kind"], "RESULT")  # type: ignore[index]
            self.assertEqual(result["resolution"], "PUBLICATION_ERROR")  # type: ignore[index]
            self.assertFalse(result["consumer_allowed"])  # type: ignore[index]


if __name__ == "__main__":
    unittest.main()
