#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "game/game_init.h"
#include "game/level_update.h"
#include "game/mario.h"
#include "game/area.h"
#include "sm64.h"

#include "pc/configfile.h"
#include "pc/djui/djui.h"
#include "pc/fs/fs.h"
#include "pc/emulator/emu_ghost.h"
#include "pc/emulator/emu_dev_ghosts.h"
#include "pc/emulator/emu_dev_race.h"
#include "pc/emulator/emu_time.h"
#include "pc/emulator/emu_timetrial.h"

#define TT_BEST_MAX_ENTRIES 64
#define TT_MAX_RUN_FRAMES   (EMU_GHOST_FPS * 60 * 10)

struct EmuTimeTrialBest {
    s16 levelNum;
    s16 areaIndex;
    u32 frames;
};

static enum EmuTimeTrialState sState = EMU_TT_IDLE;
static u32 sRunFrames = 0;
static s32 sDeltaFrames = 0;
static u32 sDeltaHint = 0;
static bool sStarCollected = false;
static s16 sRunLevel = -1;
static s16 sRunArea = -1;
static s16 sDevLevel = -1;
static s16 sDevArea = -1;
static u32 sFinishedAt = 0;

static bool sBestLoaded = false;
static bool sBestDirty = false;
static struct EmuTimeTrialBest sBest[TT_BEST_MAX_ENTRIES];
static u32 sBestCount = 0;

static void tt_popup(const char *message) {
    djui_popup_create(message, 1);
}

  //////////////////
 // best times   //
//////////////////

// Paths live in static buffers: these run inside the game frame, and three
// 4 KB path arrays on the stack per call is more than this code needs.
static char sBestDirPath[SYS_MAX_PATH];
static char sBestFilePath[SYS_MAX_PATH];
static char sBestTmpPath[SYS_MAX_PATH];

static bool tt_best_paths(void) {
    const char *root = fs_get_write_path("");
    if (root == NULL || root[0] == '\0') { return false; }
    if (snprintf(sBestDirPath, sizeof(sBestDirPath), "%stimetrial", root) >= (int)sizeof(sBestDirPath)) { return false; }
    if (snprintf(sBestFilePath, sizeof(sBestFilePath), "%s/best.txt", sBestDirPath) >= (int)sizeof(sBestFilePath)) { return false; }
    if (snprintf(sBestTmpPath, sizeof(sBestTmpPath), "%s/best.txt.tmp", sBestDirPath) >= (int)sizeof(sBestTmpPath)) { return false; }
    return true;
}

static void tt_best_load(void) {
    if (sBestLoaded) { return; }
    sBestLoaded = true;
    sBestCount = 0;

    if (!tt_best_paths()) { return; }

    FILE *f = fopen(sBestFilePath, "r");
    if (f == NULL) { return; }

    char line[128];
    while (fgets(line, sizeof(line), f) != NULL && sBestCount < TT_BEST_MAX_ENTRIES) {
        int level = 0, area = 0;
        unsigned int frames = 0;
        if (sscanf(line, "%d %d %u", &level, &area, &frames) != 3) { continue; }
        if (frames == 0 || frames > TT_MAX_RUN_FRAMES) { continue; }
        sBest[sBestCount].levelNum = (s16)level;
        sBest[sBestCount].areaIndex = (s16)area;
        sBest[sBestCount].frames = frames;
        sBestCount++;
    }
    fclose(f);
}

#ifdef _WIN32
// Declared here rather than pulling <windows.h> into game code.
__declspec(dllimport) int __stdcall MoveFileExA(const char *from, const char *to, unsigned long flags);
#define TT_MOVEFILE_REPLACE_EXISTING 0x1
#define TT_MOVEFILE_WRITE_THROUGH    0x8
#endif

// Replaces best.txt with the finished temp file. POSIX rename() does this
// atomically; the Windows CRT rename() refuses when the target exists, so
// Windows uses MoveFileEx, which replaces without deleting the good copy first.
static bool tt_best_replace(void) {
#ifdef _WIN32
    return MoveFileExA(sBestTmpPath, sBestFilePath,
                       TT_MOVEFILE_REPLACE_EXISTING | TT_MOVEFILE_WRITE_THROUGH) != 0;
#else
    return rename(sBestTmpPath, sBestFilePath) == 0;
#endif
}

