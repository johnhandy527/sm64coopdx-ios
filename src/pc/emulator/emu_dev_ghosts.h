#ifndef EMU_DEV_GHOSTS_H
#define EMU_DEV_GHOSTS_H

#include <PR/ultratypes.h>
#include <stdbool.h>

// Developer ghosts: the runs time trial and casual races race against.
//
// Two sources, in this order:
//   1. "<write path>/ghosts/dev_<level>_<area>.ghost" on disk, which is where a
//      developer (or a mod) drops a ghost file, and where "Save Dev Ghost"
//      writes the run that was just recorded
//   2. ghosts baked into the binary by tools/ghost_pack.py, which is how ghosts
//      ship inside an app that has no writable asset folder on iOS
//
// The generated table lives at the bottom of emu_dev_ghosts.c between the two
// markers, and the packer rewrites only that block.

// Loads the best available developer ghost for a level/area into the ghost
// player. Returns false when there is none.
bool emu_dev_ghost_load(s16 levelNum, s16 areaIndex);

// Writes the current ghost recording out as the developer ghost for this
// level/area, then loads it back so it can be raced immediately.
bool emu_dev_ghost_save_recording(s16 levelNum, s16 areaIndex);

// True when a developer ghost exists on disk or in the binary for this area.
bool emu_dev_ghost_exists(s16 levelNum, s16 areaIndex);

// "disk", "builtin" or "none", for the panel.
const char *emu_dev_ghost_source(void);

// Number of ghosts baked into the binary.
u32 emu_dev_ghost_builtin_count(void);

#endif // EMU_DEV_GHOSTS_H
