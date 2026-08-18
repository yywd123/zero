from __future__ import annotations

import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from checkers import (
    CheckContext,
    _c_struct_layout_map,
    _c_struct_declarations,
    _c_struct_tag_occurrences,
    _c_symbol_owner_map,
    _c_typedef_alias_occurrences,
    _declared_c_symbol_occurrences,
    _declared_c_symbols,
    _declared_nasm_symbol_occurrences,
    _numeric_symbol_map,
    _strip_nasm_comments,
    _strip_c_comments,
    run,
)


class CDefinitionParsingTests(unittest.TestCase):
    def test_comment_only_definitions_are_ignored(self) -> None:
        values, duplicates = _numeric_symbol_map(
            "/* #define ABI_FAKE 1U */\n#define ABI_REAL 2U\n// #define ABI_OTHER 3U\n",
            r"#define\s+(ABI_[A-Z0-9_]+)\s+([0-9]+)U",
        )
        self.assertEqual(values, {"ABI_REAL": 2})
        self.assertEqual(duplicates, set())

    def test_duplicate_active_definitions_are_reported(self) -> None:
        values, duplicates = _numeric_symbol_map(
            "#define ABI_VALUE 1U\n#define ABI_VALUE 1U\n",
            r"#define\s+(ABI_[A-Z0-9_]+)\s+([0-9]+)U",
        )
        self.assertEqual(values, {"ABI_VALUE": 1})
        self.assertEqual(duplicates, {"ABI_VALUE"})

    def test_struct_layout_ignores_comments_and_preserves_fields(self) -> None:
        layouts, duplicates = _c_struct_layout_map(
            "/* typedef struct fake { uint32_t bad; } wire_fake_t; */\n"
            "typedef struct real { uint16_t kind; uint8_t data[4]; } wire_real_t;\n",
            "wire_",
        )
        self.assertEqual(layouts, {"wire_real_t": ("uint16_t kind", "uint8_t data[4]")})
        self.assertEqual(duplicates, set())

    def test_symbol_family_rejects_symbolic_extras_and_duplicates(self) -> None:
        symbols, duplicates = _declared_c_symbols(
            "#define ABI_ONE 1U\n#define ABI_ALIAS ABI_ONE\n"
            "#define ABI_ONE 1U\n/* #define ABI_COMMENTED 2U */\n",
            "ABI_",
        )
        self.assertEqual(symbols, {"ABI_ONE", "ABI_ALIAS"})
        self.assertEqual(duplicates, {"ABI_ONE"})

    def test_symbol_family_includes_implicit_enum_members(self) -> None:
        symbols, duplicates = _declared_c_symbols(
            "enum values { ABI_ONE = 1, ABI_TWO, ABI_THREE = ABI_TWO + 1, };\n",
            "ABI_",
        )
        self.assertEqual(symbols, {"ABI_ONE", "ABI_TWO", "ABI_THREE"})
        self.assertEqual(duplicates, set())

    def test_cross_header_symbol_owners_preserve_duplicate_occurrences(self) -> None:
        owners = _c_symbol_owner_map({
            Path("one.h"): "#define ABI_ONE 1U\n#define ABI_ONE 1U\n",
            Path("two.h"): "enum values { ABI_ONE = 1, ABI_TWO, };\n",
        }, "ABI_")
        self.assertEqual(
            owners,
            {"ABI_ONE": [Path("one.h"), Path("one.h"), Path("two.h")],
             "ABI_TWO": [Path("two.h")]},
        )

    def test_anonymous_struct_layout_is_included(self) -> None:
        layouts, duplicates = _c_struct_layout_map(
            "typedef struct { uint32_t value; } wire_record_t;\n",
            "wire_",
        )
        self.assertEqual(layouts, {"wire_record_t": ("uint32_t value",)})
        self.assertEqual(duplicates, set())

    def test_struct_inventory_exposes_anonymous_and_forward_alias_bypasses(self) -> None:
        declarations, forward_aliases = _c_struct_declarations(
            "typedef struct { uint32_t value; } wire_record_t;\n"
            "typedef struct existing_tag wire_alias_t;\n"
            "typedef struct wire_hidden { uint16_t value; } unrelated_t;\n",
            "wire_",
        )
        self.assertEqual(
            declarations,
            {(None, "wire_record_t"), ("wire_hidden", "unrelated_t")},
        )
        self.assertEqual(forward_aliases, {"wire_alias_t"})

    def test_typedef_inventory_includes_function_pointer_and_array_aliases(self) -> None:
        aliases = _c_typedef_alias_occurrences(
            "typedef uint8_t wire_bytes_t[16];\n"
            "typedef int (*wire_callback_t)(int);\n"
            "typedef struct wire_record { uint32_t value; } wire_record_t;\n"
            "uint32_t wire_not_a_typedef_t;\n",
            "wire_",
        )
        self.assertEqual(
            aliases,
            ["wire_callback_t", "wire_bytes_t", "wire_record_t"],
        )

    def test_nasm_comment_only_contract_tokens_are_ignored(self) -> None:
        active = _strip_nasm_comments(
            "; %define ABI_FAKE 1\n%define ABI_REAL 2 ; ABI_FAKE\n")
        self.assertNotIn("ABI_FAKE", active)
        self.assertIn("%define ABI_REAL 2", active)

    def test_disabled_definitions_are_ignored_and_nasm_variants_are_owned(self) -> None:
        self.assertEqual(
            _declared_c_symbol_occurrences(
                "%:if (0)\n#define ABI_DEAD 1\n%:endif\n#define ABI_LIVE 2\n", "ABI_"),
            ["ABI_LIVE"],
        )
        self.assertEqual(
            _declared_nasm_symbol_occurrences(
                "%if (0)\n%xdefine ABI_DEAD 1\n%endif\n%ixdefine ABI_LIVE 2\n%assign ABI_SLOT 3\n%defalias ABI_ALIAS ABI_LIVE\n",
                "ABI_",
            ),
            ["ABI_LIVE", "ABI_SLOT", "ABI_ALIAS"],
        )
        self.assertEqual(
            _declared_c_symbol_occurrences(
                "#if 0\n#define ABI_DEAD 1\n#elif 1\n#define ABI_LIVE 2\n#else\n#define ABI_ELSE 3\n#endif\n",
                "ABI_",
            ),
            ["ABI_LIVE"],
        )
        self.assertEqual(
            _declared_c_symbol_occurrences(
                "#if 1\n#define ABI_FIRST 1\n#elif MAYBE\n#define ABI_MAYBE 2\n#else\n#define ABI_ELSE 3\n#endif\n",
                "ABI_",
            ),
            ["ABI_FIRST"],
        )
        self.assertEqual(
            _declared_c_symbol_occurrences(
                "%:if MAYBE\n#define ABI_MAYBE 1\n%:elif 0\n#define ABI_DEAD 2\n%:elif 1\n#define ABI_FALLBACK 3\n%:else\n#define ABI_ELSE 4\n%:endif\n",
                "ABI_",
            ),
            ["ABI_MAYBE", "ABI_FALLBACK"],
        )
        self.assertEqual(
            _declared_nasm_symbol_occurrences(
                "%if MAYBE\n%define ABI_MAYBE 1\n%elif 0\n%define ABI_DEAD 2\n%elif 1\n%define ABI_FALLBACK 3\n%else\n%define ABI_ELSE 4\n%endif\n",
                "ABI_",
            ),
            ["ABI_MAYBE", "ABI_FALLBACK"],
        )

    def test_comment_strippers_preserve_quoted_markers_and_c_continuations(self) -> None:
        c_active = _strip_c_comments(
            'const char *url = "https://example/old"; // fake \\\n'
            '#define ABI_COMMENTED 1\n#define ABI_REAL 2\n')
        self.assertIn('"https://example/old"', c_active)
        self.assertNotIn("ABI_COMMENTED", c_active)
        self.assertIn("ABI_REAL", c_active)
        nasm_active = _strip_nasm_comments(
            'db "value;still-data", `also;data`, 0 ; retired-token\n'
            "db 'raw\\'; hidden-token\nmov eax, 1\n")
        self.assertIn('"value;still-data"', nasm_active)
        self.assertIn('`also;data`', nasm_active)
        self.assertNotIn("retired-token", nasm_active)
        self.assertNotIn("hidden-token", nasm_active)
        split_comment = _strip_c_comments(
            "/\\\n/ hidden\n#define ABI_REAL 1\n")
        self.assertNotIn("hidden", split_comment)
        self.assertIn("ABI_REAL", split_comment)

    def test_struct_tag_inventory_includes_standalone_tags(self) -> None:
        tags = _c_struct_tag_occurrences(
            "struct wire_forward;\n"
            "typedef struct wire_record { uint32_t value; } wire_record_t;\n",
            "wire_",
        )
        self.assertEqual(tags, ["wire_forward", "wire_record"])


