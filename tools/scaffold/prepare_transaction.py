from __future__ import annotations

import hashlib
import json
import os
import threading
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Mapping, Sequence

import https_source_supervisor
import prepare_model
import prepare_sources
import prepare_store


PREPARE_POLICIES = ("ensure", "reuse")
NETWORK_POLICIES = ("allow-https", "deny")
MAX_RECORD_BYTES = 16 * 1024
MAX_HTTPS_TOTAL_SECONDS = 160.0
_MAX_CLI_SOURCES = 4
_MAX_TOTAL_SOURCES = 8
_REASONS = {
    "LOCAL_NOT_FOUND", "LOCAL_DENIED", "LOCAL_UNSAFE", "DNS_FAILED",
    "ADDRESS_REJECTED", "TLS_FAILED", "HTTP_STATUS", "HTTP_PROTOCOL",
    "TIMEOUT", "TRUNCATED", "OVERSIZED", "READ_FAILED", "HASH_MISMATCH",
    "WORKER_FAILED", "SUCCESS",
}


class PrepareTransactionError(ValueError):
    pass


class PrepareInterrupted(InterruptedError):
    def __init__(self, reason: str) -> None:
        if reason not in {"USER_INTERRUPT", "HOST_TERMINATION"}:
            raise ValueError("interrupt reason is invalid")
        super().__init__(reason)
        self.reason = reason


class PrepareInterruptQuiesceError(RuntimeError):
    pass


class InterruptController:
    """Typed latch for a future top-level command/signal owner."""

    def __init__(self) -> None:
        self._event = threading.Event()
        self._reason = "USER_INTERRUPT"

    def interrupt(self, reason: str) -> None:
        if reason not in {"USER_INTERRUPT", "HOST_TERMINATION"}:
            raise ValueError("interrupt reason is invalid")
        self._reason = reason
        self._event.set()

    def check(self) -> None:
        if self._event.is_set():
            raise PrepareInterrupted(self._reason)


@dataclass(frozen=True)
class ConsumerContext:
    kind: str
    profile: str | None = None
    slot: str | None = None
    resource: str | None = None

    @property
    def record(self) -> dict[str, object]:
        if self.kind == "explicit-prepare" and all(
            value is None for value in (self.profile, self.slot, self.resource)
        ):
            return {"kind": self.kind}
        if self.kind == "auto-debug" and self.profile is not None \
                and self.slot == "firmware" and self.resource == "ovmf":
            prepare_model.canonical_resource_name(self.profile)
            return {
                "kind": self.kind, "profile": self.profile,
                "slot": self.slot, "resource": self.resource,
            }
        raise PrepareTransactionError("consumer context is invalid")


@dataclass(frozen=True)
class ResolvedPreparePlan:
    resource_spec: prepare_model.ResourceSpec
    sources: tuple[prepare_model.SourceDescriptor, ...]
    prepare_policy: str
    network_policy: str
    consumer: ConsumerContext
    identity: str

    @property
    def record(self) -> dict[str, object]:
        return {
            **_plan_payload(self.resource_spec, self.sources, self.prepare_policy,
                            self.network_policy, self.consumer),
            "identity": self.identity,
        }


@dataclass(frozen=True)
class DiagnosticAttempt:
    index: int
    kind: str
    reason: str
    observed_size: int | None = None
    observed_sha256: str | None = None
    http_status: int | None = None

    @property
    def record(self) -> dict[str, object]:
        return {
            "index": self.index,
            "kind": self.kind,
            "reason": self.reason,
            "observed_size": self.observed_size,
            "observed_sha256": self.observed_sha256,
            "http_status": self.http_status,
        }


@dataclass(frozen=True)
class PrepareDiagnostics:
    plan_identity: str
    attempts: tuple[DiagnosticAttempt, ...]

    @property
    def record(self) -> dict[str, object]:
        return {
            "schema": "scaffold.prepare-diagnostics.experimental-1",
            "plan_identity": self.plan_identity,
            "attempts": [attempt.record for attempt in self.attempts],
        }


@dataclass(frozen=True)
class PrepareResult:
    plan_identity: str
    resource_name: str
    resource_identity: str
    prepare_policy: str
    network_policy: str
    resolution: str
    consumer_allowed: bool
    selected: Mapping[str, object] | None
    network_attempted: bool
    cas_postcondition: str
    identity: str
    object_path: Path | None
    diagnostics: PrepareDiagnostics

    @property
    def record(self) -> dict[str, object]:
        return {
            **_result_payload(
                self.plan_identity, self.resource_name, self.resource_identity,
                self.prepare_policy, self.network_policy, self.resolution,
                self.consumer_allowed, self.selected, self.network_attempted,
                self.cas_postcondition,
            ),
            "identity": self.identity,
        }


