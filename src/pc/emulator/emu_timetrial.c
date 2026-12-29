#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "game/game_init.h"
#include "game/level_update.h"
#include "game/mario.h"
#include "game/area.h"

#include "pc/configfile.h"
#include "pc/djui/djui.h"
#include "pc/fs/fs.h"
#include "pc/emulator/emu_ghost.h"
#include "pc/emulator/emu_dev_ghosts.h"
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
static struct EmuTimeTrialBest sBest[TT_BEST_MAX_ENTRIES];
static u32 sBestCount = 0;

static void tt_popup(const char *message) {
    djui_popup_create(message, 1);
}

  //////////////////
 // best times   //
//////////////////

static void tt_best_dir(char *out, u32 outSize) {
    snprintf(out, outSize, "%stimetrial", fs_get_write_path(""));
}

static void tt_best_path(char *out, u32 outSize) {
    char dir[SYS_MAX_PATH];
    tt_best_dir(dir, sizeof(dir));
    snprintf(out, outSize, "%s/best.txt", dir);
}

static void tt_best_load(void) {
    if (sBestLoaded) { return; }
    sBestLoaded = true;
    sBestCount = 0;

    char path[SYS_MAX_PATH];
    tt_best_path(path, sizeof(path));

    FILE *f = fopen(path, "r");
    if (f == NULL) { return; }

    char line[128];
    while (fgets(line, sizeof(line), f) != NULL && sBestCount < TT_BEST_MAX_ENTRIES) {
        int level = 0, area = 0;
        unsigned int frames = 0;
        if (sscanf(line, "%d %d %u", &level, &area, &frames) != 3) { continue; }
        if (frames == 0) { continue; }
        sBest[sBestCount].levelNum = (s16)level;
        sBest[sBestCount].areaIndex = (s16)area;
        sBest[sBestCount].frames = frames;
        sBestCount++;
    }
    fclose(f);
}

static void tt_best_save(void) {
    char dir[SYS_MAX_PATH];
    tt_best_dir(dir, sizeof(dir));
    fs_sys_mkdir(dir);

    char path[SYS_MAX_PATH];
    tt_best_path(path, sizeof(path));

    FILE *f = fopen(path, "w");
    if (f == NULL) { return; }
    for (u32 i = 0; i < sBestCount; i++) {
        fprintf(f, "%d %d %u\n", (int)sBest[i].levelNum, (int)sBest[i].areaIndex, (unsigned int)sBest[i].frames);
    }
    fclose(f);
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
        tt_best_save();
        return true;
    }

    if (sBestCount >= TT_BEST_MAX_ENTRIES) { return false; }
    sBest[sBestCount].levelNum = levelNum;
    sBest[sBestCount].areaIndex = areaIndex;
    sBest[sBestCount].frames = frames;
    sBestCount++;
    tt_best_save();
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

    // the recorded run becomes the local ghost, so it can be raced right away
    emu_ghost_stop_recording();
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
