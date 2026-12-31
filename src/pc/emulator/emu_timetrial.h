#ifndef EMU_TIMETRIAL_H
#define EMU_TIMETRIAL_H

#include <PR/ultratypes.h>
#include <stdbool.h>

// Time trial mode with developer ghosts.
//
// "Start Time Trial" is a solo run (timer and best time). "Race Dev Ghost" runs
// the same trial against the course's developer ghost, drawn in red.
//
// Start a run, and the game arms a timer: it starts on your first input, records
// you while you play, races the developer ghost for the course, and stops the
// clock when you collect a star. Your time is compared with the best time stored
// for that level and area, and with the developer ghost's time.
//
// The ghost you record is the local ghost, so it is also playable afterwards
// with the ordinary Ghost On / Off control, and "Save Dev Ghost" writes it out as
// the developer ghost for the course.

enum EmuTimeTrialState {
    EMU_TT_IDLE = 0,
    EMU_TT_ARMED,    // waiting for the first input
    EMU_TT_RUNNING,
    EMU_TT_FINISHED,
};

void emu_time_trial_toggle(void);
bool emu_time_trial_start(void);          // solo run, no dev ghost
bool emu_time_trial_race_dev_ghost(void); // run against the course's dev ghost
void emu_time_trial_cancel(void);
bool emu_time_trial_is_active(void);
enum EmuTimeTrialState emu_time_trial_state(void);

// Call once per game iteration.
void emu_time_trial_tick(void);

// Call when the local player collects a star. Counts only while a run is going.
void emu_time_trial_note_star_collected(void);

u32  emu_time_trial_run_frames(void);
s32  emu_time_trial_delta_frames(void);   // negative = ahead of the dev ghost
bool emu_time_trial_has_dev_ghost(void);
u32  emu_time_trial_dev_total_frames(void);
u32  emu_time_trial_best_frames(void);

// Writes the recording from the last run as this course's developer ghost.
bool emu_time_trial_save_dev_ghost(void);

// "1:23.45" from a frame count at 30 fps.
void emu_time_trial_format(char *out, u32 outSize, u32 frames);

// One line for the HUD, empty when idle.
void emu_time_trial_status(char *out, u32 outSize);

// Forgets the run and the developer ghost. Called on level and area changes.
void emu_time_trial_clear(void);

#endif // EMU_TIMETRIAL_H