def resolve_prepare_plan(
    resource_spec: prepare_model.ResourceSpec,
    cli_local_sources: Sequence[str | prepare_model.SourceDescriptor] = (),
    *,
    prepare_policy: str,
    network_policy: str,
    consumer: ConsumerContext | None = None,
) -> ResolvedPreparePlan:
    """Freeze the complete closed authority projection before any effect."""
    _validate_resource_spec(resource_spec)
    if resource_spec.name != "ovmf":
        raise PrepareTransactionError("the first prepared resource is fixed to ovmf")
    if prepare_policy not in PREPARE_POLICIES or network_policy not in NETWORK_POLICIES:
        raise PrepareTransactionError("prepare or network policy is invalid")
    if prepare_policy == "reuse" and network_policy != "deny":
        raise PrepareTransactionError("reuse policy requires deny network policy")
    if len(cli_local_sources) > _MAX_CLI_SOURCES:
        raise PrepareTransactionError("resolved plan has more than four CLI sources")
    context = consumer or ConsumerContext("explicit-prepare")
    context.record

    cli_sources: list[prepare_model.SourceDescriptor] = []
    for candidate in cli_local_sources:
        try:
            parsed = prepare_model.parse_dynamic_source(
                candidate.locator if isinstance(candidate, prepare_model.SourceDescriptor)
                else candidate,
                allowed_kinds=resource_spec.dynamic_source_kinds,
            )
        except prepare_model.PrepareModelError as error:
            raise PrepareTransactionError("CLI local source is not authorized") from error
        if isinstance(candidate, prepare_model.SourceDescriptor) and candidate != parsed:
            raise PrepareTransactionError("CLI local source is not canonical")
        cli_sources.append(parsed)
    sources = tuple(cli_sources) + resource_spec.sources
    if len(sources) > _MAX_TOTAL_SOURCES:
        raise PrepareTransactionError("resolved plan has more than eight total sources")
    payload = _plan_payload(resource_spec, sources, prepare_policy, network_policy, context)
    identity = _identity(b"Zero Resolved Prepare Plan v1\0", payload)
    plan = ResolvedPreparePlan(
        resource_spec, sources, prepare_policy, network_policy, context, identity,
    )
    _check_budget(plan.record, "resolved prepare plan")
    return plan