// Writes best.txt. Never called from the star frame itself: a finish only
// marks the table dirty, and tt_best_flush() writes it once the star dance
// is over. The file is written to a temp name and replaces the old one only
// after every line was written, so an interrupted or failed write cannot
// leave a half file that breaks the next load. Returns true once best.txt
// holds the table; the dirty flag is cleared only then, so a failed save is
// retried.
static bool tt_best_save(void) {
    if (!tt_best_paths()) { return false; }
    if (!fs_sys_dir_exists(sBestDirPath)) { fs_sys_mkdir(sBestDirPath); }

    FILE *f = fopen(sBestTmpPath, "w");
    if (f == NULL) { return false; }
    bool ok = true;
    u32 count = (sBestCount > TT_BEST_MAX_ENTRIES) ? TT_BEST_MAX_ENTRIES : sBestCount;
    for (u32 i = 0; i < count && ok; i++) {
        if (fprintf(f, "%d %d %u\n", (int)sBest[i].levelNum, (int)sBest[i].areaIndex,
                    (unsigned int)sBest[i].frames) < 0) { ok = false; }
    }
    if (ok && (fflush(f) != 0 || ferror(f))) { ok = false; }
    if (fclose(f) != 0) { ok = false; }
    if (!ok || !tt_best_replace()) { remove(sBestTmpPath); return false; }

    sBestDirty = false;
    return true;
}

// A failed save waits this long before the next try, so a full disk or a
// read-only folder does not turn into a file write on every game tick.
#define TT_SAVE_RETRY_FRAMES 300
static u32 sBestRetryAt = 0;
static bool sBestRetryPending = false;

static void tt_best_flush(void) {
    if (!sBestDirty) { return; }
    if (sBestRetryPending && (s32)(gGlobalTimer - sBestRetryAt) < 0) { return; }
    if (tt_best_save()) {
        sBestRetryPending = false;
    } else {
        sBestRetryPending = true;
        sBestRetryAt = gGlobalTimer + TT_SAVE_RETRY_FRAMES;
    }
}

void emu_time_trial_flush_now(void) {
    if (sBestDirty) {
        sBestRetryPending = false;
        tt_best_flush();
    }
}

static struct EmuTimeTrialBest *tt_best_for(s16 levelNum, s16 areaIndex) {
    tt_best_load();
    for (u32 i = 0; i < sBestCount; i++) {
        if (sBest[i].levelNum == levelNum && sBest[i].areaIndex == areaIndex) { return &sBest[i]; }
    }
    return NULL;
}

u32 emu_time_trial_best_frames(void) {
    struct EmuTimeTrialBest *best = tt_best_for(gCurrLevelNum, gCurrAreaIndex);
    return (best != NULL) ? best->frames : 0;
}

static bool tt_best_submit(s16 levelNum, s16 areaIndex, u32 frames) {
    struct EmuTimeTrialBest *best = tt_best_for(levelNum, areaIndex);
    if (best != NULL) {
        if (frames >= best->frames) { return false; }
        best->frames = frames;
        sBestDirty = true;
        return true;
    }

    if (sBestCount >= TT_BEST_MAX_ENTRIES) { return false; }
    sBest[sBestCount].levelNum = levelNum;
    sBest[sBestCount].areaIndex = areaIndex;
    sBest[sBestCount].frames = frames;
    sBestCount++;
    sBestDirty = true;
    return true;
}

  ////////////////////
 // time formatting //
////////////////////

void emu_time_trial_format(char *out, u32 outSize, u32 frames) {
    u32 totalSeconds = frames / EMU_GHOST_FPS;
    u32 minutes = totalSeconds / 60;
    u32 seconds = totalSeconds % 60;
    u32 hundredths = ((frames % EMU_GHOST_FPS) * 100) / EMU_GHOST_FPS;
    snprintf(out, outSize, "%u:%02u.%02u", (unsigned)minutes, (unsigned)seconds, (unsigned)hundredths);
}

  ///////////////////
 // run lifecycle //
///////////////////

enum EmuTimeTrialState emu_time_trial_state(void) {
    return sState;
}

bool emu_time_trial_is_active(void) {
    return sState == EMU_TT_ARMED || sState == EMU_TT_RUNNING;
}

