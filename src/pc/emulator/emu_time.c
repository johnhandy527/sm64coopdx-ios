#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "game/area.h"
#include "game/display.h"
#include "game/game_init.h"
#include "game/level_update.h"

#include "pc/configfile.h"
#include "pc/djui/djui.h"
#include "pc/djui/djui_panel.h"
#include "pc/djui/djui_panel_pause.h"
#include "pc/djui/djui_hud_utils.h"
#include "pc/network/network_player.h"
#include "pc/emulator/emu_state.h"
#include "pc/emulator/emu_ghost.h"
#include "pc/emulator/emu_dev_race.h"
#include "pc/emulator/emu_timetrial.h"
#include "pc/emulator/emu_time.h"

// The rewind ring keeps one full state plus a chain of "undo" patches. Rewind
// only ever walks backwards, so a chain of backwards patches is exactly enough
// and no forward data is ever needed.

#define REWIND_MAX_ENTRIES 1024
#define REWIND_MIN_SKIP_WORDS 4

struct RewindEntry {
    u8 *data;
    u32 size;
    u8 full;
};

static struct RewindEntry sRewind[REWIND_MAX_ENTRIES];
static u32 sRewindCount = 0;
static u32 sRewindCursor = 0; // 0 == newest
static u32 sRewindBytes = 0;
static s16 sRewindLevel = -1;
static s16 sRewindArea = -1;
static u32 sRewindGeneration = 0; // emu_state_area_generation() of the entries

static u8 *sRewindFull = NULL;    // full state at the cursor
static u8 *sRewindScratch = NULL; // decode target
static u32 sRewindStateSize = 0;

static bool sTimePaused = false;
static bool sFastForward = false;
static bool sSlow = false;
static bool sRewinding = false;
static bool sRewindHeld = false;
static bool sStepRequested = false;
static u32 sSlowAccum = 0;
static u32 sIterationsThisTick = 0;
static u32 sFramesSinceCapture = 0;
static s32 sSlot = 0;

static void emu_time_popup(const char *message);

static u32 emu_time_rewind_budget_bytes(void) {
    u32 mb = configEmuRewindMemoryMB;
    if (mb < 8) { mb = 8; }
    if (mb > 1024) { mb = 1024; }
    return mb * 1024u * 1024u;
}

static u32 emu_time_rewind_interval(void) {
    u32 interval = configEmuRewindInterval;
    if (interval < 1) { interval = 1; }
    if (interval > 120) { interval = 120; }
    return interval;
}

  ///////////////////////////
 // delta compressed ring //
///////////////////////////

static void emu_delta_write_u32(u8 *out, u32 *offset, u32 value) {
    memcpy(out + *offset, &value, 4);
    *offset += 4;
}

static u8 *emu_delta_encode(const u8 *from, const u8 *to, u32 size, u32 *outSize) {
    u32 words = size / 4;
    const u32 *src = (const u32 *)from;
    const u32 *dst = (const u32 *)to;

    // every changed word costs 4 bytes, every run header 8 bytes; this bound is
    // the pathological case of all-word alternation
    u32 capacity = 8 + words * 12;
    u8 *out = malloc(capacity);
    if (out == NULL) { return NULL; }

    u32 offset = 0;
    u32 i = 0;
    while (i < words) {
        // unchanged run
        u32 j = i;
        while (j < words && src[j] == dst[j]) { j++; }

        if ((j - i) >= REWIND_MIN_SKIP_WORDS || (i == 0 && j > i)) {
            emu_delta_write_u32(out, &offset, 0);
            emu_delta_write_u32(out, &offset, j - i);
            i = j;
            continue;
        }

        // literal run: keep going until we see a long unchanged stretch
        u32 start = i;
        while (i < words) {
            if (src[i] == dst[i]) {
                u32 k = i;
                while (k < words && src[k] == dst[k]) { k++; }
                if ((k - i) >= REWIND_MIN_SKIP_WORDS) { break; }
                i = k;
            } else {
                i++;
            }
        }

        u32 count = i - start;
        emu_delta_write_u32(out, &offset, 1);
        emu_delta_write_u32(out, &offset, count);
        memcpy(out + offset, &dst[start], count * 4);
        offset += count * 4;
    }

    *outSize = offset;
    return out;
}