def execute_prepare_plan(
    plan: ResolvedPreparePlan,
    store: prepare_store.PrepareStore,
    *,
    project_root_fd: int,
    interrupt: InterruptController | None = None,
    result_publisher: Callable[[ResolvedPreparePlan, PrepareResult], None] | None = None,
) -> PrepareResult:
    _validate_plan(plan)
    controller = interrupt or InterruptController()
    controller.check()
    identity_text = prepare_model.encode_resource_identity(plan.resource_spec.identity)
    if plan.prepare_policy == "reuse":
        resource = store.reuse_resource(plan.resource_spec.name, identity_text)
        with resource.lock(exclusive=False):
            try:
                descriptor = resource.open_object_locked()
            except (FileNotFoundError, prepare_store.PrepareObjectInvalid):
                return _finish_result(plan, _make_result(
                    plan, "UNSATISFIED", None, False,
                    "UNCHANGED_INVALID_OR_ABSENT", (), None,
                ), result_publisher)
            else:
                os.close(descriptor)
                return _finish_result(plan, _make_result(
                    plan, "REUSED", {"kind": "CAS"}, False,
                    "EXACT", (), resource.object_path,
                ), result_publisher)

    resource = store.ensure_resource(plan.resource_spec.name, identity_text)
    attempts: list[DiagnosticAttempt] = []
    network_attempted = False
    saw_hash_mismatch = False
    https_deadline: float | None = None
    with resource.lock(exclusive=True):
        controller.check()
        if resource.exact_object_available():
            return _finish_result(plan, _make_result(
                plan, "REUSED", {"kind": "CAS"}, False,
                "EXACT", (), resource.object_path,
            ), result_publisher)
        try:
            resource.prepare_acquisition()
        except prepare_store.PrepareStoreError:
            return _finish_result(plan, _make_result(
                plan, "PUBLICATION_ERROR", None, False,
                "REVALIDATION_REQUIRED", (), None,
            ), result_publisher)

        for index, source in enumerate(plan.sources):
            controller.check()
            if source.kind == "https" and plan.network_policy == "deny":
                continue
            try:
                staging_fd, staging_path = resource.create_staging()
            except prepare_store.PrepareStoreError:
                return _finish_result(plan, _make_result(
                    plan, "PUBLICATION_ERROR", None, network_attempted,
                    "REVALIDATION_REQUIRED", attempts, None,
                ), result_publisher)
            live_fd: int | None = staging_fd
            try:
                if source.kind in {"project", "file"}:
                    prepare_sources.copy_source_candidate(
                        source, plan.resource_spec.identity, staging_fd,
                        project_root_fd=project_root_fd,
                    )
                    observed_size = plan.resource_spec.identity.size
                    observed_hash = plan.resource_spec.identity.sha256
                    http_status = None
                elif source.kind == "https":
                    network_attempted = True
                    if https_deadline is None:
                        https_deadline = time.monotonic() + MAX_HTTPS_TOTAL_SECONDS
                    remaining = https_deadline - time.monotonic()
                    if remaining <= 0:
                        raise https_source_supervisor.HttpsSourceSupervisorError(
                            "TIMEOUT", "cumulative HTTPS deadline expired",
                        )
                    observation = https_source_supervisor.fetch_https_source(
                        source, plan.resource_spec.identity, staging_fd,
                        timeout_seconds=min(
                            https_source_supervisor.https_source_worker.SOURCE_TIMEOUT_SECONDS,
                            remaining,
                        ),
                        interrupt_check=controller.check,
                    )
                    observed_size = observation.observed_size
                    observed_hash = None
                    http_status = observation.http_status
                else:
                    raise PrepareTransactionError("resolved source kind is unsupported")
            except PrepareInterrupted:
                resource.discard_staging(live_fd, staging_path)
                raise
            except https_source_supervisor.HttpsSourceQuiesceError as error:
                try:
                    resource.discard_staging(live_fd, staging_path)
                except BaseException:
                    pass
                raise PrepareInterruptQuiesceError("HTTPS worker quiesce failed") from error
            except prepare_store.PreparePublicationError:
                try:
                    resource.discard_staging(live_fd, staging_path)
                except prepare_store.PrepareStagingCleanupError:
                    raise
                except prepare_store.PrepareStoreError:
                    pass
                return _finish_result(plan, _make_result(
                    plan, "PUBLICATION_ERROR", None, network_attempted,
                    "REVALIDATION_REQUIRED", attempts, None,
                ), result_publisher)
            except https_source_supervisor.HttpsSourceSupervisorError as error:
                if error.reason == "HASH_MISMATCH":
                    saw_hash_mismatch = True
                try:
                    resource.discard_staging(live_fd, staging_path)
                except prepare_store.PrepareStagingCleanupError:
                    raise
                except prepare_store.PrepareStoreError:
                    return _finish_result(plan, _make_result(
                        plan, "PUBLICATION_ERROR", None, network_attempted,
                        "REVALIDATION_REQUIRED", attempts, None,
                    ), result_publisher)
                attempts.append(DiagnosticAttempt(
                    index, source.kind, error.reason,
                    error.observed_size, error.observed_sha256, error.http_status,
                ))
                continue
            except prepare_sources.PrepareSourceError as error:
                if error.reason == "HASH_MISMATCH":
                    saw_hash_mismatch = True
                observed_hash = _staging_sha256(live_fd, error.observed_size) \
                    if error.reason == "HASH_MISMATCH" else None
                try:
                    resource.discard_staging(live_fd, staging_path)
                except prepare_store.PrepareStagingCleanupError:
                    raise
                except prepare_store.PrepareStoreError:
                    return _finish_result(plan, _make_result(
                        plan, "PUBLICATION_ERROR", None, network_attempted,
                        "REVALIDATION_REQUIRED", attempts, None,
                    ), result_publisher)
                attempts.append(DiagnosticAttempt(
                    index, source.kind, error.reason, error.observed_size, observed_hash,
                ))
                continue
            except BaseException:
                resource.discard_staging(live_fd, staging_path)
                raise

            try:
                write_fd = live_fd
                live_fd = None
                if write_fd is None:
                    raise prepare_store.PrepareStagingVerificationError(
                        "staging writer is unavailable",
                    )
                live_fd, observed_size, observed_hash = resource.verify_staging(
                    write_fd, staging_path,
                )
            except prepare_store.PrepareStagingVerificationError as error:
                try:
                    resource.discard_staging(None, staging_path)
                except prepare_store.PrepareStagingCleanupError:
                    raise
                if error.observed_size is None:
                    return _finish_result(plan, _make_result(
                        plan, "PUBLICATION_ERROR", None, network_attempted,
                        "REVALIDATION_REQUIRED", attempts, None,
                    ), result_publisher)
                reason = "HASH_MISMATCH" if error.observed_sha256 is not None else (
                    "OVERSIZED" if error.observed_size > plan.resource_spec.identity.size
                    else "TRUNCATED"
                )
                if reason == "HASH_MISMATCH":
                    saw_hash_mismatch = True
                attempts.append(DiagnosticAttempt(
                    index, source.kind, reason, error.observed_size,
                    error.observed_sha256, http_status,
                ))
                continue
            except prepare_store.PrepareStoreError:
                try:
                    resource.discard_staging(None, staging_path)
                except prepare_store.PrepareStagingCleanupError:
                    raise
                return _finish_result(plan, _make_result(
                    plan, "PUBLICATION_ERROR", None, network_attempted,
                    "REVALIDATION_REQUIRED", attempts, None,
                ), result_publisher)

            try:
                object_path = resource.publish_staging(live_fd, staging_path)
            except prepare_store.PrepareStagingCleanupError:
                raise
            except prepare_store.PrepareStoreError:
                return _finish_result(plan, _make_result(
                    plan, "PUBLICATION_ERROR", None, network_attempted,
                    "REVALIDATION_REQUIRED", attempts, None,
                ), result_publisher)
            attempts.append(DiagnosticAttempt(
                index, source.kind, "SUCCESS", observed_size, observed_hash, http_status,
            ))
            return _finish_result(plan, _make_result(
                plan, "PUBLISHED", {"kind": "SOURCE", "index": index},
                network_attempted, "EXACT", attempts, object_path,
            ), result_publisher)

        resolution = "VERIFICATION_FAILED" if saw_hash_mismatch else "ACQUISITION_FAILED"
        return _finish_result(plan, _make_result(
            plan, resolution, None, network_attempted,
            "NO_EXACT_OBJECT_PUBLISHED", attempts, None,
        ), result_publisher)


