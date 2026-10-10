from __future__ import annotations
import copy
import unittest
import common
import kernel_closure


class KernelClosureTests(unittest.TestCase):
    def setUp(self):
        self.artifacts = [dict(role=r, path=r, bytes=7, sha256='a'*64)
                          for r in ('symbols', 'efi')]
        self.record = dict(owner='Kernel', scope='actual-build-closure', coverage='PARTIAL',
                           uncovered=['runtime libraries'],
                           artifacts={r: dict(path=r, bytes=7, sha256='a'*64)
                                      for r in ('symbols', 'efi')})
        self.record['identity'] = common.value_identity(self.record)

    def test_real_binding_accepts_only_exact_bytes_and_digest(self):
        self.assertEqual(kernel_closure.validate(self.record, self.artifacts), self.record)
        for key, value in [('bytes', 8), ('sha256', 'b'*64)]:
            changed = copy.deepcopy(self.artifacts)
            changed[1][key] = value
            with self.assertRaisesRegex(ValueError, 'artifact binding mismatch: efi'):
                kernel_closure.validate(self.record, changed)

    def test_missing_and_tampered_records_rejected(self):
        with self.assertRaisesRegex(ValueError, 'missing'):
            kernel_closure.validate(None, self.artifacts)
        changed = dict(self.record, coverage='COMPLETE')
        with self.assertRaisesRegex(ValueError, 'content identity mismatch'):
            kernel_closure.validate(changed, self.artifacts)

    def test_partial_requires_precise_exclusions(self):
        changed = dict(self.record, uncovered=[])
        changed.pop('identity')
        changed['identity'] = common.value_identity(changed)
        with self.assertRaisesRegex(ValueError, 'no exclusions'):
            kernel_closure.validate(changed, self.artifacts)
