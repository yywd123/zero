from __future__ import annotations

import argparse
import os
import sys
import time
from pathlib import Path

from serial import _strip_prefix
from integration_manifest import injection_mask


class OracleError(RuntimeError):
    pass


def evaluate(
    serial_path: Path,
    *,
    qemu_status: int,
    expected_test_count: int,
    iterations: int,
    seed: int,
    inject: int,
    profile: str,
    qemu_smp: int,
    require_no_skips: bool = False,
    require_skips: bool = False,
    expected_skip_names: tuple[str, ...] = (),
    required_log: str = "",
    require_complete_topology: bool = False,
) -> dict[str, int | str]:
    data = serial_path.read_bytes()
    lines = [_strip_prefix(line) for line in data.decode("utf-8", errors="replace").splitlines()]
    if sum(line.startswith("boot_dump.v1 guest.begin ") for line in lines) != 1 \
            or sum(line == "boot_dump.v1 guest.end" for line in lines) != 1:
        raise OracleError("requires one complete guest boot dump")
    if require_complete_topology:
        topology = [line for line in lines if line.startswith("boot_dump.v1 guest.topology ")]
        if len(topology) != 1:
            raise OracleError("requires exactly one guest topology record")
        fields = _fields(topology[0].split()[2:])
        if int(fields.get("described_cpus", "-1")) != qemu_smp \
                or int(fields.get("started_cpus", "-1")) != qemu_smp:
            raise OracleError("guest topology does not match requested SMP")
    if qemu_status != 1:
        raise OracleError(f"unexpected debug-exit status={qemu_status}, expected 1")
    completions = [line for line in lines if line.startswith("test: complete ")]
    if len(completions) != 1:
        raise OracleError("requires exactly one test: complete line")
    tokens = completions[0].split()
    if len(tokens) != 11 or tokens[:2] != ["test:", "complete"] or tokens[-1] != "PASS":
        raise OracleError(f"malformed or non-PASS complete line: {completions[0]}")
    fields = _fields(tokens[2:-1])
    required = {"iterations", "executed", "skipped", "failures", "pages", "cooperative_tlb", "seed", "inject"}
    if fields.keys() != required:
        raise OracleError("completion fields do not match the protocol")
    try:
        actual_iterations = int(fields["iterations"])
        executed = int(fields["executed"])
        skipped = int(fields["skipped"])
        failures = int(fields["failures"])
        int(fields["cooperative_tlb"])
        actual_seed = int(fields["seed"])
        final_pages_text, separator, start_pages_text = fields["pages"].partition("/")
        if not separator:
            raise ValueError
        final_pages = int(final_pages_text)
        start_pages = int(start_pages_text)
        actual_inject = int(fields["inject"], 16)
    except ValueError as error:
        raise OracleError("completion contains malformed numeric fields") from error
    expected_total = expected_test_count * iterations
    if actual_iterations != iterations or executed + skipped != expected_total \
            or failures != 0 or final_pages != start_pages or actual_seed != seed or actual_inject != inject:
        raise OracleError(f"completion metadata mismatch: {completions[0]}")
    if require_no_skips and skipped != 0:
        raise OracleError("completed with skipped tests")
    if require_skips and skipped == 0:
        raise OracleError("expected explicit topology skips")
    actual_skips = sorted(
        line for line in lines if line.startswith("  [SKIP] ")
    )
    if expected_skip_names:
        expected_skips = sorted(
            f"  [SKIP] iter=0 test={name} min_cpus=2 online_cpus=1"
            for name in expected_skip_names
        )
        if actual_skips != expected_skips:
            raise OracleError("topology skip names/count do not match expectation")
    if required_log and not any(required_log in line for line in lines):
        raise OracleError(f"did not exercise required path: {required_log}")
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


def _fields(tokens: list[str]) -> dict[str, str]:
    fields: dict[str, str] = {}
    for token in tokens:
        key, separator, value = token.partition("=")
        if not separator or not key or not value or key in fields:
            raise OracleError("record contains malformed or duplicate fields")
        fields[key] = value
    return fields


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


def _append_terminal(path: Path, reason: str) -> None:
    with path.open("a", encoding="utf-8") as stream:
        stream.write(f"exit_reason={reason}\n")