def _finish_result(
    plan: ResolvedPreparePlan,
    result: PrepareResult,
    publisher: Callable[[ResolvedPreparePlan, PrepareResult], None] | None,
) -> PrepareResult:
    validate_result_diagnostics_pair(result, result.diagnostics, plan)
    if publisher is not None:
        publisher(plan, result)
    return result


def parse_plan_record(record: object) -> ResolvedPreparePlan:
    _check_parsed_budget(record, "resolved prepare plan")
    if not isinstance(record, dict) or set(record) != {
        "schema", "resource_name", "resource_identity", "sources", "prepare_policy",
        "network_policy", "consumer", "identity",
    }:
        raise PrepareTransactionError("resolved prepare plan shape is invalid")
    if record["schema"] != "scaffold.resolved-prepare-plan.experimental-1" \
            or record["resource_name"] != "ovmf" \
            or record["prepare_policy"] not in PREPARE_POLICIES \
            or record["network_policy"] not in NETWORK_POLICIES \
            or (record["prepare_policy"] == "reuse" and record["network_policy"] != "deny") \
            or not isinstance(record["identity"], str):
        raise PrepareTransactionError("resolved prepare plan contract mismatch")
    parsed_sources = _parse_sources(record["sources"])
    configured_started = False
    for source in parsed_sources:
        if source["origin"] == "CONFIG":
            configured_started = True
        elif configured_started:
            raise PrepareTransactionError("resolved source order is invalid")
    spec = prepare_model.ResourceSpec(
        name=prepare_model.canonical_resource_name(record["resource_name"]),
        identity=prepare_model.parse_resource_identity(record["resource_identity"]),
        sources=tuple(
            prepare_model.SourceDescriptor(item["origin"], item["kind"], item["locator"])
            for item in parsed_sources
        ),
        dynamic_source_kinds=(),
    )
    raw_consumer = record["consumer"]
    if not isinstance(raw_consumer, dict):
        raise PrepareTransactionError("consumer context is invalid")
    kind = raw_consumer.get("kind")
    if not isinstance(kind, str):
        raise PrepareTransactionError("consumer context kind is invalid")
    consumer = ConsumerContext(
        kind=kind, profile=raw_consumer.get("profile"),
        slot=raw_consumer.get("slot"), resource=raw_consumer.get("resource"),
    )
    if consumer.record != raw_consumer:
        raise PrepareTransactionError("consumer context is not closed")
    payload = dict(record)
    claimed = payload.pop("identity")
    if claimed != _identity(b"Zero Resolved Prepare Plan v1\0", payload):
        raise PrepareTransactionError("resolved prepare plan identity is invalid")
    # Parsed plans deliberately cannot recover dynamic CLI authority; they are validation-only.
    return ResolvedPreparePlan(
        spec, spec.sources, str(record["prepare_policy"]), str(record["network_policy"]),
        consumer, str(claimed),
    )