u32 emu_time_trial_run_frames(void) { return sRunFrames; }
s32 emu_time_trial_delta_frames(void) { return sDeltaFrames; }
bool emu_time_trial_has_dev_ghost(void) { return emu_dev_ghost_available(); }
u32 emu_time_trial_dev_total_frames(void) { return emu_dev_ghost_total_frames(); }

void emu_time_trial_clear(void) {
    tt_best_flush();
    sState = EMU_TT_IDLE;
    sRunFrames = 0;
    sDeltaFrames = 0;
    sDeltaHint = 0;
    sRunLevel = -1;
    sRunArea = -1;
    sDevLevel = -1;
    sDevArea = -1;
    sFinishedAt = 0;
    emu_dev_ghost_clear();
}

bool emu_time_trial_start(void) {
    if (!emu_time_is_allowed()) {
        tt_popup(DLANG(TIME, MULTIPLAYER_BLOCKED));
        return false;
    }
    if (gCurrentArea == NULL || gMarioStates[0].marioObj == NULL) {
        tt_popup(DLANG(TIME, TT_NO_LEVEL));
        return false;
    }

    // Both modes use the single developer-ghost slot. Time trial takes it over
    // without disturbing the local recording or any stored best times.
    if (emu_dev_race_is_active()) { emu_dev_race_stop(); }

    sState = EMU_TT_ARMED;
    sRunFrames = 0;
    sDeltaFrames = 0;
    sDeltaHint = 0;
    sStarCollected = false;
    sRunLevel = gCurrLevelNum;
    sRunArea = gCurrAreaIndex;

    // load the course's developer ghost, and start recording this run so it can
    // become a ghost itself
    if (emu_dev_ghost_load(sRunLevel, sRunArea)) {
        sDevLevel = sRunLevel;
        sDevArea = sRunArea;
    } else {
        sDevLevel = -1;
        sDevArea = -1;
    }
    emu_ghost_start_recording_limit(TT_MAX_RUN_FRAMES);

    tt_popup(emu_dev_ghost_available() ? DLANG(TIME, TT_STARTED_WITH_GHOST) : DLANG(TIME, TT_STARTED));
    return true;
}

void emu_time_trial_cancel(void) {
    if (sState == EMU_TT_IDLE) { return; }

    if (emu_ghost_is_recording()) {
        // do not hand a partial run to the ghost player
        emu_ghost_clear();
    }
    emu_dev_ghost_hide();
    sState = EMU_TT_IDLE;
    sRunFrames = 0;
    sDeltaFrames = 0;
    sDeltaHint = 0;
}

void emu_time_trial_toggle(void) {
    if (emu_time_trial_is_active()) {
        emu_time_trial_cancel();
        tt_popup(DLANG(TIME, TT_CANCELLED));
        return;
    }
    emu_time_trial_start();
}

static void tt_finish(void) {
    u32 frames = sRunFrames;
    bool isBest = tt_best_submit(sRunLevel, sRunArea, frames);

    // Keep the recorded run as the local ghost, but do not start drawing it
    // here: this runs on the star frame, mid star dance, and spawning a second
    // Mario-geo object then is the other thing that can take the game down.
    // Ghost On/Off (or the next run) plays it.
    emu_ghost_stop_recording_no_play();
    emu_dev_ghost_hide();

    sState = EMU_TT_FINISHED;
    sFinishedAt = gGlobalTimer;

    char timeText[16];
    char bestText[16];
    char message[192];
    emu_time_trial_format(timeText, sizeof(timeText), frames);
    emu_time_trial_format(bestText, sizeof(bestText), emu_time_trial_best_frames());

    if (isBest) {
        snprintf(message, sizeof(message), DLANG(TIME, TT_NEW_BEST_FORMAT), timeText);
    } else {
        snprintf(message, sizeof(message), DLANG(TIME, TT_FINISH_FORMAT), timeText, bestText);
    }
    tt_popup(message);
}

  /////////////
 // ticking //
/////////////

void emu_time_trial_note_star_collected(void) {
    // the star interaction runs even for a star already in the save, so this is
    // the only reliable signal that the player reached one during the run
    if (sState == EMU_TT_RUNNING) { sStarCollected = true; }
}

static bool tt_first_input(void) {
    OSContPad *pad = &gControllerPads[0];
    if (pad->button != 0) { return true; }
    if (pad->stick_x > 8 || pad->stick_x < -8) { return true; }
    if (pad->stick_y > 8 || pad->stick_y < -8) { return true; }
    return false;
}

