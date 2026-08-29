from __future__ import annotations

import argparse
import os
import re
import sys
import time
from pathlib import Path

from dump_decode import DumpDecodeError, decode_dump
from serial import _strip_prefix
from structured_kv import StructuredKVError, parse_fields


class OracleError(RuntimeError):
    pass


def evaluate(
    serial_path: Path,
    *,
    qemu_status: int,
    expected_test_count: int,
    iterations: int,
    seed: int,
    inject: tuple[str, ...],
    profile: str,
    qemu_smp: int,
) -> dict[str, int | str]:
    dump = decode_dump(serial_path.read_bytes())
    _require_classification(dump, "completion", "test-pass")
    _validate_boot_messages(dump, qemu_smp)
    return evaluate_text(
        _ring_text(dump),
        qemu_status=qemu_status,
        expected_test_count=expected_test_count,
        iterations=iterations,
        seed=seed,
        inject=inject,
        profile=profile,
        qemu_smp=qemu_smp,
    )


def evaluate_text(
    text: str,
    *,
    qemu_status: int,
    expected_test_count: int,
    iterations: int,
    seed: int,
    inject: tuple[str, ...],
    profile: str,
    qemu_smp: int,
) -> dict[str, int | str]:
    lines = [_strip_prefix(line) for line in text.splitlines()]
    del qemu_smp
    if qemu_status != 1:
        raise OracleError(f"unexpected debug-exit status={qemu_status}, expected 1")
    completions = [line for line in lines if line.startswith("test: complete ")]
    if len(completions) != 1:
        raise OracleError("requires exactly one test: complete line")
    fields = _completion_fields(completions[0], "PASS")
    required = {"iterations", "executed", "skipped", "failures", "pages", "cooperative_tlb", "seed", "inject"}
    if fields.keys() != required:
        raise OracleError("completion fields do not match the protocol")
    actual_inject = fields["inject"]
    if not isinstance(actual_inject, list):
        raise OracleError("completion inject field must be an array")
    try:
        scalar_fields = {
            key: value for key, value in fields.items() if isinstance(value, str)
        }
        if len(scalar_fields) != 7:
            raise ValueError
        actual_iterations = int(scalar_fields["iterations"])
        executed = int(scalar_fields["executed"])
        skipped = int(scalar_fields["skipped"])
        failures = int(scalar_fields["failures"])
        int(scalar_fields["cooperative_tlb"])
        actual_seed = int(scalar_fields["seed"])
        final_pages_text, separator, start_pages_text = scalar_fields["pages"].partition("/")
        if not separator:
            raise ValueError
        final_pages = int(final_pages_text)
        start_pages = int(start_pages_text)
    except ValueError as error:
        raise OracleError("completion contains malformed numeric fields") from error
    expected_total = expected_test_count * iterations
    if actual_iterations != iterations or executed + skipped != expected_total \
            or failures != 0 or final_pages != start_pages or actual_seed != seed \
            or tuple(actual_inject) != inject:
        raise OracleError(f"completion metadata mismatch: {completions[0]}")
    return {
        "profile": profile,
        "iterations": actual_iterations,
        "executed": executed,
        "skipped": skipped,
    }


def wait_for_stable(path: Path, observations: int = 5, interval: float = 1.0) -> None:
    previous = -1
    stable = 0
    for _ in range(observations):
        size = path.stat().st_size
        if size == previous:
            stable += 1
            if stable == 2:
                return
        else:
            previous = size
            stable = 0
        time.sleep(interval)
    raise OracleError("serial log did not become stable")


def _scalar_fields(tokens: list[str]) -> dict[str, str]:
    try:
        fields = parse_fields(" ".join(tokens))
    except StructuredKVError as error:
        raise OracleError("record contains malformed or duplicate fields") from error
    if not all(isinstance(value, str) for value in fields.values()):
        raise OracleError("record fields must be scalar strings")
    return {key: value for key, value in fields.items() if isinstance(value, str)}