def parse_result_record(record: object, plan: ResolvedPreparePlan) -> PrepareResult:
    _check_parsed_budget(record, "prepare result")
    if not isinstance(record, dict) or set(record) != {
        "schema", "plan_identity", "resource_name", "resource_identity",
        "prepare_policy", "network_policy", "resolution", "consumer_allowed",
        "selected", "network_attempted", "cas_postcondition", "identity",
    }:
        raise PrepareTransactionError("prepare result shape is invalid")
    if record["schema"] != "scaffold.prepare-result.experimental-1" \
            or record["plan_identity"] != plan.identity \
            or record["resource_name"] != plan.resource_spec.name \
            or record["resource_identity"] != prepare_model.encode_resource_identity(
                plan.resource_spec.identity,
            ) \
            or record["prepare_policy"] != plan.prepare_policy \
            or record["network_policy"] != plan.network_policy \
            or not isinstance(record["consumer_allowed"], bool) \
            or not isinstance(record["network_attempted"], bool) \
            or not isinstance(record["identity"], str):
        raise PrepareTransactionError("prepare result contract mismatch")
    payload = dict(record)
    claimed = payload.pop("identity")
    if claimed != _identity(b"Zero Prepare Result v1\0", payload):
        raise PrepareTransactionError("prepare result identity is invalid")
    expected = _make_result(
        plan, str(record["resolution"]), record["selected"],
        record["network_attempted"], str(record["cas_postcondition"]), (), None,
    )
    if expected.record != record:
        raise PrepareTransactionError("prepare result does not match its plan")
    return expected


def parse_diagnostics(record: object, plan: ResolvedPreparePlan) -> PrepareDiagnostics:
    _check_parsed_budget(record, "prepare diagnostics")
    if not isinstance(record, dict) or set(record) != {"schema", "plan_identity", "attempts"} \
            or record["schema"] != "scaffold.prepare-diagnostics.experimental-1" \
            or record["plan_identity"] != plan.identity or not isinstance(record["attempts"], list) \
            or len(record["attempts"]) > 8:
        raise PrepareTransactionError("prepare diagnostics shape is invalid")
    attempts: list[DiagnosticAttempt] = []
    previous = -1
    success_seen = False
    for position, raw in enumerate(record["attempts"]):
        if not isinstance(raw, dict) or set(raw) != {
            "index", "kind", "reason", "observed_size", "observed_sha256", "http_status",
        }:
            raise PrepareTransactionError("diagnostic attempt shape is invalid")
        attempt = DiagnosticAttempt(**raw)
        if not isinstance(attempt.index, int) or isinstance(attempt.index, bool) \
                or attempt.index <= previous or not 0 <= attempt.index < len(plan.sources) \
                or not isinstance(attempt.kind, str) \
                or not isinstance(attempt.reason, str) \
                or attempt.kind != plan.sources[attempt.index].kind or attempt.reason not in _REASONS \
                or (attempt.observed_size is not None and (
                    not isinstance(attempt.observed_size, int)
                    or isinstance(attempt.observed_size, bool)
                    or not 0 <= attempt.observed_size
                    <= plan.resource_spec.identity.size + 1
                )) \
                or (attempt.observed_sha256 is not None and (
                    not isinstance(attempt.observed_sha256, str)
                    or len(attempt.observed_sha256) != 64
                    or any(character not in "0123456789abcdef"
                           for character in attempt.observed_sha256)
                )) \
                or (attempt.http_status is not None and (
                    not isinstance(attempt.http_status, int)
                    or isinstance(attempt.http_status, bool)
                    or not 100 <= attempt.http_status <= 599
                )) \
                or (attempt.reason == "HTTP_STATUS" and attempt.http_status is None) \
                or (attempt.observed_sha256 is not None
                    and attempt.observed_size != plan.resource_spec.identity.size) \
                or (attempt.reason == "HASH_MISMATCH" and (
                    attempt.observed_size is None
                    or attempt.observed_sha256 is None
                    or attempt.observed_sha256 == plan.resource_spec.identity.sha256
                )) \
                or (attempt.reason == "SUCCESS" and (
                    success_seen or position != len(record["attempts"]) - 1
                    or attempt.observed_size != plan.resource_spec.identity.size
                    or attempt.observed_sha256 != plan.resource_spec.identity.sha256
                    or (attempt.kind == "https" and attempt.http_status != 200)
                    or (attempt.kind != "https" and attempt.http_status is not None)
                )):
            raise PrepareTransactionError("diagnostic attempt contract mismatch")
        if attempt.reason == "SUCCESS":
            success_seen = True
        previous = attempt.index
        attempts.append(attempt)
    diagnostics = PrepareDiagnostics(plan.identity, tuple(attempts))
    _check_budget(diagnostics.record, "prepare diagnostics")
    return diagnostics