void emu_time_trial_tick(void) {
    if (sState == EMU_TT_IDLE || sState == EMU_TT_FINISHED) {
        // write a new best once the star dance is over (or the level is gone)
        if (sBestDirty) {
            struct MarioState *m = &gMarioStates[0];
            bool dancing = (m->marioObj != NULL)
                && (m->action == ACT_STAR_DANCE_EXIT || m->action == ACT_STAR_DANCE_NO_EXIT
                    || m->action == ACT_STAR_DANCE_WATER || m->action == ACT_FALL_AFTER_STAR_GRAB);
            if (!dancing || (gGlobalTimer - sFinishedAt) > 300) { tt_best_flush(); }
        }
        // the result stays on the indicator for a few seconds, then the mode
        // goes quiet again
        if (sState == EMU_TT_FINISHED && (gGlobalTimer - sFinishedAt) > 150) {
            emu_time_trial_clear();
        } else if (emu_dev_ghost_available() && sDevLevel >= 0
                && (sDevLevel != gCurrLevelNum || sDevArea != gCurrAreaIndex)) {
            // a ghost for another course must not linger
            emu_time_trial_clear();
        }
        return;
    }

    if (gCurrentArea == NULL || gMarioStates[0].marioObj == NULL) {
        emu_time_trial_cancel();
        return;
    }

    // leaving the level or the area ends the run, and a death cancels it
    if (gCurrLevelNum != sRunLevel || gCurrAreaIndex != sRunArea) {
        if (sState == EMU_TT_RUNNING && sStarCollected) {
            tt_finish();
        } else {
            emu_time_trial_cancel();
        }
        return;
    }

    if (gMarioStates[0].health <= 0) {
        emu_time_trial_cancel();
        tt_popup(DLANG(TIME, TT_FAILED));
        return;
    }

    if (sState == EMU_TT_ARMED) {
        if (tt_first_input()) {
            sState = EMU_TT_RUNNING;
            emu_dev_ghost_play();
        }
        return;
    }

    // running
    sRunFrames++;

    if (emu_dev_ghost_available()) {
        const f32 *pos = gMarioStates[0].marioObj->header.gfx.pos;
        sDeltaHint = emu_dev_ghost_frame_near(pos, sDeltaHint);
        sDeltaFrames = (s32)sRunFrames - (s32)(sDeltaHint + 1);
    }

    if (sStarCollected) {
        tt_finish();
    }
}

  ////////////////
 // panel glue //
////////////////

bool emu_time_trial_save_dev_ghost(void) {
    s16 levelNum = (sState != EMU_TT_IDLE) ? sRunLevel : gCurrLevelNum;
    s16 areaIndex = (sState != EMU_TT_IDLE) ? sRunArea : gCurrAreaIndex;

    if (!emu_dev_ghost_save_recording(levelNum, areaIndex)) {
        tt_popup(DLANG(TIME, TT_SAVE_FAILED));
        return false;
    }
    tt_popup(DLANG(TIME, TT_SAVED));
    return true;
}

void emu_time_trial_status(char *out, u32 outSize) {
    if (out == NULL || outSize == 0) { return; }
    out[0] = '\0';

    char timeText[16];
    char deltaText[16];

    switch (sState) {
        case EMU_TT_ARMED:
            snprintf(out, outSize, "%s", DLANG(TIME, TT_READY));
            break;

        case EMU_TT_RUNNING: {
            emu_time_trial_format(timeText, sizeof(timeText), sRunFrames);
            if (emu_dev_ghost_available()) {
                s32 delta = sDeltaFrames;
                const char *sign = (delta < 0) ? "-" : "+";
                if (delta < 0) { delta = -delta; }
                emu_time_trial_format(deltaText, sizeof(deltaText), (u32)delta);
                snprintf(out, outSize, "TT %s %s%s", timeText, sign, deltaText);
            } else {
                snprintf(out, outSize, "TT %s", timeText);
            }
            break;
        }

        case EMU_TT_FINISHED:
            emu_time_trial_format(timeText, sizeof(timeText), sRunFrames);
            snprintf(out, outSize, "TT %s", timeText);
            break;

        default:
            break;
    }
}