static void emu_delta_decode(const u8 *base, const u8 *patch, u32 patchSize, u32 stateSize, u8 *out) {
    memcpy(out, base, stateSize);

    u32 words = stateSize / 4;
    u32 *target = (u32 *)out;
    u32 offset = 0;
    u32 index = 0;

    while (offset + 8 <= patchSize && index < words) {
        u32 kind, count;
        memcpy(&kind, patch + offset, 4); offset += 4;
        memcpy(&count, patch + offset, 4); offset += 4;

        if (index + count > words) { break; }

        if (kind == 1) {
            u32 bytes = count * 4;
            if (offset + bytes > patchSize) { break; }
            memcpy(&target[index], patch + offset, bytes);
            offset += bytes;
        }
        index += count;
    }
}

static void emu_rewind_free_all(void) {
    for (u32 i = 0; i < sRewindCount; i++) {
        free(sRewind[i].data);
        sRewind[i].data = NULL;
        sRewind[i].size = 0;
        sRewind[i].full = 0;
    }
    sRewindCount = 0;
    sRewindCursor = 0;
    sRewindBytes = 0;
}

void emu_time_clear_rewind(void) {
    emu_rewind_free_all();
    free(sRewindFull);
    free(sRewindScratch);
    sRewindFull = NULL;
    sRewindScratch = NULL;
    sRewindStateSize = 0;
    sRewindLevel = -1;
    sRewindArea = -1;
    sRewindGeneration = 0;
    sFramesSinceCapture = 0;
}

static void emu_rewind_trim_budget(void) {
    u32 budget = emu_time_rewind_budget_bytes();
    while (sRewindCount > 2 && sRewindBytes > budget) {
        sRewindCount--;
        sRewindBytes -= sRewind[sRewindCount].size;
        free(sRewind[sRewindCount].data);
        sRewind[sRewindCount].data = NULL;
        sRewind[sRewindCount].size = 0;
        sRewind[sRewindCount].full = 0;
    }
}

static void emu_rewind_push(u8 *state, u32 size) {
    if (sRewindFull == NULL || sRewindScratch == NULL || sRewindStateSize != size) {
        emu_rewind_free_all();
        free(sRewindFull);
        free(sRewindScratch);
        sRewindStateSize = size;
        sRewindFull = malloc(size);
        sRewindScratch = malloc(size);
        if (sRewindFull == NULL || sRewindScratch == NULL) {
            free(sRewindFull);
            free(sRewindScratch);
            sRewindFull = NULL;
            sRewindScratch = NULL;
            return;
        }
        memcpy(sRewindFull, state, size);
        sRewindCount = 1;
        sRewindCursor = 0;
        sRewindLevel = gCurrLevelNum;
        sRewindArea = gCurrAreaIndex;
        sRewindGeneration = emu_state_area_generation();
        return; // first entry, nothing to diff against yet
    }

    if (sRewindLevel != gCurrLevelNum || sRewindArea != gCurrAreaIndex
            || sRewindGeneration != emu_state_area_generation()) {
        // geometry pointers are invalid across areas and across rebuilds of one, drop everything
        emu_rewind_free_all();
        memcpy(sRewindFull, state, size);
        sRewindCount = 1;
        sRewindCursor = 0;
        sRewindLevel = gCurrLevelNum;
        sRewindArea = gCurrAreaIndex;
        sRewindGeneration = emu_state_area_generation();
        return;
    }

    // moving forward invalidates the states we rewound past
    if (sRewindCursor > 0) {
        for (u32 i = 1; i <= sRewindCursor && i < sRewindCount; i++) {
            sRewindBytes -= sRewind[i].size;
            free(sRewind[i].data);
            sRewind[i].data = NULL;
            sRewind[i].size = 0;
            sRewind[i].full = 0;
        }
        if (sRewindCursor + 1 <= sRewindCount) {
            memmove(&sRewind[1], &sRewind[1 + sRewindCursor],
                    sizeof(struct RewindEntry) * (sRewindCount - 1 - sRewindCursor));
        }
        sRewindCount -= sRewindCursor;
        sRewindCursor = 0;
    }

    u32 patchSize = 0;
    u8 *patch = emu_delta_encode(state, sRewindFull, size, &patchSize);

    struct RewindEntry entry;
    entry.data = patch;
    entry.size = patchSize;
    entry.full = 0;

    if (patch == NULL || patchSize >= size) {
        // delta not worth it, keep a verbatim copy
        free(patch);
        entry.data = malloc(size);
        if (entry.data == NULL) { return; }
        memcpy(entry.data, state, size);
        entry.size = size;
        entry.full = 1;
    }

    if (sRewindCount >= REWIND_MAX_ENTRIES) {
        sRewindCount--;
        sRewindBytes -= sRewind[sRewindCount].size;
        free(sRewind[sRewindCount].data);
        sRewind[sRewindCount].data = NULL;
    }

    if (sRewindCount > 0) {
        memmove(&sRewind[2], &sRewind[1], sizeof(struct RewindEntry) * (sRewindCount - 1));
    }
    sRewind[1] = entry;
    sRewindCount++;
    sRewindBytes += entry.size;
    memcpy(sRewindFull, state, size);

    sRewindLevel = gCurrLevelNum;
    sRewindArea = gCurrAreaIndex;
    sRewindGeneration = emu_state_area_generation();

    emu_rewind_trim_budget();
}

