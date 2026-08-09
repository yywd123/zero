from __future__ import annotations

import json
import socket
from pathlib import Path


class QmpError(RuntimeError):
    pass


def quit_qemu(socket_path: Path, timeout: float = 2.0) -> None:
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as connection:
        connection.settimeout(timeout)
        connection.connect(str(socket_path))
        stream = connection.makefile("rwb", buffering=0)
        greeting = _read_message(stream)
        if "QMP" not in greeting:
            raise QmpError("QMP greeting is missing")
        _execute(stream, "qmp_capabilities")
        _execute(stream, "quit")


def _execute(stream: object, command: str) -> None:
    stream.write(json.dumps({"execute": command}, separators=(",", ":")).encode("ascii") + b"\r\n")
    while True:
        message = _read_message(stream)
        if "error" in message:
            raise QmpError(f"QMP {command} failed: {message['error']}")
        if "return" in message:
            return


def _read_message(stream: object) -> dict[str, object]:
    line = stream.readline()
    if not line:
        raise QmpError("QMP connection closed")
    try:
        message = json.loads(line)
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise QmpError("malformed QMP response") from error
    if not isinstance(message, dict):
        raise QmpError("QMP response is not an object")
    return message
