"""Version-specific code generation must never select hooks by address alone."""
import hashlib
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "recomp"))
from recompile import uses_legacy_mobile_hooks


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


if __name__ == "__main__":
    unittest.main()
