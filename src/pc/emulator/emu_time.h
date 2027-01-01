#ifndef EMU_TIME_H
#define EMU_TIME_H

#include <PR/ultratypes.h>
#include <stdbool.h>

// Time control: pause, frame advance, fast forward, slow motion and rewind.
//
// pc_main.c asks emu_time_begin_frame() how many game iterations to run for the
// current rendered tick. Returning 0 freezes the world while input, the DJUI and
// rendering keep running, which is what makes pause/rewind/step possible without
// touching the level code.

void emu_time_init(void);
void emu_time_shutdown(void);

u32  emu_time_begin_frame(void);
void emu_time_end_frame(void);

bool emu_time_is_frozen(void);
bool emu_time_is_allowed(void);
bool emu_time_should_mute_audio(void);

void emu_time_toggle_pause(void);
void emu_time_toggle_fast_forward(void);
void emu_time_toggle_slow(void);
void emu_time_request_step(void);

void emu_time_set_rewind_hold(bool held);
void emu_time_toggle_rewind(void);
void emu_time_clear_rewind(void);
bool emu_time_is_rewinding(void);
u32  emu_time_rewind_available(void);
u32  emu_time_rewind_seconds(void);

void emu_time_savestate(void);
void emu_time_loadstate(void);
void emu_time_toggle_record(void);
void emu_time_toggle_playback(void);

// Called after a Blinx take has restored its exact start state. Clears stale
// rewind history and returns the normal simulation controls to their default.
void emu_time_blinx_rewind_complete(void);

bool emu_time_is_fast_forwarding(void);
bool emu_time_is_slowing(void);
bool emu_time_is_time_paused(void);

s32  emu_time_slot(void);
void emu_time_set_slot(s32 slot);

// one line human readable status, used by the HUD indicator and the menu
void emu_time_status(char *out, u32 outSize);

// hotkeys, dispatched from djui_interactable (keyboard, gamepad and touch)
bool emu_time_on_key_down(s32 scancode);
bool emu_time_on_key_up(s32 scancode);

#endif // EMU_TIME_H