def _completion_fields(line: str, verdict: str) -> dict[str, str | list[str] | None]:
    prefix = "test: complete "
    suffix = f" {verdict}"
    if not line.startswith(prefix) or not line.endswith(suffix):
        raise OracleError(f"malformed or non-{verdict} complete line: {line}")
    try:
        return parse_fields(line[len(prefix):-len(suffix)])
    except StructuredKVError as error:
        raise OracleError("completion contains malformed or duplicate fields") from error


def _enabled(name: str, default: bool = False) -> bool:
    return os.environ.get(name, "1" if default else "0") == "1"


def _single_record(text: str, prefix: str) -> str:
    records = [line for line in text.splitlines() if line.startswith(prefix)]
    if len(records) != 1:
        raise OracleError(f"controlled fatal-stop record is not unique: {prefix}")
    return records[0]


def _hex_field(value: str) -> int:
    if len(value) != 16 or any(character not in "0123456789abcdef" for character in value):
        raise OracleError("record contains a non-canonical hex field")
    return int(value, 16)


def _append_terminal(path: Path, reason: str, runner_status: int) -> None:
    with path.open("a", encoding="utf-8") as stream:
        stream.write(f"exit_reason={reason}\n")
        stream.write(f"runner_exit_status={runner_status}\n")


def _complete_envelope(text: str) -> bool:
    return re.search(
        r"zero\.dump\.envelope\.v1 begin .*?zero\.dump\.envelope\.v1 end",
        text, re.DOTALL) is not None


def evaluate_fatal_uart_busy(text: str, qemu_status: int,
        injections: tuple[str, ...]) -> None:
    if injections != ("fatal-uart-busy",):
        raise OracleError("fatal UART busy oracle requires its manifest injection")
    if qemu_status != 9:
        raise OracleError("fatal UART busy QEMU status does not attest poll exhaustion")
    if _complete_envelope(text):
        raise OracleError("fatal UART busy unexpectedly produced a complete envelope")
    if re.search(r"^test: complete .* PASS\r?$", text, re.MULTILINE) \
            or re.search(r"zero\.dump\.envelope\.v1 begin .*reason=test-pass(?:\s|$)", text):
        raise OracleError("fatal UART busy contains guest PASS evidence")


def _append_uart_busy_terminal(path: Path) -> None:
    fields = {
        "transport_schema": "scaffold.uart-transport.v1",
        "transport": "uart16550-com1",
        "transport_fault": "permanent-busy",
        "transport_outcome": "poll-budget-exhausted",
        "transport_source": "guest-latch-debug-exit",
        "terminal_envelope": "not-complete",
        "watchdog": "not-fired",
        "diagnostic_verdict": "no-pass",
        "exit_reason": "uart-failure-bounded",
        "runner_exit_status": "0",
    }
    with path.open("a", encoding="utf-8") as stream:
        for key, value in fields.items():
            stream.write(f"{key}={value}\n")


def _ring_text(dump: dict[str, object]) -> str:
    sections = dump.get("sections")
    if not isinstance(sections, list):
        raise OracleError("terminal dump has no sections")
    rings = [section for section in sections
        if isinstance(section, dict) and section.get("schema") == "zero.dump.ring.v1"]
    if len(rings) != 1 or not isinstance(rings[0].get("payload"), bytes):
        raise OracleError("terminal dump has no unique decoded ring")
    return rings[0]["payload"].decode("utf-8", errors="replace")


