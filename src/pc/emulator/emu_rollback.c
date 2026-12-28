#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "types.h"
#include "game/game_init.h"
#include "game/level_update.h"
#include "game/object_list_processor.h"
#include "pc/configfile.h"
#include "pc/network/network.h"
#include "pc/utils/misc.h"
#include "pc/emulator/emu_state.h"
#include "pc/emulator/emu_rollback.h"

// One stored frame: the whole world plus the pad that drove it.
struct EmuRollbackSlot {
    u8 *blob;
    u32 size;
    bool valid;
    OSContPad pad;
};

// Authoritative remote state that arrived while we were running ahead of it.
struct EmuRollbackCorrection {
    struct MarioState m;
    struct Object obj;
    bool valid;
};

static struct EmuRollbackSlot sSlots[EMU_ROLLBACK_MAX_FRAMES];
static struct EmuRollbackCorrection sCorrections[MAX_PLAYERS];

static u32 sHead;          // next slot to write
static u32 sStored;        // number of valid slots, up to EMU_ROLLBACK_MAX_FRAMES
static u32 sPendingMask;   // players whose correction has not been applied yet
static bool sSimulating;
static bool sActive;

static u32 sCorrectionsMade;
static u32 sFramesResimulated;
static u32 sDeepestRollback;
static u32 sLastCostUs;

static OSContPad sLivePad;

u32 emu_rollback_get_depth(void) {
    u32 depth = configEmuRollbackFrames;
    if (depth < 1) { depth = 1; }
    if (depth > EMU_ROLLBACK_MAX_FRAMES) { depth = EMU_ROLLBACK_MAX_FRAMES; }
    return depth;
}

bool emu_rollback_enabled(void) {
    if (!configEmuRollback) { return false; }
    // nothing streams remote state without a session, so do not spend the
    // per-frame capture on single player
    if (gNetworkType == NT_NONE) { return false; }
    return emu_state_in_game();
}

bool emu_rollback_is_simulating(void) {
    return sSimulating;
}

static void rollback_forget_frames(void) {
    for (u32 i = 0; i < EMU_ROLLBACK_MAX_FRAMES; i++) { sSlots[i].valid = false; }
    sHead = 0;
    sStored = 0;
}

void emu_rollback_clear(void) {
    rollback_forget_frames();
    memset(sCorrections, 0, sizeof(sCorrections));
    sPendingMask = 0;
    sActive = false;
    sSimulating = false;
}

static void reuse_pad(OSContPad *dst, const OSContPad *src) {
    memcpy(dst, src, sizeof(*dst));
}

// Puts a recorded pad back into the input path. read_controller_inputs() does
// the same thing for live hardware, this is the replayable half of it.
static void rollback_apply_pad(const OSContPad *pad) {
    gControllerPads[0].button = pad->button;
    gControllerPads[0].stick_x = pad->stick_x;
    gControllerPads[0].stick_y = pad->stick_y;
    gControllerPads[0].ext_stick_x = pad->ext_stick_x;
    gControllerPads[0].ext_stick_y = pad->ext_stick_y;
    apply_controller_inputs();
}

// Captures into a slot, growing its buffer the first time it is used.
static bool rollback_store(int slot, const OSContPad *pad) {
    struct EmuRollbackSlot *s = &sSlots[slot];
    u32 size = emu_state_get_size();

    if (s->blob == NULL || s->size != size) {
        u8 *grown = realloc(s->blob, size);
        if (grown == NULL) {
            s->valid = false;
            return false;
        }
        s->blob = grown;
        s->size = size;
    }

    if (emu_state_capture_into(s->blob, s->size) == 0) {
        s->valid = false;
        return false;
    }

    reuse_pad(&s->pad, pad);
    s->valid = true;
    return true;
}

