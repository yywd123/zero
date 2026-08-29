from __future__ import annotations

import argparse
import hashlib
import os
import sys
from pathlib import Path

import common
import config
import prepare_store
import prepare_transaction


COMMAND_SCHEMA = "scaffold.prepare-command-result.experimental-1"
COMMAND_DOMAIN = b"Zero Prepare Command Result v1\0"


class _ResultPublicationFailed(RuntimeError):
    pass


class _PreparePreflightRejected(RuntimeError):
    pass


def run(arguments: argparse.Namespace) -> int:
    run_id = common.new_run_id("prepare")
    result_dir = common.make_result_dir("prepare", run_id)
    plan: prepare_transaction.ResolvedPreparePlan | None = None
    published_result: prepare_transaction.PrepareResult | None = None
    try:
        resources = config.prepare_resources()
        resource_name = str(arguments.resource)
        resource = resources.get(resource_name)
        if resource is None:
            raise ValueError(f"unknown Prepare resource: {resource_name}")
        local_sources = _local_sources(resource_name, arguments.add_source)
        plan = prepare_transaction.resolve_prepare_plan(
            resource,
            local_sources,
            prepare_policy="ensure",
            network_policy=str(arguments.network_policy),
        )
    except (config.ConfigError, prepare_transaction.PrepareTransactionError, ValueError) as error:
        _publish_command(result_dir, _terminal("NOT_STARTED", plan, None, "REJECTED", "UNOBSERVED"))
        print(f"prepare: {error}", file=sys.stderr)
        return 1

    try:
        try:
            store = prepare_store.PrepareStore(common.REPO_ROOT)
        except OSError as error:
            raise _PreparePreflightRejected(
                "project root is unavailable before execution",
            ) from error
        try:
            project_fd = os.open(
                common.REPO_ROOT,
                os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW,
            )
        except OSError as error:
            raise _PreparePreflightRejected(
                "project root is unavailable before execution",
            ) from error
        try:
            try:
                project_metadata = os.fstat(project_fd)
            except OSError as error:
                raise _PreparePreflightRejected(
                    "project root cannot be classified before execution",
                ) from error
            if (project_metadata.st_dev, project_metadata.st_ino) != store.repository_anchor:
                raise _PreparePreflightRejected("project root changed before execution")

            def publish(
                resolved: prepare_transaction.ResolvedPreparePlan,
                result: prepare_transaction.PrepareResult,
            ) -> None:
                nonlocal published_result
                try:
                    _write_record(result_dir / "plan.json", resolved.record)
                    _write_record(result_dir / "result.json", result.record)
                    _write_record(result_dir / "diagnostics.json", result.diagnostics.record)
                    read_plan = prepare_transaction.parse_plan_record(
                        _read_record(result_dir / "plan.json"),
                    )
                    read_result = prepare_transaction.parse_result_record(
                        _read_record(result_dir / "result.json"), resolved,
                    )
                    read_diagnostics = prepare_transaction.parse_diagnostics(
                        _read_record(result_dir / "diagnostics.json"), resolved,
                    )
                    if read_plan.record != resolved.record:
                        raise prepare_transaction.PrepareTransactionError(
                            "Prepare plan readback mismatch",
                        )
                    prepare_transaction.validate_result_diagnostics_pair(
                        read_result, read_diagnostics, resolved,
                    )
                except BaseException as error:
                    raise _ResultPublicationFailed("Prepare result record publication failed") from error
                published_result = result

            result = prepare_transaction.execute_prepare_plan(
                plan,
                store,
                project_root_fd=project_fd,
                result_publisher=publish,
            )
        finally:
            os.close(project_fd)
        if published_result is not result:
            raise _ResultPublicationFailed("Prepare result publisher lost the terminal result")
        terminal = _terminal("RESULT", plan, result, None, result.cas_postcondition)
        _publish_command(result_dir, terminal)
        print(f"prepare: {result.resolution} resource={resource_name} result={result_dir}")
        return 0 if result.consumer_allowed else 1
    except (KeyboardInterrupt, prepare_transaction.PrepareInterrupted) as error:
        if published_result is not None and plan is not None:
            _publish_command(
                result_dir,
                _terminal(
                    "RESULT", plan, published_result, None,
                    published_result.cas_postcondition,
                ),
            )
            return 130
        reason = error.reason if isinstance(error, prepare_transaction.PrepareInterrupted) \
            else "HOST_TERMINATION" if isinstance(error, common.HostTerminationInterrupt) \
            else "USER_INTERRUPT"
        _publish_command(
            result_dir, _terminal("INTERRUPTED", plan, None, reason,
                                  "REVALIDATION_REQUIRED"),
        )
        return 130
    except _PreparePreflightRejected as error:
        _publish_command(result_dir, _terminal(
            "NOT_STARTED", plan, None, "REJECTED", "UNOBSERVED",
        ))
        print(f"prepare: {error}", file=sys.stderr)
        return 1
    except prepare_store.PrepareStoreInitError as error:
        _publish_command(result_dir, _terminal(
            "NOT_STARTED", plan, None, "STORE_INIT_FAILED", "UNOBSERVED",
        ))
        print(f"prepare: {error}", file=sys.stderr)
        return 1
    except prepare_store.PrepareLockUnavailable as error:
        _publish_command(result_dir, _terminal(
            "NOT_STARTED", plan, None, "LOCK_UNAVAILABLE", "UNOBSERVED",
        ))
        print(f"prepare: {error}", file=sys.stderr)
        return 1
    except prepare_store.PrepareStoreInvalid as error:
        _publish_command(result_dir, _terminal(
            "NOT_STARTED", plan, None, "STORE_INVALID", "UNOBSERVED",
        ))
        print(f"prepare: {error}", file=sys.stderr)
        return 1
    except _ResultPublicationFailed as error:
        _publish_command(result_dir, _terminal(
            "RESULT_ERROR", plan, None, "RESULT_PUBLICATION_FAILED",
            "REVALIDATION_REQUIRED",
        ))
        print(f"prepare: {error}", file=sys.stderr)
        return 1
    except prepare_store.PrepareStagingCleanupError as error:
        _publish_command(result_dir, _terminal(
            "RESULT_ERROR", plan, None, "STAGING_CLEANUP_FAILED",
            "REVALIDATION_REQUIRED",
        ))
        print(f"prepare: {error}", file=sys.stderr)
        return 1
    except prepare_transaction.PrepareInterruptQuiesceError as error:
        _publish_command(result_dir, _terminal(
            "RESULT_ERROR", plan, None, "INTERRUPT_QUIESCE_FAILED",
            "REVALIDATION_REQUIRED",
        ))
        print(f"prepare: {error}", file=sys.stderr)
        return 1
    except prepare_store.PrepareUnlockError as error:
        _publish_command(result_dir, _terminal(
            "RESULT_ERROR", plan, None, "UNLOCK_FAILED", "REVALIDATION_REQUIRED",
        ))
        print(f"prepare: {error}", file=sys.stderr)
        return 1
    except BaseException as error:
        # Unclassified effect failures are not allowed to impersonate a closed stage.
        print(f"prepare: {error}", file=sys.stderr)
        return 1