static bool emu_rewind_step_back(void) {
    if (sRewindFull == NULL || sRewindScratch == NULL) { return false; }
    if (sRewindCursor + 1 >= sRewindCount) { return false; }

    struct RewindEntry *entry = &sRewind[sRewindCursor + 1];
    if (entry->full) {
        memcpy(sRewindScratch, entry->data, sRewindStateSize);
    } else {
        emu_delta_decode(sRewindFull, entry->data, entry->size, sRewindStateSize, sRewindScratch);
    }

    enum EmuStateResult result = emu_state_apply(sRewindScratch, sRewindStateSize);
    if (result != EMU_STATE_OK) {
        emu_time_clear_rewind();
        return false;
    }

    memcpy(sRewindFull, sRewindScratch, sRewindStateSize);
    sRewindCursor++;
    return true;
}

u32 emu_time_rewind_available(void) {
    if (sRewindCursor >= sRewindCount) { return 0; }
    return sRewindCount - sRewindCursor - 1;
}

u32 emu_time_rewind_seconds(void) {
    u32 frames = emu_time_rewind_available() * emu_time_rewind_interval();
    return frames / 30;
}

  ///////////////
 // lifecycle //
///////////////

void emu_time_init(void) {
    sTimePaused = false;
    sFastForward = false;
    sSlow = false;
    sRewinding = false;
    sRewindHeld = false;
    sStepRequested = false;
    sSlowAccum = 0;
    sIterationsThisTick = 0;
    sFramesSinceCapture = 0;
    sSlot = 0;
    emu_time_clear_rewind();
}

void emu_time_shutdown(void) {
    emu_time_clear_rewind();
    free(sRewindFull);
    free(sRewindScratch);
    sRewindFull = NULL;
    sRewindScratch = NULL;
    sRewindStateSize = 0;
}

  //////////////
 // frame API //
//////////////

static u32 emu_time_clamped_speed(u32 value, u32 fallback) {
    if (value < 2) { value = fallback; }
    if (value > 16) { value = 16; }
    return value;
}

bool emu_time_is_fast_forwarding(void) { return sFastForward; }
bool emu_time_is_slowing(void)        { return sSlow; }
bool emu_time_is_time_paused(void)    { return sTimePaused; }

bool emu_time_is_frozen(void) {
    if (sRewinding) { return true; }
    if (!sTimePaused) { return false; }
    return !sStepRequested;
}

bool emu_time_should_mute_audio(void) {
    return sFastForward || sRewinding || sTimePaused;
}

