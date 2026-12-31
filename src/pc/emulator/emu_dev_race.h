#ifndef EMU_DEV_RACE_H
#define EMU_DEV_RACE_H

#include <PR/ultratypes.h>
#include <stdbool.h>

// Casual race against the developer ghost for the current course.
//
// This is deliberately separate from time trial: starting a race loads and
// plays the ghost immediately, without arming a timer, recording the player,
// submitting a best time, or finishing on a star. The ghost loops until the
// race is stopped or the course changes.

bool emu_dev_race_toggle(void);
bool emu_dev_race_start(void);
// Hide the race ghost without changing any time-trial state. Used when the two
// modes need to take over the single developer-ghost slot.
void emu_dev_race_stop(void);
bool emu_dev_race_is_active(void);

// Call once per game iteration, after emu_ghost_tick().
void emu_dev_race_tick(void);

// Playback position for the HUD, empty when no race is active.
void emu_dev_race_status(char *out, u32 outSize);

#endif // EMU_DEV_RACE_H
