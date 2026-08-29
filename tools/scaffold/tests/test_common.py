from __future__ import annotations

import fcntl
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import common
from common import run_command


class CommandRunnerTests(unittest.TestCase):
    def test_result_directory_durably_publishes_every_new_level(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            calls: list[tuple[int, int]] = []
            real_fsync = os.fsync

            def fsync(descriptor: int) -> None:
                metadata = os.fstat(descriptor)
                calls.append((metadata.st_dev, metadata.st_ino))
                real_fsync(descriptor)

            with mock.patch.object(common, "REPO_ROOT", root), \
                    mock.patch("common.os.fsync", side_effect=fsync):
                result = common.make_result_dir("prepare", "run")
            self.assertEqual(result, root / "output/scaffold-results/prepare/run")
            self.assertTrue(result.is_dir())
            self.assertGreaterEqual(len(calls), 8)
            self.assertTrue({
                (path.stat().st_dev, path.stat().st_ino)
                for path in (root, root / "output", root / "output/scaffold-results",
                             root / "output/scaffold-results/prepare", result)
            }.issubset(set(calls)))

    def test_result_directory_rejects_concurrent_final_eexist(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "output/scaffold-results/prepare/run").mkdir(parents=True)
            with mock.patch.object(common, "REPO_ROOT", root), \
                    self.assertRaises(FileExistsError):
                common.make_result_dir("prepare", "run")

    def test_result_directory_eexist_reopen_fsyncs_directory_and_parent(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            parent_path = Path(directory)
            parent = os.open(parent_path, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
            parent_metadata = os.fstat(parent)
            parent_identity = (parent_metadata.st_dev, parent_metadata.st_ino)
            real_mkdir = os.mkdir
            synced: list[tuple[int, int]] = []
            descriptor: int | None = None

            def raced_mkdir(name: str, *, dir_fd: int) -> None:
                real_mkdir(name, dir_fd=dir_fd)
                raise FileExistsError

            def fsync(descriptor: int) -> None:
                metadata = os.fstat(descriptor)
                synced.append((metadata.st_dev, metadata.st_ino))

            try:
                with mock.patch("common.os.mkdir", side_effect=raced_mkdir), \
                        mock.patch("common.os.fsync", side_effect=fsync):
                    descriptor = common._open_or_durable_create_directory(
                        parent, "raced", exclusive=False,
                    )
                parent = -1
                child_metadata = os.fstat(descriptor)
                self.assertEqual(
                    set(synced),
                    {parent_identity, (child_metadata.st_dev, child_metadata.st_ino)},
                )
            finally:
                if descriptor is not None:
                    os.close(descriptor)
                if parent >= 0:
                    os.close(parent)

    def test_command_without_log_path(self) -> None:
        result = run_command(["true"], echo=False)
        self.assertEqual(result.exit_code, 0)
        self.assertFalse(result.timed_out)

    def test_timeout_terminates_process_group(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result = run_command(
                ["sh", "-c", "sleep 30"],
                log_path=Path(directory) / "command.log",
                execution_timeout=0.1,
                echo=False,
            )
        self.assertTrue(result.timed_out)

    def test_timeout_runs_handler_before_termination(self) -> None:
        calls: list[str] = []
        result = run_command(
            ["python3", "-c", "import time; time.sleep(10)"],
            echo=False,
            execution_timeout=0.1,
            termination_timeout=0.1,
            timeout_handler=lambda: calls.append("timeout"),
        )
        self.assertTrue(result.timed_out)
        self.assertEqual(calls, ["timeout"])
        self.assertNotEqual(result.exit_code, 0)

    def test_exited_parent_with_inherited_pipe_is_bounded(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            started = time.monotonic()
            result = run_command(
                ["sh", "-c", "(sleep 30) & exit 0"],
                log_path=Path(directory) / "command.log",
                echo=False,
            )
        self.assertEqual(result.exit_code, 0)
        self.assertLess(time.monotonic() - started, 2.0)

    def test_exited_parent_with_term_ignoring_descendant_is_bounded(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            started = time.monotonic()
            result = run_command(
                ["sh", "-c", "(trap '' TERM; sleep 30) & exit 0"],
                log_path=Path(directory) / "command.log",
                echo=False,
            )
        self.assertEqual(result.exit_code, 0)
        self.assertLess(time.monotonic() - started, 2.0)

    def test_on_failure_requires_log_path(self) -> None:
        with self.assertRaises(ValueError):
            run_command(["false"], output_mode="on-failure")

    def test_quiet_still_writes_log(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "command.log"
            result = run_command(["sh", "-c", "printf hello"], log_path=log, output_mode="quiet")
            self.assertEqual(result.exit_code, 0)
            self.assertEqual(log.read_bytes(), b"hello")

    def test_pass_fds_reaches_child(self) -> None:
        descriptor = os.open("/dev/null", os.O_RDONLY | os.O_CLOEXEC)
        try:
            result = run_command([
                sys.executable, "-c",
                "import os, sys; os.fstat(int(sys.argv[1]))", str(descriptor),
            ], echo=False, pass_fds=(descriptor,))
        finally:
            os.close(descriptor)
        self.assertEqual(result.exit_code, 0)

    def test_pass_fds_rejects_non_closed_or_invalid_members(self) -> None:
        descriptor = os.open("/dev/null", os.O_RDONLY | os.O_CLOEXEC)
        try:
            invalid_values = ([descriptor], (True,), (-1,), (descriptor, descriptor))
            for value in invalid_values:
                with self.subTest(value=value), self.assertRaises(ValueError):
                    run_command(["true"], echo=False, pass_fds=value)  # type: ignore[arg-type]
        finally:
            os.close(descriptor)

    def test_pass_fds_rejects_descriptor_without_cloexec(self) -> None:
        descriptor = os.open("/dev/null", os.O_RDONLY | os.O_CLOEXEC)
        try:
            fcntl.fcntl(descriptor, fcntl.F_SETFD, 0)
            with self.assertRaisesRegex(ValueError, "FD_CLOEXEC"):
                run_command(["true"], echo=False, pass_fds=(descriptor,))
        finally:
            os.close(descriptor)


if __name__ == "__main__":
    unittest.main()