// The rollback itself: rewind depth frames, put the corrected remote players
// back on top of the rewound world, then replay those frames with the pads that
// were actually used.
static void rollback_rewind(void) {
    u32 depth = emu_rollback_get_depth();
    if (sStored < 2) { sPendingMask = 0; return; }

    if (depth > sStored - 1) { depth = sStored - 1; }
    if (depth == 0) { sPendingMask = 0; return; }

    u32 newest = (sHead + EMU_ROLLBACK_MAX_FRAMES - 1) % EMU_ROLLBACK_MAX_FRAMES;
    u32 target = (newest + EMU_ROLLBACK_MAX_FRAMES - depth) % EMU_ROLLBACK_MAX_FRAMES;

    if (!sSlots[target].valid) { sPendingMask = 0; return; }
    if (emu_state_apply_fast(sSlots[target].blob, sSlots[target].size) != EMU_STATE_OK) {
        sPendingMask = 0;
        rollback_forget_frames();
        return;
    }

    // The restore took the remote players back in time with everything else, so
    // the authoritative state that just arrived has to be written back on top.
    for (u32 i = 0; i < MAX_PLAYERS; i++) {
        if ((sPendingMask & (1u << i)) == 0) { continue; }
        if (!sCorrections[i].valid) { continue; }

        memcpy(&gMarioStates[i], &sCorrections[i].m, sizeof(struct MarioState));

        // The object pool is a static array, so the pointer the packet came with
        // is still a live slot; writing the whole object back also re-instates
        // it if the rewound world had freed it.
        if (gMarioStates[i].marioObj != NULL) {
            memcpy(gMarioStates[i].marioObj, &sCorrections[i].obj, sizeof(struct Object));
        }
    }

    f32 start = clock_elapsed();

    sSimulating = true;
    for (u32 n = 1; n <= depth; n++) {
        u32 index = (target + n) % EMU_ROLLBACK_MAX_FRAMES;
        if (!sSlots[index].valid) { break; }

        OSContPad pad = sSlots[index].pad;
        rollback_apply_pad(&pad);
        play_mode_normal();
        sFramesResimulated++;

        // keep the ring continuous so the next correction can chain off this
        rollback_store((int)index, &pad);
    }
    sSimulating = false;

    sLastCostUs = (u32) ((clock_elapsed() - start) * 1000000.0f);
    sCorrectionsMade++;
    if (depth > sDeepestRollback) { sDeepestRollback = depth; }

    // Head is unchanged (we rewrote slots in place), and the live frame keeps
    // its own input.
    rollback_apply_pad(&sLivePad);
    sPendingMask = 0;
}

void emu_rollback_frame_begin(void) {
    sActive = emu_rollback_enabled();
    if (!sActive) {
        if (sStored != 0 || sPendingMask != 0) { emu_rollback_clear(); }
        return;
    }

    reuse_pad(&sLivePad, &gControllerPads[0]);

    if (sPendingMask != 0) {
        rollback_rewind();
    }
}

void emu_rollback_frame_end(void) {
    if (!emu_rollback_enabled()) {
        if (sStored != 0) { rollback_forget_frames(); }
        return;
    }

    if (!rollback_store((int)sHead, &gControllerPads[0])) { return; }

    sHead = (sHead + 1) % EMU_ROLLBACK_MAX_FRAMES;
    if (sStored < EMU_ROLLBACK_MAX_FRAMES) { sStored++; }
}

void emu_rollback_note_remote_state(u8 playerIndex) {
    if (playerIndex >= MAX_PLAYERS) { return; }
    if (!emu_rollback_enabled() || sSimulating) { return; }

    struct MarioState *m = &gMarioStates[playerIndex];
    if (m->marioObj == NULL) { return; }
    if (sStored < 2) { return; }

    memcpy(&sCorrections[playerIndex].m, m, sizeof(struct MarioState));
    memcpy(&sCorrections[playerIndex].obj, m->marioObj, sizeof(struct Object));
    sCorrections[playerIndex].valid = true;
    sPendingMask |= (1u << playerIndex);
}

u32 emu_rollback_correction_count(void) { return sCorrectionsMade; }
u32 emu_rollback_resimulated_frames(void) { return sFramesResimulated; }
u32 emu_rollback_deepest_rollback(void) { return sDeepestRollback; }
u32 emu_rollback_last_cost_us(void) { return sLastCostUs; }

void emu_rollback_status(char *out, u32 outSize) {
    if (out == NULL || outSize == 0) { return; }

    if (!emu_rollback_enabled()) {
        out[0] = '\0';
        return;
    }

    snprintf(out, outSize, "RB %u/%u f  %u rb  %u.%ums",
             (unsigned)sStored, (unsigned)emu_rollback_get_depth(),
             (unsigned)sCorrectionsMade,
             (unsigned)(sLastCostUs / 1000), (unsigned)((sLastCostUs / 100) % 10));
}
