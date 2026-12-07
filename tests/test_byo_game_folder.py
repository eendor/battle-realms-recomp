"""Exercise the launcher validator without Android or any PC game files."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
VALIDATOR = ROOT / "recompapp/src/main/java/org/battlerealms/recomp/GameFolder.java"
JAVA, JAVAC = shutil.which("java"), shutil.which("javac")
FIXTURE = b"executable fingerprint fixture"

DRIVER = """
package org.battlerealms.recomp;

import java.io.File;

public final class CheckGameFolder {
    public static void main(String[] args) {
        File dir = new File(args[0]);
        String mode = args.length == 4 ? args[3] : "";
        if ("unreadable".equals(mode)) {
            dir = new File(dir.getPath()) {
                @Override public File[] listFiles() { return null; }
            };
        } else if ("vanished".equals(mode)) {
            // Simulate the executable disappearing between directory lookup
            // and open, without depending on timing or host permissions.
            dir = new File(dir.getPath()) {
                @Override public File[] listFiles() {
                    File[] children = super.listFiles();
                    for (int i = 0; i < children.length; ++i) {
                        if (children[i].getName().equals(GameFolder.EXE_NAME)) {
                            children[i] = new File(this, "absent/" + GameFolder.EXE_NAME) {
                                @Override public boolean isFile() { return true; }
                            };
                        }
                    }
                    return children;
                }
            };
        }
        String error = args.length == 1 ? GameFolder.validate(dir)
            : GameFolder.validate(dir, Long.parseLong(args[1]), Long.parseLong(args[2], 16));
        if (error != null) System.out.println(error);
        else if ("resolve".equals(mode)) System.out.println(GameFolder.findExecutable(dir).getName());
        else System.out.println("OK");
    }
}
"""


@unittest.skipUnless(JAVA and JAVAC, "folder validation requires a JDK")
class ByoGameFolder(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.classes = Path(cls.enterClassContext(tempfile.TemporaryDirectory()))
        driver = cls.classes / "CheckGameFolder.java"
        driver.write_text(DRIVER, encoding="utf-8")
        subprocess.run(
            [JAVAC, "-d", str(cls.classes), str(VALIDATOR), str(driver)],
            check=True, capture_output=True, text=True, timeout=30,
        )

    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))

    def write_layout(self, mixed_case=False):
        def name(original):
            return original.swapcase() if mixed_case else original

        for sub in ("Interface", "Levels", "Models", "Sound", "Terrain", "Textures", "Scripts"):
            (self.root / name(sub)).mkdir()
        (self.root / name("Battle Realms.xlsx")).touch()
        exe = self.root / name("Battle_Realms_F.exe")
        exe.write_bytes(FIXTURE)
        return exe

    def validate(self, real_fingerprint=False, mode=""):
        cmd = [JAVA, "-cp", str(self.classes), "org.battlerealms.recomp.CheckGameFolder",
               str(self.root)]
        if not real_fingerprint:
            cmd += [str(len(FIXTURE)), f"{zlib.crc32(FIXTURE):08x}", mode]
        return subprocess.run(cmd, check=True, capture_output=True, text=True, timeout=15).stdout.strip()

    def test_folder_does_not_require_a_specific_steam_dll(self):
        self.write_layout()
        self.assertEqual(self.validate(), "OK")
        (self.root / "steam_api.dll").write_bytes(b"unrelated DLL fixture")
        self.assertEqual(self.validate(), "OK")

    def test_matches_windows_name_casing(self):
        exe = self.write_layout(mixed_case=True)
        self.assertEqual(self.validate(mode="resolve"), exe.name)

    def test_missing_directory_is_named(self):
        self.write_layout()
        (self.root / "Models").rmdir()
        self.assertEqual(self.validate(), "Missing: Models/")

    def test_unreadable_folder_is_not_reported_as_missing_files(self):
        self.write_layout()
        self.assertEqual(self.validate(mode="unreadable"), "Cannot read folder. Check storage access.")

    def test_uses_expected_release_size(self):
        self.write_layout()
        self.assertIn("requires 4,523,008 bytes", self.validate(real_fingerprint=True))

    def test_same_size_different_executable_is_rejected(self):
        exe = self.write_layout()
        with exe.open("wb") as f:
            f.truncate(4_523_008)
        self.assertIn("requires 6f1745ed", self.validate(real_fingerprint=True))

    def test_open_failure_is_not_a_fingerprint_mismatch(self):
        exe = self.write_layout()
        self.assertTrue(self.validate(mode="vanished").startswith(f"Cannot read {exe.name}."))


if __name__ == "__main__":
    unittest.main()
