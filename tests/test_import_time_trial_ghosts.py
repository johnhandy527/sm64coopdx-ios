import importlib.util
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

SPEC = importlib.util.spec_from_file_location('ghost_import', Path(__file__).resolve().parents[1] / 'tools/import_time_trial_ghosts.py')
ghost_import = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(ghost_import)


def image_fixture():
    image = bytearray(0x420)
    struct.pack_into('>BBHI', image, 0, 9, 2, 2, 0x80400400)
    struct.pack_into('>fhHfBBH', image, 0x400, 12.5, -128, 0xFE00, -33.25, 0, 72, 4)
    struct.pack_into('>fhHfBBH', image, 0x410, 44, 999, 0x2000, 55, 0, 73, 8)
    return bytes(image)


class GhostImportTest(unittest.TestCase):
    def test_command_line_creates_importable_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / 'ram.bin'
            destination = Path(tmp) / 'time-trial.modfs'
            source.write_bytes(image_fixture())
            result = subprocess.run(
                [sys.executable, str(Path(SPEC.origin)), str(source), str(destination), '--base', '0x80400000'],
                capture_output=True, text=True, check=True,
            )
            self.assertIn('1 ghost(s)', result.stdout)
            with zipfile.ZipFile(destination) as archive:
                self.assertEqual(archive.read('legacy-ghosts.bin'), image_fixture())

    def test_cropped_image_preserves_existing_modfs(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / 'ram.bin'
            destination = Path(tmp) / 'time-trial.modfs'
            source.write_bytes(image_fixture())
            original_properties = {'isPublic': False, 'files': {'ghost-1-0.bin': {'isText': False}}}
            with zipfile.ZipFile(destination, 'w') as archive:
                archive.writestr('ghost-1-0.bin', b'TTG1\x00\x01')
                archive.writestr('properties.json', json.dumps(original_properties))
            self.assertEqual(ghost_import.import_ghosts(source, destination, 0x80400000), 1)
            with zipfile.ZipFile(destination) as archive:
                self.assertEqual(archive.read('legacy-ghosts.bin'), image_fixture())
                self.assertEqual(archive.read('ghost-1-0.bin'), b'TTG1\x00\x01')
                properties = json.loads(archive.read('properties.json'))
                self.assertEqual(properties['isPublic'], False)
                self.assertEqual(properties['files']['ghost-1-0.bin'], {'isText': False})
                self.assertEqual(properties['files']['legacy-ghosts.bin']['isText'], False)

    def test_full_ram_and_invalid_pointer_do_not_destroy_existing_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / 'ram.bin'
            destination = Path(tmp) / 'time-trial.modfs'
            source.write_bytes(b'\0' * 0x400000 + image_fixture())
            self.assertEqual(ghost_import.import_ghosts(source, destination, 0x80000000), 1)
            before = destination.read_bytes()
            corrupted = bytearray(image_fixture())
            struct.pack_into('>I', corrupted, 4, 0x807FFFF0)
            source.write_bytes(corrupted)
            with self.assertRaises(ValueError):
                ghost_import.import_ghosts(source, destination, 0x80400000)
            self.assertEqual(destination.read_bytes(), before)

    def test_empty_truncated_and_unterminated_tables_are_rejected(self):
        with self.assertRaises(ValueError):
            ghost_import.validate_image(bytes(0x400))
        with self.assertRaises(ValueError):
            ghost_import.validate_image(image_fixture()[:-1])
        image = bytearray(image_fixture())
        for offset in range(0, ghost_import.TABLE_END, 8):
            struct.pack_into('>BBHI', image, offset, 9, 2, 1, 0x80400400)
        with self.assertRaises(ValueError):
            ghost_import.validate_image(image)


if __name__ == '__main__':
    unittest.main()