def evaluate_fatal(text: str, qemu_status: int, trigger: str, panic: str,
        require_ack: bool, expected_targets: int | None = None) -> None:
    if qemu_status != 7:
        raise OracleError("controlled fatal-stop QEMU status is not panic")
    if trigger not in text:
        raise OracleError("controlled fatal-stop trigger is missing")
    envelope_begin = "zero.fatal.envelope.v1 begin reason=panic"
    envelope_end = "zero.fatal.envelope.v1 end"
    begin_position = text.rfind(envelope_begin)
    end_position = text.rfind(envelope_end)
    if begin_position < 0 or end_position < begin_position:
        raise OracleError("controlled fatal-stop envelope is missing")
    envelope = text[begin_position:end_position + len(envelope_end)]
    if envelope.count(panic) != 1:
        raise OracleError("controlled fatal-stop panic owner is not unique")
    ordered_markers = (
        envelope_begin,
        "zero.fatal.panic.v1 begin",
        "zero.fatal.panic.v1 end",
        "zero.fatal.stack.v1 begin",
        "zero.fatal.stack.v1 end",
        "zero.fatal.stop.v1",
        "zero.fatal.ring.v1 begin",
        "zero.fatal.ring.v1 end",
        envelope_end,
    )
    positions = []
    for marker in ordered_markers:
        if envelope.count(marker) != 1:
            raise OracleError(f"controlled fatal-stop module is not unique: {marker}")
        positions.append(envelope.index(marker))
    if positions != sorted(positions):
        raise OracleError("controlled fatal-stop modules are out of order")

    stop_record = _single_record(envelope, "zero.fatal.stop.v1 ")
    stop_fields = _fields(stop_record.split()[1:])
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

    ring_record = _single_record(envelope, "zero.fatal.ring.v1 begin ")
    ring_fields = _fields(ring_record.split()[2:])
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
    payload_end = envelope.index("zero.fatal.ring.v1 end", payload_begin)
    payload = "".join(envelope[payload_begin:payload_end].split())
    if any(character not in "0123456789abcdef" for character in payload):
        raise OracleError("controlled fatal ring payload contains non-hex data")
    if len(payload) != copied_bytes * 2:
        raise OracleError("controlled fatal ring payload length does not match metadata")

    if "fatal-stop incomplete" in envelope:
        raise OracleError("controlled fatal-stop did not stop every target CPU")
    if require_ack:
        if not stop_available or targets == 0 or not complete:
            raise OracleError("controlled fatal-stop did not acknowledge every target CPU")
        if expected_targets is not None and targets != expected_targets:
            raise OracleError("controlled fatal-stop target count does not match profile")
        if envelope.count("fatal-stop complete:") != 1:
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
    arguments = parser.parse_args(argv)
    try:
        wait_for_stable(arguments.serial)
        sys.stdout.buffer.write(arguments.serial.read_bytes())
        sys.stdout.buffer.flush()
        if arguments.timeout_marker.is_file():
            _append_terminal(arguments.terminal, "timeout")
            raise OracleError(f"timed out after {arguments.timeout_seconds}s")
        if _enabled("ZERO_QEMU_EXPECT_FATAL_STOP"):
            text = arguments.serial.read_text(encoding="utf-8", errors="replace")
            trigger = os.environ.get("ZERO_QEMU_FATAL_TRIGGER", "test: triggering fatal-stop probe")
            panic = os.environ.get("ZERO_QEMU_FATAL_PANIC", "panic: test: fatal-stop probe")
            expected_targets_text = os.environ.get("ZERO_QEMU_EXPECTED_FATAL_TARGETS")
            expected_targets = int(expected_targets_text) if expected_targets_text else None
            evaluate_fatal(text, arguments.qemu_status, trigger, panic,
                _enabled("ZERO_QEMU_REQUIRE_FATAL_ACK", True), expected_targets)
            _append_terminal(arguments.terminal, "controlled-fatal-pass")
            return 0
        result = evaluate(
            arguments.serial,
            qemu_status=arguments.qemu_status,
            expected_test_count=arguments.expected_test_count,
            iterations=int(os.environ.get("ZERO_TEST_ITERATIONS", "100")),
            seed=int(os.environ.get("ZERO_TEST_SEED", "1")),
            inject=injection_mask(tuple(filter(None, os.environ.get("ZERO_TEST_INJECT", "").split(",")))),
            profile=os.environ.get("ZERO_QEMU_TEST_PROFILE", "active"),
            qemu_smp=arguments.qemu_smp,
            require_no_skips=_enabled("ZERO_QEMU_REQUIRE_NO_SKIPS"),
            require_skips=_enabled("ZERO_QEMU_REQUIRE_SKIPS"),
            expected_skip_names=tuple(filter(None, os.environ.get("ZERO_QEMU_EXPECTED_SKIP_NAMES", "").split(","))),
            required_log=os.environ.get("ZERO_QEMU_REQUIRED_LOG", ""),
            require_complete_topology=_enabled("ZERO_QEMU_REQUIRE_COMPLETE_TOPOLOGY"),
        )
    except (OSError, OracleError, ValueError) as error:
        print(f"QEMU integration oracle: {error}", file=sys.stderr)
        return 1
    print(
        f"QEMU integration profile {result['profile']}: PASS "
        f"tests_per_iteration={arguments.expected_test_count} iterations={result['iterations']} "
        f"executed={result['executed']} skipped={result['skipped']}"
    )
    _append_terminal(arguments.terminal, "pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
