from __future__ import annotations

import unittest

import prepare_model


IDENTITY = "zero+resource:v1/file/v1?sha256=" + "a" * 64 + "&size=4096"


def resource_spec(**overrides: object) -> dict[str, object]:
    value: dict[str, object] = {
        "identity": IDENTITY,
        "dynamic_source_kinds": ["project", "file"],
        "sources": [
            {"locator": "project:固件 输入/OVMF.fd"},
            {"locator": "https://firmware.example:443/objects/OVMF.fd"},
        ],
    }
    value.update(overrides)
    return value


class PrepareModelTests(unittest.TestCase):
    def test_resource_identity_and_spec_are_closed(self) -> None:
        identity = prepare_model.parse_resource_identity(IDENTITY)
        self.assertEqual(prepare_model.encode_resource_identity(identity), IDENTITY)
        spec = prepare_model.parse_resource_spec("ovmf", resource_spec())
        self.assertEqual([source.kind for source in spec.sources], ["project", "https"])
        for invalid in (
            IDENTITY.replace("4096", "04096"), IDENTITY.replace("a" * 64, "A" * 64),
            IDENTITY + "&selector=x",
        ):
            with self.subTest(invalid=invalid), self.assertRaises(prepare_model.PrepareModelError):
                prepare_model.parse_resource_identity(invalid)
        with self.assertRaises(prepare_model.PrepareModelError):
            prepare_model.parse_resource_spec("ovmf", resource_spec(selector="debug"))

    def test_local_locator_accepts_canonical_unicode_without_normalizing(self) -> None:
        composed = "project:固件/é image.fd"
        decomposed = "project:固件/e\u0301 image.fd"
        self.assertEqual(prepare_model.parse_source_locator(composed, allow_https=False),
                         ("project", composed))
        self.assertEqual(prepare_model.parse_source_locator(decomposed, allow_https=False),
                         ("project", decomposed))
        self.assertNotEqual(composed, decomposed)
        self.assertEqual(
            prepare_model.parse_source_locator("file:///tmp/固件 image.fd", allow_https=False),
            ("file", "file:///tmp/固件 image.fd"),
        )
        for locator in (
            "project:/x", "project:a//b", "project:a/../b", "project:a\\b",
            "file:////tmp/x", "file://host/tmp/x", "project:" + "x" * 4097,
            "project:\ud800",
        ):
            with self.subTest(locator=repr(locator)), self.assertRaises(
                prepare_model.PrepareModelError,
            ):
                prepare_model.parse_source_locator(locator, allow_https=False)

    def test_https_locator_stays_exact_ascii_with_explicit_port(self) -> None:
        locator = "https://firmware.example:443/objects/OVMF.fd"
        self.assertEqual(prepare_model.parse_source_locator(locator, allow_https=True),
                         ("https", locator))
        for invalid in (
            "https://firmware.example/OVMF.fd", "https://Firmware.example:443/OVMF.fd",
            "https://127.0.0.1:443/OVMF.fd", "https://u@firmware.example:443/OVMF.fd",
            "https://firmware.example:443/OVMF.fd?q=1",
        ):
            with self.subTest(invalid=invalid), self.assertRaises(prepare_model.PrepareModelError):
                prepare_model.parse_source_locator(invalid, allow_https=True)

    def test_prepared_execution_input_is_fixed_ovmf_without_selector(self) -> None:
        inputs = prepare_model.validate_execution_inputs({"firmware": {
            "input_owner": "prepared-resource",
            "resource": "ovmf",
            "consumer_role": "qemu-pflash-code",
        }}, ["ovmf"])
        prepared = inputs["firmware"]
        self.assertEqual(prepared.resource, "ovmf")  # type: ignore[union-attr]
        self.assertFalse(hasattr(prepare_model, "parse_prepared_resource_selectors"))
        for binding in (
            {"input_owner": "prepared-resource", "resource": "debug",
             "consumer_role": "qemu-pflash-code"},
            {"input_owner": "prepared-resource", "resource": "ovmf",
             "allowed_resources": ["ovmf"], "consumer_role": "qemu-pflash-code"},
        ):
            with self.subTest(binding=binding), self.assertRaises(prepare_model.PrepareModelError):
                prepare_model.validate_execution_inputs({"firmware": binding}, ["ovmf", "debug"])

    def test_slot_inheritance_replaces_the_whole_binding(self) -> None:
        parent = {"firmware": {"input_owner": "prepared-resource", "resource": "ovmf",
                               "consumer_role": "qemu-pflash-code"}}
        child = {"firmware": {"input_owner": "prepared-resource", "resource": "ovmf"}}
        inherited = prepare_model.inherit_execution_inputs(parent, child)
        self.assertEqual(inherited, child)
        with self.assertRaises(prepare_model.PrepareModelError):
            prepare_model.validate_execution_inputs(inherited, ["ovmf"])


if __name__ == "__main__":
    unittest.main()
