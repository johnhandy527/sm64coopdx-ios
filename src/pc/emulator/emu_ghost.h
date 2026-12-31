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

#define EMU_GHOST_FPS 30

struct EmuGhostFrame {
    Vec3f pos;
    Vec3s angle;
    Vec3f scale;
    struct AnimInfo animInfo;
    struct MarioBodyState body;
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

bool emu_ghost_start_recording(void);
bool emu_ghost_start_recording_limit(u32 maxFrames);
void emu_ghost_stop_recording(void);
// Ends a recording and keeps it, without starting playback.
void emu_ghost_stop_recording_no_play(void);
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

// Render hooks, called from the Mario geo callbacks.
struct MarioBodyState *emu_ghost_body_state_for(struct Object *obj);
struct MarioState *emu_ghost_mario_state_for(struct Object *obj);

// Palette for a ghost being rendered. The developer ghost has its own red
// palette; NULL means that the normal player palette should be used. This is
// object-scoped so neither the live player nor the local ghost is recolored.
const struct PlayerPalette *emu_ghost_player_palette_for(struct Object *obj);

// One line status for the HUD, empty when idle.
void emu_ghost_status(char *out, u32 outSize);

#endif // EMU_GHOST_H