u32 emu_time_begin_frame(void) {
    u32 iterations = 0;

    if (!emu_time_is_allowed()) {
        sTimePaused = false;
        sFastForward = false;
        sSlow = false;
        sRewinding = false;
        sRewindHeld = false;
        sSlowAccum = 0;
        sIterationsThisTick = 1;
        return 1;
    }

    if (sRewinding) {
        if (!emu_rewind_step_back()) {
            // ran out of history, drift back to live play
            sRewinding = false;
            sRewindHeld = false;
            iterations = 1;
        }
    } else if (sTimePaused) {
        if (sStepRequested) {
            sStepRequested = false;
            iterations = 1;
        }
    } else if (sSlow) {
        u32 divisor = emu_time_clamped_speed(configEmuSlowSpeed, 2);
        sSlowAccum++;
        if (sSlowAccum >= divisor) {
            sSlowAccum = 0;
            iterations = 1;
        }
    } else if (sFastForward) {
        iterations = emu_time_clamped_speed(configEmuFastForwardSpeed, 4);
    } else {
        iterations = 1;
    }

    sIterationsThisTick = iterations;

    // While the world is frozen nothing reads the start button, so opening the
    // pause menu has to be handled here or the player could get stuck.
    if (iterations == 0 && !sRewinding
        && (gControllers[0].buttonPressed & START_BUTTON)
        && !gDjuiPanelPauseCreated && !djui_panel_is_active() && !gDjuiChatBoxFocus) {
        djui_open_pause_menu();
    }

    return iterations;
}

void emu_time_end_frame(void) {
    if (sRewinding) { return; }
    if (sIterationsThisTick == 0) { return; }
    if (!emu_state_in_game()) {
        if (sRewindCount > 0) { emu_time_clear_rewind(); }
        return;
    }

    sFramesSinceCapture += sIterationsThisTick;
    if (sFramesSinceCapture < emu_time_rewind_interval()) { return; }
    sFramesSinceCapture = 0;

    if (sRewindLevel < 0) {
        sRewindLevel = gCurrLevelNum;
        sRewindArea = gCurrAreaIndex;
        sRewindGeneration = emu_state_area_generation();
    }

    u32 size = 0;
    u8 *state = emu_state_capture(&size);
    if (state == NULL) { return; }
    emu_rewind_push(state, size);
    free(state);
}

  /////////////
 // actions //
/////////////

// Freezing or accelerating the simulation would desync everyone else.
bool emu_time_is_allowed(void) {
    return network_player_connected_count() <= 1;
}

static bool emu_time_check_allowed(void) {
    if (emu_time_is_allowed()) { return true; }
    emu_time_popup(DLANG(TIME, MULTIPLAYER_BLOCKED));
    return false;
}

static void emu_time_popup(const char *message) {
    djui_popup_create(message, 1);
}

static bool emu_time_check_no_blinx_recording(void) {
    if (!emu_ghost_is_blinx_recording()) { return true; }
    emu_time_popup(DLANG(TIME, RECORD_ACTIVE));
    return false;
}

void emu_time_toggle_pause(void) {
    if (!emu_time_check_allowed()) { return; }
    sTimePaused = !sTimePaused;
    sFastForward = false;
    sSlow = false;
    sStepRequested = false;
    sSlowAccum = 0;
    if (sTimePaused) { sRewinding = false; sRewindHeld = false; }
    emu_time_popup(sTimePaused ? DLANG(TIME, PAUSED) : DLANG(TIME, RESUMED));
}

void emu_time_toggle_fast_forward(void) {
    if (!emu_time_check_allowed()) { return; }
    sFastForward = !sFastForward;
    if (sFastForward) {
        sSlow = false;
        sTimePaused = false;
        sRewinding = false;
        sRewindHeld = false;
    }
    if (sFastForward) {
        char message[64];
        snprintf(message, sizeof(message), DLANG(TIME, FAST_FORWARD_FORMAT),
                 (int)emu_time_clamped_speed(configEmuFastForwardSpeed, 4));
        emu_time_popup(message);
    } else {
        emu_time_popup(DLANG(TIME, SPEED_NORMAL));
    }
}

void emu_time_toggle_slow(void) {
    if (!emu_time_check_allowed()) { return; }
    sSlow = !sSlow;
    if (sSlow) {
        sFastForward = false;
        sTimePaused = false;
        sRewinding = false;
        sRewindHeld = false;
    }
    if (sSlow) {
        char message[64];
        snprintf(message, sizeof(message), DLANG(TIME, SLOW_FORMAT),
                 (int)emu_time_clamped_speed(configEmuSlowSpeed, 2));
        emu_time_popup(message);
    } else {
        emu_time_popup(DLANG(TIME, SPEED_NORMAL));
    }
}

