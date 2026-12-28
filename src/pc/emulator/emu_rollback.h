#ifndef EMU_ROLLBACK_H
#define EMU_ROLLBACK_H

#include <PR/ultratypes.h>
#include <stdbool.h>

// Rollback netcode.
//
// coopdx netplay does not exchange inputs, it exchanges authoritative player
// state: every peer simulates its own Mario and streams position, action and
// animation about 30 times a second. Everyone else renders that stream, so a
// remote player is on screen wherever their last packet put them, which is
// half a round trip in the past. Interactions (stomps, coin pickups, enemy
// collisions) therefore resolve against a stale position, and the correction
// only arrives after the fact.
//
// Rollback here fixes that the same way rollback netcode fixes it anywhere
// else, just with the roles swapped: instead of predicting remote *inputs*, we
// keep a ring of local world states and local inputs, and when a remote state
// packet finally lands we rewind to the frame it belongs to, apply it, and
// re-simulate the frames in between. The result is that the world resolves the
// interaction where the remote player actually was, and the local player never
// sees a stomp or a pickup "miss" because the other player's packet was late.
//
// Constraints, because this reuses the save state machinery:
//   - the state blob must describe the whole world, which it does (object pool,
//     Mario states, camera, RNG), so a rewind is a verbatim restore
//   - re-simulation runs the normal play mode update, with audio muted and the
//     frame budget bounded by emu_rollback_get_depth()
//   - it needs a state to be capturable every frame, which the time control
//     save states already guarantee
//
// Not rolled back, same as rewind: the audio sequencer and heap allocations
// made during the rolled back frames (they are never freed, see emu_state.h).

// Depth is how many frames we are willing to rewind. Eight frames covers a
// round trip of roughly 250 ms at 30 fps, which is already past the point where
// the remote player would rather be teleporting than rubber banding.
#define EMU_ROLLBACK_MAX_FRAMES 8

// True when rollback is configured on and a state can be captured right now.
bool emu_rollback_enabled(void);

// Configured depth, clamped to [1, EMU_ROLLBACK_MAX_FRAMES].
u32 emu_rollback_get_depth(void);

// Call once per game iteration, after read_controller_inputs() and before the
// world update. Performs a pending rewind + re-simulation, then restores the
// live pad so the frame that is about to run keeps its input.
void emu_rollback_frame_begin(void);

// Call once per game iteration, after the world update. Stores the world state
// and the pad for this frame.
void emu_rollback_frame_end(void);

// Called by the network layer when an authoritative remote player state has
// been applied to gMarioStates[playerIndex].
void emu_rollback_note_remote_state(u8 playerIndex);

// True while frames are being re-simulated. Audio is muted and this must not
// be treated as a normal frame by anything counting frames.
bool emu_rollback_is_simulating(void);

// Drops every stored frame and forgets pending corrections. Called on level and
// area changes, and when rollback is turned off.
void emu_rollback_clear(void);

// "RB 4/8 f  12 rb  3.1 ms" style one line summary, empty when disabled.
void emu_rollback_status(char *out, u32 outSize);

// Counters, for the panel and for debugging.
u32 emu_rollback_correction_count(void);
u32 emu_rollback_resimulated_frames(void);
u32 emu_rollback_deepest_rollback(void);
u32 emu_rollback_last_cost_us(void);

#endif // EMU_ROLLBACK_H
