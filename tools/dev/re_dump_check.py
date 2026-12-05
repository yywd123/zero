#!/usr/bin/env python3
"""按需重发（re-dump）的端到端证人。

用法：python3 tools/dev/re_dump_check.py
前置：./scaffold build production-vtd-deny-all-acceptance 已跑过。



第一份终态报告到达后，往串口写一个字节，期望收到第二份；
两份除 delivery= 之外必须逐字节相同。
"""
import re
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ESP = Path("/tmp/redump-esp")
PORT = 5599
KERNEL = ROOT / "output/obj/debug/x86_64-gcc-production-generic-vtd-deny-all/zero.efi"
BUNDLE = ROOT / "output/bundle/debug/x86_64-gcc-production-generic-acceptance-completion-vtd-deny-all/root.bnd"


def build_esp() -> None:
    shutil.rmtree(ESP, ignore_errors=True)
    (ESP / "efi/boot").mkdir(parents=True)
    (ESP / "efi/zero").mkdir(parents=True)
    shutil.copy(KERNEL, ESP / "efi/boot/bootx64.efi")
    shutil.copy(BUNDLE, ESP / "efi/zero/root.bnd")


def read_until_end(sock: socket.socket, buffer: bytes, deadline: float) -> tuple[bytes, bytes]:
    marker = b"zero.dump.envelope.v1 end"
    while marker not in buffer:
        if time.monotonic() > deadline:
            break
        try:
            chunk = sock.recv(4096)
        except (TimeoutError, OSError):
            break
        if not chunk:
            break
        buffer += chunk
    return buffer, buffer


def main() -> int:
    build_esp()
    qemu = subprocess.Popen(
        [
            "qemu-system-x86_64",
            "-drive", "if=pflash,format=raw,unit=0,readonly=on,"
                      f"file={ROOT}/output/scaffold-inputs/ovmf/OVMF_CODE_4M.fd",
            "-drive", f"file=fat:rw:{ESP},format=raw",
            "-device", "intel-iommu,aw-bits=39,intremap=off,caching-mode=off,device-iotlb=off",
            "-machine", "q35,accel=tcg", "-vga", "std", "-net", "none", "-smp", "2",
            "-display", "none", "-monitor", "none", "-no-reboot", "-cpu", "max,-x2apic",
            "-chardev", f"socket,id=s0,host=127.0.0.1,port={PORT},server=on,wait=off",
            "-serial", "chardev:s0",
        ],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    try:
        deadline = time.monotonic() + 60
        sock = None
        while time.monotonic() < deadline:
            try:
                sock = socket.create_connection(("127.0.0.1", PORT), timeout=1)
                break
            except OSError:
                time.sleep(0.2)
        if sock is None:
            print("FAIL: 连不上串口 socket")
            return 1
        sock.settimeout(5)

        first, _ = read_until_end(sock, b"", deadline)
        if b"report_delivery=0000000000000001" not in first:
            print("FAIL: 第一份报告没有 delivery=1")
            print(first[-300:].decode("utf-8", "replace"))
            return 1

        # 触发重发：任意一个字节
        sock.sendall(b"x")
        second_all, _ = read_until_end(sock, b"", time.monotonic() + 20)
        tail = second_all.rsplit(b"zero.dump.envelope.v1 end", 1)[0]
        if b"report_delivery=0000000000000002" not in tail:
            print("FAIL: 没有收到第二份报告（或 delivery 不是 2）")
            print(tail[-400:].decode("utf-8", "replace"))
            return 1

        def strip(data: bytes) -> bytes:
            return re.sub(rb"report_delivery=[0-9a-f]{16}", b"report_delivery=<n>", data)

        pattern = rb"zero\.dump\.envelope\.v1 begin.*?zero\.dump\.envelope\.v1 end"
        first_dump = strip(re.findall(pattern, first, re.S)[0])
        second_dump = strip(re.findall(pattern, second_all, re.S)[0])
        if first_dump != second_dump:
            print("FAIL: 两份报告除 delivery 之外不一致")
            for a, b in zip(first_dump.splitlines(), second_dump.splitlines()):
                if a != b:
                    print("  first :", a.decode("utf-8", "replace"))
                    print("  second:", b.decode("utf-8", "replace"))
            return 1
        print("PASS: 按需重发两次，除 report_delivery 外逐字节相同")
        return 0
    finally:
        qemu.terminate()
        try:
            qemu.wait(timeout=10)
        except subprocess.TimeoutExpired:
            qemu.kill()


if __name__ == "__main__":
    sys.exit(main())