void emu_time_request_step(void) {
    if (!emu_time_check_allowed()) { return; }
    sTimePaused = true;
    sFastForward = false;
    sSlow = false;
    sRewinding = false;
    sStepRequested = true;
}

void emu_time_set_rewind_hold(bool held) {
    sRewindHeld = held;
    if (held) {
        if (!emu_time_check_no_blinx_recording()) { sRewindHeld = false; return; }
        if (!emu_time_check_allowed()) { sRewindHeld = false; return; }
        if (emu_time_rewind_available() == 0) {
            emu_time_popup(DLANG(TIME, REWIND_EMPTY));
            sRewindHeld = false;
            return;
        }
        sRewinding = true;
        sTimePaused = false;
        sFastForward = false;
        sSlow = false;
    } else if (sRewinding) {
        sRewinding = false;
    }
}

void emu_time_toggle_rewind(void) {
    if (sRewinding || sRewindHeld) {
        sRewinding = false;
        sRewindHeld = false;
        return;
    }
    emu_time_set_rewind_hold(true);
}

bool emu_time_is_rewinding(void) { return sRewinding; }

void emu_time_blinx_rewind_complete(void) {
    // The exact start-state restore invalidates every forward entry in the old
    // ring. Start a fresh history at the restored state instead of allowing a
    // later manual rewind to return to the take that was just undone.
    sTimePaused = false;
    sFastForward = false;
    sSlow = false;
    sRewinding = false;
    sRewindHeld = false;
    sStepRequested = false;
    sSlowAccum = 0;
    emu_time_clear_rewind();
}

s32 emu_time_slot(void) { return sSlot; }

void emu_time_set_slot(s32 slot) {
    if (slot < 0) { slot = 0; }
    if (slot >= EMU_STATE_SLOT_COUNT) { slot = EMU_STATE_SLOT_COUNT - 1; }
    sSlot = slot;
}

void emu_time_savestate(void) {
    if (!emu_time_check_allowed()) { return; }
    if (!emu_time_check_no_blinx_recording()) { return; }
    enum EmuStateResult result = emu_state_save_slot(sSlot);
    char message[128];
    if (result == EMU_STATE_OK) {
        snprintf(message, sizeof(message), DLANG(TIME, STATE_SAVED_FORMAT), (int)(sSlot + 1));
    } else {
        snprintf(message, sizeof(message), DLANG(TIME, STATE_FAILED_FORMAT),
                 emu_state_result_string(result));
    }
    emu_time_popup(message);
}

void emu_time_loadstate(void) {
    // Loading rewrites every Mario state, the synced object pool and the timers
    // on this client only, so the session would desync like any other time
    // control action. Both the panel button and the hotkey land here.
    if (!emu_time_check_allowed()) { return; }
    if (!emu_time_check_no_blinx_recording()) { return; }
    enum EmuStateResult result = emu_state_load_slot(sSlot);
    char message[128];
    if (result == EMU_STATE_OK) {
        snprintf(message, sizeof(message), DLANG(TIME, STATE_LOADED_FORMAT), (int)(sSlot + 1));
        emu_time_clear_rewind();
        sRewinding = false;
        sRewindHeld = false;
    } else {
        snprintf(message, sizeof(message), DLANG(TIME, STATE_FAILED_FORMAT),
                 emu_state_result_string(result));
    }
    emu_time_popup(message);
}

