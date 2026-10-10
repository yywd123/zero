from __future__ import annotations

import unittest

import host_tests


class HostTestModuleTests(unittest.TestCase):
    def test_known_test_source_sets(self) -> None:
        self.assertIn("hosttests/registry_backend_test.c", host_tests.TESTS["registry-backend"])
        self.assertIn("user/service/core/registry/registry_worker.c", host_tests.TESTS["registry-actor"])
        self.assertEqual(len(host_tests.TESTS["supervisor-backend"]), 2)

    def test_unknown_test_is_rejected(self) -> None:
        with self.assertRaisesRegex(ValueError, "unknown host test"):
            host_tests.run("missing")


if __name__ == "__main__":
    unittest.main()
