#!/usr/bin/env python3
"""Add an N64 RAM ghost table to the Time Trial mod's existing ModFS archive."""

import argparse
import json
import os
from pathlib import Path
import struct
import tempfile
import zipfile

BASE = 0x80400000
TABLE_END = 0x3F8
FRAME_SIZE = 16
MAX_FRAMES = 18000
MAX_IMAGE_SIZE = 0x400000
MAX_MODFS_SIZE = 0x2000000
MAX_FILES = 512
GHOST_FILE = 'legacy-ghosts.bin'


def validate_image(image):
    if not 0x400 <= len(image) <= MAX_IMAGE_SIZE:
        raise ValueError('Ghost image must contain 0x80400000 and the table at 0x804003ff')
    found = 0
    for offset in range(0, TABLE_END, 8):
        level, act, count, pointer = struct.unpack_from('>BBHI', image, offset)
        if level == 0 and act == 0 and count == 0:
            break
        start = pointer - BASE
        if not level or not act or not 0 < count <= MAX_FRAMES or start < 0x400 or start % 16 or start + count * FRAME_SIZE > len(image):
            raise ValueError(f'Invalid ghost table entry at offset 0x{offset:x}')
        found += 1
    else:
        raise ValueError('Ghost table has no terminating entry')
    if not found:
        raise ValueError('Ghost table is empty')
    return found


def import_ghosts(source, destination, base):
    source, destination = Path(source), Path(destination)
    if source.resolve() == destination.resolve():
        raise ValueError('Input and destination must be different files')
    with source.open('rb') as f:
        f.seek(BASE - base)
        image = f.read(MAX_IMAGE_SIZE + 1)
    found = validate_image(image)

    contents = []
    properties = {}
    if destination.exists():
        with zipfile.ZipFile(destination) as archive:
            infos = archive.infolist()
            names = [item.filename for item in infos]
            if len(names) != len(set(names)):
                raise ValueError('ModFS archive has duplicate filenames')
            if len(infos) > MAX_FILES + 1 or sum(item.file_size for item in infos) > MAX_MODFS_SIZE:
                raise ValueError('Existing ModFS archive exceeds its size or file limit')
            for info in infos:
                if info.filename == 'properties.json':
                    properties = json.loads(archive.read(info))
                elif info.filename != GHOST_FILE:
                    contents.append((info, archive.read(info)))
    if not isinstance(properties, dict) or not isinstance(properties.get('files', {}), dict):
        raise ValueError('Invalid ModFS properties')
    if len(contents) + 1 > MAX_FILES or sum(len(data) for _, data in contents) + len(image) > MAX_MODFS_SIZE:
        raise ValueError('Imported ghosts would exceed ModFS limits')
    files = properties.setdefault('files', {})
    ghost_properties = files.get(GHOST_FILE, {})
    if not isinstance(ghost_properties, dict):
        raise ValueError('Invalid ghost file properties')
    ghost_properties['isText'] = False
    files[GHOST_FILE] = ghost_properties

    destination.parent.mkdir(parents=True, exist_ok=True)
    fd, temporary = tempfile.mkstemp(prefix='.ghost-import-', dir=destination.parent)
    os.close(fd)
    try:
        with zipfile.ZipFile(temporary, 'w', compression=zipfile.ZIP_DEFLATED) as archive:
            for info, data in contents:
                archive.writestr(info, data)
            archive.writestr(GHOST_FILE, image)
            archive.writestr('properties.json', json.dumps(properties))
        os.replace(temporary, destination)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dump', help='big-endian N64 RAM dump')
    parser.add_argument('modfs', help='time-trial.modfs to create or update')
    parser.add_argument('--base', required=True, choices=('0x80000000', '0x80400000'),
                        help='address represented by the first byte of the dump')
    args = parser.parse_args()
    try:
        count = import_ghosts(args.dump, args.modfs, int(args.base, 16))
    except (OSError, ValueError, zipfile.BadZipFile) as exc:
        parser.exit(1, f'Import failed: {exc}\n')
    print(f'Imported table with {count} ghost(s) into {args.modfs}.')


if __name__ == '__main__':
    main()
