#ifndef EMU_GHOST_FILE_H
#define EMU_GHOST_FILE_H

#include <PR/ultratypes.h>
#include <stdbool.h>

#include "pc/emulator/emu_ghost.h"

// The on-disk ghost format is small on purpose: it is the format developer
// ghosts ship in, so a three minute run has to be a few tens of kilobytes rather
// than a megabyte.
//
//   48 byte header  "SGHO" magic, version, level / area / act, frame count,
//                   run length, author tag, checksum
//   12 byte frames  position as s16 at 1/4 unit precision, yaw, animation id,
//                   animation frame, flags
//
// Loading expands the frames back into struct EmuGhostFrame, resolving the
// animation id against Mario's animation table so the geo graph can animate it.

#define EMU_GHOST_FILE_MAGIC    "SGHO"
#define EMU_GHOST_FILE_VERSION  1
#define EMU_GHOST_FILE_EXT      ".ghost"

bool emu_ghost_file_save(const char *path, const struct EmuGhostFrame *frames, u32 count,
                         u32 totalFrames, s16 levelNum, s16 areaIndex, const char *author);

// Parses an in-memory ghost blob (an embedded developer ghost is one of these).
// Returns a malloc'd frame array (caller owns it) or NULL.
struct EmuGhostFrame *emu_ghost_file_parse(const u8 *data, u32 size, u32 *outCount,
                                          u32 *outTotalFrames, s16 *outLevelNum, s16 *outAreaIndex);

// Returns a malloc'd frame array (caller owns it) or NULL.
struct EmuGhostFrame *emu_ghost_file_load(const char *path, u32 *outCount, u32 *outTotalFrames,
                                          s16 *outLevelNum, s16 *outAreaIndex);

// "<write path>/ghosts" and "<write path>/ghosts/<name>.ghost"
void emu_ghost_file_dir(char *out, u32 outSize);
void emu_ghost_file_dev_path(char *out, u32 outSize, s16 levelNum, s16 areaIndex);

#endif // EMU_GHOST_FILE_H
