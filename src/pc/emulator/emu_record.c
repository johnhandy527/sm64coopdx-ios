#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "game/area.h"
#include "pc/fs/fs.h"
#include "pc/platform.h"
#include "pc/emulator/emu_state.h"
#include "pc/emulator/emu_time.h"
#include "pc/emulator/emu_record.h"

struct EmuRecordFrame {
    u16 button;
    s8 stickX;
    s8 stickY;
    s8 extX;
    s8 extY;
};

struct EmuRecordHeader {
    u32 magic;
    u32 version;
    u32 frameCount;
    u32 stateSize; // bytes of save state that follow the header, 0 if none
    s16 levelNum;
    s16 areaIndex;
    u32 reserved;
};

static bool sRecording = false;
static bool sPlaying = false;

static struct EmuRecordFrame *sFrames = NULL;
static u32 sFrameCount = 0;
static u32 sFrameCapacity = 0;

static u8 *sRecordState = NULL;
static u32 sRecordStateSize = 0;

static struct EmuRecordFrame *sPlayFrames = NULL;
static u32 sPlayFrameCount = 0;
static u32 sPlayFrame = 0;

static const char *emu_record_path(void) {
    static char buf[SYS_MAX_PATH];
    char dir[SYS_MAX_PATH];
    snprintf(dir, sizeof(dir), "%srecordings", fs_get_write_path(""));
    snprintf(buf, sizeof(buf), "%s/last.rec", dir);
    return buf;
}

static void emu_record_free_frames(void) {
    free(sFrames);
    sFrames = NULL;
    sFrameCount = 0;
    sFrameCapacity = 0;
    free(sRecordState);
    sRecordState = NULL;
    sRecordStateSize = 0;
}

static void emu_record_free_playback(void) {
    free(sPlayFrames);
    sPlayFrames = NULL;
    sPlayFrameCount = 0;
    sPlayFrame = 0;
}

bool emu_record_is_recording(void) { return sRecording; }
bool emu_record_is_playing(void)   { return sPlaying; }
u32  emu_record_frame_count(void)  { return sRecording ? sFrameCount : sPlayFrameCount; }

u32 emu_record_playback_frame(void) {
    return sPlaying ? sPlayFrame : 0;
}

bool emu_record_has_file(void) {
    FILE *f = fopen(emu_record_path(), "rb");
    if (f == NULL) { return false; }
    fclose(f);
    return true;
}

void emu_record_delete(void) {
    emu_record_stop();
    emu_record_playback_stop();
    remove(emu_record_path());
}

bool emu_record_start(void) {
    if (sRecording) { return true; }

    emu_record_playback_stop();
    emu_record_free_frames();

    sFrames = malloc(sizeof(struct EmuRecordFrame) * 1024);
    if (sFrames == NULL) { return false; }
    sFrameCapacity = 1024;

    // Snapshot the state the run starts from so a replay can be exact-ish
    sRecordState = emu_state_capture(&sRecordStateSize);
    if (sRecordState == NULL) { sRecordStateSize = 0; }

    sFrameCount = 0;
    sRecording = true;
    return true;
}

void emu_record_stop(void) {
    if (!sRecording) { return; }
    sRecording = false;

    if (sFrameCount == 0) {
        emu_record_free_frames();
        return;
    }

    char dir[SYS_MAX_PATH];
    snprintf(dir, sizeof(dir), "%srecordings", fs_get_write_path(""));
    fs_sys_mkdir(dir);

    FILE *f = fopen(emu_record_path(), "wb");
    if (f == NULL) {
        emu_record_free_frames();
        return;
    }

    struct EmuRecordHeader header;
    memset(&header, 0, sizeof(header));
    header.magic      = EMU_RECORD_MAGIC;
    header.version    = EMU_RECORD_VERSION;
    header.frameCount = sFrameCount;
    header.stateSize  = sRecordStateSize;
    header.levelNum   = gCurrLevelNum;
    header.areaIndex  = gCurrAreaIndex;

    fwrite(&header, sizeof(header), 1, f);
    if (sRecordState != NULL && sRecordStateSize > 0) {
        fwrite(sRecordState, 1, sRecordStateSize, f);
    }
    fwrite(sFrames, sizeof(struct EmuRecordFrame), sFrameCount, f);
    fclose(f);

    emu_record_free_frames();
}

