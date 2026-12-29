#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "pc/fs/fs.h"
#include "pc/emulator/emu_ghost.h"
#include "pc/emulator/emu_ghost_file.h"
#include "pc/emulator/emu_dev_ghosts.h"

// A ghost compiled into the binary. The data is a complete .ghost file, so the
// embedded path and the disk path parse identically.
struct EmuDevGhostBuiltin {
    s16 levelNum;
    s16 areaIndex;
    const char *name;
    const u8 *data;
    u32 size;
};

// ==== BEGIN GENERATED DEVELOPER GHOSTS ====
// Regenerate with: python3 tools/ghost_pack.py pack <file.ghost> ...
// Each entry is a .ghost file embedded verbatim. Empty by default: ghosts are
// real recorded runs, see docs/dev_ghosts.md.
static const struct EmuDevGhostBuiltin sBuiltins[] = {
    // (no developer ghosts baked in yet)
};
// ==== END GENERATED DEVELOPER GHOSTS ====

static const char *sSource = "none";

static const struct EmuDevGhostBuiltin *builtin_for(s16 levelNum, s16 areaIndex, u32 *outCount) {
    u32 count = sizeof(sBuiltins) / sizeof(sBuiltins[0]);
    if (outCount != NULL) { *outCount = count; }

    for (u32 i = 0; i < count; i++) {
        if (sBuiltins[i].data == NULL || sBuiltins[i].size == 0) { continue; }
        if (sBuiltins[i].levelNum != levelNum) { continue; }
        if (sBuiltins[i].areaIndex != areaIndex) { continue; }
        return &sBuiltins[i];
    }
    return NULL;
}

u32 emu_dev_ghost_builtin_count(void) {
    u32 count = 0;
    builtin_for(0, 0, &count);
    return count;
}

const char *emu_dev_ghost_source(void) {
    return sSource;
}

static bool dev_ghost_path(char *out, u32 outSize, s16 levelNum, s16 areaIndex) {
    emu_ghost_file_dev_path(out, outSize, levelNum, areaIndex);
    return true;
}

bool emu_dev_ghost_exists(s16 levelNum, s16 areaIndex) {
    char path[SYS_MAX_PATH];
    dev_ghost_path(path, sizeof(path), levelNum, areaIndex);

    FILE *f = fopen(path, "rb");
    if (f != NULL) {
        fclose(f);
        return true;
    }
    return builtin_for(levelNum, areaIndex, NULL) != NULL;
}

bool emu_dev_ghost_load(s16 levelNum, s16 areaIndex) {
    emu_dev_ghost_clear();
    sSource = "none";

    // disk first, so a ghost recorded on the device beats the shipped one
    char path[SYS_MAX_PATH];
    dev_ghost_path(path, sizeof(path), levelNum, areaIndex);

    u32 count = 0;
    u32 totalFrames = 0;
    s16 ghostLevel = -1;
    s16 ghostArea = -1;

    struct EmuGhostFrame *frames = emu_ghost_file_load(path, &count, &totalFrames, &ghostLevel, &ghostArea);
    if (frames != NULL && count > 0) {
        if (emu_ghost_set_dev_track(frames, count, totalFrames, levelNum, areaIndex)) {
            sSource = "disk";
            return true;
        }
        free(frames);
    }

    const struct EmuDevGhostBuiltin *builtin = builtin_for(levelNum, areaIndex, NULL);
    if (builtin != NULL) {
        frames = emu_ghost_file_parse(builtin->data, builtin->size, &count, &totalFrames, &ghostLevel, &ghostArea);
        if (frames != NULL && count > 0) {
            if (emu_ghost_set_dev_track(frames, count, totalFrames, levelNum, areaIndex)) {
                sSource = "builtin";
                return true;
            }
            free(frames);
        }
    }

    return false;
}

bool emu_dev_ghost_save_recording(s16 levelNum, s16 areaIndex) {
    u32 count = 0;
    const struct EmuGhostFrame *frames = emu_ghost_peek_frames(&count);
    if (frames == NULL || count < EMU_GHOST_FPS) { return false; }

    char path[SYS_MAX_PATH];
    dev_ghost_path(path, sizeof(path), levelNum, areaIndex);

    // the run length is the frame count here: a saved developer ghost is a whole
    // run, not a loop of a longer one
    if (!emu_ghost_file_save(path, frames, count, count, levelNum, areaIndex, "player")) {
        return false;
    }

    // load it straight back so the ghost that was just saved can be raced
    emu_dev_ghost_load(levelNum, areaIndex);
    return true;
}
