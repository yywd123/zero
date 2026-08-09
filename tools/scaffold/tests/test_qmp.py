from __future__ import annotations

import json
import socket
import sys
import tempfile
import threading
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from qmp import QmpError, quit_qemu


class QmpTests(unittest.TestCase):
    def test_quit_negotiates_capabilities(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            socket_path = Path(directory) / "qmp.sock"
            commands: list[str] = []
            ready = threading.Event()

            def server() -> None:
                with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
                    listener.bind(str(socket_path))
                    listener.listen(1)
                    ready.set()
                    connection, _ = listener.accept()
                    with connection, connection.makefile("rwb", buffering=0) as stream:
                        stream.write(b'{"QMP":{"version":{}}}\r\n')
                        for _ in range(2):
                            command = json.loads(stream.readline())["execute"]
                            commands.append(command)
                            stream.write(b'{"return":{}}\r\n')

            thread = threading.Thread(target=server)
            thread.start()
            self.assertTrue(ready.wait(1))
            quit_qemu(socket_path)
            thread.join(timeout=1)
            self.assertEqual(commands, ["qmp_capabilities", "quit"])

    def test_rejects_missing_greeting(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            socket_path = Path(directory) / "qmp.sock"
            ready = threading.Event()

            def server() -> None:
                with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
                    listener.bind(str(socket_path))
                    listener.listen(1)
                    ready.set()
                    connection, _ = listener.accept()
                    with connection:
                        connection.sendall(b'{"event":"READY"}\r\n')

            thread = threading.Thread(target=server)
            thread.start()
            self.assertTrue(ready.wait(1))
            with self.assertRaises(QmpError):
                quit_qemu(socket_path)
            thread.join(timeout=1)


if __name__ == "__main__":
    unittest.main()
