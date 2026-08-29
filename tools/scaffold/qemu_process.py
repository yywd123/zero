from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path
from typing import TYPE_CHECKING, Callable

import common
from attempt_journal import AttemptJournal, process_start_identity, stream_identity
from dump_decode import (
    DumpDecodeError, _resolve_symbols, decode_dump, format_dump, format_symbols,
    verify_symbol_file,
)
from qmp import quit_qemu

if TYPE_CHECKING:
    import prepared_input


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--timeout", type=int, required=True)
    parser.add_argument("--qmp", type=Path, required=True)
    parser.add_argument("--qmp-journal", type=Path)
    parser.add_argument("--attempt-id")
    parser.add_argument("--attempt-journal", type=Path)
    parser.add_argument("--attempt-serial", type=Path)
    parser.add_argument("--timeout-marker", type=Path, required=True)
    parser.add_argument("--log", type=Path, required=True)
    parser.add_argument("--serial", type=Path)
    parser.add_argument("--symbols", type=Path)
    parser.add_argument("--gdb-result", type=Path)
    parser.add_argument("--gdb-skip-reason")
    parser.add_argument("--prepared-firmware-fd", type=int)
    parser.add_argument("--prepared-record-fd", type=int)
    parser.add_argument("--expected-record-identity")
    parser.add_argument("--expected-resource-identity")
    parser.add_argument("--verification-result", type=Path)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    arguments = parser.parse_args(argv)
    command = arguments.command
    if command[:1] == ["--"]:
        command = command[1:]
    if not command:
        parser.error("QEMU command is required after --")
    if (arguments.attempt_id is None) != (arguments.attempt_journal is None):
        parser.error("--attempt-id and --attempt-journal must be provided together")
    prepared_firmware = (
        arguments.prepared_firmware_fd,
        arguments.prepared_record_fd,
        arguments.expected_record_identity,
        arguments.expected_resource_identity,
        arguments.verification_result,
    )
    if any(value is not None for value in prepared_firmware) \
            and any(value is None for value in prepared_firmware):
        parser.error(
            "prepared firmware fd, record fd, expected identities, and verification result "
            "must be provided together"
        )
    firmware_pass_fds: tuple[int, ...] = ()
    received: prepared_input.PreparedInput | None = None
    if arguments.prepared_firmware_fd is not None:
        import prepared_input
        import prepare_model

        assert arguments.prepared_record_fd is not None
        assert arguments.expected_record_identity is not None
        assert arguments.expected_resource_identity is not None
        assert arguments.verification_result is not None
        resource_identity = prepare_model.parse_resource_identity(
            arguments.expected_resource_identity,
        )
        os.set_inheritable(arguments.prepared_firmware_fd, False)
        os.set_inheritable(arguments.prepared_record_fd, False)
        received = prepared_input.receive_prepared_input(
            arguments.prepared_firmware_fd,
            arguments.prepared_record_fd,
            arguments.expected_record_identity,
            resource_identity,
        )
        try:
            _validate_prepared_firmware_command(command, received.firmware_fd)
            _write_verification_result(
                arguments.verification_result,
                preparation_record_identity=received.record_identity,
                resource_identity=received.resource_identity.encode(),
                qemu_argv_identity=common.value_identity(command),
            )
        except BaseException:
            try:
                received.close()
            except BaseException:
                pass
            received = None
            raise
        firmware_pass_fds = (received.firmware_fd,)
    attempt = AttemptJournal(arguments.attempt_journal, arguments.attempt_id) \
        if arguments.attempt_journal is not None else None

    def process_started(process: subprocess.Popen[bytes]) -> None:
        if attempt is not None:
            attempt.append(
                "qemu-started",
                qemu_process=process_start_identity(process.pid, command),
                serial=stream_identity(arguments.attempt_serial)
                if arguments.attempt_serial else {
                    "status": "unavailable", "reason": "serial-path-not-provided"},
            )

    def interrupted(_signum: int, _frame: object) -> None:
        raise KeyboardInterrupt

    for signum in (signal.SIGHUP, signal.SIGTERM):
        signal.signal(signum, interrupted)

    status: int
    was_interrupted = False
    try:
        if arguments.serial is None:
            def timeout() -> None:
                arguments.timeout_marker.touch()
                quit_qemu(arguments.qmp, journal_path=arguments.qmp_journal,
                          attempt_id=arguments.attempt_id,
                          attempt_journal_path=arguments.attempt_journal)

            result = common.run_command(
                command,
                output_mode="quiet",
                log_path=arguments.log,
                execution_timeout=arguments.timeout,
                termination_timeout=5,
                timeout_handler=timeout,
                process_started_handler=process_started,
                pass_fds=firmware_pass_fds,
            )
            status = result.exit_code
        else:
            status = _run_interactive(
                arguments, command, process_started, pass_fds=firmware_pass_fds,
            )
    except KeyboardInterrupt:
        status = 130
        was_interrupted = True
    except BaseException:
        if received is not None:
            try:
                received.close()
            except BaseException:
                pass
        raise

    cleanup_error: BaseException | None = None
    if received is not None:
        try:
            received.close()
        except BaseException as error:
            cleanup_error = error
    terminal_status = status if status != 0 or cleanup_error is None else 1
    if attempt is not None:
        fields: dict[str, object] = {
            "qemu_status": status,
            "serial": stream_identity(arguments.attempt_serial, include_hash=True)
            if arguments.attempt_serial else {
                "status": "unavailable", "reason": "serial-path-not-provided"},
        }
        if cleanup_error is not None:
            fields["prepared_input_cleanup_error"] = {
                "type": type(cleanup_error).__name__,
                "message": str(cleanup_error),
            }
        try:
            attempt.append("terminal-observed", unique=True, **fields)
        except RuntimeError:
            if not was_interrupted:
                raise
    return terminal_status


