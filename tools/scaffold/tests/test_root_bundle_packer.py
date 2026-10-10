"""ELF 打包行为与 Kernel 索引验证器的交叉证据，不是启动 oracle。"""
from pathlib import Path

import struct
import subprocess
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[3]
SCRIPT = REPO / "scripts/pack-root-bundle.py"


def elf_image(*, address=0x400000, entry=None, flags=5, memory=4096,
              payload=b"\xc3", offset=4096, kind=1):
    entry = address if entry is None else entry
    ident = b"\x7fELF\x02\x01\x01" + bytes(9)
    header = struct.pack("<16sHHIQQQIHHHHHH", ident, 2, 62, 1, entry,
                         64, 0, 0, 64, 56, 1, 0, 0, 0)
    phdr = struct.pack("<IIQQQQQQ", kind, flags, offset, address, address,
                       len(payload), memory, 4096)
    return header + phdr + bytes(max(0, offset - 120)) + payload


class RootBundlePackerTests(unittest.TestCase):
    def setUp(self):
        self.assertTrue(SCRIPT.is_file(), "external Root Bundle packer is missing")
        # 直接编译当前源，反向验证不能误读同秒同长度修改留下的 pyc。
        import types
        self.module = types.ModuleType("root_bundle_packer")
        self.module.__file__ = str(SCRIPT)
        exec(compile(SCRIPT.read_bytes(), str(SCRIPT), "exec"), self.module.__dict__)

    def pack(self, image, **kwargs):
        return self.module.pack(image, stack_base=0x700000, stack_bytes=4096,
                                bootstrap_address=0x500000,
                                bundle_address=0x600000, **kwargs)

    def test_offset_zero_index_and_exact_source_bytes(self):
        payload = b"\xc3hello"
        image = elf_image(payload=payload, memory=8192)
        result = self.pack(image)
        self.assertEqual(result[:16], b"ZEROBOOTINDEXEXP")
        fields = struct.unpack_from("<II6Q", result, 16)
        self.assertEqual(fields, (120, 1, len(result), 0x400000,
                                 0x700000, 4096, 0x500000, 0x600000))
        source, size, address, memory, protection, reserved = struct.unpack_from(
            "<QQQQII", result, 80)
        self.assertEqual((size, address, memory, protection, reserved),
                         (len(payload), 0x400000, 8192, 5, 0))
        self.assertEqual(result[source:source + size], payload)

    def test_opaque_tail_preserves_root_segments_and_updates_extent(self):
        image = elf_image(payload=b"\xc3root")
        base = self.pack(image)
        tail = bytes(range(256)) * 33
        result = self.pack(image, opaque_tail=tail)
        self.assertEqual(result[len(base):], tail)
        self.assertEqual(struct.unpack_from("<Q", result, 24)[0], len(result))
        self.assertEqual(result[:24], base[:24])
        self.assertEqual(result[32:len(base)], base[32:])
        maximum = self.module.BUNDLE_LIMIT - len(base)
        self.assertEqual(len(self.pack(image, opaque_tail=bytes(maximum))), self.module.BUNDLE_LIMIT)
        with self.assertRaisesRegex(ValueError, "source budget"):
            self.pack(image, opaque_tail=bytes(maximum + 1))
        with self.assertRaisesRegex(ValueError, "overlap"):
            self.module.pack(image, stack_base=0x601000, stack_bytes=4096,
                             bootstrap_address=0x500000, bundle_address=0x600000,
                             opaque_tail=tail)

    def test_rejects_elf_format_and_mapping_counterexamples(self):
        bad_ident = bytearray(elf_image()); bad_ident[5] = 2
        rwx_data = bytearray(elf_image())
        struct.pack_into("<H", rwx_data, 56, 2)
        rwx_data[120:176] = struct.pack("<IIQQQQQQ", 1, 7, 4096, 0x900000,
                                       0x900000, 1, 4096, 4096)
        cases = {
            "truncated-header": b"\x7fELF",
            "wrong-endian": bad_ident,
            "truncated-program-table": elf_image()[:100],
            "truncated-source": elf_image()[:-1],
            "unknown-program-type": elf_image(kind=3),
            "rwx": elf_image(flags=7),
            "rwx-secondary-with-valid-entry": rwx_data,
            "unreadable": elf_image(flags=1),
            "unaligned-target": elf_image(address=0x400001),
            "filesz-over-memsz": elf_image(memory=0),
            "entry-bss": elf_image(entry=0x400001),
            "entry-padding": elf_image(entry=0x401000),
            "image-budget": elf_image(memory=128 * 1024 + 1),
            "bootstrap-overlap": elf_image(address=0x500000),
        }
        for name, image in cases.items():
            with self.subTest(name=name), self.assertRaises(ValueError):
                self.pack(image)

    def test_budget_edges_and_bss_segment(self):
        result = self.pack(elf_image(memory=128 * 1024))
        self.assertEqual(struct.unpack_from("<Q", result, 104)[0], 128 * 1024)
        with self.assertRaises(ValueError):
            self.pack(elf_image(memory=128 * 1024 + 1))
        result = self.module.pack(elf_image(), stack_base=0x700000,
                                 stack_bytes=32 * 4096,
                                 bootstrap_address=0x500000,
                                 bundle_address=0x600000)
        self.assertEqual(struct.unpack_from("<Q", result, 48)[0], 32 * 4096)
        with self.assertRaises(ValueError):
            self.module.pack(elf_image(), stack_base=0x700000,
                             stack_bytes=32 * 4096 + 1,
                             bootstrap_address=0x500000,
                             bundle_address=0x600000)
        image = bytearray(elf_image(memory=4096))
        struct.pack_into("<H", image, 56, 2)
        image[120:176] = struct.pack("<IIQQQQQQ", 1, 6, 0, 0x900000,
                                    0x900000, 0, 8192, 4096)
        result = self.pack(image)
        self.assertEqual(struct.unpack_from("<I", result, 20)[0], 2)
        self.assertEqual(struct.unpack_from("<QQQQII", result, 120)[1:],
                         (0, 0x900000, 8192, 6, 0))

    def test_cli_opaque_tail_and_rejection_preserve_output(self):
        with tempfile.TemporaryDirectory() as d:
            source = Path(d) / "root.elf"; source.write_bytes(elf_image())
            tail = Path(d) / "member.bin"; tail.write_bytes(b"opaque-member\x00" * 500)
            target = Path(d) / "root.bnd"
            argv = ["python3", str(SCRIPT), str(source), str(target), "--opaque-tail", str(tail)]
            completed = subprocess.run(argv, capture_output=True, text=True)
            self.assertEqual(completed.returncode, 0, completed.stderr)
            valid = target.read_bytes()
            self.assertTrue(valid.endswith(tail.read_bytes()))
            self.assertEqual(struct.unpack_from("<Q", valid, 24)[0], len(valid))
            for invalid in (b"x" * (self.module.BUNDLE_LIMIT + 1), None):
                if invalid is None:
                    tail.unlink()
                else:
                    tail.write_bytes(invalid)
                completed = subprocess.run(argv, capture_output=True, text=True)
                self.assertNotEqual(completed.returncode, 0)
                self.assertEqual(target.read_bytes(), valid)

    def test_cli_defaults_fit_actual_public_user_window(self):
        with tempfile.TemporaryDirectory() as d:
            source = Path(d) / "root.elf"; source.write_bytes(elf_image())
            target = Path(d) / "root.bnd"
            completed = subprocess.run(["python3", str(SCRIPT), str(source),
                                        str(target)], capture_output=True, text=True)
            self.assertEqual(completed.returncode, 0, completed.stderr)
            result = target.read_bytes()
            stack, size = struct.unpack_from("<QQ", result, 40)
            self.assertLessEqual(stack + size, 0x00007fffffe00000)

    def test_explicit_layout_accepts_second_root_address(self):
        result = self.pack(elf_image(address=0x800000))
        self.assertEqual(struct.unpack_from("<Q", result, 32)[0], 0x800000)

    def test_output_is_accepted_by_production_kernel_validator(self):
        import ctypes
        with tempfile.TemporaryDirectory() as d:
            library = Path(d) / "index.so"
            compiled = subprocess.run([
                "gcc", "-std=c2x", "-shared", "-fPIC", "-Wall", "-Wextra", "-Werror",
                "-I", str(REPO / "include"), "-include", str(REPO / "include/base.h"),
                str(REPO / "src/kernel/root_bundle_index/root_bundle_index.c"),
                "-o", str(library)], capture_output=True, text=True)
            self.assertEqual(compiled.returncode, 0, compiled.stderr)
            verify = ctypes.CDLL(str(library)).root_bundle_index_verify
            verify.argtypes = (ctypes.c_void_p, ctypes.c_size_t, ctypes.c_size_t, ctypes.c_uint64,
                               ctypes.c_uint64, ctypes.c_void_p)
            verify.restype = ctypes.c_int
            for address, tail in ((0x400000, b""), (0x800000, b""),
                                  (0x400000, bytes(range(256)) * 33),
                                  (0x800000, bytes(self.module.BUNDLE_LIMIT - 121))):
                data = self.pack(elf_image(address=address), opaque_tail=tail)
                source = ctypes.create_string_buffer(data)
                plan = ctypes.create_string_buffer(1024)
                self.assertEqual(verify(source, len(data), len(data), 0x10000,
                                       0x7fffffe00000, plan), 0)
                invalid = bytearray(data); invalid[72] = 1
                source = ctypes.create_string_buffer(bytes(invalid))
                ctypes.memset(plan, 0xa5, 1024)
                self.assertEqual(verify(source, len(invalid), len(invalid), 0x10000,
                                       0x7fffffe00000, plan), 2)
                self.assertEqual(plan.raw, bytes([0xa5]) * 1024)

    def test_make_exposes_external_bundle_target(self):
        completed = subprocess.run(["make", "-n", "root-bundle"], cwd=REPO,
                                   capture_output=True, text=True)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        self.assertIn("scripts/pack-root-bundle.py", completed.stdout)

    def test_cli_rejection_does_not_replace_existing_artifact(self):
        with tempfile.TemporaryDirectory() as d:
            source = Path(d) / "bad.elf"; source.write_bytes(b"bad")
            target = Path(d) / "root.bnd"; target.write_bytes(b"previous")
            completed = subprocess.run(["python3", str(SCRIPT), str(source),
                                        str(target)], capture_output=True, text=True)
            self.assertNotEqual(completed.returncode, 0)
            self.assertEqual(target.read_bytes(), b"previous")
            self.assertIn("ELF", completed.stderr)


if __name__ == "__main__":
    unittest.main()
