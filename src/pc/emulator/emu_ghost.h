#ifndef EMU_GHOST_H
#define EMU_GHOST_H

#include <PR/ultratypes.h>
#include <stdbool.h>

#include "types.h"
#include "game/player_palette.h"

// Ghost recording and playback.
//
// A frame stores everything the renderer needs to rebuild Mario's pose: the
// transform of his object node, the animation info of that node, and his body
// state (cap / eyes / hands / wings / shading). Playback drives a normal object
// whose shared geo child is Mario's, so it is drawn by the regular object
// renderer; the geo callbacks are redirected to the ghost's own body state by
// emu_ghost_body_state_for() / emu_ghost_mario_state_for().
//
// There are two independent ghosts:
//   - the local ghost, which is the thing Record Ghost records, and
//   - the developer ghost, which time trial or a casual race loads from a file
//     (or from the ghosts baked into the binary by tools/ghost_pack.py)
// Both can be visible at once, which is what a race against a dev ghost is.
//
// Record Ghost (emu_ghost_start_recording) is the Blinx-style take: it saves an
// exact start state, records with temporary invulnerability, restores that
// state, and plays the take as a green gameplay clone. Enemies can target it,
// and it participates in object collisions and interactions. The limited-frame
// API below is deliberately separate: time trial uses it without a rewind, a
// colour change, or gameplay interactions.

#define EMU_GHOST_FPS 30

// Object-local attribution for network events. The flag is not a player slot:
// a clone always uses the real local client's network identity for transport.
#define EMU_GHOST_OBJ_CLONE_FLAG       (1 << 4)
// The Blinx clone uses a free local player slot so existing object behaviors
// can resolve it through gMarioStates/gMarioObjects. It is never given a
// NetworkPlayer. The slot is selected when playback starts and may differ from
// slot 1 when another network player occupies it.
s32 emu_ghost_gameplay_player_index(void);

struct EmuGhostFrame {
    Vec3f pos;
    Vec3s angle;
    Vec3f scale;
    struct AnimInfo animInfo;
    struct MarioBodyState body;
    // Interaction-only motion metadata. These fields are captured for the
    // in-memory Record Ghost take so attack/hazard handlers see the same
    // vertical and forward speed as the recorded player. The compact .ghost
    // file format remains a visual-only track and does not serialize them.
    Vec3f vel;
    f32 forwardVel;
    u32 action;
    u32 flags;
    u32 cap;
    s16 capTimer;
    s16 invincTimer;
};

// A loaded ghost: frames plus the place it belongs to and the length of the run
// it came from (which can be longer than the stored frames if the track was
// downsampled).
struct EmuGhostTrack {
    struct EmuGhostFrame *frames;
    u32 count;
    u32 totalFrames;
    s16 levelNum;
    s16 areaIndex;
    u32 checksum;
};

  /////////////////
 // local ghost //
/////////////////

// Blinx-style Record Ghost. The configured Ghost Length is the frame limit.
bool emu_ghost_start_recording(void);
// Direct recording used by time trial. This never performs the Blinx rewind.
bool emu_ghost_start_recording_limit(u32 maxFrames);
void emu_ghost_stop_recording(void);
// Ends a recording and keeps it, without starting playback.
void emu_ghost_stop_recording_no_play(void);
bool emu_ghost_toggle_recording(void);
bool emu_ghost_is_recording(void);
bool emu_ghost_is_blinx_recording(void);
u32  emu_ghost_record_frame(void);
u32  emu_ghost_record_total(void);

// Applies the temporary Blinx-recording invulnerability before the world update.
// Direct/time-trial recording does nothing here.
void emu_ghost_before_tick(void);

bool emu_ghost_toggle_playback(void);
void emu_ghost_play(void);
void emu_ghost_hide(void);
bool emu_ghost_is_playing(void);
u32  emu_ghost_play_frame(void);
u32  emu_ghost_frame_count(void);
bool emu_ghost_has_recording(void);

