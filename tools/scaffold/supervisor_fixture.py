"""外部fixture编译原smoke supervisor；所有生成物留在fixture目录。"""
from pathlib import Path
import subprocess

import common


def build(destination: Path, compiler: str) -> bytes:
    destination.mkdir(parents=True, exist_ok=True)
    sources = (
        "user/integration/smoke_supervisor.c",
        "user/integration/smoke_supervisor_plan.c",
        "user/runtime/runtime.c",
        "user/service/supervisor_backend.c",
        "user/service/core/supervisor/supervisor.c",
        "user/service/core/supervisor/supervisor_runtime.c",
        "user/service/core/spawn.c",
    )
    flags = ["-std=gnu2x", "-O2", "-ffreestanding", "-nostdlib", "-fno-pic",
             "-fno-pie", "-fno-stack-protector", "-fno-asynchronous-unwind-tables",
             "-fno-unwind-tables", "-fno-ident", "-fno-builtin", "-ffunction-sections",
             "-fdata-sections", "-mno-red-zone", "-mcmodel=small", "-m64", "-march=x86-64",
             "-Wall", "-Wextra", "-Werror", "-Iinclude", "-include", "include/base.h",
             "-DZERO_EXTERNAL_SMOKE_SUPERVISOR=1"]
    objects = [destination / "start.o"]
    commands = [["nasm", "-f", "elf64",
                 "src/arch/x86_64/bin/integration/common/ring3_smoke_supervisor.nasm",
                 "-o", str(objects[0])]]
    for index, source in enumerate(sources):
        obj = destination / f"{index}.o"
        objects.append(obj)
        commands.append([compiler, *flags, "-c", source, "-o", str(obj)])
    elf = destination / "supervisor.elf"
    binary = destination / "supervisor.bin"
    commands.extend([
        ["ld", "-nostdlib", "--gc-sections", "-z", "noexecstack", "-T",
         "src/arch/x86_64/bin/production_init.ld", "-o", str(elf),
         *(str(obj) for obj in objects)],
        ["objcopy", "-O", "binary", str(elf), str(binary)],
    ])
    with (destination / "build.log").open("wb") as log:
        for command in commands:
            subprocess.run(command, cwd=common.REPO_ROOT, stdout=log,
                           stderr=subprocess.STDOUT, check=True, timeout=60)
    data = binary.read_bytes()
    if not data or len(data) > 128 * 1024:
        raise ValueError("external supervisor image size is invalid")
    return data
