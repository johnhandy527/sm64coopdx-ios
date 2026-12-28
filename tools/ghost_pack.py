#!/usr/bin/env python3
"""Developer ghost tool.

Ghost files (.ghost) are what time trial races against. A ghost is a compact
position track: 64 byte header, then 16 bytes per frame at 30 Hz.

    python3 tools/ghost_pack.py inspect ghosts/dev_9_1.ghost
    python3 tools/ghost_pack.py pack ghosts/*.ghost          # bake into the app
    python3 tools/ghost_pack.py demo ghosts/dev_9_1.ghost    # sample track

`pack` rewrites only the block between the GENERATED markers in
src/pc/emulator/emu_dev_ghosts.c, so ghosts can be shipped inside the binary
(an iOS app cannot rely on a writable asset folder).

In game, "Save Dev Ghost" writes a ghost for the course you just ran to
<user path>/ghosts/dev_<level>_<area>.ghost; pack those files with the command
above to ship them.
"""

import argparse
import glob
import math
import os
import struct
import sys

MAGIC = b"SGHO"
VERSION = 1
FPS = 30
HEADER_SIZE = 64
FRAME_SIZE = 16

HEADER_FMT = "<4sHHhhhHII3fI24s"
FRAME_FMT = "<hhhhhBBI"

assert struct.calcsize(HEADER_FMT) == HEADER_SIZE, struct.calcsize(HEADER_FMT)
assert struct.calcsize(FRAME_FMT) == FRAME_SIZE, struct.calcsize(FRAME_FMT)

POS_SCALE = 4.0

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEV_GHOSTS_C = os.path.join(REPO_ROOT, "src", "pc", "emulator", "emu_dev_ghosts.c")
BEGIN_MARK = "// ==== BEGIN GENERATED DEVELOPER GHOSTS ===="
END_MARK = "// ==== END GENERATED DEVELOPER GHOSTS ===="


def fnv1a(data):
    h = 2166136261
    for byte in data:
        h ^= byte
        h = (h * 16777619) & 0xFFFFFFFF
    return h


def read_ghost(path):
    with open(path, "rb") as f:
        blob = f.read()
    if len(blob) < HEADER_SIZE:
        raise ValueError("%s: too short for a ghost header" % path)

    (magic, version, header_size, level, area, act, fps, frame_count,
     total_frames, ox, oy, oz, checksum, author) = struct.unpack(
        HEADER_FMT, blob[:HEADER_SIZE])

    if magic != MAGIC:
        raise ValueError("%s: bad magic %r" % (path, magic))
    if version != VERSION:
        raise ValueError("%s: unsupported version %d" % (path, version))
    if header_size != HEADER_SIZE:
        raise ValueError("%s: bad header size %d" % (path, header_size))

    frames = blob[HEADER_SIZE:]
    if len(frames) != frame_count * FRAME_SIZE:
        raise ValueError("%s: expected %d frames, file holds %d bytes"
                         % (path, frame_count, len(frames)))
    if fnv1a(frames) != checksum:
        raise ValueError("%s: checksum mismatch" % path)

    return {
        "path": path,
        "level": level,
        "area": area,
        "act": act,
        "fps": fps,
        "frame_count": frame_count,
        "total_frames": total_frames,
        "origin": (ox, oy, oz),
        "author": author.split(b"\0")[0].decode("ascii", "replace"),
        "frames": frames,
    }


def signed16(value):
    value &= 0xFFFF
    return value - 0x10000 if value >= 0x8000 else value


def write_ghost(path, level, area, act, frames, total_frames=None,
                origin=(0.0, 0.0, 0.0), author="arena"):
    """frames: iterable of (x, y, z, yaw, anim_id, anim_frame, flags)."""
    payload = bytearray()
    for (x, y, z, yaw, anim_id, anim_frame, flags) in frames:
        payload += struct.pack(
            FRAME_FMT,
            int((x - origin[0]) * POS_SCALE),
            int((y - origin[1]) * POS_SCALE),
            int((z - origin[2]) * POS_SCALE),
            signed16(int(yaw)),
            int(anim_id),
            int(anim_frame) & 0xFF,
            int(flags) & 0xFF,
            0,  # reserved
        )

    count = len(payload) // FRAME_SIZE
    header = struct.pack(
        HEADER_FMT,
        MAGIC, VERSION, HEADER_SIZE, level, area, act, FPS,
        count, total_frames if total_frames else count,
        float(origin[0]), float(origin[1]), float(origin[2]),
        fnv1a(bytes(payload)),
        author.encode("ascii", "replace")[:23],
    )

    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "wb") as f:
        f.write(header + payload)
    return count