class AbiNamespaceMutationTests(unittest.TestCase):
    def _run_with_mutations(self, mutations) -> object:
        root = Path(".").resolve()
        normalized = {path.resolve(): mutation for path, mutation in mutations.items()}
        original_read_text = Path.read_text
        original_read_bytes = Path.read_bytes

        def read_text(path, *args, **kwargs):
            text = original_read_text(path, *args, **kwargs)
            mutation = normalized.get(path.resolve())
            return mutation(text) if mutation else text

        def read_bytes(path, *args, **kwargs):
            data = original_read_bytes(path, *args, **kwargs)
            mutation = normalized.get(path.resolve())
            return mutation(data.decode()).encode() if mutation else data

        with mock.patch.object(Path, "read_text", read_text), mock.patch.object(
                Path, "read_bytes", read_bytes):
            return run("check-abi-namespace", CheckContext(root, 60))

    def test_comment_only_contract_and_retired_tokens_are_inert(self) -> None:
        root = Path(".").resolve()
        result = self._run_with_mutations({
            root / "include/zero/abi.h": lambda text: text +
                "\n/* SYSCALL_WAIT_TOKEN_CREATE */\n",
            root / "src/service/native_image.c": lambda text: text +
                "\n// " + "native_image" + "_v1\n",
        })
        self.assertEqual(result.status, "PASS", result.failure_reason)

    def test_literal_and_comment_spoofs_do_not_satisfy_contracts(self) -> None:
        root = Path(".").resolve()
        construction_token = "#define ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC 0x5a425354U"
        nasm_token = "%define SERIAL_TX_MAGIC 0x5854535a"
        result = self._run_with_mutations({
            root / "include/zero/experimental/construction.h":
                lambda text: text.replace(
                    construction_token, f"/* {construction_token} */") +
                f'\nstatic const char *spoof = "{construction_token}";\n',
            root / "include/service/experimental/registry_worker.h":
                lambda text: text.replace(
                    "REGISTRY_WORKER_FAILED = 3,",
                    "WORKER_PADDING = 3,\n\tREGISTRY_WORKER_FAILED,") +
                '\nstatic const char *spoof = "REGISTRY_WORKER_FAILED = 3";\n',
            root / "src/arch/x86_64/bin/production_init.nasm":
                lambda text: text.replace(nasm_token, "").replace(
                    "cmp r12d, 2", "cmp r12d, 9", 1) +
                f"\ndb 'raw\\'; {nasm_token}\n",
        })
        self.assertEqual(result.status, "FAIL")
        self.assertIn("Construction registered identity changed", result.failure_reason or "")
        self.assertIn("Registry Worker internal symbol family is not closed",
                      result.failure_reason or "")
        self.assertIn("production init NASM contract value drifted",
                      result.failure_reason or "")
        self.assertIn("Registry child role mapping drifted: role=2",
                      result.failure_reason or "")

    def test_global_symbol_and_wire_type_bypasses_are_rejected(self) -> None:
        root = Path(".").resolve()
        result = self._run_with_mutations({
            root / "include/zero/experimental/device.h": lambda text: text +
                "\n# define ZERO_EXPERIMENTAL_DEVICE_RECORD_EXTRA SOME_SYMBOL\n"
                "%:define ZERO_EXPERIMENTAL_DEVICE_RECORD_DIGRAPH SOME_SYMBOL\n",
            root / "include/zero/experimental/wait.h": lambda text: text +
                "\n#define ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_SUMMARY UINT16_C(1)\n",
            root / "src/service/registry/registry_internal.h": lambda text: text +
                "\n#define ZERO_EXPERIMENTAL_DEVICE_RECORD_CROSS_HEADER SOME_SYMBOL\n"
                "#define SPAWN_EXTRA SOME_SYMBOL\n"
                "#define REGISTRY_WORKER_OK 0\n",
            root / "src/service/native_image.c": lambda text: text +
                "\n#define ZERO_EXPERIMENTAL_NATIVE_IMAGE_ABI_EPOCH 1U\n",
            root / "unittests/main.c": lambda text: text +
                "\n#define ZERO_EXPERIMENTAL_NATIVE_IMAGE_ABI_EPOCH 1U\n",
            root / "include/zero/experimental/native_image.h": lambda text: text +
                "\ntypedef struct zero_experimental_native_image_extra { uint32_t value; } "
                "zero_experimental_native_image_extra_t;\n",
            root / "include/zero/experimental/registry_wire.h": lambda text: text +
                "\ntypedef int (*zero_experimental_registry_wire_v1_callback_t)(int);\n"
                "typedef uint32_t zero_experimental_registry_wire_v1_word;\n"
                "struct zero_experimental_registry_wire_v1_hidden;\n",
        })
        self.assertEqual(result.status, "FAIL")
        self.assertIn("Device public symbol family is not closed", result.failure_reason or "")
        self.assertIn("Device registered symbols lack unique global owners",
                      result.failure_reason or "")
        self.assertIn("Device global symbol family is not closed",
                      result.failure_reason or "")
        self.assertIn("registered global symbol family is not closed: SPAWN_",
                      result.failure_reason or "")
        self.assertIn("Registry Worker internal symbols lack designated owners",
                      result.failure_reason or "")
        self.assertIn("Native Image public symbol family lacks unique global owners",
                      result.failure_reason or "")
        self.assertIn("registered contract header digest changed: include/zero/experimental/native_image.h",
                      result.failure_reason or "")
        self.assertIn("Registry Wire public layout inventory is not closed",
                      result.failure_reason or "")

    def test_disabled_and_registry_worker_contract_bypasses_are_rejected(self) -> None:
        root = Path(".").resolve()
        construction_token = "#define ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC 0x5a425354U"
        result = self._run_with_mutations({
            root / "include/zero/experimental/construction.h":
                lambda text: text.replace(
                    construction_token, f"#if 0\n{construction_token}\n#endif"),
            root / "include/service/experimental/registry_worker.h":
                lambda text: text.replace("uint64_t endpoint_handle", "uint32_t endpoint_handle"),
            root / "src/arch/x86_64/bin/production_init.nasm":
                lambda text: text.replace(
                    "cmp r12d, 6\n\tjne .registry_exit_ok",
                    "cmp r12d, 5\n\tjne .registry_exit_ok").replace(
                    "cmp r12d, 7\n\tjne .registry_serial_payload_final",
                    "%if 0\n\tcmp r12d, 7\n\tjne .registry_serial_payload_final\n%endif"),
        })
        self.assertEqual(result.status, "FAIL")
        self.assertIn("Construction registered identity changed", result.failure_reason or "")
        self.assertIn("registered contract header digest changed: include/service/experimental/registry_worker.h",
                      result.failure_reason or "")
        self.assertIn("Registry Worker public layout inventory is not closed",
                      result.failure_reason or "")
        self.assertIn("Registry child secondary role mapping drifted: role=7",
                      result.failure_reason or "")
        self.assertIn("Registry child secondary role mapping drifted: role=6",
                      result.failure_reason or "")

    def test_ordinary_declaration_cannot_spoof_missing_typedef(self) -> None:
        root = Path(".").resolve()
        alias = "zero_experimental_registry_wire_v1_opcode_t"
        result = self._run_with_mutations({
            root / "include/zero/experimental/registry_wire.h":
                lambda text: text.replace(f"}} {alias};", f"}};\nuint32_t {alias};"),
        })
        self.assertEqual(result.status, "FAIL")
        self.assertIn("Registry Wire public layout inventory is not closed",
                      result.failure_reason or "")


