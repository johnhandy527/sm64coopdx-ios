#include <stdio.h>

#include "types.h"
#include "game/area.h"
#include "game/game_init.h"
#include "game/level_update.h"

#include "pc/djui/djui.h"
#include "pc/emulator/emu_dev_ghosts.h"
#include "pc/emulator/emu_dev_race.h"
#include "pc/emulator/emu_ghost.h"
#include "pc/emulator/emu_time.h"
#include "pc/emulator/emu_timetrial.h"

static bool sActive = false;
static s16 sRaceLevel = -1;
static s16 sRaceArea = -1;

static void race_popup(const char *message) {
    djui_popup_create(message, 1);
}

bool emu_dev_race_is_active(void) {
    return sActive;
}

bool emu_dev_race_start(void) {
    if (sActive) { return true; }

    if (!emu_time_is_allowed()) {
        race_popup(DLANG(TIME, MULTIPLAYER_BLOCKED));
        return false;
    }
    if (emu_time_trial_is_active()) {
        race_popup(DLANG(TIME, RACE_TIME_TRIAL_ACTIVE));
        return false;
    }
    if (gCurrentArea == NULL || gMarioStates[0].marioObj == NULL) {
        race_popup(DLANG(TIME, RACE_NO_LEVEL));
        return false;
    }
    if (emu_ghost_is_blinx_recording()) {
        race_popup(DLANG(TIME, RECORD_ACTIVE));
        return false;
    }

    // Time trial and a casual race share the developer-ghost slot. Forget any
    // previous time-trial result or cancelled-run ownership before loading the
    // race track; otherwise its area cleanup could clear this new race.
    emu_time_trial_clear();

    if (!emu_dev_ghost_load(gCurrLevelNum, gCurrAreaIndex)) {
        race_popup(DLANG(TIME, RACE_NO_GHOST));
        return false;
    }

    sRaceLevel = gCurrLevelNum;
    sRaceArea = gCurrAreaIndex;
    sActive = true;
    emu_dev_ghost_play();
    race_popup(DLANG(TIME, RACE_STARTED));
    return true;
}

void emu_dev_race_stop(void) {
    if (!sActive) { return; }

    // Keep the loaded track: the time-trial panel can still inspect it, and
    // starting the next race reloads the best available source anyway.
    emu_dev_ghost_hide();
    sActive = false;
    sRaceLevel = -1;
    sRaceArea = -1;
}

bool emu_dev_race_toggle(void) {
    if (sActive) {
        emu_dev_race_stop();
        race_popup(DLANG(TIME, RACE_STOPPED));
        return false;
    }
    return emu_dev_race_start();
}

void emu_dev_race_tick(void) {
    if (!sActive) { return; }

    // A ghost track is only meaningful in the geometry it was recorded in.
    if (gCurrentArea == NULL || gMarioStates[0].marioObj == NULL
            || gCurrLevelNum != sRaceLevel || gCurrAreaIndex != sRaceArea) {
        emu_dev_ghost_clear();
        sActive = false;
        sRaceLevel = -1;
        sRaceArea = -1;
        return;
    }

    // Time trial and a casual race share the one developer-ghost instance.
    // Starting time trial normally stops the race itself; this is a safeguard
    // for any other caller that starts it directly.
    if (emu_time_trial_is_active()) {
        emu_dev_race_stop();
        return;
    }

    if (!emu_dev_ghost_available()) {
        sActive = false;
        sRaceLevel = -1;
        sRaceArea = -1;
        return;
    }

    // Saving a developer ghost reloads the track and leaves playback stopped.
    // Keep an active race alive across that operation.
    if (!emu_dev_ghost_is_playing()) {
        emu_dev_ghost_play();
    }
}

void emu_dev_race_status(char *out, u32 outSize) {
    if (out == NULL || outSize == 0) { return; }
    out[0] = '\0';

    if (!sActive || !emu_dev_ghost_is_playing()) { return; }
    snprintf(out, outSize, DLANG(TIME, RACE_STATUS_FORMAT),
             (int)emu_dev_ghost_play_frame(), (int)emu_dev_ghost_frame_count());
}