def cmd_inspect(args):
    for path in args.files:
        try:
            g = read_ghost(path)
        except ValueError as err:
            print("bad ghost: %s" % err)
            continue
        print("%s" % g["path"])
        print("  course      level %d area %d act %d" % (g["level"], g["area"], g["act"]))
        print("  length      %d frames (%.2f s at %d fps)"
              % (g["frame_count"], g["frame_count"] / float(g["fps"]), g["fps"]))
        print("  origin      %.1f %.1f %.1f" % g["origin"])
        print("  author      %s" % g["author"])


def cmd_pack(args):
    ghosts = []
    for pattern in args.files:
        for path in sorted(glob.glob(pattern)):
            ghosts.append(read_ghost(path))

    if not ghosts:
        print("no ghosts given")
        return 1

    # A ghost per course: a later file for the same course replaces an earlier one.
    unique = {}
    for g in ghosts:
        unique[(g["level"], g["area"])] = g
    ghosts = [unique[key] for key in sorted(unique)]

    source = open(DEV_GHOSTS_C).read()
    start = source.index(BEGIN_MARK) + len(BEGIN_MARK)
    end = source.index(END_MARK)

    lines = [
        "",
        "// Regenerate with: python3 tools/ghost_pack.py pack <file.ghost> ...",
        "// Each entry is a .ghost file embedded verbatim.",
    ]

    for index, g in enumerate(ghosts):
        name = os.path.basename(g["path"])
        lines.append("")
        lines.append("// %s - level %d area %d, %d frames, author %s"
                     % (name, g["level"], g["area"], g["frame_count"], g["author"]))
        lines.append("static const u8 sDevGhostData%d[] = {" % index)
        data = open(g["path"], "rb").read()
        for offset in range(0, len(data), 16):
            chunk = data[offset:offset + 16]
            lines.append("    " + " ".join("0x%02X," % b for b in chunk))
        lines.append("};")

    lines.append("")
    lines.append("static const struct EmuDevGhostBuiltin sBuiltins[] = {")
    for index, g in enumerate(ghosts):
        label = ", ".join('"%s"' % c for c in os.path.basename(g["path"]).split())
        lines.append("    { .levelNum = %d, .areaIndex = %d, .name = %s,"
                     % (g["level"], g["area"], label))
        lines.append("      .data = sDevGhostData%d, .size = sizeof(sDevGhostData%d) },"
                     % (index, index))
    if not ghosts:
        lines.append("    // (no developer ghosts baked in yet)")
    lines.append("};")
    lines.append("")

    source = source[:start] + "\n" + "\n".join(lines) + source[end:]
    open(DEV_GHOSTS_C, "w").write(source)
    print("packed %d ghost(s) into %s" % (len(ghosts), os.path.relpath(DEV_GHOSTS_C, REPO_ROOT)))
    return 0


def cmd_demo(args):
    """Writes a small synthetic track: a slow hover loop at the origin.

    This exists to exercise the format and the playback path without recording a
    real run. A shipped developer ghost should come from a real recording.
    """
    frames = []
    count = args.seconds * FPS
    for i in range(count):
        angle = (i / float(count)) * math.tau
        x = math.cos(angle) * args.radius
        z = math.sin(angle) * args.radius
        yaw = int((angle + math.pi / 2.0) * 0x8000 / math.pi) & 0xFFFF
        frames.append((x, args.height, z, yaw, args.anim, 0, 0))

    count = write_ghost(args.path, args.level, args.area, 1, frames,
                        origin=(0.0, args.height, 0.0), author="arena")
    print("wrote %s: %d frames (%.1f s), level %d area %d"
          % (args.path, count, count / float(FPS), args.level, args.area))
    return 0


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)

    inspect = sub.add_parser("inspect", help="print ghost file headers")
    inspect.add_argument("files", nargs="+")
    inspect.set_defaults(func=cmd_inspect)

    pack = sub.add_parser("pack", help="bake ghost files into emu_dev_ghosts.c")
    pack.add_argument("files", nargs="+")
    pack.set_defaults(func=cmd_pack)

    demo = sub.add_parser("demo", help="write a synthetic track, for testing the pipeline")
    demo.add_argument("path")
    demo.add_argument("--level", type=int, default=9)
    demo.add_argument("--area", type=int, default=1)
    demo.add_argument("--seconds", type=int, default=6)
    demo.add_argument("--radius", type=float, default=120.0)
    demo.add_argument("--height", type=float, default=60.0)
    demo.add_argument("--anim", type=int, default=0)
    demo.set_defaults(func=cmd_demo)

    args = parser.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