def _local_sources(resource: str, values: list[str]) -> list[str]:
    result: list[str] = []
    for value in values:
        selected, separator, locator = value.partition("=")
        if not separator or selected != resource or not locator:
            raise ValueError(f"--add-source must use {resource}=<project:...|file:///...>")
        result.append(locator)
    return result


def _publish_command(result_dir: Path, terminal: dict[str, object]) -> None:
    payload = {"schema": COMMAND_SCHEMA, "prepare_terminal": terminal}
    record = dict(payload)
    record["identity"] = hashlib.sha256(
        COMMAND_DOMAIN + prepare_transaction.canonical_record_bytes(payload),
    ).hexdigest()
    _write_record(result_dir / "command.json", record)
    if _parse_command_record(_read_record(result_dir / "command.json")) != record:
        raise RuntimeError("Prepare command result readback mismatch")


def _write_record(path: Path, value: object) -> None:
    temporary = path.with_name(f".{path.name}.{os.getpid()}.tmp")
    data = prepare_transaction.canonical_record_bytes(value)
    if len(data) > prepare_transaction.MAX_RECORD_BYTES:
        raise RuntimeError("Prepare record exceeds 16384 bytes")
    with temporary.open("xb") as stream:
        stream.write(data)
        stream.flush()
        os.fsync(stream.fileno())
    temporary.replace(path)
    common.fsync_directory(path.parent)
    if _read_record_bytes(path) != data:
        raise RuntimeError("Prepare record byte readback mismatch")