def validate_result_diagnostics_pair(
    result: PrepareResult, diagnostics: PrepareDiagnostics,
    plan: ResolvedPreparePlan,
) -> None:
    if not isinstance(result, PrepareResult) or not isinstance(diagnostics, PrepareDiagnostics):
        raise PrepareTransactionError("prepare result/diagnostics pair type is invalid")
    if result.plan_identity != plan.identity or diagnostics.plan_identity != plan.identity:
        raise PrepareTransactionError("prepare result/diagnostics pair plan is invalid")
    parse_result_record(result.record, plan)
    parse_diagnostics(diagnostics.record, plan)
    if result.network_policy == "deny" and result.network_attempted:
        raise PrepareTransactionError(
            "deny network policy requires no network attempt",
        )
    if result.network_policy == "deny" and any(
        attempt.kind == "https" for attempt in diagnostics.attempts
    ):
        raise PrepareTransactionError("deny network policy forbids HTTPS diagnostics")
    if result.resolution in {"REUSED", "UNSATISFIED"} and diagnostics.attempts:
        raise PrepareTransactionError(
            f"{result.resolution} result must have empty diagnostics attempts",
        )
    if result.resolution == "UNSATISFIED" and (
        result.prepare_policy != "reuse"
        or result.network_policy != "deny"
        or result.network_attempted
    ):
        raise PrepareTransactionError(
            "UNSATISFIED result requires reuse+deny with no network attempt or diagnostics",
        )
    if result.resolution == "REUSED" and (
        result.network_attempted
    ):
        raise PrepareTransactionError(
            "REUSED result requires no network attempt or diagnostics",
        )
    if result.resolution in {
        "PUBLISHED", "ACQUISITION_FAILED", "VERIFICATION_FAILED",
        "PUBLICATION_ERROR",
    } and result.prepare_policy != "ensure":
        raise PrepareTransactionError(
            f"{result.resolution} result requires ensure policy",
        )
    successes = [attempt for attempt in diagnostics.attempts if attempt.reason == "SUCCESS"]
    if result.resolution == "PUBLISHED":
        selected = result.selected
        if not isinstance(selected, Mapping) or selected.get("kind") != "SOURCE" \
                or len(successes) != 1 or not diagnostics.attempts \
                or diagnostics.attempts[-1] != successes[0] \
                or selected.get("index") != successes[0].index:
            raise PrepareTransactionError(
                "PUBLISHED result is not bound to the terminal SUCCESS diagnostic",
            )
    elif successes:
        raise PrepareTransactionError(
            f"{result.resolution} result must not contain SUCCESS diagnostics",
        )
    hash_mismatches = [
        attempt for attempt in diagnostics.attempts
        if attempt.reason == "HASH_MISMATCH"
    ]
    if result.resolution == "VERIFICATION_FAILED" and not hash_mismatches:
        raise PrepareTransactionError(
            "VERIFICATION_FAILED result requires a HASH_MISMATCH diagnostic",
        )
    if result.resolution == "ACQUISITION_FAILED" and hash_mismatches:
        raise PrepareTransactionError(
            "ACQUISITION_FAILED result must not contain HASH_MISMATCH diagnostics",
        )


