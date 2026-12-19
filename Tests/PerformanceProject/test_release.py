import hashlib
from pathlib import Path
import tempfile
import unittest
import zipfile

from prepare_release import prepare, variant


class ReleaseTest(unittest.TestCase):
    def setUp(self):
        sandbox = tempfile.TemporaryDirectory()
        self.addCleanup(sandbox.cleanup)
        self.source = Path(__file__).resolve().parent
        self.dest = Path(sandbox.name) / "FdProbe"
        self.archive = self.dest.parent / "sdk.zip"
        self.module = self.dest / "Source/FdProbe/FdProbe.cpp"
        self.plugin = "Framedash/Source/Framedash/Private/FramedashSubsystem.cpp"
        with zipfile.ZipFile(self.archive, "w") as sdk:
            sdk.writestr("Framedash/Framedash.uplugin", "{}")
            sdk.writestr(self.plugin, b"original")

    def prepare(self, candidate=False):
        digest = hashlib.sha256(self.archive.read_bytes()).hexdigest()
        prepare(self.source, self.dest, self.archive, digest, candidate)

    def test_release_variants(self):
        self.prepare()
        a = self.module.read_text(encoding="utf-8")
        self.assertIn("FD_PROBE_WRITE_KEY", a)
        self.assertNotIn("0.050f", a)
        self.assertNotIn("@REV@", a)
        self.prepare(candidate=True)
        b = self.module.read_text(encoding="utf-8")
        self.assertIn("0.050f", b)
        self.assertNotEqual(a.split("sha256-")[1][:64], b.split("sha256-")[1][:64])
        self.assertEqual((self.dest / "Plugins" / self.plugin).read_bytes(), b"original")
        with self.assertRaises(ValueError):
            self.prepare(candidate=True)

    def test_wrong_digest(self):
        with self.assertRaises(ValueError):
            prepare(self.source, self.dest, self.archive, "0" * 64, False)
        self.assertFalse(self.dest.exists())

    def test_editor_relink(self):
        editor = "Framedash/Binaries/Win64/UnrealEditor-Framedash.dll"
        with zipfile.ZipFile(self.archive, "a") as sdk:
            sdk.writestr(editor, b"packaged")
        self.prepare()
        dll = self.dest / "Plugins" / editor
        self.assertEqual(dll.read_bytes(), b"packaged")
        dll.write_bytes(b"relinked")
        self.prepare(candidate=True)
        self.assertEqual(dll.read_bytes(), b"relinked")

    def test_modified_plugin(self):
        self.prepare()
        (self.dest / "Plugins" / self.plugin).write_bytes(b"instrumented")
        with self.assertRaises(ValueError):
            self.prepare(candidate=True)

    def test_modified_fixture(self):
        self.prepare()
        self.module.write_text("different", encoding="utf-8")
        with self.assertRaises(ValueError):
            self.prepare(candidate=True)

    def test_archive_path(self):
        with zipfile.ZipFile(self.archive, "a") as sdk:
            sdk.writestr("Framedash/../../outside", "unexpected")
        with self.assertRaises(ValueError):
            self.prepare()
        self.assertFalse((self.dest / "outside").exists())

    def test_invalid_anchor(self):
        with self.assertRaises(ValueError):
            variant("no match", False)

    def test_missing_descriptor(self):
        with zipfile.ZipFile(self.archive, "w") as sdk:
            sdk.writestr(self.plugin, b"only source")
        with self.assertRaises(ValueError):
            self.prepare()

    def test_unknown_source(self):
        self.prepare()
        (self.dest / "Plugins" / self.plugin).with_name("Extra.cpp").write_text("injected")
        with self.assertRaises(ValueError):
            self.prepare(candidate=True)


if __name__ == "__main__":
    unittest.main()