def _read_record(path: Path) -> object:
    return prepare_transaction.parse_canonical_record(_read_record_bytes(path))


def _read_record_bytes(path: Path) -> bytes:
    with path.open("rb") as stream:
        data = stream.read(prepare_transaction.MAX_RECORD_BYTES + 1)
    if len(data) > prepare_transaction.MAX_RECORD_BYTES:
        raise prepare_transaction.PrepareTransactionError(
            "Prepare record exceeds 16384 bytes",
        )
    return data


def _terminal(
    kind: str, plan: prepare_transaction.ResolvedPreparePlan | None,
    result: prepare_transaction.PrepareResult | None, reason: str | None,
    postcondition: str,
) -> dict[str, object]:
    return {
        "kind": kind,
        "plan_identity": plan.identity if plan is not None else None,
        "result_identity": result.identity if result is not None else None,
        "reason": reason,
        "cas_postcondition": postcondition,
    }


def _parse_command_record(value: object) -> dict[str, object]:
    if len(prepare_transaction.canonical_record_bytes(value)) \
            > prepare_transaction.MAX_RECORD_BYTES:
        raise ValueError("Prepare command record exceeds 16384 bytes")
    if not isinstance(value, dict) or set(value) != {"schema", "prepare_terminal", "identity"} \
            or value["schema"] != COMMAND_SCHEMA or not isinstance(value["identity"], str):
        raise ValueError("Prepare command record shape is invalid")
    terminal = value["prepare_terminal"]
    if not isinstance(terminal, dict) or set(terminal) != {
        "kind", "plan_identity", "result_identity", "reason", "cas_postcondition",
    }:
        raise ValueError("Prepare command terminal shape is invalid")
    kind = terminal["kind"]
    plan_identity = terminal["plan_identity"]
    result_identity = terminal["result_identity"]
    reason = terminal["reason"]
    postcondition = terminal["cas_postcondition"]
    digest = lambda item: isinstance(item, str) and len(item) == 64 \
        and all(character in "0123456789abcdef" for character in item)
    valid = (
        kind == "RESULT" and digest(plan_identity) and digest(result_identity)
        and reason is None and postcondition in {
            "EXACT", "UNCHANGED_INVALID_OR_ABSENT", "NO_EXACT_OBJECT_PUBLISHED",
            "REVALIDATION_REQUIRED",
        }
    ) or (
        kind == "NOT_STARTED" and (plan_identity is None or digest(plan_identity))
        and result_identity is None and reason in {
            "REJECTED", "STORE_INIT_FAILED", "LOCK_UNAVAILABLE", "STORE_INVALID",
        } and postcondition == "UNOBSERVED"
    ) or (
        kind == "RESULT_ERROR" and digest(plan_identity) and result_identity is None
        and reason in {
            "RESULT_PUBLICATION_FAILED", "INTERRUPT_QUIESCE_FAILED",
            "STAGING_CLEANUP_FAILED", "UNLOCK_FAILED",
        } and postcondition == "REVALIDATION_REQUIRED"
    ) or (
        kind == "INTERRUPTED" and (plan_identity is None or digest(plan_identity))
        and result_identity is None and reason in {"USER_INTERRUPT", "HOST_TERMINATION"}
        and postcondition == "REVALIDATION_REQUIRED"
    )
    if not valid:
        raise ValueError("Prepare command terminal contract mismatch")
    payload = {"schema": COMMAND_SCHEMA, "prepare_terminal": terminal}
    if value["identity"] != hashlib.sha256(
        COMMAND_DOMAIN + prepare_transaction.canonical_record_bytes(payload),
    ).hexdigest():
        raise ValueError("Prepare command identity is invalid")
    return value