def _make_result(
    plan: ResolvedPreparePlan, resolution: str, selected: Mapping[str, object] | None,
    network_attempted: bool, postcondition: str,
    attempts: Sequence[DiagnosticAttempt], object_path: Path | None,
) -> PrepareResult:
    success = resolution in {"REUSED", "PUBLISHED"}
    if resolution == "REUSED" and selected != {"kind": "CAS"}:
        raise PrepareTransactionError("REUSED requires CAS selection")
    if resolution == "PUBLISHED":
        if not isinstance(selected, Mapping) or set(selected) != {"kind", "index"} \
                or selected["kind"] != "SOURCE" or not isinstance(selected["index"], int) \
                or isinstance(selected["index"], bool) \
                or not 0 <= selected["index"] < len(plan.sources):
            raise PrepareTransactionError("PUBLISHED source selection is invalid")
    if not success and selected is not None:
        raise PrepareTransactionError("failed result must not select input")
    expected_postconditions = {
        "REUSED": "EXACT", "PUBLISHED": "EXACT",
        "UNSATISFIED": "UNCHANGED_INVALID_OR_ABSENT",
        "ACQUISITION_FAILED": "NO_EXACT_OBJECT_PUBLISHED",
        "VERIFICATION_FAILED": "NO_EXACT_OBJECT_PUBLISHED",
        "PUBLICATION_ERROR": "REVALIDATION_REQUIRED",
    }
    if expected_postconditions.get(resolution) != postcondition:
        raise PrepareTransactionError("result CAS postcondition is invalid")
    resource_identity = prepare_model.encode_resource_identity(plan.resource_spec.identity)
    payload = _result_payload(
        plan.identity, plan.resource_spec.name, resource_identity,
        plan.prepare_policy, plan.network_policy, resolution, success,
        selected, network_attempted, postcondition,
    )
    result = PrepareResult(
        plan.identity, plan.resource_spec.name, resource_identity,
        plan.prepare_policy, plan.network_policy, resolution, success,
        selected, network_attempted, postcondition,
        _identity(b"Zero Prepare Result v1\0", payload), object_path,
        PrepareDiagnostics(plan.identity, tuple(attempts)),
    )
    _check_budget(result.record, "prepare result")
    _check_budget(result.diagnostics.record, "prepare diagnostics")
    return result


def _plan_payload(
    spec: prepare_model.ResourceSpec, sources: Sequence[prepare_model.SourceDescriptor],
    prepare_policy: str, network_policy: str, consumer: ConsumerContext,
) -> dict[str, object]:
    return {
        "schema": "scaffold.resolved-prepare-plan.experimental-1",
        "resource_name": spec.name,
        "resource_identity": prepare_model.encode_resource_identity(spec.identity),
        "sources": [_source_record(source) for source in sources],
        "prepare_policy": prepare_policy,
        "network_policy": network_policy,
        "consumer": consumer.record,
    }


def _result_payload(
    plan_identity: str, resource_name: str, resource_identity: str,
    prepare_policy: str, network_policy: str, resolution: str,
    consumer_allowed: bool, selected: Mapping[str, object] | None,
    network_attempted: bool, cas_postcondition: str,
) -> dict[str, object]:
    return {
        "schema": "scaffold.prepare-result.experimental-1",
        "plan_identity": plan_identity,
        "resource_name": resource_name,
        "resource_identity": resource_identity,
        "prepare_policy": prepare_policy,
        "network_policy": network_policy,
        "resolution": resolution,
        "consumer_allowed": consumer_allowed,
        "selected": dict(selected) if selected is not None else None,
        "network_attempted": network_attempted,
        "cas_postcondition": cas_postcondition,
    }


def _source_record(source: prepare_model.SourceDescriptor) -> dict[str, object]:
    return {"origin": source.origin, "kind": source.kind, "locator": source.locator}