def _validate_boot_messages(dump: dict[str, object], qemu_smp: int) -> None:
    sections = dump.get("sections")
    if not isinstance(sections, list):
        raise OracleError("terminal dump has no sections")
    matches = [section for section in sections
               if isinstance(section, dict)
               and section.get("schema") == "zero.dump.messages.v1"]
    if len(matches) != 1 or not isinstance(matches[0].get("message_records"), list):
        raise OracleError("terminal dump has no unique decoded message section")
    records = matches[0]["message_records"]
    topology = [record for record in records
                if isinstance(record, dict) and record.get("message") == 0x101]
    platform = [record for record in records
                if isinstance(record, dict) and record.get("message") == 0x10c]
    if len(topology) != 1 or len(platform) != 1:
        raise OracleError("requires one complete typed guest boot summary")
    try:
        described = int(str(topology[0]["arg0"]), 16)
        started = int(str(topology[0]["arg1"]), 16)
        platform_values = tuple(int(str(platform[0][f"arg{index}"]), 16)
                                for index in range(4))
    except (KeyError, ValueError) as error:
        raise OracleError("typed guest boot summary is malformed") from error
    if described != qemu_smp or started != qemu_smp:
        raise OracleError("guest topology does not match requested SMP")
    if platform_values[:3] != (1, 1, 4) or platform_values[3] not in (0, 1):
        raise OracleError("guest platform summary does not match x86_64 UEFI boot")


def _classification(dump: dict[str, object]) -> tuple[str, str]:
    envelope = dump.get("envelope")
    if not isinstance(envelope, dict):
        raise OracleError("terminal dump envelope is malformed")
    kind = envelope.get("kind")
    reason = envelope.get("reason")
    if not isinstance(kind, str) or not isinstance(reason, str):
        raise OracleError("terminal dump classification is malformed")
    return kind, reason


def _require_classification(
    dump: dict[str, object], kind: str, reason: str,
) -> None:
    observed = _classification(dump)
    if observed != (kind, reason):
        raise OracleError(
            f"terminal dump classification is {observed[0]}/{observed[1]}, "
            f"expected {kind}/{reason}"
        )


def evaluate_failure_text(text: str) -> dict[str, int | str]:
    lines = [_strip_prefix(line) for line in text.splitlines()]
    completions = [line for line in lines if line.startswith("test: complete ")]
    if len(completions) != 1:
        raise OracleError("test-fail terminal dump requires exactly one completion record")
    fields = _completion_fields(completions[0], "FAIL")
    if set(fields) != {"iterations", "executed", "skipped", "failures", "pages",
                       "cooperative_tlb", "seed", "inject"}:
        raise OracleError("test-fail completion fields do not match the protocol")
    if not isinstance(fields["inject"], list):
        raise OracleError("test-fail completion inject field must be an array")
    try:
        executed = int(str(fields["executed"]))
        skipped = int(str(fields["skipped"]))
        failures = int(str(fields["failures"]))
    except (TypeError, ValueError) as error:
        raise OracleError("test-fail completion contains malformed counts") from error
    if executed <= 0 or skipped < 0 or failures <= 0:
        raise OracleError("test-fail completion does not describe a first failure")
    return {"executed": executed, "skipped": skipped, "failures": failures}