// Read only view of the current recording, used to write a developer ghost file
// without disturbing playback.
const struct EmuGhostFrame *emu_ghost_peek_frames(u32 *outCount);

// Drops the recording (and removes the ghost from the level).
void emu_ghost_clear(void);

  /////////////////////
 // developer ghost //
/////////////////////

// Takes ownership of frames. The level/area decide where it is allowed to show.
bool emu_ghost_set_dev_track(struct EmuGhostFrame *frames, u32 count, u32 totalFrames, s16 levelNum, s16 areaIndex);
bool emu_dev_ghost_load_builtin(s16 levelNum, s16 areaIndex);
void emu_dev_ghost_clear(void);
void emu_dev_ghost_play(void);
void emu_dev_ghost_hide(void);
bool emu_dev_ghost_is_playing(void);
bool emu_dev_ghost_available(void);
u32  emu_dev_ghost_frame_count(void);
u32  emu_dev_ghost_total_frames(void);
u32  emu_dev_ghost_play_frame(void);

// Frame index of the dev ghost that is closest to a position, searching around a
// hint index. Used for the live "ahead / behind" pace delta.
u32 emu_dev_ghost_frame_near(const f32 *pos, u32 hint);

  //////////////
 // playback //
//////////////

// Advance recording / ghost playback. Call once per game iteration.
void emu_ghost_tick(void);

// The green Blinx clone is a gameplay player. Other ghosts remain visual-only.
bool emu_ghost_has_gameplay_clone(void);
struct Object *emu_ghost_gameplay_object(void);
struct MarioState *emu_ghost_gameplay_state(void);
bool emu_ghost_is_gameplay_object(struct Object *obj);
bool emu_ghost_is_gameplay_state(struct MarioState *m);
// Ownership is true even before the first playback frame or after teardown.
// Use this for initialization and cleanup guards, not for active targeting.
bool emu_ghost_state_is_clone(struct MarioState *m);
void emu_ghost_process_interactions(void);
// Scoped while a gameplay-clone interaction handler runs. This identifies the
// local cooperative actor for action hooks; it is not a network identity.
void emu_ghost_begin_interaction(void);
void emu_ghost_end_interaction(void);
bool emu_ghost_interaction_is_active(void);
// Mark the actor which caused an object transition. This is object metadata,
// not a NetworkPlayer identity and not a save-state slot.
void emu_ghost_set_object_clone_marked(struct Object *obj, bool marked);
bool emu_ghost_object_is_clone_marked(struct Object *obj);
// Legacy private-contact helpers are retained for mods and for the recovery
// heart's non-interaction collision path. Shared pickups use object status.
bool emu_ghost_pickup_consumed(struct Object *obj);
void emu_ghost_mark_pickup_consumed(struct Object *obj);
s32 emu_ghost_heart_spin_update(struct Object *heart, struct MarioState *mario,
                                bool collided, s32 angleVel);
// Playback position is stored in the save-state payload's reserved fields.
// These calls transfer that metadata across the state serializer without
// changing the state format or serializing ghost-owned pointers.
void emu_ghost_get_playback_state(bool *playing, bool *green, u32 *nextFrame);
void emu_ghost_restore_playback_state(bool playing, bool green, u32 nextFrame);
// Called after a state/rollback restore has committed the player and object
// arrays. Rebinds the clone without treating restored real players as ghosts.
void emu_ghost_on_state_restored(void);
bool emu_ghost_on_object_unloaded(struct Object *obj);

// Render hooks, called from the Mario geo callbacks.
struct MarioBodyState *emu_ghost_body_state_for(struct Object *obj);
struct MarioState *emu_ghost_mario_state_for(struct Object *obj);

// Palette for a ghost being rendered. A Blinx clone is green and the developer
// ghost is gold; NULL means that the normal player palette should be used. This
// is object-scoped so the live player and the other ghost are not recolored.
const struct PlayerPalette *emu_ghost_player_palette_for(struct Object *obj);

// One line status for the HUD, empty when idle.
void emu_ghost_status(char *out, u32 outSize);

#endif // EMU_GHOST_H
