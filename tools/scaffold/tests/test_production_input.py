from __future__ import annotations

import os
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import production_runner


class InputInjectionSettingsTests(unittest.TestCase):
    """
    runner 的可选输入注入是 opt-in 的 host 测试刺激：默认必须完全关闭，
    配置非法时必须在启动 QEMU 前失败，而不是跑一轮没有输入的空实验。
    """

    def test_disabled_by_default(self):
        with mock.patch.dict(os.environ, {}, clear=True):
            self.assertIsNone(production_runner._input_injection_settings())

    def test_parses_keys_interval_and_limit(self):
        environment = {
            "ZERO_QEMU_SEND_KEYS": "a, shift",
            "ZERO_QEMU_SEND_KEY_INTERVAL": "0.5",
            "ZERO_QEMU_SEND_KEY_LIMIT": "7",
        }
        with mock.patch.dict(os.environ, environment, clear=True):
            settings = production_runner._input_injection_settings()
        self.assertEqual(settings, (["a", "shift"], 0.5, 7))

    def test_defaults_for_interval_and_limit(self):
        with mock.patch.dict(os.environ, {"ZERO_QEMU_SEND_KEYS": "a"}, clear=True):
            settings = production_runner._input_injection_settings()
        assert settings is not None
        keys, interval, limit = settings
        self.assertEqual(keys, ["a"])
        self.assertGreater(interval, 0)
        self.assertGreater(limit, 0)

    def test_empty_key_list_stays_disabled(self):
        with mock.patch.dict(os.environ, {"ZERO_QEMU_SEND_KEYS": " , "}, clear=True):
            self.assertIsNone(production_runner._input_injection_settings())

    def test_rejects_non_positive_interval_or_limit(self):
        for environment in (
            {"ZERO_QEMU_SEND_KEYS": "a", "ZERO_QEMU_SEND_KEY_INTERVAL": "0"},
            {"ZERO_QEMU_SEND_KEYS": "a", "ZERO_QEMU_SEND_KEY_LIMIT": "0"},
        ):
            with self.subTest(environment=environment):
                with mock.patch.dict(os.environ, environment, clear=True):
                    with self.assertRaises(RuntimeError):
                        production_runner._input_injection_settings()


if __name__ == "__main__":
    unittest.main()


class MouseInjectionSettingsTests(unittest.TestCase):
    """鼠标注入同样是 opt-in：没有真实输入源时，AUX 解析只能靠 host 近似。"""

    def test_disabled_by_default(self):
        with mock.patch.dict(os.environ, {}, clear=True):
            self.assertIsNone(production_runner._mouse_injection_settings())

    def test_parses_relative_offset(self):
        with mock.patch.dict(os.environ, {"ZERO_QEMU_SEND_MOUSE": "8,-3"},
                             clear=True):
            self.assertEqual(
                production_runner._mouse_injection_settings(), (8, -3))

    def test_rejects_malformed_offset(self):
        with mock.patch.dict(os.environ, {"ZERO_QEMU_SEND_MOUSE": "8"},
                             clear=True):
            with self.assertRaises(RuntimeError):
                production_runner._mouse_injection_settings()
