from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from dump_decode import decode_dump
from production_runner import (
    COM2_PAYLOAD, MARKERS, _count_text, _validate_com2, _validate_completion,
    _validate_diagnostic_dump, _validate_failure_dump,
)
from tools.scaffold.tests.test_dump_decode import diagnostic_dump, dump, production_dump


class ProductionRunnerTests(unittest.TestCase):
    def test_completion_oracle_uses_typed_envelope_and_retained_ring(self) -> None:
        ring = _validate_completion(decode_dump(production_dump()), "generic")
        self.assertEqual(_count_text(ring, MARKERS["ready"]), 1)
        self.assertEqual(_count_text(ring, MARKERS["lifecycle"]), 1)

    def test_completion_oracle_rejects_wrong_profile(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "profile mismatch"):
            _validate_completion(decode_dump(production_dump()), "device-acceptance")

    def test_com2_oracle_ignores_firmware_preamble(self) -> None:
        preamble = b"BdsDxe: starting firmware\n"
        _validate_com2(preamble, "generic")
        _validate_com2(preamble + COM2_PAYLOAD, "device-acceptance")

    def test_com2_oracle_rejects_guest_payload_mismatch(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "COM2 output mismatch"):
            _validate_com2(COM2_PAYLOAD.replace(b"uart-u4", b"uart-x4"),
                           "device-acceptance")

    def test_failure_oracle_requires_exact_init_and_kernel_panic(self) -> None:
        init_failure = decode_dump(dump(
            b"[    1.000000] zero: production init fail 01\n",
        ).replace(
            b"kernel: example",
            b"panic: production init exited: status=1 reason=1",
        ))
        _validate_failure_dump(init_failure, "init-fail")
        kernel_failure = decode_dump(dump().replace(
            b"kernel: example",
            b"panic: production init: stage=smoke-injected-kernel-fatal errno=-5",
        ))
        _validate_failure_dump(kernel_failure, "kernel-fatal")
        with self.assertRaisesRegex(RuntimeError, "init-fail evidence mismatch"):
            _validate_failure_dump(kernel_failure, "init-fail")

    def test_diagnostic_oracle_accepts_architectural_nmi_snapshot(self) -> None:
        ring = _validate_diagnostic_dump(decode_dump(diagnostic_dump()))
        self.assertIsInstance(ring, str)

    def test_diagnostic_oracle_rejects_wrong_classification(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "diagnostic snapshot"):
            _validate_diagnostic_dump(decode_dump(dump()))

    def test_diagnostic_oracle_rejects_completion_evidence(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "observed production-acceptance"):
            _validate_diagnostic_dump(decode_dump(production_dump()))
        completion_like = decode_dump(diagnostic_dump())
        completion_like["sections"] = completion_like["sections"] + [{
            "schema": "zero.dump.production.v1", "fields": {"profile": "generic"},
        }]
        with self.assertRaisesRegex(RuntimeError, "completion evidence"):
            _validate_diagnostic_dump(completion_like)

    def test_diagnostic_oracle_rejects_wrong_guest_origin(self) -> None:
        snapshot = diagnostic_dump().replace(
            b"kind=diagnostic reason=nmi-snapshot entry=architectural-nmi origin=unknown",
            b"kind=diagnostic reason=nmi-snapshot entry=architectural-nmi origin=qmp-injected",
        )
        with self.assertRaisesRegex(RuntimeError, "diagnostic"):
            _validate_diagnostic_dump(decode_dump(snapshot))


if __name__ == "__main__":
    unittest.main()