bool emu_record_toggle(void) {
    if (sRecording) {
        emu_record_stop();
        return false;
    }
    return emu_record_start();
}

bool emu_record_playback_start(void) {
    if (sPlaying) { return true; }
    if (sRecording) { emu_record_stop(); }

    FILE *f = fopen(emu_record_path(), "rb");
    if (f == NULL) { return false; }

    struct EmuRecordHeader header;
    if (fread(&header, sizeof(header), 1, f) != 1
        || header.magic != EMU_RECORD_MAGIC
        || header.version != EMU_RECORD_VERSION
        || header.frameCount == 0
        || header.frameCount > EMU_RECORD_MAX_FRAMES) {
        fclose(f);
        return false;
    }

    // Restore the state the recording started from, so the replay runs from the
    // same situation. If it does not apply (different level) we still replay.
    if (header.stateSize > 0) {
        u8 *state = malloc(header.stateSize);
        if (state != NULL) {
            if (fread(state, 1, header.stateSize, f) == header.stateSize) {
                emu_state_apply(state, header.stateSize);
            }
            free(state);
        } else {
            fseek(f, (long)header.stateSize, SEEK_CUR);
        }
    }

    emu_record_free_playback();
    sPlayFrames = malloc(sizeof(struct EmuRecordFrame) * header.frameCount);
    if (sPlayFrames == NULL) {
        fclose(f);
        return false;
    }

    if (fread(sPlayFrames, sizeof(struct EmuRecordFrame), header.frameCount, f) != header.frameCount) {
        fclose(f);
        emu_record_free_playback();
        return false;
    }
    fclose(f);

    sPlayFrameCount = header.frameCount;
    sPlayFrame = 0;
    sPlaying = true;
    return true;
}

void emu_record_playback_stop(void) {
    if (!sPlaying) { return; }
    sPlaying = false;
    emu_record_free_playback();
}

bool emu_record_playback_toggle(void) {
    if (sPlaying) {
        emu_record_playback_stop();
        return false;
    }
    return emu_record_playback_start();
}

void emu_record_pad_hook(OSContPad *pad) {
    if (pad == NULL) { return; }

    // While the world is frozen no game frame is produced, so a frame must not
    // be recorded (or consumed) for it.
    if (emu_time_is_frozen()) { return; }

    if (sRecording) {
        if (sFrameCount >= EMU_RECORD_MAX_FRAMES) {
            emu_record_stop();
        } else {
            if (sFrameCount >= sFrameCapacity) {
                u32 newCapacity = sFrameCapacity * 2;
                struct EmuRecordFrame *grown = realloc(sFrames, sizeof(struct EmuRecordFrame) * newCapacity);
                if (grown == NULL) {
                    emu_record_stop();
                    return;
                }
                sFrames = grown;
                sFrameCapacity = newCapacity;
            }
            struct EmuRecordFrame *frame = &sFrames[sFrameCount++];
            frame->button = pad->button;
            frame->stickX = pad->stick_x;
            frame->stickY = pad->stick_y;
            frame->extX   = pad->ext_stick_x;
            frame->extY   = pad->ext_stick_y;
        }
    }

    if (sPlaying) {
        if (sPlayFrame >= sPlayFrameCount) {
            emu_record_playback_stop();
            return;
        }
        struct EmuRecordFrame *frame = &sPlayFrames[sPlayFrame++];
        pad->button      = frame->button;
        pad->stick_x     = frame->stickX;
        pad->stick_y     = frame->stickY;
        pad->ext_stick_x = frame->extX;
        pad->ext_stick_y = frame->extY;
    }
}