def evaluate_fatal(text: str, qemu_status: int, trigger: str, panic: str,
        require_ack: bool, expected_targets: int | None = None) -> None:
    if qemu_status != 7:
        raise OracleError("controlled fatal-stop QEMU status is not panic")
    if trigger not in text:
        raise OracleError("controlled fatal-stop trigger is missing")
    envelope_begin = "zero.dump.envelope.v1 begin "
    envelope_end = "zero.dump.envelope.v1 end"
    begin_position = text.rfind(envelope_begin)
    end_position = text.rfind(envelope_end)
    if begin_position < 0 or end_position < begin_position:
        raise OracleError("controlled fatal-stop envelope is missing")
    envelope = text[begin_position:end_position + len(envelope_end)]
    if not re.search(r"zero\.dump\.envelope\.v1 begin .*reason=panic(?:\s|$)", envelope):
        raise OracleError("controlled fatal-stop envelope reason is not panic")
    if envelope.count(panic) != 1:
        raise OracleError("controlled fatal-stop panic owner is not unique")
    ordered_markers = (
        "zero.dump.envelope.v1 begin ",
        "zero.dump.boot.v1 ",
        "zero.dump.panic.v1 begin",
        "zero.dump.panic.v1 end",
        "zero.dump.stop.v1",
        "zero.dump.capture.v1",
        "zero.dump.cpus.v1 begin",
        "zero.dump.cpus.v1 end",
        "zero.dump.stack.v1 begin",
        "zero.dump.stack.v1 end",
        "zero.dump.ring.v1 begin",
        "zero.dump.ring.v1 end",
        envelope_end,
    )
    positions = []
    for marker in ordered_markers:
        if envelope.count(marker) != 1:
            raise OracleError(f"controlled fatal-stop module is not unique: {marker}")
        positions.append(envelope.index(marker))
    if positions != sorted(positions):
        raise OracleError("controlled fatal-stop modules are out of order")

    stop_record = _single_record(envelope, "zero.dump.stop.v1 ")
    stop_fields = _scalar_fields(stop_record.split()[1:])
    required_stop_fields = {
        "targets", "acknowledgements", "stop_available", "delivery_failed", "status",
    }
    if set(stop_fields) != required_stop_fields:
        raise OracleError("controlled fatal-stop record fields do not match schema")
    try:
        targets = _hex_field(stop_fields["targets"])
        acknowledgements = _hex_field(stop_fields["acknowledgements"])
        stop_available = _hex_field(stop_fields["stop_available"])
        delivery_failed = _hex_field(stop_fields["delivery_failed"])
    except KeyError as error:
        raise OracleError("controlled fatal-stop record is missing a field") from error
    complete = delivery_failed == 0 and acknowledgements == targets
    if acknowledgements > targets or stop_available not in (0, 1) \
            or delivery_failed not in (0, 1):
        raise OracleError("controlled fatal-stop record contains invalid values")
    if stop_fields["status"] != ("complete" if complete else "incomplete"):
        raise OracleError("controlled fatal-stop status contradicts its counters")

    capture_record = _single_record(envelope, "zero.dump.capture.v1 ")
    capture_fields = _scalar_fields(capture_record.split()[1:])
    required_capture_fields = {
        "status", "ready_cpus", "committed_cpus", "targeted_cpus",
        "targeted_committed", "local_status", "local_source", "local_vector",
        "local_rip",
    }
    if set(capture_fields) != required_capture_fields:
        raise OracleError("controlled fatal capture fields do not match schema")
    try:
        ready_cpus = _hex_field(capture_fields["ready_cpus"])
        committed_cpus = _hex_field(capture_fields["committed_cpus"])
        targeted_cpus = _hex_field(capture_fields["targeted_cpus"])
        targeted_committed = _hex_field(capture_fields["targeted_committed"])
        local_source = _hex_field(capture_fields["local_source"])
        local_vector = _hex_field(capture_fields["local_vector"])
        local_rip = _hex_field(capture_fields["local_rip"])
    except KeyError as error:
        raise OracleError("controlled fatal capture count is invalid") from error
    if capture_fields["status"] != "complete" \
            or capture_fields["local_status"] != "committed" \
            or local_source != 3 or local_vector != 0 or local_rip == 0 \
            or targeted_cpus != targets or targeted_committed != targets \
            or ready_cpus < targets + 1 or committed_cpus < targets + 1:
        raise OracleError("controlled fatal capture is incomplete")

    try:
        decoded = decode_dump(envelope.encode())
    except DumpDecodeError as error:
        raise OracleError(f"controlled terminal dump does not decode: {error}") from error
    _require_classification(decoded, "fatal", "panic")
    cpu_sections = [section for section in decoded["sections"]
                    if section.get("schema") == "zero.dump.cpus.v1"]
    if len(cpu_sections) != 1 or cpu_sections[0].get("begin_fields", {}).get("status") != "complete":
        raise OracleError("controlled fatal CPU records are missing or truncated")
    cpu_records = cpu_sections[0].get("crash_records")
    if not isinstance(cpu_records, list):
        raise OracleError("controlled fatal CPU records did not decode")
    local_records = [record for record in cpu_records if record.get("local")]
    targeted_records = [record for record in cpu_records if record.get("targeted")]
    if len(local_records) != 1 or local_records[0].get("slot_state") != "committed" \
            or local_records[0].get("source") != 3 or local_records[0].get("vector") != 0 \
            or int(str(local_records[0].get("rip", "0")), 16) == 0:
        raise OracleError("controlled fatal local CPU record is not the panic capture")
    if len(targeted_records) != targets or any(
            record.get("slot_state") != "committed"
            or (require_ack and not record.get("acknowledged"))
            or record.get("source") != 1
            or record.get("vector") != 2
            for record in targeted_records):
        raise OracleError("controlled fatal remote CPU records are incomplete")

    ring_record = _single_record(envelope, "zero.dump.ring.v1 begin ")
    ring_fields = _scalar_fields(ring_record.split()[2:])
    required_ring_fields = {
        "status", "encoding", "commit_sequence", "total_bytes", "rotations",
        "available_bytes", "copied_bytes",
    }
    if set(ring_fields) != required_ring_fields:
        raise OracleError("controlled fatal ring fields do not match schema")
    if ring_fields["status"] not in ("ok", "writer-active", "changed"):
        raise OracleError("controlled fatal ring status is invalid")
    if ring_fields["encoding"] != "hex":
        raise OracleError("controlled fatal ring payload is not safely encoded")
    try:
        commit_sequence = _hex_field(ring_fields["commit_sequence"])
        total_bytes = _hex_field(ring_fields["total_bytes"])
        rotations = _hex_field(ring_fields["rotations"])
        available_bytes = _hex_field(ring_fields["available_bytes"])
        copied_bytes = _hex_field(ring_fields["copied_bytes"])
    except KeyError as error:
        raise OracleError("controlled fatal ring byte count is invalid") from error
    if copied_bytes > available_bytes or available_bytes > total_bytes:
        raise OracleError("controlled fatal ring byte counts are inconsistent")
    if ring_fields["status"] != "ok" and copied_bytes:
        raise OracleError("unavailable controlled fatal ring carries payload data")
    payload_begin = envelope.index("\n", envelope.index(ring_record)) + 1
    payload_end = envelope.index("zero.dump.ring.v1 end", payload_begin)
    payload = "".join(envelope[payload_begin:payload_end].split())
    if any(character not in "0123456789abcdef" for character in payload):
        raise OracleError("controlled fatal ring payload contains non-hex data")
    if len(payload) != copied_bytes * 2:
        raise OracleError("controlled fatal ring payload length does not match metadata")

    if require_ack and "terminal-stop incomplete" in envelope:
        raise OracleError("controlled fatal-stop did not stop every target CPU")
    if require_ack:
        if not stop_available or targets == 0 or not complete:
            raise OracleError("controlled fatal-stop did not acknowledge every target CPU")
        if expected_targets is not None and targets != expected_targets:
            raise OracleError("controlled fatal-stop target count does not match profile")
        if envelope.count("terminal-stop complete:") != 1:
            raise OracleError("controlled fatal-stop completion record is not unique")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--serial", type=Path, required=True)
    parser.add_argument("--terminal", type=Path, required=True)
    parser.add_argument("--timeout-marker", type=Path, required=True)
    parser.add_argument("--qemu-status", type=int, required=True)
    parser.add_argument("--expected-test-count", type=int, required=True)
    parser.add_argument("--qemu-smp", type=int, required=True)
    parser.add_argument("--timeout-seconds", type=int, required=True)
    parser.add_argument("--terminal-policy", choices=("exit", "hang-on-fault"), default="exit")
    arguments = parser.parse_args(argv)
    try:
        wait_for_stable(arguments.serial)
        sys.stdout.buffer.write(arguments.serial.read_bytes())
        sys.stdout.buffer.flush()
        if arguments.timeout_marker.is_file():
            _append_terminal(arguments.terminal, "timeout", 1)
            print(f"QEMU integration oracle: timed out after "
                  f"{arguments.timeout_seconds}s", file=sys.stderr)
            return 1
        data = arguments.serial.read_bytes()
        text = data.decode("utf-8", errors="replace")
        if _enabled("ZERO_QEMU_EXPECT_FATAL_UART_BUSY"):
            injections = tuple(filter(None,
                os.environ.get("ZERO_TEST_INJECT", "").split(",")))
            evaluate_fatal_uart_busy(text, arguments.qemu_status, injections)
            _append_uart_busy_terminal(arguments.terminal)
            print("QEMU fatal UART busy: bounded diagnostic failure, no guest PASS")
            return 0
        dump = decode_dump(data)
        _validate_boot_messages(dump, arguments.qemu_smp)
        ring_text = _ring_text(dump)
        sys.stdout.write("\nDecoded kernel ring\n===================\n")
        sys.stdout.write(ring_text)
        if ring_text and not ring_text.endswith("\n"):
            sys.stdout.write("\n")
        sys.stdout.flush()
        semantic_text = text + "\n" + ring_text
        effective_status = arguments.qemu_status
        if arguments.terminal_policy == "hang-on-fault":
            effective_status = {
                ("completion", "test-pass"): 1,
                ("completion", "test-fail"): 3,
                ("fatal", "panic"): 7,
            }.get(_classification(dump), arguments.qemu_status)
        if _enabled("ZERO_QEMU_EXPECT_FATAL_STOP"):
            trigger = os.environ.get("ZERO_QEMU_FATAL_TRIGGER", "test: triggering fatal-stop probe")
            panic = os.environ.get("ZERO_QEMU_FATAL_PANIC", "panic: test: fatal-stop probe")
            expected_targets_text = os.environ.get("ZERO_QEMU_EXPECTED_FATAL_TARGETS")
            expected_targets = int(expected_targets_text) if expected_targets_text else None
            evaluate_fatal(semantic_text, effective_status, trigger, panic,
                _enabled("ZERO_QEMU_REQUIRE_FATAL_ACK", True), expected_targets)
            _append_terminal(arguments.terminal, "controlled-fatal-pass", 0)
            return 0
        expected_reason = "test-pass" if effective_status == 1 else "test-fail"
        _require_classification(dump, "completion", expected_reason)
        if expected_reason == "test-fail":
            result = evaluate_failure_text(ring_text)
        else:
            seed_text = os.environ.get("ZERO_TEST_SEED")
            if seed_text is None:
                raise OracleError("ZERO_TEST_SEED is required for integration oracle")
            result = evaluate_text(
                ring_text,
                qemu_status=effective_status,
                expected_test_count=arguments.expected_test_count,
                iterations=int(os.environ.get("ZERO_TEST_ITERATIONS", "100")),
                seed=int(seed_text),
                inject=tuple(filter(None, os.environ.get("ZERO_TEST_INJECT", "").split(","))),
                profile=os.environ.get("ZERO_QEMU_TEST_PROFILE", "active"),
                qemu_smp=arguments.qemu_smp,
            )
    except (OSError, DumpDecodeError, OracleError, ValueError) as error:
        print(f"QEMU integration oracle: {error}", file=sys.stderr)
        _append_terminal(arguments.terminal, "oracle-error", 1)
        return 1
    if expected_reason == "test-fail":
        print(
            f"QEMU integration profile {os.environ.get('ZERO_QEMU_TEST_PROFILE', 'active')}: "
            f"FAIL executed={result['executed']} skipped={result['skipped']}"
        )
        _append_terminal(arguments.terminal, "test-fail", 1)
        return 1
    print(
        f"QEMU integration profile {result['profile']}: PASS "
        f"tests_per_iteration={arguments.expected_test_count} iterations={result['iterations']} "
        f"executed={result['executed']} skipped={result['skipped']}"
    )
    _append_terminal(arguments.terminal, "test-pass", 0)
    return 0


if __name__ == "__main__":
    sys.exit(main())