class ProductionOracleConditionTests(unittest.TestCase):
    def _context(self) -> CheckContext:
        return CheckContext(Path(".").resolve(), 60)

    def _runner(self, extra: str = "") -> str:
        return (
            'MARKERS = {\n'
            '    "ready": "zero: production init ready",\n'
            '    "lifecycle": "zero: production lifecycle verified",\n'
            '}\n'
            '_validate_failure_dump(...)\n'
            '    "panic: production init exited: status=1 reason=1"\n'
            'required_vtd = ("guest.dmar parsed=1", '
            '"guest.iommu implementation=deny-all state=active", '
            '"guest.vtd_plan state=active")\n'
            + extra
        )

    def _scaffold(self, records: list[str]) -> str:
        lines = ["schema = \"scaffold.config.v1\""]
        for index, record in enumerate(records):
            lines.append(
                f"[debug.production-{index}-smoke.conditions.c{index}]\n"
                f"source = \"fatal.dump\"\n"
                f"parser = \"dump-text.v1\"\n"
                f"section = \"zero.dump.ring.v1\"\n"
                f"record = \"{record}\"\n"
                f"match_policy = \"greater-than\"\n"
                f"match_data = 0\n"
            )
        return "\n".join(lines)

    @mock.patch("checkers.tomllib.loads")
    @mock.patch("checkers.Path.read_text")
    def test_all_evidence_tokens_are_declared(self, read_text, loads) -> None:
        read_text.return_value = self._runner()
        loads.return_value = {
            "debug": {
                "production-0-smoke": {"conditions": {"c0": {
                    "parser": "dump-text.v1", "record": "zero: production init ready",
                }, "c1": {"record": "zero: production lifecycle verified"},
                "c2": {"record": "panic: production init exited: status=1 reason=1"},
                "c3": {"record": "guest.dmar parsed=1"},
                "c4": {"record": "guest.iommu implementation=deny-all state=active"},
                "c5": {"record": "guest.vtd_plan state=active"},
                "c6": {"record": "profile=generic"},
                "c7": {"record": "profile=device-acceptance"}}},
            },
        }
        result = run("check-production-oracle-conditions", self._context())
        self.assertEqual(result.status, "PASS")

    @mock.patch("checkers.tomllib.loads")
    @mock.patch("checkers.Path.read_text")
    def test_undeclared_evidence_token_fails(self, read_text, loads) -> None:
        read_text.return_value = self._runner(
            '    "guest.vtd_receipt state=active"\n')
        loads.return_value = {
            "debug": {"production-0-smoke": {"conditions": {"c0": {
                "parser": "dump-text.v1", "record": "zero: production init ready",
            }}}},
        }
        result = run("check-production-oracle-conditions", self._context())
        self.assertEqual(result.status, "FAIL")
        self.assertIn("guest.vtd_receipt state=active",
                      result.observed.get("undeclared", []))


if __name__ == "__main__":
    unittest.main()
