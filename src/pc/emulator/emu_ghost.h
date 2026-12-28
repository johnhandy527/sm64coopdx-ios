#ifndef EMU_GHOST_H
#define EMU_GHOST_H

#include <PR/ultratypes.h>
#include <stdbool.h>

// Ghost recording: records the local Mario for a few seconds and then replays
// that recording as a translucent clone standing in the level.
//
// A frame stores everything the renderer needs to rebuild Mario's pose: the
// transform of his object node, the animation info of that node, and his body
// state (cap / eyes / hands / wings / shading). Playback drives a normal object
// whose shared geo child is Mario's, so it is drawn by the regular object
// renderer; the geo callbacks are redirected to the ghost's own body state by
// emu_ghost_body_state_for() / emu_ghost_mario_state_for().

bool emu_ghost_start_recording(void);
void emu_ghost_stop_recording(void);
bool emu_ghost_toggle_recording(void);
bool emu_ghost_is_recording(void);
u32  emu_ghost_record_frame(void);
u32  emu_ghost_record_total(void);

bool emu_ghost_toggle_playback(void);
void emu_ghost_play(void);
void emu_ghost_hide(void);
bool emu_ghost_is_playing(void);
u32  emu_ghost_play_frame(void);
u32  emu_ghost_frame_count(void);
bool emu_ghost_has_recording(void);

// Advance recording / ghost playback. Call once per game iteration.
void emu_ghost_tick(void);

// Drops the recording (and removes the ghost from the level).
void emu_ghost_clear(void);

// Render hooks, called from the Mario geo callbacks.
struct MarioBodyState *emu_ghost_body_state_for(struct Object *obj);
struct MarioState *emu_ghost_mario_state_for(struct Object *obj);

// One line status for the HUD, empty when idle.
void emu_ghost_status(char *out, u32 outSize);

#endif // EMU_GHOST_H
