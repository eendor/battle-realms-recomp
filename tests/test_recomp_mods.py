"""Exercise the actual Android importer with the host JDK, without game assets."""
from io import BytesIO
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
import zipfile

PACKAGE = "org.battlerealms.recomp"
SOURCE = (Path(__file__).resolve().parents[1] / "recompapp/src/main/java"
          / PACKAGE.replace(".", "/") / "ModPack.java")
DRIVER = """
package org.battlerealms.recomp;
import java.io.*;
public class ImportPack {
    public static void main(String[] args) throws IOException {
        if (args.length == 1) {
            System.out.print(ModPack.isMapOnly(new File(args[0])));
            return;
        }
        try (InputStream in = new FileInputStream(args[1])) {
            File pack = ModPack.install(new File(args[0]), args[2], in);
            System.out.print(pack.getName());
        }
    }
}
"""


def archive(entries):
    output = BytesIO()
    with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as data:
        for name, content in entries:
            data.writestr(name, content)
    return output.getvalue()


@unittest.skipUnless(shutil.which("java") and shutil.which("javac"), "host JDK required")
class ModImport(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.classes = Path(tmp.name)
        driver = cls.classes / "ImportPack.java"
        driver.write_text(DRIVER, encoding="utf-8")
        subprocess.run(["javac", "-d", str(cls.classes), str(driver), str(SOURCE)], check=True)

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.library = self.root / "mods"

    def install(self, name, contents, success=True):
        source = self.root / "input"
        source.write_bytes(contents)
        run = subprocess.run(["java", "-cp", str(self.classes), PACKAGE + ".ImportPack",
                              str(self.library), str(source), name], capture_output=True, text=True)
        self.assertEqual(run.returncode == 0, success, run.stderr)
        return self.library / run.stdout.strip()

    def test_wrapped_and_workshop_data(self):
        contents = archive([("./mod/Textures/Textures.H2O", b"replacement"),
                            ("__MACOSX/Levels/._My Map.BRE", b"metadata"),
                            ("mod/AIProfiles/Arah.ini", b"[AI]"),
                            ("workshop/12345/My Map.BRE", b"map"), ("readme.txt", b"doc")])
        pack = self.install("example.zip", contents)
        self.assertEqual((pack / "data/textures/textures.h2o").read_bytes(), b"replacement")
        self.assertEqual((pack / "data/aiprofiles/arah.ini").read_bytes(), b"[AI]")
        self.assertEqual((pack / "data/levels/my map.bre").read_bytes(), b"map")
        self.assertFalse((pack / "data/readme.txt").exists())
        self.assertEqual(len(list((pack / "data/levels").iterdir())), 1)

    def test_loose_map_and_workbook(self):
        pack = self.install("Example.SAM", b"map")
        self.assertEqual((pack / "data/levels/example.sam").read_bytes(), b"map")
        sheet = archive([("[Content_Types].xml", b"types"), ("xl/workbook.xml", b"sheet")])
        pack = self.install("My Balance.xlsx", sheet)
        self.assertEqual((pack / "data/battle realms.xlsx").read_bytes(), sheet)
        self.install("invalid.xlsx", b"old workbook", success=False)

    def test_map_only_layer(self):
        def map_only(pack):
            run = subprocess.run(["java", "-cp", str(self.classes), PACKAGE + ".ImportPack",
                                  str(pack)], capture_output=True, text=True, check=True)
            return run.stdout == "true"

        sheet = archive([("[Content_Types].xml", b"types"), ("xl/workbook.xml", b"sheet")])
        self.assertTrue(map_only(self.install("map.sam", b"map")))
        self.assertTrue(map_only(self.install("map.zip", archive([("Levels/Nested/Map.bre", b"map")]))))
        self.assertFalse(map_only(self.install("gameplay.xlsx", sheet)))
        self.assertFalse(map_only(self.install("mixed.zip", archive([
            ("Levels/Map.bre", b"map"), ("Battle Realms.xlsx", sheet)]))))
        self.assertFalse(map_only(self.install("not-a-map.zip", archive([("Levels/TempBrushes.wbr", b"brush")]))))

    def test_bad_import_never_replaces_an_installed_pack(self):
        existing = self.install("Existing.bre", b"keep")
        for bad in [
            archive([("Levels/../outside.bre", b"x")]),
            archive([("Levels/Map.bre", b"a"), ("levels/map.BRE", b"b")]),
            archive([("Levels/Map.bre", b"ok"), ("Scripts/new.dll", b"unsupported")]),
            archive([("readme.txt", b"no data")]),
            archive([("Levels/test.bre", b"x")])[:-18],
        ]:
            self.install("bad.zip", bad, success=False)
            self.assertEqual(list(self.library.iterdir()), [existing])
            self.assertEqual((existing / "data/levels/existing.bre").read_bytes(), b"keep")
        self.assertFalse((self.root / "outside.bre").exists())
