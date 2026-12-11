"""Version-specific code generation must never select hooks by address alone."""
import hashlib
import json
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "recomp"))
from recompile import uses_legacy_mobile_hooks
from gen_dispatch import load_entries
from image_identity import file_sha256, require_identity


class TargetIdentityTests(unittest.TestCase):
    def pe(self, data, entry=0x33050E):
        return SimpleNamespace(
            OPTIONAL_HEADER=SimpleNamespace(ImageBase=0x400000, AddressOfEntryPoint=entry),
            __data__=data,
        )

    def test_same_addresses_do_not_authorize_different_image(self):
        self.assertFalse(uses_legacy_mobile_hooks(self.pe(b"another executable")))

    def test_known_image_requires_matching_digest_and_entry(self):
        data = b"fixture"
        with patch("recompile.LEGACY_GAME_SHA256", hashlib.sha256(data).hexdigest()):
            self.assertTrue(uses_legacy_mobile_hooks(self.pe(data)))
            self.assertFalse(uses_legacy_mobile_hooks(self.pe(data, 0x2C3913)))
            self.assertFalse(uses_legacy_mobile_hooks(self.pe(data + b"x")))

    def test_missing_or_mismatched_identity_is_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "input.exe"
            path.write_bytes(b"fixture")
            digest = file_sha256(path)
            require_identity({"input_sha256": digest}, "input_sha256", digest, "fixture")
            for record in ({}, {"input_sha256": "different"}):
                with self.assertRaisesRegex(ValueError, "mismatched input_sha256"):
                    require_identity(record, "input_sha256", digest, "fixture")

    def test_dispatch_rejects_old_or_partial_lift(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "emitted_entries.json"
            data = {"analysis_sha256": "current", "complete": True,
                    "entries": {"0x401010": "fn_00401000__at_00401010"}}
            path.write_text(json.dumps(data), encoding="utf-8")
            self.assertEqual(load_entries(path, set(), "current"),
                             {0x401010: "fn_00401000__at_00401010"})
            with self.assertRaisesRegex(ValueError, "mismatched analysis_sha256"):
                load_entries(path, set(), "old")
            data["complete"] = False
            path.write_text(json.dumps(data), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "incomplete lift"):
                load_entries(path, set(), "current")


if __name__ == "__main__":
    unittest.main()