def _parse_sources(value: object) -> list[dict[str, str]]:
    if not isinstance(value, list) or len(value) > 8:
        raise PrepareTransactionError("plan sources are invalid")
    result: list[dict[str, str]] = []
    for item in value:
        if not isinstance(item, dict) or set(item) != {"origin", "kind", "locator"} \
                or item["origin"] not in {"CONFIG", "CLI"} \
                or item["kind"] not in {"project", "file", "https"} \
                or not isinstance(item["locator"], str):
            raise PrepareTransactionError("source descriptor is invalid")
        kind, locator = prepare_model.parse_source_locator(
            item["locator"], allow_https=item["origin"] == "CONFIG",
        )
        if kind != item["kind"] or locator != item["locator"]:
            raise PrepareTransactionError("source descriptor is not canonical")
        result.append(item)
    return result


def _validate_resource_spec(spec: prepare_model.ResourceSpec) -> None:
    if not isinstance(spec, prepare_model.ResourceSpec):
        raise PrepareTransactionError("resource spec type is invalid")
    try:
        rebuilt = prepare_model.parse_resource_spec(spec.name, {
            "identity": prepare_model.encode_resource_identity(spec.identity),
            "sources": [{"locator": source.locator} for source in spec.sources],
            "dynamic_source_kinds": list(spec.dynamic_source_kinds),
        })
    except prepare_model.PrepareModelError as error:
        raise PrepareTransactionError("resource spec is invalid") from error
    if rebuilt != spec:
        raise PrepareTransactionError("resource spec is not canonical")


def _validate_plan(plan: ResolvedPreparePlan) -> None:
    if not isinstance(plan, ResolvedPreparePlan):
        raise PrepareTransactionError("resolved plan type is invalid")
    payload = _plan_payload(plan.resource_spec, plan.sources, plan.prepare_policy,
                            plan.network_policy, plan.consumer)
    if plan.identity != _identity(b"Zero Resolved Prepare Plan v1\0", payload):
        raise PrepareTransactionError("resolved plan identity changed")


def _staging_sha256(descriptor: int | None, size: int | None) -> str | None:
    if descriptor is None or size is None:
        return None
    digest = hashlib.sha256()
    offset = 0
    try:
        while offset < size:
            chunk = os.pread(descriptor, min(1024 * 1024, size - offset), offset)
            if not chunk:
                return None
            digest.update(chunk)
            offset += len(chunk)
    except OSError:
        return None
    return digest.hexdigest()


def _identity(domain: bytes, record: Mapping[str, object]) -> str:
    return hashlib.sha256(domain + canonical_record_bytes(record)).hexdigest()


def canonical_record_bytes(value: object) -> bytes:
    def reject(node: object) -> None:
        if isinstance(node, float):
            raise PrepareTransactionError("canonical JSON forbids float")
        if isinstance(node, dict):
            for key, child in node.items():
                if not isinstance(key, str):
                    raise PrepareTransactionError("canonical JSON key is not a string")
                reject(child)
        elif isinstance(node, (list, tuple)):
            for child in node:
                reject(child)
    reject(value)
    try:
        return json.dumps(value, ensure_ascii=False, sort_keys=True,
                          separators=(",", ":")).encode("utf-8")
    except (TypeError, UnicodeEncodeError, ValueError) as error:
        raise PrepareTransactionError("record is not canonical JSON") from error


def parse_canonical_record(data: bytes) -> object:
    if not isinstance(data, bytes):
        raise PrepareTransactionError("canonical record input must be bytes")
    if len(data) > MAX_RECORD_BYTES:
        raise PrepareTransactionError("canonical record exceeds 16384 bytes")

    def closed_object(pairs: list[tuple[str, object]]) -> dict[str, object]:
        result: dict[str, object] = {}
        for key, value in pairs:
            if key in result:
                raise PrepareTransactionError("canonical record has a duplicate key")
            result[key] = value
        return result

    def reject_constant(_value: str) -> object:
        raise PrepareTransactionError("canonical record has a non-finite number")

    try:
        value = json.loads(
            data.decode("utf-8"), object_pairs_hook=closed_object,
            parse_constant=reject_constant,
        )
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise PrepareTransactionError("canonical record is malformed") from error
    if canonical_record_bytes(value) != data:
        raise PrepareTransactionError("record bytes are not canonical")
    return value


def _check_budget(record: Mapping[str, object], label: str) -> None:
    if len(canonical_record_bytes(record)) > MAX_RECORD_BYTES:
        raise PrepareTransactionError(f"{label} exceeds 16384 bytes")


def _check_parsed_budget(record: object, label: str) -> None:
    if len(canonical_record_bytes(record)) > MAX_RECORD_BYTES:
        raise PrepareTransactionError(f"{label} exceeds 16384 bytes")
