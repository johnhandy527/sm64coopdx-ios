"""Exercise the iOS ZIP installer with the same miniz implementation as the game."""

import ctypes
import os
from pathlib import Path
import stat
import subprocess
import tempfile
import unittest
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile, ZipInfo

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = b"-- name: Test mod\n"


class ModPackageTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build = tempfile.TemporaryDirectory()
        cls.addClassCleanup(build.cleanup)
        lib = Path(build.name) / "mod_package.so"
        subprocess.run([
            os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
            "-shared", "-fPIC", "-Isrc", "platform/ios/mod_package.c",
            "src/pc/utils/miniz/miniz.c", "-o", str(lib),
        ], check=True, cwd=ROOT)
        cls.extract = ctypes.CDLL(str(lib)).ios_mod_extract_zip
        cls.extract.argtypes = (ctypes.c_char_p, ctypes.c_char_p)
        cls.extract.restype = ctypes.c_bool

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.archive = self.root / "test.zip"
        self.staging = self.root / "staging"
        self.staging.mkdir()

    def write_zip(self, entries, compression=ZIP_DEFLATED):
        with ZipFile(self.archive, "w", compression) as archive:
            for name, data in entries:
                archive.writestr(name, data)

    def unpack(self):
        return self.extract(os.fsencode(self.archive), os.fsencode(self.staging))

    def test_wrapped_mod_keeps_assets_with_implicit_directories(self):
        self.write_zip([
            ("Sample Mod/actors/object.bin", b"actor"),
            ("Sample Mod/main.lua", SCRIPT),
            ("__MACOSX/._Sample Mod", b"metadata"),
        ])
        self.assertTrue(self.unpack())
        self.assertEqual((self.staging / "main.lua").read_bytes(), SCRIPT)
        self.assertEqual((self.staging / "actors/object.bin").read_bytes(), b"actor")
        self.assertFalse((self.staging / "__MACOSX").exists())

    def test_single_lua_in_zip_becomes_main(self):
        self.write_zip([("mod.lua", SCRIPT)])
        self.assertTrue(self.unpack())
        self.assertEqual((self.staging / "main.lua").read_bytes(), SCRIPT)

    def test_rejects_unsafe_paths_before_extraction(self):
        for filename in ("../outside", "/absolute", "nested/../../outside", "x\\outside", "C:/outside"):
            with self.subTest(filename=filename):
                self.write_zip([("main.lua", SCRIPT), (filename, b"bad")])
                self.assertFalse(self.unpack())
                self.assertEqual(list(self.staging.iterdir()), [])
                self.assertFalse((self.root / "outside").exists())

    def test_rejects_link_entries(self):
        entry = ZipInfo("link")
        entry.create_system = 3
        entry.external_attr = (stat.S_IFLNK | 0o777) << 16
        self.write_zip([("main.lua", SCRIPT), (entry, b"../outside")])
        self.assertFalse(self.unpack())
        self.assertFalse((self.staging / "link").exists())

    def test_rejects_unrelated_mods_in_one_archive(self):
        self.write_zip([("a/main.lua", SCRIPT), ("other/main.lua", SCRIPT)])
        self.assertFalse(self.unpack())

    def test_rejects_archive_without_lua(self):
        self.write_zip([("palette.png", b"texture")])
        self.assertFalse(self.unpack())

    def test_does_not_replace_existing_files(self):
        (self.staging / "main.lua").write_bytes(b"existing")
        self.write_zip([("main.lua", SCRIPT)])
        self.assertFalse(self.unpack())
        self.assertEqual((self.staging / "main.lua").read_bytes(), b"existing")

    def test_rejects_corrupted_file_contents(self):
        self.write_zip([("main.lua", SCRIPT)], ZIP_STORED)
        self.archive.write_bytes(self.archive.read_bytes().replace(SCRIPT, b"x" * len(SCRIPT), 1))
        self.assertFalse(self.unpack())


if __name__ == "__main__":
    unittest.main()
