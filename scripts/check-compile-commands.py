#!/usr/bin/env python3
import json
import pathlib
import subprocess


ROOT = pathlib.Path(__file__).resolve().parents[1]
DATABASE = ROOT / "compile_commands.json"


def fail(message: str) -> None:
    raise SystemExit(f"compile commands gate: {message}")


if not DATABASE.exists():
    ignored = subprocess.run(
        ["git", "check-ignore", "--quiet", "--", DATABASE.name],
        cwd=ROOT,
        check=False,
    )
    if ignored.returncode == 0:
        print("compile commands gate: absent ignored database SKIP")
        raise SystemExit(0)
    fail("compile_commands.json is absent and not ignored")
if not DATABASE.is_file():
    fail("compile_commands.json is not a regular file")

try:
    entries = json.loads(DATABASE.read_text(encoding="utf-8"))
except (OSError, UnicodeError, json.JSONDecodeError) as error:
    fail(f"cannot parse compile_commands.json: {error}")

if not isinstance(entries, list):
    fail("compile_commands.json root is not an array")

missing = []
obsolete_active = []
for index, entry in enumerate(entries):
    if not isinstance(entry, dict):
        fail(f"entry {index} is not an object")
    directory = entry.get("directory")
    source = entry.get("file")
    if not isinstance(directory, str) or not directory:
        fail(f"entry {index} has no valid directory")
    if not isinstance(source, str) or not source:
        fail(f"entry {index} has no valid file")
    source_path = pathlib.Path(source)
    if not source_path.is_absolute():
        directory_path = pathlib.Path(directory)
        if not directory_path.is_absolute():
            directory_path = ROOT / directory_path
        source_path = directory_path / source_path
    if not source_path.is_file():
        missing.append(f"entry {index}: {source_path}")
    try:
        relative = source_path.resolve().relative_to(ROOT).as_posix()
    except ValueError:
        relative = ""
    if relative and not relative.startswith("regression/") and any(
        marker in relative for marker in (
            "device_v1", "device_authority", "synthetic_driver_v1",
            "synthetic_manager_v1", "integration_phase5_synthetic",
            "ring3_phase5_synthetic", "ring3_synthetic_wait",
        )
    ):
        obsolete_active.append(f"entry {index}: {relative}")

if missing:
    fail("source paths do not exist:\n" + "\n".join(missing))
if obsolete_active:
    fail("Device V1 source paths outside regression:\n" + "\n".join(obsolete_active))

print(f"compile commands gate: {len(entries)} source paths exist PASS")