void emu_time_toggle_record(void) {
    if (!emu_time_check_allowed()) { return; }

    if (emu_ghost_is_blinx_recording()) {
        // The ghost module performs the automatic rewind and reports the result.
        emu_ghost_stop_recording();
        return;
    }

    // Time trial owns the direct recording API. Do not let the Record button
    // stop or replace a run that is still being timed.
    if (emu_ghost_is_recording() || emu_time_trial_is_active() || emu_dev_race_is_active()) {
        emu_time_popup(DLANG(TIME, RECORD_ACTIVE));
        return;
    }

    if (emu_ghost_start_recording()) {
        char message[128];
        u32 seconds = emu_ghost_record_total() / EMU_GHOST_FPS;
        if (seconds >= 60) {
            snprintf(message, sizeof(message), DLANG(TIME, RECORD_STARTED_MINUTES_FORMAT), (int)(seconds / 60));
        } else {
            snprintf(message, sizeof(message), DLANG(TIME, RECORD_STARTED_FORMAT), (int)seconds);
        }
        emu_time_popup(message);
    } else {
        emu_time_popup(DLANG(TIME, RECORD_FAILED));
    }
}

void emu_time_toggle_playback(void) {
    if (emu_ghost_is_blinx_recording()) {
        emu_ghost_stop_recording();
        return;
    }
    if (emu_ghost_is_recording()) {
        emu_time_popup(DLANG(TIME, RECORD_ACTIVE));
        return;
    }

    if (emu_ghost_toggle_playback()) {
        emu_time_popup(DLANG(TIME, PLAYBACK_STARTED));
    } else if (emu_ghost_has_recording()) {
        emu_time_popup(DLANG(TIME, PLAYBACK_STOPPED));
    } else {
        emu_time_popup(DLANG(TIME, PLAYBACK_FAILED));
    }
}

void emu_time_status(char *out, u32 outSize) {
    if (out == NULL || outSize == 0) { return; }

    // a running time trial owns the indicator: it is the number the player is
    // actually watching
    emu_time_trial_status(out, outSize);
    if (out[0] != '\0') { return; }

    emu_dev_race_status(out, outSize);
    if (out[0] != '\0') { return; }

    if (sRewinding) {
        snprintf(out, outSize, DLANG(TIME, STATUS_REWINDING), (int)emu_time_rewind_available());
    } else if (sTimePaused) {
        snprintf(out, outSize, "%s", DLANG(TIME, STATUS_PAUSED));
    } else if (sFastForward) {
        snprintf(out, outSize, DLANG(TIME, STATUS_FAST_FORWARD),
                 (int)emu_time_clamped_speed(configEmuFastForwardSpeed, 4));
    } else if (sSlow) {
        snprintf(out, outSize, DLANG(TIME, STATUS_SLOW),
                 (int)emu_time_clamped_speed(configEmuSlowSpeed, 2));
    } else if (emu_ghost_is_recording() || emu_ghost_is_playing()) {
        emu_ghost_status(out, outSize);
    } else {
        out[0] = '\0';
    }
}

  //////////////
 // hot keys //
//////////////

bool emu_time_on_key_down(s32 scancode) {
    for (int i = 0; i < MAX_BINDS; i++) {
        if (scancode == (int)configKeyTimeSave[i])    { emu_time_savestate(); return true; }
        if (scancode == (int)configKeyTimeLoad[i])    { emu_time_loadstate(); return true; }
        if (scancode == (int)configKeyTimeFF[i])      { emu_time_toggle_fast_forward(); return true; }
        if (scancode == (int)configKeyTimeSlow[i])    { emu_time_toggle_slow(); return true; }
        if (scancode == (int)configKeyTimePause[i])   { emu_time_toggle_pause(); return true; }
        if (scancode == (int)configKeyTimeStep[i])    { emu_time_request_step(); return true; }
        if (scancode == (int)configKeyTimeRecord[i])  { emu_time_toggle_record(); return true; }
        if (scancode == (int)configKeyTimePlay[i])    { emu_time_toggle_playback(); return true; }
        if (scancode == (int)configKeyTimeRewind[i])  { emu_time_set_rewind_hold(true); return true; }
        if (scancode == (int)configKeyTimeTrial[i])   { emu_time_trial_toggle(); return true; }
        if (scancode == (int)configKeyTimeRace[i])    { emu_dev_race_toggle(); return true; }
    }
    return false;
}

bool emu_time_on_key_up(s32 scancode) {
    for (int i = 0; i < MAX_BINDS; i++) {
        if (scancode == (int)configKeyTimeRewind[i]) {
            if (sRewindHeld) { emu_time_set_rewind_hold(false); }
            return true;
        }
    }
    return false;
}