def _complete_envelope(
    path: Path,
) -> tuple[bool, int | None, str | None, str | None]:
    try:
        dump = decode_dump(path.read_bytes())
    except (OSError, DumpDecodeError):
        return False, None, None, None
    envelope = dump.get("envelope")
    if not isinstance(envelope, dict):
        return False, None, None, None
    kind = envelope.get("kind")
    reason = envelope.get("reason")
    image_base = envelope.get("image_base")
    if not isinstance(kind, str) or not isinstance(reason, str):
        return False, None, None, None
    try:
        parsed_image_base = int(image_base, 16) if isinstance(image_base, str) else None
    except ValueError:
        parsed_image_base = None
    return (
        True,
        parsed_image_base,
        kind,
        reason,
    )


def _validate_prepared_firmware_command(command: list[str], descriptor: int) -> None:
    import prepared_input

    expected = f"/proc/self/fd/{descriptor}"
    pflash_specs: list[str] = []
    index = 0
    while index < len(command):
        argument = command[index]
        if argument in ("-bios", "-pflash") \
                or argument.startswith("-bios=") or argument.startswith("-pflash="):
            raise prepared_input.PreparedInputError(
                "prepared firmware command must not contain a mutable firmware path"
            )
        if argument == "-drive":
            if index + 1 >= len(command):
                raise prepared_input.PreparedInputError("QEMU -drive option has no value")
            specification = command[index + 1]
            index += 1
        elif argument.startswith("-drive="):
            specification = argument.removeprefix("-drive=")
        else:
            index += 1
            continue
        fields = specification.split(",")
        if "if=pflash" in fields:
            pflash_specs.append(specification)
        index += 1

    references = []
    for specification in pflash_specs:
        references.extend(
            field.removeprefix("file=")
            for field in specification.split(",") if field.startswith("file=")
        )
    if len(pflash_specs) != 1 or references != [expected]:
        raise prepared_input.PreparedInputError(
            "prepared firmware command must contain exactly one pflash "
            f"file={expected} reference and no mutable pflash path"
        )


def _write_verification_result(
    path: Path,
    *,
    preparation_record_identity: str,
    resource_identity: str,
    qemu_argv_identity: str,
) -> None:
    result = {
        "schema": "scaffold.qemu-prepared-input-verification.v1",
        "preparation_record_identity": preparation_record_identity,
        "resource_identity": resource_identity,
        "qemu_argv_identity": qemu_argv_identity,
    }
    encoded = json.dumps(
        result, sort_keys=True, separators=(",", ":"), ensure_ascii=True,
    ).encode("ascii") + b"\n"
    descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC, 0o600)
    try:
        written = 0
        while written < len(encoded):
            count = os.write(descriptor, encoded[written:])
            if count <= 0:
                raise OSError("verification result write made no progress")
            written += count
        os.fsync(descriptor)
    finally:
        os.close(descriptor)


def _write_gdb_result(path: Path | None, status: str, reason: str) -> None:
    if path is not None:
        path.write_text(f"gdb_attach={status}\nreason={reason}\n", encoding="ascii")


def _gdb_attachable(kind: str | None, reason: str | None) -> bool:
    return kind == "fatal" or (kind, reason) == ("completion", "test-fail")


def _decode_for_gdb(serial: Path, symbols: Path) -> tuple[str, int]:
    dump = decode_dump(serial.read_bytes())
    build_id = verify_symbol_file(dump, symbols)
    symbols_file, resolved = _resolve_symbols(dump, symbols)
    reason = dump.get("envelope")
    image_base_text = reason.get("image_base") if isinstance(reason, dict) else None
    if not isinstance(image_base_text, str) or not re.fullmatch(r"[0-9a-fA-F]+", image_base_text):
        raise DumpDecodeError("terminal envelope has no valid image_base")
    output = "Pre-GDB terminal dump\n=====================\n" + format_dump(dump)
    output += f"\nSymbols verified\n  file: {symbols.resolve()}\n  build-id: {build_id}\n"
    if resolved:
        assert symbols_file is not None
        output += "\n" + format_symbols(dump, symbols_file, resolved)
    elif symbols_file is not None:
        output += "  stacktrace: no image-relative addresses in dump\n"
    return output, int(image_base_text, 16)


