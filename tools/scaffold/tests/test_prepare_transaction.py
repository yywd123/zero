from __future__ import annotations

import dataclasses
import hashlib
import os
import platform
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import https_source_supervisor
import prepare_model
import prepare_store
import prepare_transaction


CONTENT = b"exact transaction object"


def spec(*sources: str, digest: str | None = None) -> prepare_model.ResourceSpec:
    return prepare_model.parse_resource_spec("ovmf", {
        "identity": "zero+resource:v1/file/v1?sha256="
                    + (digest or hashlib.sha256(CONTENT).hexdigest())
                    + f"&size={len(CONTENT)}",
        "dynamic_source_kinds": ["project", "file"],
        "sources": [{"locator": source} for source in sources],
    })


@unittest.skipUnless(platform.system() == "Linux" and platform.machine() == "x86_64",
                     "transaction requires Linux x86_64")
class PrepareTransactionTests(unittest.TestCase):
    def execute(self, root: Path, plan: prepare_transaction.ResolvedPreparePlan
                ) -> prepare_transaction.PrepareResult:
        project_fd = os.open(root, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
        try:
            return prepare_transaction.execute_prepare_plan(
                plan, prepare_store.PrepareStore(root), project_root_fd=project_fd,
            )
        finally:
            os.close(project_fd)

    def plan(self, resource: prepare_model.ResourceSpec, *, policy: str = "ensure",
             network: str = "deny") -> prepare_transaction.ResolvedPreparePlan:
        return prepare_transaction.resolve_prepare_plan(
            resource, prepare_policy=policy, network_policy=network,
        )

    def test_closed_plan_identity_binds_policy_sources_and_consumer(self) -> None:
        plan = prepare_transaction.resolve_prepare_plan(
            spec("project:configured.fd"), ["project:CLI 固件.fd"],
            prepare_policy="ensure", network_policy="deny",
            consumer=prepare_transaction.ConsumerContext(
                "auto-debug", "qemu-integration-auto-prepare", "firmware", "ovmf",
            ),
        )
        self.assertEqual(set(plan.record), {
            "schema", "resource_name", "resource_identity", "sources", "prepare_policy",
            "network_policy", "consumer", "identity",
        })
        self.assertEqual(plan.record["sources"][0]["origin"], "CLI")  # type: ignore[index]
        changed = self.plan(spec("project:configured.fd"), network="allow-https")
        self.assertNotEqual(plan.identity, changed.identity)
        with self.assertRaises(prepare_transaction.PrepareTransactionError):
            prepare_transaction.resolve_prepare_plan(
                spec("project:x"), prepare_policy="reuse", network_policy="allow-https",
            )

    def test_ensure_publishes_first_success_then_reuses(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "good.fd").write_bytes(CONTENT)
            plan = self.plan(spec("project:missing.fd", "project:good.fd"))
            first = self.execute(root, plan)
            self.assertEqual(first.resolution, "PUBLISHED")
            self.assertEqual(first.selected, {"kind": "SOURCE", "index": 1})
            self.assertEqual([item.reason for item in first.diagnostics.attempts],
                             ["LOCAL_NOT_FOUND", "SUCCESS"])
            (root / "good.fd").unlink()
            second = self.execute(root, plan)
            self.assertEqual((second.resolution, second.selected),
                             ("REUSED", {"kind": "CAS"}))

    def test_reuse_is_shared_readonly_and_unsatisfied_without_init(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            plan = self.plan(spec("project:any.fd"), policy="reuse")
            with self.assertRaises(prepare_store.PrepareStoreError):
                self.execute(root, plan)
            self.assertFalse((root / "output").exists())

            ensure = self.plan(spec("project:good.fd"))
            (root / "good.fd").write_bytes(CONTENT)
            self.execute(root, ensure)
            resource = prepare_store.PrepareStore(root).reuse_resource(
                "ovmf", prepare_model.encode_resource_identity(plan.resource_spec.identity),
            )
            resource.object_path.write_bytes(b"corrupt")
            os.chmod(resource.object_path, 0o600)
            result = self.execute(root, plan)
            self.assertEqual(result.resolution, "UNSATISFIED")
            self.assertEqual(resource.object_path.read_bytes(), b"corrupt")

    def test_hash_mismatch_dominates_acquisition_failures(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "wrong.fd").write_bytes(CONTENT)
            plan = self.plan(spec("project:missing.fd", "project:wrong.fd", digest="0" * 64))
            result = self.execute(root, plan)
            self.assertEqual(result.resolution, "VERIFICATION_FAILED")
            self.assertEqual(result.cas_postcondition, "NO_EXACT_OBJECT_PUBLISHED")

    def test_managed_staging_write_failure_never_falls_back_to_next_source(self) -> None:
        cases = (
            (
                spec("project:first.fd", "project:second.fd"),
                "deny",
                prepare_transaction.prepare_sources,
                "copy_source_candidate",
                False,
            ),
            (
                spec(
                    "https://first.example:443/object.fd",
                    "https://second.example:443/object.fd",
                ),
                "allow-https",
                https_source_supervisor,
                "fetch_https_source",
                True,
            ),
        )
        for resource_spec, network, owner, method, network_attempted in cases:
            with self.subTest(method=method), tempfile.TemporaryDirectory() as directory:
                failure = prepare_store.PreparePublicationError("injected staging write failure")
                with mock.patch.object(owner, method, side_effect=failure) as operation:
                    root = Path(directory)
                    result = self.execute(root, self.plan(resource_spec, network=network))
                self.assertEqual(operation.call_count, 1)
                self.assertEqual(
                    (result.resolution, result.cas_postcondition, result.network_attempted),
                    ("PUBLICATION_ERROR", "REVALIDATION_REQUIRED", network_attempted),
                )
                self.assertEqual(result.diagnostics.attempts, ())
                staging = root / "output/scaffold-workspace/prepare-v1/resources/ovmf/staging"
                self.assertEqual(list(staging.iterdir()), [])

    def test_local_size_diagnostics_use_typed_observed_bytes(self) -> None:
        cases = (
            (b"ab", b"a", "OVERSIZED", 2),
            (b"a", b"ab", "TRUNCATED", 1),
        )
        for source_content, expected_content, reason, observed_size in cases:
            with self.subTest(reason=reason), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                (root / "source.fd").write_bytes(source_content)
                resource = prepare_model.parse_resource_spec("ovmf", {
                    "identity": "zero+resource:v1/file/v1?sha256="
                                + hashlib.sha256(expected_content).hexdigest()
                                + f"&size={len(expected_content)}",
                    "dynamic_source_kinds": ["project", "file"],
                    "sources": [{"locator": "project:source.fd"}],
                })
                result = self.execute(root, self.plan(resource))
                self.assertEqual(result.resolution, "ACQUISITION_FAILED")
                self.assertEqual(len(result.diagnostics.attempts), 1)
                attempt = result.diagnostics.attempts[0]
                self.assertEqual((attempt.reason, attempt.observed_size),
                                 (reason, observed_size))

    def test_https_deny_has_zero_worker_effect_and_allow_uses_typed_observation(self) -> None:
        resource = spec("https://firmware.example:443/firmware.fd")
        with tempfile.TemporaryDirectory() as directory, mock.patch.object(
            https_source_supervisor, "fetch_https_source",
            side_effect=AssertionError("network called under deny"),
        ):
            result = self.execute(Path(directory), self.plan(resource))
            self.assertEqual(result.resolution, "ACQUISITION_FAILED")
            self.assertFalse(result.network_attempted)

        def fetch(
            _source: object, _identity: object, staging_fd: int, **_kwargs: object,
        ) -> https_source_supervisor.HttpsFetchResult:
            os.write(staging_fd, CONTENT)
            return https_source_supervisor.HttpsFetchResult(len(CONTENT), 200)

        with tempfile.TemporaryDirectory() as directory, mock.patch.object(
            https_source_supervisor, "fetch_https_source", side_effect=fetch,
        ):
            result = self.execute(
                Path(directory), self.plan(resource, network="allow-https"),
            )
            self.assertEqual(result.resolution, "PUBLISHED")
            self.assertEqual(result.diagnostics.attempts[-1].reason, "SUCCESS")

        wrong = spec(
            "https://firmware.example:443/firmware.fd", digest="0" * 64,
        )
        with tempfile.TemporaryDirectory() as directory, mock.patch.object(
            https_source_supervisor, "fetch_https_source", side_effect=fetch,
        ):
            root = Path(directory)
            result = self.execute(root, self.plan(wrong, network="allow-https"))
            self.assertEqual(result.resolution, "VERIFICATION_FAILED")
            self.assertEqual(result.diagnostics.attempts[-1].reason, "HASH_MISMATCH")
            resource_root = root / "output/scaffold-workspace/prepare-v1/resources/ovmf"
            self.assertEqual(list((resource_root / "staging").iterdir()), [])
            self.assertEqual(list((resource_root / "objects/sha256").iterdir()), [])

    def test_result_and_diagnostics_are_closed_and_identity_recomputed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "good.fd").write_bytes(CONTENT)
            plan = self.plan(spec("project:good.fd"))
            result = self.execute(root, plan)
            self.assertEqual(prepare_transaction.parse_result_record(result.record, plan).record,
                             result.record)
            self.assertEqual(
                prepare_transaction.parse_diagnostics(result.diagnostics.record, plan).record,
                result.diagnostics.record,
            )
            forged = dict(result.record)
            forged["consumer_allowed"] = False
            with self.assertRaises(prepare_transaction.PrepareTransactionError):
                prepare_transaction.parse_result_record(forged, plan)

            prepare_transaction.validate_result_diagnostics_pair(
                prepare_transaction.parse_result_record(result.record, plan),
                prepare_transaction.parse_diagnostics(result.diagnostics.record, plan),
                plan,
            )

            for record in (plan.record, result.record, result.diagnostics.record):
                encoded = prepare_transaction.canonical_record_bytes(record)
                self.assertFalse(encoded.endswith(b"\n"))
                self.assertEqual(prepare_transaction.parse_canonical_record(encoded), record)

    def test_canonical_record_rejects_duplicate_keys_and_any_trailing_whitespace(self) -> None:
        for encoded in (b'{"a":1,"a":1}', b'{"a":1}\n', b'{ "a":1}'):
            with self.subTest(encoded=encoded), self.assertRaises(
                prepare_transaction.PrepareTransactionError,
            ):
                prepare_transaction.parse_canonical_record(encoded)

        with self.assertRaisesRegex(
            prepare_transaction.PrepareTransactionError, "exceeds 16384",
        ):
            prepare_transaction.parse_canonical_record(
                b"{" + b" " * prepare_transaction.MAX_RECORD_BYTES,
            )

    def test_diagnostics_success_is_unique_terminal_and_pair_bound(self) -> None:
        plan = self.plan(spec("project:first.fd", "project:second.fd"))
        success = {
            "index": 0, "kind": "project", "reason": "SUCCESS",
            "observed_size": len(CONTENT),
            "observed_sha256": hashlib.sha256(CONTENT).hexdigest(),
            "http_status": None,
        }
        failure = {
            "index": 1, "kind": "project", "reason": "LOCAL_NOT_FOUND",
            "observed_size": None, "observed_sha256": None, "http_status": None,
        }
        for attempts in ([success, failure], [success, {**success, "index": 1}]):
            with self.subTest(attempts=attempts), self.assertRaises(
                prepare_transaction.PrepareTransactionError,
            ):
                prepare_transaction.parse_diagnostics({
                    "schema": "scaffold.prepare-diagnostics.experimental-1",
                    "plan_identity": plan.identity,
                    "attempts": attempts,
                }, plan)

        terminal_success = prepare_transaction.parse_diagnostics({
            "schema": "scaffold.prepare-diagnostics.experimental-1",
            "plan_identity": plan.identity,
            "attempts": [{**success, "index": 1}],
        }, plan)
        wrong_source = prepare_transaction._make_result(
            plan, "PUBLISHED", {"kind": "SOURCE", "index": 0}, False,
            "EXACT", (), Path("unused"),
        )
        reused = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("unused"),
        )
        for result in (wrong_source, reused):
            with self.subTest(resolution=result.resolution), self.assertRaises(
                prepare_transaction.PrepareTransactionError,
            ):
                prepare_transaction.validate_result_diagnostics_pair(
                    result, terminal_success, plan,
                )

    def test_reused_and_unsatisfied_require_empty_diagnostics_attempts(self) -> None:
        plan = self.plan(spec("project:first.fd"))
        diagnostics = prepare_transaction.PrepareDiagnostics(plan.identity, (
            prepare_transaction.DiagnosticAttempt(
                0, "project", "LOCAL_NOT_FOUND", None, None, None,
            ),
        ))
        results = (
            prepare_transaction._make_result(
                plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("unused"),
            ),
            prepare_transaction._make_result(
                plan, "UNSATISFIED", None, False,
                "UNCHANGED_INVALID_OR_ABSENT", (), None,
            ),
        )
        for result in results:
            with self.subTest(resolution=result.resolution), self.assertRaisesRegex(
                prepare_transaction.PrepareTransactionError, "empty diagnostics attempts",
            ):
                prepare_transaction.validate_result_diagnostics_pair(
                    result, diagnostics, plan,
                )

    def test_pair_rejects_impossible_policy_result_and_network_combinations(self) -> None:
        ensure = self.plan(spec("project:first.fd"))
        reuse = self.plan(spec("project:first.fd"), policy="reuse")
        reuse_with_network = dataclasses.replace(reuse, network_policy="allow-https")
        cases = (
            (
                prepare_transaction._make_result(
                    ensure, "UNSATISFIED", None, False,
                    "UNCHANGED_INVALID_OR_ABSENT", (), None,
                ),
                prepare_transaction.PrepareDiagnostics(ensure.identity, ()),
                ensure,
                "UNSATISFIED result requires reuse\\+deny",
            ),
            (
                prepare_transaction._make_result(
                    reuse_with_network, "UNSATISFIED", None, False,
                    "UNCHANGED_INVALID_OR_ABSENT", (), None,
                ),
                prepare_transaction.PrepareDiagnostics(reuse_with_network.identity, ()),
                reuse_with_network,
                "UNSATISFIED result requires reuse\\+deny",
            ),
            (
                prepare_transaction._make_result(
                    reuse, "UNSATISFIED", None, True,
                    "UNCHANGED_INVALID_OR_ABSENT", (), None,
                ),
                prepare_transaction.PrepareDiagnostics(reuse.identity, ()),
                reuse,
                "deny network policy requires no network attempt",
            ),
            (
                prepare_transaction._make_result(
                    reuse, "REUSED", {"kind": "CAS"}, True, "EXACT", (), Path("unused"),
                ),
                prepare_transaction.PrepareDiagnostics(reuse.identity, ()),
                reuse,
                "deny network policy requires no network attempt",
            ),
        )
        for result, diagnostics, plan, message in cases:
            with self.subTest(resolution=result.resolution), self.assertRaisesRegex(
                prepare_transaction.PrepareTransactionError, message,
            ):
                prepare_transaction.validate_result_diagnostics_pair(
                    result, diagnostics, plan,
                )

        for resolution, selected, postcondition in (
            ("PUBLISHED", {"kind": "SOURCE", "index": 0}, "EXACT"),
            ("ACQUISITION_FAILED", None, "NO_EXACT_OBJECT_PUBLISHED"),
            ("VERIFICATION_FAILED", None, "NO_EXACT_OBJECT_PUBLISHED"),
            ("PUBLICATION_ERROR", None, "REVALIDATION_REQUIRED"),
        ):
            result = prepare_transaction._make_result(
                reuse, resolution, selected, False, postcondition, (), None,
            )
            with self.subTest(resolution=resolution), self.assertRaisesRegex(
                prepare_transaction.PrepareTransactionError,
                f"{resolution} result requires ensure policy",
            ):
                prepare_transaction.validate_result_diagnostics_pair(
                    result, result.diagnostics, reuse,
                )

        deny_attempt = prepare_transaction._make_result(
            ensure, "ACQUISITION_FAILED", None, True,
            "NO_EXACT_OBJECT_PUBLISHED", (), None,
        )
        with self.assertRaisesRegex(
            prepare_transaction.PrepareTransactionError,
            "deny network policy requires no network attempt",
        ):
            prepare_transaction.validate_result_diagnostics_pair(
                deny_attempt, deny_attempt.diagnostics, ensure,
            )

        deny_https = self.plan(spec("https://firmware.example:443/firmware.fd"))
        deny_https_result = prepare_transaction._make_result(
            deny_https, "ACQUISITION_FAILED", None, False,
            "NO_EXACT_OBJECT_PUBLISHED", (), None,
        )
        deny_https_diagnostics = prepare_transaction.parse_diagnostics({
            "schema": "scaffold.prepare-diagnostics.experimental-1",
            "plan_identity": deny_https.identity,
            "attempts": [{
                "index": 0,
                "kind": "https",
                "reason": "DNS_FAILED",
                "observed_size": 0,
                "observed_sha256": None,
                "http_status": None,
            }],
        }, deny_https)
        with self.assertRaisesRegex(
            prepare_transaction.PrepareTransactionError,
            "deny network policy forbids HTTPS diagnostics",
        ):
            prepare_transaction.validate_result_diagnostics_pair(
                deny_https_result, deny_https_diagnostics, deny_https,
            )

    def test_hash_mismatch_diagnostic_requires_exact_nonmatching_observation(self) -> None:
        plan = self.plan(spec("project:first.fd"))
        expected_hash = plan.resource_spec.identity.sha256
        base = {
            "index": 0, "kind": "project", "reason": "HASH_MISMATCH",
            "observed_size": len(CONTENT), "observed_sha256": "1" * 64,
            "http_status": None,
        }
        invalid = (
            {**base, "observed_size": None},
            {**base, "observed_size": True},
            {**base, "observed_sha256": None},
            {**base, "observed_sha256": "A" * 64},
            {**base, "observed_sha256": expected_hash},
        )
        for attempt in invalid:
            with self.subTest(attempt=attempt), self.assertRaises(
                prepare_transaction.PrepareTransactionError,
            ):
                prepare_transaction.parse_diagnostics({
                    "schema": "scaffold.prepare-diagnostics.experimental-1",
                    "plan_identity": plan.identity,
                    "attempts": [attempt],
                }, plan)

    def test_failure_resolution_is_bound_to_hash_mismatch_diagnostics(self) -> None:
        plan = self.plan(spec("project:first.fd"))
        mismatch = prepare_transaction.PrepareDiagnostics(plan.identity, (
            prepare_transaction.DiagnosticAttempt(
                0, "project", "HASH_MISMATCH", len(CONTENT), "1" * 64, None,
            ),
        ))
        empty = prepare_transaction.PrepareDiagnostics(plan.identity, ())
        verification = prepare_transaction._make_result(
            plan, "VERIFICATION_FAILED", None, False,
            "NO_EXACT_OBJECT_PUBLISHED", (), None,
        )
        acquisition = prepare_transaction._make_result(
            plan, "ACQUISITION_FAILED", None, False,
            "NO_EXACT_OBJECT_PUBLISHED", (), None,
        )
        with self.assertRaisesRegex(
            prepare_transaction.PrepareTransactionError, "requires a HASH_MISMATCH",
        ):
            prepare_transaction.validate_result_diagnostics_pair(
                verification, empty, plan,
            )
        with self.assertRaisesRegex(
            prepare_transaction.PrepareTransactionError, "must not contain HASH_MISMATCH",
        ):
            prepare_transaction.validate_result_diagnostics_pair(
                acquisition, mismatch, plan,
            )

    def test_quiesce_terminal_remains_primary_after_cleanup_failure(self) -> None:
        resource_spec = spec("https://firmware.example:443/firmware.fd")
        original = prepare_store.ResourceDirectory.discard_staging

        def cleanup_then_fail(
            resource: prepare_store.ResourceDirectory, descriptor: int | None, path: Path,
        ) -> None:
            original(resource, descriptor, path)
            raise prepare_store.PrepareStagingCleanupError("injected after cleanup")

        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(
                    https_source_supervisor, "fetch_https_source",
                    side_effect=https_source_supervisor.HttpsSourceQuiesceError("injected"),
                ), mock.patch.object(
                    prepare_store.ResourceDirectory, "discard_staging",
                    autospec=True, side_effect=cleanup_then_fail,
                ):
            root = Path(directory)
            with self.assertRaises(prepare_transaction.PrepareInterruptQuiesceError):
                self.execute(root, self.plan(resource_spec, network="allow-https"))
            staging = root / "output/scaffold-workspace/prepare-v1/resources/ovmf/staging"
            self.assertEqual(list(staging.iterdir()), [])

    def test_typed_interrupt_owner_api_does_not_forge_prepare_result(self) -> None:
        controller = prepare_transaction.InterruptController()
        controller.interrupt("HOST_TERMINATION")
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            project_fd = os.open(root, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
            try:
                with self.assertRaises(prepare_transaction.PrepareInterrupted) as raised:
                    prepare_transaction.execute_prepare_plan(
                        self.plan(spec("project:x")), prepare_store.PrepareStore(root),
                        project_root_fd=project_fd, interrupt=controller,
                    )
                self.assertEqual(raised.exception.reason, "HOST_TERMINATION")
            finally:
                os.close(project_fd)
            self.assertFalse((root / "output").exists())


if __name__ == "__main__":
    unittest.main()