def _run_gdb(argv: list[str], terminal: object) -> int:
    original_foreground = os.tcgetpgrp(terminal.fileno())
    gdb = subprocess.Popen(
        argv, cwd=common.REPO_ROOT, stdin=terminal, stdout=terminal, stderr=terminal,
        process_group=0,
    )
    try:
        _set_terminal_foreground(terminal.fileno(), gdb.pid)
        os.killpg(gdb.pid, signal.SIGCONT)
        return gdb.wait()
    finally:
        _set_terminal_foreground(terminal.fileno(), original_foreground)


def _set_terminal_foreground(fd: int, process_group: int) -> None:
    previous = signal.signal(signal.SIGTTOU, signal.SIG_IGN)
    try:
        os.tcsetpgrp(fd, process_group)
    finally:
        signal.signal(signal.SIGTTOU, previous)


def _run_interactive(arguments: argparse.Namespace, command: list[str],
                      process_started: Callable[[subprocess.Popen[bytes]], None]
                      = lambda _process: None,
                      *, pass_fds: tuple[int, ...] = ()) -> int:
    started = time.monotonic()
    with arguments.log.open("wb") as log:
        process = common.spawn_process(
            command, stdout=log, stderr=subprocess.STDOUT, pass_fds=pass_fds,
        )
        try:
            process_started(process)
        except BaseException:
            common.terminate_process_group(process, timeout=5)
            raise
        try:
            while process.poll() is None:
                complete, image_base, kind, reason = _complete_envelope(arguments.serial)
                attach = _gdb_attachable(kind, reason)
                if time.monotonic() - started > arguments.timeout:
                    arguments.timeout_marker.touch()
                    try:
                        quit_qemu(arguments.qmp,
                                  journal_path=arguments.qmp_journal,
                                  attempt_id=arguments.attempt_id,
                                  attempt_journal_path=arguments.attempt_journal)
                    except Exception:
                        process.terminate()
                    break
                if complete and kind == "diagnostic":
                    _write_gdb_result(
                        arguments.gdb_result, "not-triggered", "diagnostic-policy",
                    )
                    try:
                        quit_qemu(
                            arguments.qmp,
                            journal_path=arguments.qmp_journal,
                            attempt_id=arguments.attempt_id,
                            attempt_journal_path=arguments.attempt_journal,
                        )
                    except Exception:
                        process.terminate()
                    break
                if complete and attach:
                    if arguments.gdb_skip_reason:
                        _write_gdb_result(arguments.gdb_result, "skipped", arguments.gdb_skip_reason)
                    elif shutil.which("gdb") is None:
                        _write_gdb_result(arguments.gdb_result, "skipped", "gdb-missing")
                    elif image_base is None or arguments.symbols is None:
                        _write_gdb_result(arguments.gdb_result, "skipped", "dump-metadata-missing")
                    else:
                        try:
                            terminal = open(os.ttyname(sys.stdin.fileno()), "r+b", buffering=0)
                        except OSError:
                            _write_gdb_result(
                                arguments.gdb_result, "skipped", "interactive-terminal-missing",
                            )
                            terminal = None
                        if terminal is not None:
                            with terminal:
                                try:
                                    decoded, verified_image_base = _decode_for_gdb(
                                        arguments.serial, arguments.symbols,
                                    )
                                except (OSError, DumpDecodeError) as error:
                                    terminal.write(f"debug: pre-GDB decode failed: {error}\n".encode("utf-8"))
                                    _write_gdb_result(
                                        arguments.gdb_result, "skipped", "pre-gdb-decode-failed",
                                    )
                                else:
                                    terminal.write(decoded.encode("utf-8"))
                                    terminal.write(
                                        f"\ndebug: launching GDB for image_base=0x{verified_image_base:x}; "
                                        "exit GDB to finalize capture\n".encode("utf-8")
                                    )
                                    gdb_status = _run_gdb([
                                        "gdb", "-q", "-ex", "set pagination off",
                                        "-ex", "set confirm off",
                                        "-ex", "target remote :1234",
                                        "-ex", f"add-symbol-file {arguments.symbols} -o 0x{verified_image_base:x}",
                                        "-ex", "set confirm on",
                                        "-ex", "x/i $pc",
                                    ], terminal)
                                    _write_gdb_result(
                                        arguments.gdb_result,
                                        "completed" if gdb_status == 0 else "skipped",
                                        "gdb-exited" if gdb_status == 0 else f"attach-failed-{gdb_status}",
                                    )
                    try:
                        quit_qemu(arguments.qmp,
                                  journal_path=arguments.qmp_journal,
                                  attempt_id=arguments.attempt_id,
                                  attempt_journal_path=arguments.attempt_journal)
                    except Exception:
                        process.terminate()
                    break
                time.sleep(0.1)
            return common.wait_process_group(process, timeout=5)
        except KeyboardInterrupt:
            common.terminate_process_group(process, timeout=5)
            raise


if __name__ == "__main__":
    sys.exit(main())
