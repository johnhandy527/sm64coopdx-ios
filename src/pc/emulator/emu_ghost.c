#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "sm64.h"
#include "behavior_data.h"
#include "behavior_commands.h"
#include "engine/graph_node.h"
#include "engine/math_util.h"
#include "engine/surface_collision.h"
#include "game/area.h"
#include "game/game_init.h"
#include "game/level_update.h"
#include "game/mario_misc.h"
#include "game/interaction.h"
#include "game/mario.h"
#include "game/mario_actions_automatic.h"
#include "game/mario_actions_airborne.h"
#include "game/mario_actions_moving.h"
#include "game/mario_actions_submerged.h"
#include "game/object_list_processor.h"
#include "game/spawn_object.h"

#include "pc/configfile.h"
#include "pc/djui/djui.h"
#include "pc/network/network_player.h"
#include "pc/emulator/emu_state.h"
#include "pc/emulator/emu_time.h"
#include "pc/emulator/emu_ghost.h"

#define EMU_GHOST_DEFAULT_SECONDS (3 * 60)
#define EMU_GHOST_MAX_SECONDS  (10 * 60)
#define EMU_GHOST_MAX_FRAMES   (EMU_GHOST_FPS * EMU_GHOST_MAX_SECONDS)
#define EMU_GHOST_ALPHA        0x98
#define EMU_GHOST_BEHPARAM     0x47484C00 // 'GHL' local ghost
#define EMU_DEV_GHOST_BEHPARAM 0x47484400 // 'GHD' developer ghost
#define EMU_GHOST_DRAW_DIST    20000.0f
#define EMU_GHOST_MARKER       0x47

struct EmuGhostHeartState {
    struct Object *obj;
    s32 spin;
    s32 angleVel;
};

// A ghost that is currently in the level. Two of these exist: the local ghost
// (what Record Ghost Clone records) and the developer ghost (time trial).
struct EmuGhostInstance {
    struct EmuGhostFrame *frames;
    u32 count;
    u32 capacity;
    u32 totalFrames;
    u32 playFrame;
    bool playing;
    s16 levelNum;
    s16 areaIndex;
    u32 behParams;
    struct Object *obj;
    struct MarioBodyState body;
    struct MarioState mario;
    // The recorded state above is authoritative for the pose and animation
    // shown on screen. The gameplay clone instead uses a free gMarioStates
    // slot, with its own persistent position so knockback and platform motion
    // survive. It never owns a NetworkPlayer entry.
    s32 gameplayPlayerIndex;
    Vec3f gameplayPos;
    Vec3f gameplayFramePos;
    bool gameplayInitialized;
    u32 gameplayAction;
    u32 gameplayActionTimer;
    u32 gameplayRecordedAction;
    bool gameplayRespawnPending;
    bool green;
    // Shared pickups are not consumed by the real player. This transient set
    // belongs to the local gameplay instance, not to the saved object pool.
    struct Object **pickups;
    u32 pickupCount;
    u32 pickupCapacity;
    bool pickupOverflow;
    // Hearts have no interaction status to identify their recipient. Keep the
    // clone's spin independently for each nearby heart; no shared object field
    // or network state is used for this private progression. Like pickups, this
    // table grows so a busy object pool does not impose an eight-heart limit.
    struct EmuGhostHeartState *hearts;
    u32 heartCount;
    u32 heartCapacity;
    bool heartOverflow;
};

static struct EmuGhostInstance sLocal = {
    .levelNum = -1, .areaIndex = -1, .behParams = EMU_GHOST_BEHPARAM,
    .gameplayPlayerIndex = 1,
};
static struct EmuGhostInstance sDev   = {
    .levelNum = -1, .areaIndex = -1, .behParams = EMU_DEV_GHOST_BEHPARAM,
    .gameplayPlayerIndex = -1,
};

// Private per-player storage for the gameplay clone. These are deliberately
// not NetworkPlayer entries: the clone must never be connected or synced.
static struct SpawnInfo sGhostSpawnInfo;
static struct PlayerCameraState sGhostCameraState;
static struct Controller sGhostController;
static struct MarioAnimation sGhostAnimation;

// Ghost colours are object-scoped without changing any NetworkPlayer palette.
// Keeping these separate from the player palette is important: ghosts use
// Mario's shared geo graph and can be visible in the same frame.
static const struct PlayerPalette sGoldGhostPalette =
//  Overalls   Shirt      Gloves     Shoes      Hair       Skin       Cap        Emblem
{ { { 0xff, 0xd7, 0x00 }, { 0xff, 0xd7, 0x00 }, { 0xff, 0xd7, 0x00 }, { 0xff, 0xd7, 0x00 },
    { 0xff, 0xd7, 0x00 }, { 0xff, 0xd7, 0x00 }, { 0xff, 0xd7, 0x00 }, { 0xff, 0xd7, 0x00 } } };

static const struct PlayerPalette sGreenGhostPalette =
//  Overalls   Shirt      Gloves     Shoes      Hair       Skin       Cap        Emblem
{ { { 0x20, 0xff, 0x20 }, { 0x20, 0xff, 0x20 }, { 0x20, 0xff, 0x20 }, { 0x20, 0xff, 0x20 },
    { 0x20, 0xff, 0x20 }, { 0x20, 0xff, 0x20 }, { 0x20, 0xff, 0x20 }, { 0x20, 0xff, 0x20 } } };

enum EmuGhostRecordMode {
    EMU_GHOST_RECORD_NONE = 0,
    EMU_GHOST_RECORD_DIRECT,
    EMU_GHOST_RECORD_BLINX,
};

static u32 sTargetFrames = EMU_GHOST_FPS * EMU_GHOST_DEFAULT_SECONDS;
static bool sRecording = false;
static enum EmuGhostRecordMode sRecordMode = EMU_GHOST_RECORD_NONE;

static u32 sPlayFrame = 0;
static s16 sRecordLevel = -1;
static s16 sRecordArea = -1;

// A state restore carries the next playback frame in EmuStateMisc's reserved
// fields. Keep it pending until the object/player arrays have been committed;
// binding pointers before that point would refer to the old object pool.
static u32 sInteractionDepth = 0;

static bool sRestorePlaybackPending = false;
static bool sRestorePlaybackPlaying = false;
static bool sRestorePlaybackGreen = false;
static u32 sRestorePlaybackFrame = 0;

// Blinx needs a state from the exact start of the take, not merely the nearest
// interval-based rewind-ring entry. The snapshot is process-local and is never
// written to a save-state slot.
static u8 *sBlinxStartState = NULL;
static u32 sBlinxStartStateSize = 0;
static u32 sBlinxAreaGeneration = 0;
static s16 sBlinxSavedInvincTimer = 0;
static bool sBlinxInvulnerabilityActive = false;

static void ghost_play_current(void);
static void ghost_remove_restored_local_objects(void);
static void ghost_remove_blinx_invulnerability(void);
static void ghost_reset_gameplay(struct EmuGhostInstance *inst);
static void ghost_free_private_storage(struct EmuGhostInstance *inst);
static void ghost_clear_gameplay_state(struct MarioState *m);
static void ghost_clear_gameplay_contacts(struct MarioState *m);
static bool ghost_player_slot_available(void);
static s32 ghost_player_index(void);
static s32 ghost_state_slot(const struct MarioState *m);

  //////////////
 // helpers  //
//////////////

// Keep a valid array index even while playback is stopped. Clone predicates
// additionally check the private spawn info, so an inactive slot is never
// mistaken for a real player.
static s32 ghost_player_index(void) {
    if (sLocal.gameplayPlayerIndex > 0 && sLocal.gameplayPlayerIndex < MAX_PLAYERS) {
        return sLocal.gameplayPlayerIndex;
    }
    return 1;
}

s32 emu_ghost_gameplay_player_index(void) {
    return ghost_player_index();
}

  //////////////
 // helpers  //
//////////////

static struct Object *ghost_mario_object(void) {
    struct MarioState *m = &gMarioStates[0];
    return m->marioObj;
}

static struct MarioBodyState *ghost_live_body_state(void) {
    struct MarioState *m = &gMarioStates[0];
    if (m->marioBodyState != NULL) { return m->marioBodyState; }
    return &gBodyStates[0];
}

static bool ghost_area_matches(s16 levelNum, s16 areaIndex) {
    if (levelNum < 0) { return false; }
    return levelNum == gCurrLevelNum && areaIndex == gCurrAreaIndex;
}

static bool ghost_blinx_area_current(void) {
    return ghost_area_matches(sRecordLevel, sRecordArea)
        && emu_state_area_generation() == sBlinxAreaGeneration;
}

static void ghost_capture_frame(struct EmuGhostFrame *frame) {
    struct MarioState *m = &gMarioStates[0];
    struct Object *obj = m->marioObj;

    memset(frame, 0, sizeof(*frame));
    if (obj == NULL) { return; }

    vec3f_copy(frame->pos, obj->header.gfx.pos);
    vec3s_copy(frame->angle, obj->header.gfx.angle);
    vec3f_copy(frame->scale, obj->header.gfx.scale);
    frame->animInfo = obj->header.gfx.animInfo;

    struct MarioBodyState *body = ghost_live_body_state();
    if (body != NULL) { frame->body = *body; }

    vec3f_copy(frame->vel, m->vel);
    frame->forwardVel  = m->forwardVel;
    frame->action      = m->action;
    frame->flags       = m->flags;
    frame->cap         = m->cap;
    frame->capTimer    = m->capTimer;
    frame->invincTimer = m->invincTimer;
}

  ////////////////
 // recording  //
////////////////

static bool ghost_push_frame(void) {
    if (sLocal.count >= sLocal.capacity) {
        u32 newCapacity = (sLocal.capacity == 0) ? 512 : sLocal.capacity * 2;
        if (newCapacity > EMU_GHOST_MAX_FRAMES) { newCapacity = EMU_GHOST_MAX_FRAMES; }
        if (newCapacity <= sLocal.capacity) { return false; }

        struct EmuGhostFrame *grown = realloc(sLocal.frames, sizeof(struct EmuGhostFrame) * newCapacity);
        if (grown == NULL) { return false; }
        sLocal.frames = grown;
        sLocal.capacity = newCapacity;
    }

    ghost_capture_frame(&sLocal.frames[sLocal.count]);
    sLocal.count++;
    return true;
}

bool emu_ghost_is_recording(void) { return sRecording; }
bool emu_ghost_is_blinx_recording(void) {
    return sRecording && sRecordMode == EMU_GHOST_RECORD_BLINX;
}
bool emu_ghost_is_playing(void)   { return sLocal.playing; }
bool emu_ghost_has_recording(void) { return sLocal.count > 0; }
u32  emu_ghost_frame_count(void)  { return sLocal.count; }

u32 emu_ghost_record_frame(void) {
    return sRecording ? sLocal.count : 0;
}

u32 emu_ghost_record_total(void) {
    return sTargetFrames;
}

static void ghost_free_blinx_start_state(void) {
    ghost_remove_blinx_invulnerability();
    free(sBlinxStartState);
    sBlinxStartState = NULL;
    sBlinxStartStateSize = 0;
    sBlinxAreaGeneration = 0;
    sBlinxSavedInvincTimer = 0;
    sBlinxInvulnerabilityActive = false;
}

static void ghost_apply_blinx_invulnerability(void) {
    struct MarioState *m = &gMarioStates[0];
    if (m->marioObj == NULL) { return; }

    // -1 is the game's persistent invulnerability timer value. It also keeps
    // the timer from blinking Mario, unlike a positive temporary timer. Do not
    // alter the action flags: some actions give that flag special behavior.
    m->invincTimer = -1;
}

static void ghost_begin_blinx_invulnerability(void) {
    struct MarioState *m = &gMarioStates[0];
    sBlinxSavedInvincTimer = m->invincTimer;
    sBlinxInvulnerabilityActive = true;
    ghost_apply_blinx_invulnerability();
}

static void ghost_remove_blinx_invulnerability(void) {
    if (!sBlinxInvulnerabilityActive) { return; }

    struct MarioState *m = &gMarioStates[0];
    // If the game replaced our timer with a normal positive timer, leave that
    // newer gameplay state alone. In a different area, do not restore the old
    // area's timer; just clear the temporary persistent value.
    if (m->marioObj != NULL && m->invincTimer == -1) {
        if (ghost_blinx_area_current()) {
            m->invincTimer = sBlinxSavedInvincTimer;
        } else {
            m->invincTimer = 0;
        }
    }
    sBlinxInvulnerabilityActive = false;
}

void emu_ghost_before_tick(void) {
    if (!emu_ghost_is_blinx_recording()) { return; }
    if (!ghost_blinx_area_current()) { return; }
    ghost_apply_blinx_invulnerability();
}

static bool ghost_start_recording(u32 maxFrames, bool blinx) {
    // nothing to record without a Mario in a level
    if (ghost_mario_object() == NULL || gCurrentArea == NULL || gDjuiInMainMenu) { return false; }

    // A time-trial take and a Blinx take must not cancel one another halfway
    // through. The UI also checks the active modes and explains this case.
    if (sRecording && (blinx || sRecordMode == EMU_GHOST_RECORD_BLINX)) { return false; }
    if (blinx && sDev.playing) { return false; }
    if (blinx && !ghost_player_slot_available()) { return false; }

    if (maxFrames < EMU_GHOST_FPS) { maxFrames = EMU_GHOST_FPS; }
    if (maxFrames > EMU_GHOST_MAX_FRAMES) { maxFrames = EMU_GHOST_MAX_FRAMES; }

    // Allocate before changing the current take. If this fails, the old
    // recording and its playback state are still intact.
    if (sLocal.capacity < maxFrames) {
        struct EmuGhostFrame *grown = realloc(sLocal.frames, sizeof(struct EmuGhostFrame) * maxFrames);
        if (grown == NULL) { return false; }
        sLocal.frames = grown;
        sLocal.capacity = maxFrames;
    }

    u8 *startState = NULL;
    u32 startStateSize = 0;
    u32 startAreaGeneration = 0;
    if (blinx) {
        // Capture before hiding the old ghost and before adding invulnerability.
        // The restored object pool therefore describes the actual start state.
        startAreaGeneration = emu_state_area_generation();
        startState = emu_state_capture(&startStateSize);
        if (startState == NULL) { return false; }
    }

    ghost_free_blinx_start_state();
    emu_ghost_hide();
    sRecording = false;
    sRecordMode = EMU_GHOST_RECORD_NONE;
    sTargetFrames = maxFrames;
    sLocal.totalFrames = maxFrames;
    sLocal.count = 0;
    sLocal.playFrame = 0;
    sLocal.green = blinx;
    sPlayFrame = 0;
    sRecordLevel = gCurrLevelNum;
    sRecordArea = gCurrAreaIndex;
    sLocal.levelNum = sRecordLevel;
    sLocal.areaIndex = sRecordArea;

    if (blinx) {
        sBlinxStartState = startState;
        sBlinxStartStateSize = startStateSize;
        sBlinxAreaGeneration = startAreaGeneration;
        sRecordMode = EMU_GHOST_RECORD_BLINX;
        sRecording = true;

        // Include the exact pre-update pose as frame zero. Subsequent frames
        // are captured after each world update, at the same 30 Hz cadence.
        ghost_capture_frame(&sLocal.frames[0]);
        sLocal.count = 1;
        sPlayFrame = sLocal.count;
        ghost_begin_blinx_invulnerability();
    } else {
        // Time trial retains the original direct-recording behavior.
        sRecordMode = EMU_GHOST_RECORD_DIRECT;
        sRecording = true;
    }

    return true;
}

bool emu_ghost_start_recording(void) {
    u32 seconds = configEmuGhostLength;
    if (seconds < 1) { seconds = 1; }
    if (seconds > EMU_GHOST_MAX_SECONDS) { seconds = EMU_GHOST_MAX_SECONDS; }
    return ghost_start_recording(seconds * EMU_GHOST_FPS, true);
}

bool emu_ghost_start_recording_limit(u32 maxFrames) {
    return ghost_start_recording(maxFrames, false);
}

static void ghost_finish_blinx(void) {
    if (!emu_ghost_is_blinx_recording()) { return; }

    u8 *startState = sBlinxStartState;
    u32 startStateSize = sBlinxStartStateSize;
    s16 recordLevel = sRecordLevel;
    s16 recordArea = sRecordArea;

    // Stop the temporary effect before restoring. A successful restore also
    // brings back the original Mario action and invincTimer from the snapshot.
    sRecording = false;
    sRecordMode = EMU_GHOST_RECORD_NONE;
    emu_ghost_hide();

    if (startState == NULL || startStateSize == 0 || sLocal.count == 0) {
        ghost_free_blinx_start_state();
        sLocal.count = 0;
        sLocal.green = false;
        return;
    }

    enum EmuStateResult result = emu_state_apply_fast(startState, startStateSize);
    if (result != EMU_STATE_OK) {
        // Do not leave the player permanently invulnerable when a rewind cannot
        // be applied (for example, after leaving the area).
        if (ghost_area_matches(recordLevel, recordArea)) {
            ghost_remove_blinx_invulnerability();
        }
        ghost_free_blinx_start_state();
        sLocal.count = 0;
        sLocal.green = false;
        sLocal.playing = false;
        sPlayFrame = 0;
        djui_popup_create(DLANG(TIME, RECORD_REWIND_FAILED), 1);
        return;
    }

    // The snapshot can contain the previous local ghost. Remove that restored
    // object without calling ghost_destroy_object on our new playback pointer.
    ghost_remove_restored_local_objects();
    sLocal.obj = NULL;
    sLocal.green = true;
    sLocal.playing = sLocal.count > 0 && ghost_player_slot_available();
    sLocal.playFrame = 0;
    sPlayFrame = 0;

    ghost_free_blinx_start_state();
    emu_time_blinx_rewind_complete();
    djui_popup_create(DLANG(TIME, RECORD_CLONE_READY), 1);
}

void emu_ghost_stop_recording(void) {
    if (!sRecording) { return; }

    if (sRecordMode == EMU_GHOST_RECORD_BLINX) {
        ghost_finish_blinx();
        return;
    }

    sRecording = false;
    sRecordMode = EMU_GHOST_RECORD_NONE;
    sLocal.green = false;
    if (sLocal.count > 0) {
        // Direct/time-trial recording keeps its original immediate playback.
        ghost_play_current();
    }
}

void emu_ghost_stop_recording_no_play(void) {
    if (!sRecording) { return; }

    if (sRecordMode == EMU_GHOST_RECORD_BLINX) {
        if (ghost_area_matches(sRecordLevel, sRecordArea)) {
            ghost_remove_blinx_invulnerability();
        }
        sRecording = false;
        sRecordMode = EMU_GHOST_RECORD_NONE;
        emu_ghost_hide();
        ghost_free_blinx_start_state();
        sLocal.count = 0;
        sLocal.green = false;
        return;
    }

    sRecording = false;
    sRecordMode = EMU_GHOST_RECORD_NONE;
    sLocal.green = false;
}

bool emu_ghost_toggle_recording(void) {
    if (sRecording) {
        emu_ghost_stop_recording();
        return false;
    }
    return emu_ghost_start_recording();
}

void emu_ghost_clear(void) {
    if (sRecordMode == EMU_GHOST_RECORD_BLINX
            && ghost_area_matches(sRecordLevel, sRecordArea)) {
        ghost_remove_blinx_invulnerability();
    }
    sRecording = false;
    sRecordMode = EMU_GHOST_RECORD_NONE;
    emu_ghost_hide();
    ghost_free_blinx_start_state();
    ghost_free_private_storage(&sLocal);
    sLocal.count = 0;
    sLocal.playFrame = 0;
    sLocal.green = false;
    sPlayFrame = 0;
    sRecordLevel = -1;
    sRecordArea = -1;
    sLocal.levelNum = -1;
    sLocal.areaIndex = -1;
}

const struct EmuGhostFrame *emu_ghost_peek_frames(u32 *outCount) {
    if (outCount != NULL) { *outCount = sLocal.count; }
    return sLocal.frames;
}

  ///////////////////
 // ghost object  //
///////////////////

// Visual ghosts keep the original static-object behavior. Only the green
// gameplay clone uses Mario's player-list identity. Its custom behavior never
// calls bhv_mario_update: it processes collisions without simulating a second
// live Mario route.
static const BehaviorScript sGhostNoopBehavior[] = {
    BREAK(),
};

static void ghost_gameplay_update(void);
static const BehaviorScript sGhostGameplayBehavior[] = {
    BEGIN_LOOP(),
    CALL_NATIVE(ghost_gameplay_update),
    END_LOOP(),
};

static bool ghost_instance_is_gameplay(const struct EmuGhostInstance *inst) {
    return inst == &sLocal && inst->green;
}

static const BehaviorScript *ghost_behavior(const struct EmuGhostInstance *inst) {
    return ghost_instance_is_gameplay(inst) ? bhvMario : bhvStaticObject;
}

static s32 ghost_behavior_param(const struct EmuGhostInstance *inst) {
    return ghost_instance_is_gameplay(inst) ? (emu_ghost_gameplay_player_index() + 1) : (s32)inst->behParams;
}

static bool ghost_object_has_marker(const struct Object *obj) {
    return obj != NULL && obj->oBehParams2ndByte == EMU_GHOST_MARKER;
}

static bool ghost_object_is_gameplay_marker(const struct Object *obj) {
    // The behavior parameter is the selected local slot plus one. Do not
    // compare it with the currently selected slot here: restored objects can
    // be rebound after the network player layout changes.
    return obj != NULL && obj->behavior == bhvMario
        && obj->globalPlayerIndex == 0xFF && ghost_object_has_marker(obj)
        && obj->oBehParams > 1 && obj->oBehParams <= MAX_PLAYERS;
}

static bool ghost_spawn_info_is_default(const struct MarioState *state, s32 index) {
    return state->spawnInfo == NULL || state->spawnInfo == &gPlayerSpawnInfos[index];
}

static bool ghost_object_is_standard_player_placeholder(s32 index, const struct Object *obj) {
    if (index <= 0 || index >= MAX_PLAYERS || gNetworkPlayers[index].connected) { return false; }
    if (obj == NULL || obj->behavior != bhvMario || obj->globalPlayerIndex == 0xFF) { return false; }
    if ((obj->header.gfx.node.flags & GRAPH_RENDER_INVISIBLE) == 0) { return false; }
    if (ghost_object_has_marker(obj) || (obj->activeFlags & ACTIVE_FLAG_ACTIVE) != ACTIVE_FLAG_ACTIVE) {
        return false;
    }
    if ((u32)obj->oBehParams != (u32)(index + 1)) { return false; }

    const struct MarioState *state = &gMarioStates[index];
    if (!ghost_spawn_info_is_default(state, index)) { return false; }
    const struct Object *arrayObj = gMarioObjects[index];
    if (arrayObj != NULL && arrayObj != obj) { return false; }
    if (state->marioObj != NULL && state->marioObj != obj) { return false; }
    return true;
}

static bool ghost_slot_has_real_player(s32 index) {
    if (index <= 0 || index >= MAX_PLAYERS || gNetworkPlayers[index].connected) {
        return true;
    }
    const struct MarioState *state = &gMarioStates[index];
    const struct Object *obj = gMarioObjects[index];
    if (obj != NULL && !ghost_object_is_gameplay_marker(obj)
            && !ghost_object_is_standard_player_placeholder(index, obj)) { return true; }
    if (state->marioObj != NULL && !ghost_object_is_gameplay_marker(state->marioObj)
            && !ghost_object_is_standard_player_placeholder(index, state->marioObj)) { return true; }
    return !ghost_spawn_info_is_default(state, index)
        && state->spawnInfo != &sGhostSpawnInfo;
}

static bool ghost_slot_available_at(s32 index) {
    if (index <= 0 || index >= MAX_PLAYERS || gNetworkPlayers[index].connected) {
        return false;
    }

    struct MarioState *state = &gMarioStates[index];
    struct Object *obj = gMarioObjects[index];
    bool placeholder = obj != NULL
        ? ghost_object_is_standard_player_placeholder(index, obj)
        : ghost_object_is_standard_player_placeholder(index, state->marioObj);
    if (obj != NULL && !ghost_object_is_gameplay_marker(obj) && !placeholder) { return false; }
    if (state->marioObj != NULL) {
        if (obj != NULL && state->marioObj != obj) { return false; }
        if (!ghost_object_is_gameplay_marker(state->marioObj) && !placeholder) { return false; }
    }
    // init_mario_single_from_save_file() gives every slot its default SpawnInfo,
    // including slots with no connected player. That default is not ownership:
    // only a private ghost SpawnInfo or a non-default spawn pointer reserves a
    // slot. Standard unused player objects are handled separately above.
    if (!ghost_spawn_info_is_default(state, index)
            && state->spawnInfo != &sGhostSpawnInfo) { return false; }
    if (state->spawnInfo == &sGhostSpawnInfo && state->playerIndex != index) { return false; }
    return true;
}

static bool ghost_slot_has_standard_player_placeholder(s32 index) {
    if (index <= 0 || index >= MAX_PLAYERS) { return false; }
    struct Object *obj = gMarioObjects[index];
    struct Object *stateObj = gMarioStates[index].marioObj;
    if (obj != NULL && stateObj != NULL && obj != stateObj) { return false; }
    return ghost_object_is_standard_player_placeholder(index, obj != NULL ? obj : stateObj);
}

static bool ghost_current_slot_available(void) {
    return ghost_slot_available_at(ghost_player_index());
}

static bool ghost_player_slot_available(void) {
    s32 current = ghost_player_index();
    bool currentIsClone = gMarioStates[current].spawnInfo == &sGhostSpawnInfo;

    // Active gameplay playback, including a pending respawn, retains its slot.
    // Visual-only playback and stale private state do not reserve a slot.
    bool gameplayPlayback = sLocal.green
        && (sLocal.playing || sLocal.obj != NULL || sLocal.gameplayRespawnPending);
    bool ownedGameplay = sLocal.green && sLocal.count > 0 && currentIsClone;
    if (gameplayPlayback) {
        return ghost_current_slot_available();
    }
    // A hidden owned clone must not move onto a real player. Malformed stale
    // private metadata, however, can be skipped in favor of a free slot.
    if (ownedGameplay && ghost_slot_has_real_player(current)) {
        return false;
    }
    // Keep a valid current clone binding, including when playback is hidden.
    // For visual or cleared state, a stale or occupied binding falls through
    // to another genuinely unused slot instead of failing immediately.
    if (currentIsClone && ghost_current_slot_available()) {
        return true;
    }

    // A restored snapshot can contain the clone in a non-default slot. Rebind
    // to a usable private state, but skip stale states which now belong to a
    // real player instead of rejecting every other free slot.
    for (s32 i = 1; i < MAX_PLAYERS; i++) {
        if (gMarioStates[i].spawnInfo != &sGhostSpawnInfo) { continue; }
        if (!ghost_slot_available_at(i)) { continue; }
        sLocal.gameplayPlayerIndex = i;
        return true;
    }

    // Choose any unused local slot. The clone remains absent from
    // gNetworkPlayers, so this does not create a remote-player identity.
    for (s32 i = 1; i < MAX_PLAYERS; i++) {
        if (!ghost_slot_available_at(i)) { continue; }
        sLocal.gameplayPlayerIndex = i;
        return true;
    }
    return false;
}

static bool ghost_object_is_valid(struct EmuGhostInstance *inst) {
    if (inst->obj == NULL) { return false; }
    if (inst->obj->behavior != ghost_behavior(inst)) { return false; }
    if ((u32)inst->obj->oBehParams != (u32)ghost_behavior_param(inst)) { return false; }
    if (!ghost_object_has_marker(inst->obj)) { return false; }
    if ((inst->obj->activeFlags & ACTIVE_FLAG_ACTIVE) == 0) { return false; }
    if (inst->obj->header.gfx.node.prev == NULL && inst->obj->header.gfx.node.next == NULL) { return false; }
    return true;
}

static void ghost_destroy_object(struct EmuGhostInstance *inst) {
    struct Object *obj = inst->obj;
    if (obj != NULL && ghost_object_is_valid(inst)) {
        obj->activeFlags = ACTIVE_FLAG_DEACTIVATED;
    }
    ghost_reset_gameplay(inst);
    inst->obj = NULL;
    inst->playing = false;
}

// A restored object pool can contain the local ghost that was visible when the
// Blinx take started. It is not part of the new take, so deactivate every such
// object before the new green clone is spawned on the next ghost tick.
static void ghost_remove_restored_local_objects(void) {
    for (u32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
        struct Object *obj = &gObjectPool[i];
        if (!ghost_object_has_marker(obj)) { continue; }
        bool localVisual = obj->behavior == bhvStaticObject
            && (u32)obj->oBehParams == EMU_GHOST_BEHPARAM;
        bool localGameplay = ghost_object_is_gameplay_marker(obj);
        if (!localVisual && !localGameplay) { continue; }
        obj->activeFlags = ACTIVE_FLAG_DEACTIVATED;
        obj->header.gfx.node.flags &= ~GRAPH_RENDER_ACTIVE;
        if (!localGameplay) { continue; }

        // Clear only aliases which still belong to the private clone. A
        // restored real player in the same slot must remain untouched.
        for (s32 slot = 1; slot < MAX_PLAYERS; slot++) {
            struct MarioState *state = &gMarioStates[slot];
            bool stateIsClone = state->spawnInfo == &sGhostSpawnInfo
                && state->playerIndex == slot;
            if (gMarioObjects[slot] == obj && stateIsClone
                    && !gNetworkPlayers[slot].connected) {
                gMarioObjects[slot] = NULL;
            }
            if (stateIsClone && state->marioObj == obj) {
                ghost_clear_gameplay_state(state);
            }
        }
    }
    ghost_reset_gameplay(&sLocal);
    sLocal.obj = NULL;
}

static struct Object *ghost_spawn_object(struct EmuGhostInstance *inst) {
    bool gameplay = ghost_instance_is_gameplay(inst);
    if (gameplay && !ghost_player_slot_available()) { return NULL; }
    s32 slot = emu_ghost_gameplay_player_index();
    struct Object *old = gameplay ? gMarioObjects[slot] : NULL;
    struct Object *stateOld = gameplay ? gMarioStates[slot].marioObj : NULL;
    bool placeholder = gameplay && ghost_slot_has_standard_player_placeholder(slot);
    if (gameplay && !placeholder && stateOld != NULL && stateOld != old && stateOld != inst->obj) {
        return NULL;
    }
    if (placeholder) {
        // Level initialization creates a standard Mario object for every slot,
        // including slots with no connected player. Retire only that exact
        // unused placeholder; custom or connected player objects stay protected.
        if (inst->obj != NULL && (old == inst->obj || stateOld == inst->obj)) { return NULL; }
        if (old != NULL) { unload_object(old); }
        if (stateOld != NULL && stateOld != old) { unload_object(stateOld); }
    } else if (gameplay && old != NULL && old != inst->obj) {
        if (!ghost_object_has_marker(old)) { return NULL; }
        old->activeFlags = ACTIVE_FLAG_DEACTIVATED;
        gMarioObjects[slot] = NULL;
        if (gMarioStates[slot].marioObj == old) {
            gMarioStates[slot].marioObj = NULL;
        }
    }
    if (gameplay && ((gMarioObjects[slot] != NULL && gMarioObjects[slot] != inst->obj)
            || (gMarioStates[slot].marioObj != NULL && gMarioStates[slot].marioObj != inst->obj))) {
        return NULL;
    }

    const BehaviorScript *behavior = ghost_behavior(inst);
    struct Object *obj = create_object(behavior);
    if (obj == NULL) { return NULL; }

    // create_object uses bhvMario to select OBJ_LIST_PLAYER. Replace its
    // commands before the first update so no live Mario action is executed.
    obj->behavior = behavior;
    obj->initBhvCommand = gameplay ? sGhostGameplayBehavior : sGhostNoopBehavior;
    obj->curBhvCommand = obj->initBhvCommand;
    obj->oBehParams = ghost_behavior_param(inst);
    obj->oBehParams2ndByte = EMU_GHOST_MARKER;
    obj->globalPlayerIndex = gameplay ? 0xFF
        : ((gNetworkPlayerLocal != NULL) ? gNetworkPlayerLocal->globalIndex : 0);
    obj->oDrawingDistance = EMU_GHOST_DRAW_DIST;
    obj->oCollisionDistance = 0.0f;
    obj->oGraphYOffset = 0.0f;
    obj->oInteractType = gameplay ? INTERACT_PLAYER : 0;
    obj->oIntangibleTimer = gameplay ? 0 : -1;
    obj->oRoom = -1;
    obj->allowRemoteInteractions = gameplay ? TRUE : FALSE;
    obj->hitboxRadius = gameplay ? 37.0f : 0.0f;
    obj->hitboxHeight = gameplay ? 160.0f : 0.0f;
    obj->hurtboxRadius = 0.0f;
    obj->hurtboxHeight = 0.0f;
    obj->header.gfx.node.flags |= GRAPH_RENDER_ACTIVE;
    obj->header.gfx.node.flags |= GRAPH_RENDER_HAS_ANIMATION;
    obj->header.gfx.areaIndex = gCurrAreaIndex;
    obj->header.gfx.activeAreaIndex = gCurrAreaIndex;
    obj->header.gfx.shadowInvisible = true;

    if (gameplay) {
        gMarioObjects[emu_ghost_gameplay_player_index()] = obj;
        struct MarioState *m = &gMarioStates[emu_ghost_gameplay_player_index()];
        ghost_clear_gameplay_state(m);
        m->marioObj = obj;
        // It becomes targetable on the first completed frame sync.
        m->visibleToObjects = false;
        inst->gameplayInitialized = false;
    }

    return obj;
}

static bool ghost_interaction_action_has_absolute_position(u32 action) {
    switch (action) {
        case ACT_GRAB_POLE_SLOW:
        case ACT_GRAB_POLE_FAST:
        case ACT_HOLDING_POLE:
        case ACT_TORNADO_TWIRLING:
        case ACT_CAUGHT_IN_WHIRLPOOL:
            return true;
        default:
            return false;
    }
}

static bool ghost_interaction_action_supported(u32 action) {
    switch (action) {
        case ACT_GRAB_POLE_SLOW:
        case ACT_GRAB_POLE_FAST:
        case ACT_HOLDING_POLE:
        case ACT_TORNADO_TWIRLING:
        case ACT_TWIRLING:
        case ACT_GETTING_BLOWN:
        case ACT_FREEFALL:
        case ACT_SOFT_BONK:
        case ACT_BACKWARD_AIR_KB:
        case ACT_FORWARD_AIR_KB:
        case ACT_HARD_FORWARD_AIR_KB:
        case ACT_HARD_BACKWARD_AIR_KB:
        case ACT_BACKWARD_WATER_KB:
        case ACT_FORWARD_WATER_KB:
        case ACT_CAUGHT_IN_WHIRLPOOL:
        case ACT_HARD_BACKWARD_GROUND_KB:
        case ACT_HARD_FORWARD_GROUND_KB:
        case ACT_BACKWARD_GROUND_KB:
        case ACT_FORWARD_GROUND_KB:
        case ACT_SOFT_BACKWARD_GROUND_KB:
        case ACT_SOFT_FORWARD_GROUND_KB:
            return true;
        default:
            return false;
    }
}

static void ghost_gameplay_update(void) {
    // Contacts are processed after every object has updated. Only the built-in
    // action which a contact started runs here; recorded actions remain poses.
    // This supplies the motion used by pole, tornado, whirlpool, wind and
    // knockback handlers without running a second networked Mario route.
    struct MarioState *m = emu_ghost_gameplay_state();
    if (m == NULL || sLocal.gameplayActionTimer == 0
            || m->action != sLocal.gameplayAction
            || !ghost_interaction_action_supported(m->action)) {
        return;
    }

    emu_ghost_begin_interaction();
    switch (m->action & ACT_GROUP_MASK) {
        case ACT_GROUP_AUTOMATIC:
            mario_execute_automatic_action(m);
            break;
        case ACT_GROUP_AIRBORNE:
            mario_execute_airborne_action(m);
            break;
        case ACT_GROUP_MOVING:
            mario_execute_moving_action(m);
            break;
        case ACT_GROUP_SUBMERGED:
            mario_execute_submerged_action(m);
            break;
        default:
            break;
    }
    emu_ghost_end_interaction();

    if (m->action != sLocal.gameplayAction) {
        sLocal.gameplayAction = m->action;
        if (!ghost_interaction_action_supported(m->action)) {
            // The built-in interaction has finished or entered an unrelated
            // action. Let the next sync restore the recording immediately.
            sLocal.gameplayActionTimer = 0;
        }
    }
    if (sLocal.obj != NULL) {
        sLocal.obj->oPosX = m->pos[0];
        sLocal.obj->oPosY = m->pos[1];
        sLocal.obj->oPosZ = m->pos[2];
        vec3f_copy(sLocal.obj->header.gfx.pos, m->pos);
    }
}

// Mario's own geo graph, shared the same way the mirror room shares it.
static struct GraphNode *ghost_mario_geo(void) {
    struct Object *marioObj = ghost_mario_object();
    if (marioObj == NULL) { return NULL; }
    return marioObj->header.gfx.sharedChild;
}

static void ghost_clear_gameplay_contacts(struct MarioState *m) {
    if (m == NULL) { return; }
    // These pointers describe the current contact, not a persistent inventory
    // or ride. Clear them at the next playback sync so a consumed pickup or a
    // departed object cannot become a shared owner on a later frame.
    m->interactObj = NULL;
    m->usedObj = NULL;
    m->riddenObj = NULL;
    m->heldObj = NULL;
    m->input &= ~INPUT_INTERACT_OBJ_GRABBABLE;
}

static bool ghost_used_object_is_persistent(struct MarioState *m) {
    struct Object *obj = m->usedObj;
    if (obj == NULL || (obj->activeFlags & ACTIVE_FLAG_ACTIVE) == 0) { return false; }

    switch (m->action & ACT_ID_MASK) {
        case ACT_GRAB_POLE_SLOW:
        case ACT_GRAB_POLE_FAST:
            return (obj->oInteractType & INTERACT_POLE) != 0;
        case ACT_TORNADO_TWIRLING:
            return (obj->oInteractType & INTERACT_TORNADO) != 0;
        case ACT_CAUGHT_IN_WHIRLPOOL:
            return (obj->oInteractType & INTERACT_WHIRLPOOL) != 0;
        case ACT_GETTING_BLOWN:
            return (obj->oInteractType & INTERACT_STRONG_WIND) != 0;
        default:
            return false;
    }
}

static bool ghost_object_reference_valid(struct Object *obj) {
    return obj != NULL && (obj->activeFlags & ACTIVE_FLAG_ACTIVE) != 0
        && obj->activeFlags != ACTIVE_FLAG_DEACTIVATED;
}

static bool ghost_used_object_is_persistent_action(struct MarioState *m) {
    if (m == NULL) { return false; }
    switch (m->action & ACT_ID_MASK) {
        case ACT_PULLING_DOOR:
        case ACT_PUSHING_DOOR:
        case ACT_UNLOCKING_KEY_DOOR:
        case ACT_UNLOCKING_STAR_DOOR:
        case ACT_ENTERING_STAR_DOOR:
        case ACT_WARP_DOOR_SPAWN:
        case ACT_IN_CANNON:
        case ACT_RIDING_HOOT:
            return true;
        default:
            return false;
    }
}

static void ghost_clear_gameplay_frame_contacts(struct MarioState *m) {
    if (m == NULL) { return; }
    struct Object *usedObj = m->usedObj;
    struct Object *riddenObj = m->riddenObj;
    struct Object *heldObj = m->heldObj;
    s32 slot = ghost_state_slot(m);

    // Contact pointers describe this frame, but inventory and ride pointers
    // describe persistent transitions. Keep only references which are still
    // active and still owned by this clone; unload/reset paths clear the rest.
    bool keepUsedObj = ghost_object_reference_valid(usedObj)
        && (ghost_used_object_is_persistent(m) || ghost_used_object_is_persistent_action(m));
    bool keepRiddenObj = ghost_object_reference_valid(riddenObj)
        && (m->action == ACT_RIDING_SHELL_GROUND || m->action == ACT_RIDING_SHELL_FALL
            || m->action == ACT_RIDING_SHELL_JUMP || m->action == ACT_RIDING_HOOT);
    bool keepHeldObj = ghost_object_reference_valid(heldObj)
        && heldObj->oHeldState == HELD_HELD
        && heldObj->heldByPlayerIndex == slot;

    m->interactObj = NULL;
    m->usedObj = keepUsedObj ? usedObj : NULL;
    m->riddenObj = keepRiddenObj ? riddenObj : NULL;
    m->heldObj = keepHeldObj ? heldObj : NULL;
    if (!keepHeldObj) { m->input &= ~INPUT_INTERACT_OBJ_GRABBABLE; }
}

static s32 ghost_state_slot(const struct MarioState *m) {
    for (s32 i = 0; i < MAX_PLAYERS; i++) {
        if (m == &gMarioStates[i]) { return i; }
    }
    return ghost_player_index();
}

static void ghost_clear_gameplay_state(struct MarioState *m) {
    if (m == NULL) { return; }
    s32 slot = ghost_state_slot(m);
    if (slot <= 0 || slot >= MAX_PLAYERS) { return; }
    memset(m, 0, sizeof(*m));
    memset(&gBodyStates[slot], 0, sizeof(gBodyStates[slot]));
    m->playerIndex = slot;
    m->marioBodyState = &gBodyStates[slot];
    m->spawnInfo = &sGhostSpawnInfo;
    m->statusForCamera = &sGhostCameraState;
    m->controller = &sGhostController;
    m->animation = &sGhostAnimation;
}

static void ghost_clear_pickups(struct EmuGhostInstance *inst) {
    if (inst == NULL) { return; }
    inst->pickupCount = 0;
    inst->pickupOverflow = false;
}

static void ghost_free_private_storage(struct EmuGhostInstance *inst) {
    if (inst == NULL) { return; }
    free(inst->pickups);
    inst->pickups = NULL;
    inst->pickupCount = 0;
    inst->pickupCapacity = 0;
    inst->pickupOverflow = false;
    free(inst->hearts);
    inst->hearts = NULL;
    inst->heartCount = 0;
    inst->heartCapacity = 0;
    inst->heartOverflow = false;
}

static void ghost_reset_hearts(struct EmuGhostInstance *inst) {
    if (inst == NULL) { return; }
    // Retain the allocation for reuse, but no entry from an earlier route or
    // object generation remains visible.
    inst->heartCount = 0;
    inst->heartOverflow = false;
}

static void ghost_forget_heart(struct EmuGhostInstance *inst, struct Object *obj) {
    if (inst == NULL || obj == NULL) { return; }
    u32 dst = 0;
    for (u32 i = 0; i < inst->heartCount; i++) {
        if (inst->hearts[i].obj != obj) {
            inst->hearts[dst++] = inst->hearts[i];
        }
    }
    inst->heartCount = dst;
}

static void ghost_forget_pickup(struct EmuGhostInstance *inst, struct Object *obj) {
    if (inst == NULL || obj == NULL) { return; }
    u32 dst = 0;
    for (u32 i = 0; i < inst->pickupCount; i++) {
        if (inst->pickups[i] != obj) {
            inst->pickups[dst++] = inst->pickups[i];
        }
    }
    inst->pickupCount = dst;
}

bool emu_ghost_pickup_consumed(struct Object *obj) {
    if (obj == NULL || !ghost_instance_is_gameplay(&sLocal)) { return false; }
    // If allocation fails, fail closed: suppress further shared pickups rather
    // than repeatedly changing the real player's world for the clone.
    if (sLocal.pickupOverflow) { return true; }
    for (u32 i = 0; i < sLocal.pickupCount; i++) {
        if (sLocal.pickups[i] == obj) { return true; }
    }
    return false;
}

void emu_ghost_mark_pickup_consumed(struct Object *obj) {
    if (obj == NULL || !ghost_instance_is_gameplay(&sLocal)
            || emu_ghost_pickup_consumed(obj)) { return; }
    if (sLocal.pickupCount == sLocal.pickupCapacity) {
        u32 newCapacity = sLocal.pickupCapacity == 0 ? 16 : sLocal.pickupCapacity * 2;
        struct Object **grown = realloc(sLocal.pickups, sizeof(*grown) * newCapacity);
        if (grown == NULL) {
            sLocal.pickupOverflow = true;
            return;
        }
        sLocal.pickups = grown;
        sLocal.pickupCapacity = newCapacity;
    }
    sLocal.pickups[sLocal.pickupCount++] = obj;
}

s32 emu_ghost_heart_spin_update(struct Object *heart, struct MarioState *mario,
                                bool collided, s32 angleVel) {
    if (heart == NULL) { return 0; }
    if (!ghost_instance_is_gameplay(&sLocal) || !emu_ghost_has_gameplay_clone()) {
        ghost_reset_hearts(&sLocal);
        return 0;
    }

    u32 slot = sLocal.heartCount;
    for (u32 i = 0; i < sLocal.heartCount; i++) {
        if (sLocal.hearts[i].obj == heart) {
            slot = i;
            break;
        }
    }
    if (slot == sLocal.heartCount) {
        // Fail closed if allocation fails: never fall back to the shared
        // object's progression fields or heal the real player by accident.
        if (sLocal.heartOverflow) { return 0; }
        if (sLocal.heartCount == sLocal.heartCapacity) {
            u32 newCapacity = sLocal.heartCapacity == 0 ? 8 : sLocal.heartCapacity * 2;
            if (newCapacity < sLocal.heartCapacity) {
                sLocal.heartOverflow = true;
                return 0;
            }
            struct EmuGhostHeartState *grown = realloc(
                sLocal.hearts, (size_t) newCapacity * sizeof(*grown));
            if (grown == NULL) {
                sLocal.heartOverflow = true;
                return 0;
            }
            sLocal.hearts = grown;
            sLocal.heartCapacity = newCapacity;
        }
        slot = sLocal.heartCount++;
        sLocal.hearts[slot].obj = heart;
        sLocal.hearts[slot].spin = 0;
        sLocal.hearts[slot].angleVel = 400;
    }

    struct EmuGhostHeartState *state = &sLocal.hearts[slot];
    if (collided && mario != NULL) {
        state->angleVel = angleVel;
    } else if ((state->angleVel -= 50) < 400) {
        state->angleVel = 400;
        state->spin = 0;
    }

    state->spin += state->angleVel;
    if (state->spin >= 0x10000) {
        state->spin -= 0x10000;
        return 4;
    }
    return 0;
}

static void ghost_reset_gameplay(struct EmuGhostInstance *inst) {
    if (inst != &sLocal) { return; }

    ghost_clear_pickups(inst);
    ghost_reset_hearts(inst);
    struct Object *obj = inst->obj;
    if (inst->green) {
        for (s32 slot = 1; slot < MAX_PLAYERS; slot++) {
            struct MarioState *state = &gMarioStates[slot];
            if (state->spawnInfo != &sGhostSpawnInfo || state->playerIndex != slot) {
                continue;
            }
            // A private spawn-info pointer is ownership, but never clear a
            // state which has been rebound to a real player. Also leave a
            // different ghost object alone; it may be a restored alias.
            if (ghost_slot_has_real_player(slot)) { continue; }
            if (obj != NULL
                    && ((state->marioObj != NULL && state->marioObj != obj)
                        || (gMarioObjects[slot] != NULL && gMarioObjects[slot] != obj))) {
                continue;
            }
            ghost_clear_gameplay_contacts(state);
            if (gMarioObjects[slot] == obj
                    || (obj == NULL && ghost_object_is_gameplay_marker(gMarioObjects[slot]))) {
                if (!gNetworkPlayers[slot].connected) { gMarioObjects[slot] = NULL; }
            }
            ghost_clear_gameplay_state(state);
        }
    }

    inst->gameplayInitialized = false;
    inst->gameplayAction = 0;
    inst->gameplayActionTimer = 0;
    inst->gameplayRecordedAction = 0;
    inst->gameplayRespawnPending = false;
    vec3f_zero(inst->gameplayPos);
    vec3f_zero(inst->gameplayFramePos);
}

void emu_ghost_get_playback_state(bool *playing, bool *green, u32 *nextFrame) {
    if (playing != NULL) { *playing = sLocal.playing; }
    if (green != NULL) { *green = sLocal.green; }
    if (nextFrame != NULL) { *nextFrame = sLocal.playing ? sPlayFrame : 0; }
}

void emu_ghost_restore_playback_state(bool playing, bool green, u32 nextFrame) {
    sRestorePlaybackPending = true;
    sRestorePlaybackPlaying = playing;
    sRestorePlaybackGreen = green;
    sRestorePlaybackFrame = nextFrame;
}

static struct Object *ghost_find_restored_local_object(bool gameplay) {
    for (u32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
        struct Object *obj = &gObjectPool[i];
        if (obj->activeFlags == ACTIVE_FLAG_DEACTIVATED || !ghost_object_has_marker(obj)) {
            continue;
        }
        if (gameplay && ghost_object_is_gameplay_marker(obj)) {
            return obj;
        }
        if (!gameplay && obj->behavior == bhvStaticObject
                && (u32)obj->oBehParams == EMU_GHOST_BEHPARAM) {
            return obj;
        }
    }
    return NULL;
}

static void ghost_stop_local_playback(void) {
    // The restored pool may contain a real player in this slot. Stop only the
    // instance's playback state; do not clear gMarioObjects/gMarioStates here.
    sLocal.playing = false;
    sLocal.obj = NULL;
    sLocal.playFrame = 0;
    sPlayFrame = 0;
    sLocal.gameplayInitialized = false;
    sLocal.gameplayAction = 0;
    sLocal.gameplayActionTimer = 0;
    sLocal.gameplayRecordedAction = 0;
    sLocal.gameplayRespawnPending = false;
    vec3f_zero(sLocal.gameplayPos);
    vec3f_zero(sLocal.gameplayFramePos);
}

void emu_ghost_on_state_restored(void) {
    // Object pointers in the transient pickup set may refer to the pre-restore
    // pool contents. Private Mario state is restored by the serializer; this
    // set is deliberately rebuilt by subsequent contacts.
    ghost_clear_pickups(&sLocal);
    ghost_reset_hearts(&sLocal);
    bool playing = sRestorePlaybackPending ? sRestorePlaybackPlaying : sLocal.playing;
    bool green = sRestorePlaybackPending ? sRestorePlaybackGreen : sLocal.green;
    u32 nextFrame = sRestorePlaybackPending ? sRestorePlaybackFrame : sPlayFrame;
    sRestorePlaybackPending = false;

    // Recording data and its snapshot are process-local. A save-state restore
    // must not silently turn an active recording into a different take.
    if (sRecording) { return; }

    // A recording is the identity of the ghost data. Do not spawn frames from
    // a different recording after loading an unrelated state.
    if (sLocal.count == 0 || sLocal.green != green) {
        ghost_stop_local_playback();
        return;
    }

    struct Object *restored = playing
        ? ghost_find_restored_local_object(green) : NULL;
    if (!playing || restored == NULL) {
        ghost_stop_local_playback();
        return;
    }

    if (!green) {
        // Visual-only ghosts need no player-slot ownership checks.
        sLocal.obj = restored;
        sLocal.playing = true;
        sLocal.playFrame = nextFrame;
        sPlayFrame = nextFrame;
        return;
    }

    // Reattach a snapshot which already contains the clone's private state.
    // The object parameter is only a hint; the private spawn info and exact
    // object pointer are the ownership proof.
    s32 restoredSlot = -1;
    struct MarioState *restoredState = NULL;
    for (s32 slot = 1; slot < MAX_PLAYERS; slot++) {
        struct MarioState *state = &gMarioStates[slot];
        if (state->spawnInfo != &sGhostSpawnInfo || state->playerIndex != slot) {
            continue;
        }
        if (state->marioObj == restored || (state->marioObj == NULL
                && gMarioObjects[slot] == restored)) {
            restoredSlot = slot;
            restoredState = state;
            break;
        }
    }

    // Never overwrite a real player alias, even if the restored object's
    // behavior parameter happens to name that player's slot.
    for (s32 slot = 1; slot < MAX_PLAYERS; slot++) {
        struct MarioState *state = &gMarioStates[slot];
        bool defaultSpawn = ghost_spawn_info_is_default(state, slot);
        if (gMarioObjects[slot] == restored) {
            if (gNetworkPlayers[slot].connected
                    || (!defaultSpawn && state->spawnInfo != &sGhostSpawnInfo)) {
                ghost_stop_local_playback();
                return;
            }
            if (restoredSlot < 0 && state->spawnInfo == &sGhostSpawnInfo
                    && state->playerIndex == slot) {
                restoredSlot = slot;
                restoredState = state;
            }
        }
        if (state->marioObj == restored && state->spawnInfo != &sGhostSpawnInfo
                && (gNetworkPlayers[slot].connected || !defaultSpawn)) {
            ghost_stop_local_playback();
            return;
        }
    }

    if (restoredState != NULL) {
        sLocal.gameplayPlayerIndex = restoredSlot;
        if (!ghost_slot_available_at(restoredSlot)) {
            ghost_stop_local_playback();
            return;
        }
        if (gMarioObjects[restoredSlot] == NULL) {
            gMarioObjects[restoredSlot] = restored;
        }
        restoredState->marioObj = restored;
        restoredState->marioBodyState = &gBodyStates[restoredSlot];
        sLocal.obj = restored;
        sLocal.playing = true;
        sLocal.playFrame = nextFrame;
        sPlayFrame = nextFrame;
        sLocal.gameplayInitialized = true;
        sLocal.gameplayAction = restoredState->action;
        sLocal.gameplayRecordedAction = restoredState->action;
        sLocal.gameplayActionTimer = 0;
        sLocal.gameplayRespawnPending = false;
        vec3f_copy(sLocal.gameplayPos, restoredState->pos);
        vec3f_copy(sLocal.gameplayFramePos, restoredState->pos);
        return;
    }

    // The object was restored without a usable clone state (for example an
    // older snapshot). Initialize it on the next sync, never over a real
    // player. Prefer its recorded slot when that slot is actually free.
    sLocal.playing = false;
    sLocal.obj = NULL;
    ghost_reset_gameplay(&sLocal);
    s32 desiredSlot = (s32)restored->oBehParams - 1;
    if (desiredSlot > 0 && desiredSlot < MAX_PLAYERS && ghost_slot_available_at(desiredSlot)) {
        sLocal.gameplayPlayerIndex = desiredSlot;
    } else if (!ghost_player_slot_available()) {
        ghost_stop_local_playback();
        return;
    }

    s32 slot = ghost_player_index();
    sLocal.obj = restored;
    sLocal.playing = true;
    sLocal.playFrame = nextFrame;
    sPlayFrame = nextFrame;
    gMarioObjects[slot] = restored;
    struct MarioState *state = &gMarioStates[slot];
    ghost_clear_gameplay_state(state);
    state->marioObj = restored;
    state->visibleToObjects = false;
}

bool emu_ghost_on_object_unloaded(struct Object *obj) {
    ghost_forget_pickup(&sLocal, obj);
    for (s32 slot = 1; slot < MAX_PLAYERS; slot++) {
        struct MarioState *state = &gMarioStates[slot];
        if (state->spawnInfo != &sGhostSpawnInfo || state->playerIndex != slot) {
            continue;
        }
        // Persistent clone contacts must not retain a pool slot after its
        // object has been unloaded. Real-player references are left to the
        // ordinary player cleanup path.
        if (state->interactObj == obj) { state->interactObj = NULL; }
        if (state->usedObj == obj) { state->usedObj = NULL; }
        if (state->riddenObj == obj) { state->riddenObj = NULL; }
        if (state->heldObj == obj) { state->heldObj = NULL; }
        if (state->heldByObj == obj) { state->heldByObj = NULL; }
        if (state->bubbleObj == obj) { state->bubbleObj = NULL; }
        if (state->marioObj != NULL && state->marioObj->platform == obj) {
            state->marioObj->platform = NULL;
        }
        if (state->marioObj == obj || gMarioObjects[slot] == obj) {
            if (!gNetworkPlayers[slot].connected && gMarioObjects[slot] == obj) {
                gMarioObjects[slot] = NULL;
            }
            if (state->marioObj == obj) { ghost_clear_gameplay_state(state); }
        }
    }
    ghost_forget_heart(&sLocal, obj);
    if (!ghost_object_is_gameplay_marker(obj)) { return false; }

    if (obj == sLocal.obj) {
        ghost_reset_gameplay(&sLocal);
        sLocal.obj = NULL;
        sLocal.playing = false;
    } else {
        // Another cleanup path may already have dropped the instance pointer.
        // Clean only aliases which still refer to this exact clone object.
        for (s32 slot = 1; slot < MAX_PLAYERS; slot++) {
            struct MarioState *state = &gMarioStates[slot];
            if (state->spawnInfo != &sGhostSpawnInfo || state->playerIndex != slot) {
                continue;
            }
            if (!gNetworkPlayers[slot].connected && gMarioObjects[slot] == obj) {
                gMarioObjects[slot] = NULL;
            }
            if (state->marioObj == obj) { ghost_clear_gameplay_state(state); }
        }
    }
    return true;
}

// Recorded actions are replayed as poses rather than running the full Mario
// action loop, so their normal action audio never runs. Give the gameplay clone
// a small set of voice cues at the same action boundaries instead of replaying
// audio from the recording or running the live player's action audio. Whitelisted
// interaction actions still execute their built-in motion in the custom update.
static void ghost_play_recorded_action_voice(struct MarioState *m, u32 action) {
    enum CharacterSound sound;
    switch (action) {
        case ACT_JUMP:
        case ACT_DOUBLE_JUMP:
        case ACT_LONG_JUMP:
        case ACT_BACKFLIP:
        case ACT_STEEP_JUMP:
        case ACT_WALL_KICK_AIR:
        case ACT_SIDE_FLIP:
        case ACT_WATER_JUMP:
        case ACT_HOLD_JUMP:
        case ACT_TOP_OF_POLE_JUMP:
            sound = CHAR_SOUND_YAH_WAH_HOO;
            break;
        case ACT_TRIPLE_JUMP:
        case ACT_FLYING:
        case ACT_TWIRLING:
            sound = CHAR_SOUND_YAHOO_WAHA_YIPPEE;
            break;
        case ACT_FLYING_TRIPLE_JUMP:
            sound = CHAR_SOUND_YAHOO;
            break;
        case ACT_GROUND_POUND:
            sound = CHAR_SOUND_GROUND_POUND_WAH;
            break;
        case ACT_PUNCHING:
        case ACT_MOVE_PUNCHING:
            sound = CHAR_SOUND_PUNCH_YAH;
            break;
        case ACT_JUMP_KICK:
        case ACT_SLIDE_KICK:
            sound = CHAR_SOUND_PUNCH_WAH;
            break;
        default:
            return;
    }
    play_character_sound(m, sound);
}

static bool ghost_sync_gameplay(struct EmuGhostInstance *inst, struct EmuGhostFrame *frame) {
    if (inst != &sLocal || !inst->green || !inst->playing || inst->obj == NULL) { return false; }

    struct MarioState *real = &gMarioStates[0];
    struct MarioState *m = &gMarioStates[emu_ghost_gameplay_player_index()];
    if (emu_ghost_state_is_clone(m)) { ghost_clear_gameplay_frame_contacts(m); }
    if ((gMarioObjects[emu_ghost_gameplay_player_index()] != NULL
            && gMarioObjects[emu_ghost_gameplay_player_index()] != inst->obj)
            || (m->marioObj != NULL && m->marioObj != inst->obj)) {
        // Never take over a real player's slot after a state restore.
        m->visibleToObjects = false;
        return false;
    }
    if (!ghost_player_slot_available()) {
        m->visibleToObjects = false;
        return false;
    }
    gMarioObjects[emu_ghost_gameplay_player_index()] = inst->obj;
    if (m->marioObj != inst->obj) {
        inst->gameplayInitialized = false;
        ghost_clear_gameplay_state(m);
        m->marioObj = inst->obj;
    }

    bool firstFrame = !inst->gameplayInitialized;
    struct MarioBodyState *gameplayBody = &gBodyStates[emu_ghost_gameplay_player_index()];
    if (firstFrame) {
        ghost_clear_gameplay_state(m);
        gameplayBody = &gBodyStates[emu_ghost_gameplay_player_index()];
        m->marioObj = inst->obj;
        m->health = real->health;
        m->numCoins = real->numCoins;
        m->numLives = real->numLives;
        m->numStars = real->numStars;
        m->flags = frame->flags;
        m->cap = frame->cap;
        m->capTimer = frame->capTimer;
        // Recorded invulnerability is a recording property, not a permanent
        // invulnerability grant for the clone's new gameplay life.
        m->invincTimer = 0;
        vec3f_copy(inst->gameplayPos, frame->pos);
        vec3f_copy(inst->gameplayFramePos, frame->pos);
        inst->gameplayInitialized = true;
    }

    u32 previousRecordedAction = inst->gameplayRecordedAction;
    u32 action = frame->action;
    bool interactionAction = !firstFrame && inst->gameplayActionTimer > 0;
    bool endingInteraction = !firstFrame && !interactionAction && inst->gameplayAction != 0;
    bool absoluteInteraction = interactionAction
        && ghost_interaction_action_has_absolute_position(m->action);

    Vec3f pos;
    if (firstFrame || endingInteraction) {
        // The recorded route takes over as soon as the local action expires.
        vec3f_copy(pos, frame->pos);
    } else if (absoluteInteraction) {
        // Pole, tornado and whirlpool actions compute a world-space position.
        vec3f_copy(pos, m->pos);
    } else {
        // Preserve the offset from the previous recorded pose and add any
        // relative movement since then. This also carries platform displacement.
        for (s32 axis = 0; axis < 3; axis++) {
            pos[axis] = frame->pos[axis] + m->pos[axis] - inst->gameplayFramePos[axis];
        }
    }
    // Keep animation and torso collision data in the same coordinate space as
    // the gameplay position instead of freezing the first body pose.
    *gameplayBody = frame->body;
    gameplayBody->mirrorMario = false;
    f32 bodyOffset[3] = {
        pos[0] - frame->pos[0],
        pos[1] - frame->pos[1],
        pos[2] - frame->pos[2],
    };
    for (s32 axis = 0; axis < 3; axis++) {
        gameplayBody->torsoPos[axis] += bodyOffset[axis];
        gameplayBody->heldObjLastPosition[axis] += bodyOffset[axis];
    }
    vec3f_copy(inst->gameplayFramePos, frame->pos);
    vec3f_copy(inst->gameplayPos, pos);
    vec3f_copy(m->pos, pos);

    // Attack and hazard handlers use motion as well as position and action.
    // Restore the recorded values on ordinary playback frames, while leaving
    // the velocity produced by a local knockback or interaction in place for
    // the duration of that interaction action.
    if (firstFrame || !interactionAction) {
        vec3f_copy(m->vel, frame->vel);
        m->forwardVel = frame->forwardVel;
    }

    if (interactionAction) {
        // The custom gameplay update and contact handlers may have advanced the
        // built-in action (for example tornado -> twirling). Keep that current
        // action instead of restoring the action which started the interaction.
        action = m->action;
        inst->gameplayAction = action;
        inst->gameplayActionTimer--;
        // set_mario_action() initialized actionArg/actionState/actionTimer for
        // the interaction. Keep them while this local action is active.
    } else if (endingInteraction || firstFrame) {
        m->actionArg = 0;
        m->actionState = 0;
        m->actionTimer = 0;
        if (endingInteraction) { inst->gameplayAction = 0; }
    }
    m->prevAction = m->action;
    m->action = action;
    inst->gameplayRecordedAction = frame->action;

    if (!firstFrame) {
        // Keep cap pickups/losses while allowing the recording to drive attack
        // and other transient flags. Cap timers advance without playing music.
        const u32 capMask = MARIO_CAPS | MARIO_CAP_ON_HEAD | MARIO_CAP_IN_HAND;
        m->flags = (m->flags & capMask) | (frame->flags & ~capMask);
        if (m->capTimer > 0) { m->capTimer--; }
        if (m->capTimer == 0) {
            m->flags &= ~MARIO_SPECIAL_CAPS;
            if (!(m->flags & MARIO_CAPS)) { m->flags &= ~MARIO_CAP_ON_HEAD; }
        }
    }

    m->marioObj = inst->obj;
    m->marioBodyState = gameplayBody;
    gameplayBody->action = m->action;
    m->playerIndex = emu_ghost_gameplay_player_index();
    m->visibleToObjects = true;
    m->area = gCurrentArea;
    m->character = real->character;
    m->animation = real->animation;
    if (!firstFrame && !interactionAction && previousRecordedAction != frame->action) {
        ghost_play_recorded_action_voice(m, frame->action);
    }
    m->collidedObjInteractTypes = inst->obj->collidedObjInteractTypes;
    m->waterLevel = real->waterLevel;
    m->wall = NULL;
    m->ceil = NULL;
    if (firstFrame || !interactionAction) {
        vec3s_copy(m->faceAngle, frame->angle);
    }

    struct Surface *floor = NULL;
    m->floorHeight = find_floor(pos[0], pos[1], pos[2], &floor);
    m->floor = floor;
    return true;
}

static void ghost_apply_frame(struct EmuGhostInstance *inst, struct EmuGhostFrame *frame) {
    struct Object *obj = inst->obj;
    if (obj == NULL) { return; }

    // Gameplay state advances even if Mario's geo graph is temporarily
    // unavailable during an area transition; only rendering is suppressed.
    if (ghost_instance_is_gameplay(inst)) {
        if (!ghost_sync_gameplay(inst, frame)) {
            ghost_destroy_object(inst);
            return;
        }
    }
    struct GraphNode *geo = ghost_mario_geo();
    obj->header.gfx.sharedChild = geo;
    f32 *drawPos = ghost_instance_is_gameplay(inst) ? inst->gameplayPos : frame->pos;

    obj->oPosX = drawPos[0];
    obj->oPosY = drawPos[1];
    obj->oPosZ = drawPos[2];
    obj->oFaceAnglePitch = frame->angle[0];
    obj->oFaceAngleYaw = frame->angle[1];
    obj->oFaceAngleRoll = frame->angle[2];

    vec3f_copy(obj->header.gfx.pos, drawPos);
    vec3f_copy(obj->header.gfx.prevPos, drawPos);
    vec3s_copy(obj->header.gfx.angle, frame->angle);
    vec3s_copy(obj->header.gfx.prevAngle, frame->angle);
    vec3f_copy(obj->header.gfx.scale, frame->scale);
    vec3f_copy(obj->header.gfx.prevScale, frame->scale);
    obj->header.gfx.animInfo = frame->animInfo;

    obj->header.gfx.prevTimestamp = gGlobalTimer;
    obj->header.gfx.prevScaleTimestamp = gGlobalTimer;
    obj->header.gfx.prevShadowPosTimestamp = gGlobalTimer;
    obj->header.gfx.areaIndex = gCurrAreaIndex;
    obj->header.gfx.activeAreaIndex = gCurrAreaIndex;
    obj->header.gfx.node.flags |= GRAPH_RENDER_ACTIVE;
    obj->header.gfx.node.flags |= GRAPH_RENDER_HAS_ANIMATION;
    if (geo == NULL) { obj->header.gfx.node.flags &= ~GRAPH_RENDER_ACTIVE; }
    obj->activeFlags = ACTIVE_FLAG_ACTIVE | ACTIVE_FLAG_UNK8;
    obj->oDrawingDistance = EMU_GHOST_DRAW_DIST;

    // Body state used by the geo callbacks. The gameplay clone is solid and
    // opaque, matching its collision and AI interactions. Visual-only ghosts
    // stay translucent so they cannot be mistaken for real players.
    if (ghost_instance_is_gameplay(inst)) {
        inst->body = gBodyStates[emu_ghost_gameplay_player_index()];
        inst->body.modelState &= ~0x100;
        gBodyStates[emu_ghost_gameplay_player_index()].modelState = inst->body.modelState;
        inst->mario = gMarioStates[emu_ghost_gameplay_player_index()];
        inst->mario.marioBodyState = &gBodyStates[emu_ghost_gameplay_player_index()];
    } else {
        inst->body = frame->body;
        inst->body.modelState = 0x100 | EMU_GHOST_ALPHA;

        memset(&inst->mario, 0, sizeof(inst->mario));
        inst->mario.action = frame->action;
        inst->mario.flags = frame->flags;
        inst->mario.cap = frame->cap;
        inst->mario.capTimer = frame->capTimer;
        inst->mario.invincTimer = frame->invincTimer;
        inst->mario.marioBodyState = &inst->body;
        inst->mario.playerIndex = 0;

        // Visual ghosts have no live Mario behind them, so give them a
        // character and animation table for the shared geo callbacks.
        if (gMarioStates[0].character != NULL) {
            inst->mario.character = gMarioStates[0].character;
        }
        if (gMarioStates[0].animation != NULL) {
            inst->mario.animation = gMarioStates[0].animation;
        }
    }
}

  /////////////////
 // local ghost //
/////////////////

static void ghost_play_current(void) {
    if (sLocal.count == 0) { return; }
    if (sLocal.green && !ghost_player_slot_available()) {
        sLocal.playing = false;
        return;
    }
    sRecording = false;
    sRecordMode = EMU_GHOST_RECORD_NONE;
    ghost_reset_gameplay(&sLocal);
    sLocal.playing = true;
    sLocal.playFrame = 0;
    sPlayFrame = 0;
}

void emu_ghost_play(void) {
    if (sRecording) {
        emu_ghost_stop_recording();
        return;
    }
    ghost_play_current();
}

void emu_ghost_hide(void) {
    sLocal.playing = false;
    ghost_destroy_object(&sLocal);
}

bool emu_ghost_toggle_playback(void) {
    if (sRecording) {
        emu_ghost_stop_recording();
        return true;
    }
    if (sLocal.playing) {
        emu_ghost_hide();
        return false;
    }
    if (sLocal.count == 0) { return false; }
    ghost_play_current();
    return sLocal.playing;
}

u32 emu_ghost_play_frame(void) {
    return sLocal.playing ? sPlayFrame : 0;
}

  /////////////////////
 // developer ghost //
/////////////////////

bool emu_ghost_set_dev_track(struct EmuGhostFrame *frames, u32 count, u32 totalFrames, s16 levelNum, s16 areaIndex) {
    emu_dev_ghost_clear();
    if (frames == NULL || count == 0) {
        free(frames);
        return false;
    }

    sDev.frames = frames;
    sDev.count = count;
    sDev.capacity = count;
    sDev.totalFrames = (totalFrames != 0) ? totalFrames : count;
    sDev.levelNum = levelNum;
    sDev.areaIndex = areaIndex;
    sDev.playFrame = 0;
    return true;
}

void emu_dev_ghost_clear(void) {
    sDev.playing = false;
    ghost_destroy_object(&sDev);
    free(sDev.frames);
    sDev.frames = NULL;
    sDev.count = 0;
    sDev.capacity = 0;
    sDev.totalFrames = 0;
    sDev.playFrame = 0;
    sDev.levelNum = -1;
    sDev.areaIndex = -1;
}

void emu_dev_ghost_play(void) {
    if (sDev.count == 0) { return; }
    sDev.playing = true;
    sDev.playFrame = 0;
}

void emu_dev_ghost_hide(void) {
    sDev.playing = false;
    ghost_destroy_object(&sDev);
}

bool emu_dev_ghost_is_playing(void) { return sDev.playing; }
bool emu_dev_ghost_available(void)  { return sDev.count > 0; }
u32  emu_dev_ghost_frame_count(void) { return sDev.count; }
u32  emu_dev_ghost_total_frames(void) { return sDev.totalFrames; }
u32  emu_dev_ghost_play_frame(void) { return sDev.playing ? sDev.playFrame : 0; }

u32 emu_dev_ghost_frame_near(const f32 *pos, u32 hint) {
    if (sDev.count == 0 || pos == NULL) { return 0; }
    if (hint >= sDev.count) { hint = sDev.count - 1; }

    // The ghost moves forward, so searching a window around the last match keeps
    // this cheap and monotonic instead of scanning the whole track every frame.
    u32 best = hint;
    f32 bestDist = 1000000000.0f;
    u32 end = hint + 45;
    if (end > sDev.count) { end = sDev.count; }

    for (u32 i = hint; i < end; i++) {
        f32 dx = sDev.frames[i].pos[0] - pos[0];
        f32 dy = sDev.frames[i].pos[1] - pos[1];
        f32 dz = sDev.frames[i].pos[2] - pos[2];
        f32 dist = dx * dx + dy * dy + dz * dz;
        if (dist < bestDist) { bestDist = dist; best = i; }
    }
    return best;
}

  /////////////
 // ticking //
/////////////

static void ghost_tick_instance(struct EmuGhostInstance *inst) {
    if (!inst->playing) { return; }

    if (!ghost_area_matches(inst->levelNum, inst->areaIndex) || inst->count == 0) {
        ghost_destroy_object(inst);
        return;
    }

    if (!ghost_object_is_valid(inst)) {
        inst->obj = ghost_spawn_object(inst);
        if (inst->obj == NULL) { return; }
    }

    if (inst->playFrame >= inst->count) { inst->playFrame = 0; }
    ghost_apply_frame(inst, &inst->frames[inst->playFrame]);
    inst->playFrame++;
}

void emu_ghost_tick(void) {
    if (gCurrentArea == NULL || gMarioStates[0].marioObj == NULL) {
        if (sRecording) { emu_ghost_clear(); }
        else if (sLocal.playing) { ghost_destroy_object(&sLocal); }
        sLocal.gameplayRespawnPending = false;
        if (sDev.playing) { ghost_destroy_object(&sDev); }
        return;
    }

    if (sLocal.gameplayRespawnPending) {
        bool canRestart = !sRecording
            && ghost_area_matches(sLocal.levelNum, sLocal.areaIndex)
            && ghost_player_slot_available();
        sLocal.gameplayRespawnPending = false;
        sLocal.playing = canRestart;
        if (canRestart) {
            sLocal.playFrame = 0;
            sPlayFrame = 0;
        }
    }

    if (sRecording) {
        if (!ghost_blinx_area_current() && sRecordMode == EMU_GHOST_RECORD_BLINX) {
            // walked through a door, the level changed, or the area was rebuilt;
            // the recorded positions and exact snapshot are no longer applicable
            emu_ghost_clear();
        } else if (!ghost_area_matches(sRecordLevel, sRecordArea)) {
            // Direct/time-trial recording only needs the level and area check.
            emu_ghost_clear();
        } else if (!ghost_push_frame()) {
            emu_ghost_stop_recording();
        } else {
            sPlayFrame = sLocal.count;
            if (sLocal.count >= sTargetFrames) {
                emu_ghost_stop_recording();
            }
        }
    } else if (sLocal.playing) {
        if (sLocal.green && !ghost_player_slot_available()) {
            ghost_destroy_object(&sLocal);
        } else if (!ghost_area_matches(sLocal.levelNum, sLocal.areaIndex) || sLocal.count == 0) {
            ghost_destroy_object(&sLocal);
        } else {
            if (!ghost_object_is_valid(&sLocal)) {
                ghost_reset_gameplay(&sLocal);
                sLocal.obj = ghost_spawn_object(&sLocal);
            }
            if (sLocal.obj != NULL) {
                if (sPlayFrame >= sLocal.count) { sPlayFrame = 0; }
                sLocal.playFrame = sPlayFrame;
                ghost_apply_frame(&sLocal, &sLocal.frames[sPlayFrame]);
                sPlayFrame++;
            }
        }
    }

    ghost_tick_instance(&sDev);
}

  ////////////////////////
 // render integration //
////////////////////////

static struct EmuGhostInstance *ghost_instance_for(struct Object *obj) {
    if (obj == NULL) { return NULL; }
    if (sLocal.obj != NULL && obj == sLocal.obj) { return &sLocal; }
    if (sDev.obj != NULL && obj == sDev.obj) { return &sDev; }
    return NULL;
}

static bool ghost_gameplay_active(void) {
    return sLocal.playing && sLocal.green && sLocal.count > 0
        && ghost_area_matches(sLocal.levelNum, sLocal.areaIndex)
        && ghost_current_slot_available()
        && sLocal.obj != NULL && ghost_object_is_valid(&sLocal)
        && gMarioObjects[emu_ghost_gameplay_player_index()] == sLocal.obj
        && gMarioStates[emu_ghost_gameplay_player_index()].marioObj == sLocal.obj;
}

bool emu_ghost_has_gameplay_clone(void) {
    return ghost_gameplay_active();
}

struct Object *emu_ghost_gameplay_object(void) {
    return ghost_gameplay_active() ? sLocal.obj : NULL;
}

struct MarioState *emu_ghost_gameplay_state(void) {
    if (!ghost_gameplay_active() || !sLocal.gameplayInitialized) { return NULL; }
    return &gMarioStates[emu_ghost_gameplay_player_index()];
}

bool emu_ghost_is_gameplay_object(struct Object *obj) {
    return obj != NULL && obj == emu_ghost_gameplay_object();
}

bool emu_ghost_is_gameplay_state(struct MarioState *m) {
    return m != NULL && m == emu_ghost_gameplay_state();
}

bool emu_ghost_state_is_clone(struct MarioState *m) {
    if (m == NULL || m->spawnInfo != &sGhostSpawnInfo) { return false; }
    for (s32 i = 1; i < MAX_PLAYERS; i++) {
        if (m == &gMarioStates[i] && m->playerIndex == i) {
            return !gNetworkPlayers[i].connected;
        }
    }
    return false;
}

static void ghost_restart_after_death(void) {
    if (!ghost_instance_is_gameplay(&sLocal)) { return; }

    // A clone death is local to the replay. Drop only its object/state and
    // restart the route on the next ghost tick; the real player's lives,
    // inventory, camera, and save data are deliberately untouched.
    ghost_destroy_object(&sLocal);
    sLocal.green = true;
    sLocal.playing = false;
    sLocal.gameplayRespawnPending = true;
    sPlayFrame = 0;
}

void emu_ghost_begin_interaction(void) {
    sInteractionDepth++;
}

void emu_ghost_end_interaction(void) {
    if (sInteractionDepth > 0) { sInteractionDepth--; }
}

bool emu_ghost_interaction_is_active(void) {
    return sInteractionDepth != 0;
}

void emu_ghost_set_object_clone_marked(struct Object *obj, bool marked) {
    if (obj == NULL) { return; }
    if (marked) {
        obj->coopFlags |= EMU_GHOST_OBJ_CLONE_FLAG;
    } else {
        obj->coopFlags &= ~EMU_GHOST_OBJ_CLONE_FLAG;
    }
}

bool emu_ghost_object_is_clone_marked(struct Object *obj) {
    return obj != NULL && (obj->coopFlags & EMU_GHOST_OBJ_CLONE_FLAG) != 0;
}

void emu_ghost_process_interactions(void) {
    struct Object *obj = emu_ghost_gameplay_object();
    struct MarioState *m = emu_ghost_gameplay_state();
    if (obj == NULL || m == NULL) { return; }

    // This function is called from the world-update tail, not from the
    // clone's behavior command. Scope all three legacy globals explicitly so
    // handlers which use the `o` macro still operate on the clone's contacts.
    struct Object *savedCurrentObject = gCurrentObject;
    gCurrentObject = obj;
    m->collidedObjInteractTypes = obj->collidedObjInteractTypes;
    u32 actionBeforeInteractions = m->action;
    emu_ghost_begin_interaction();
    mario_process_ghost_interactions(m);
    emu_ghost_end_interaction();
    obj->collidedObjInteractTypes = m->collidedObjInteractTypes;

    // Interaction handlers can move Mario directly (knockback, player
    // separation, or object push-out). Keep the object used by the next
    // collision pass on that same position.
    obj->oPosX = m->pos[0];
    obj->oPosY = m->pos[1];
    obj->oPosZ = m->pos[2];
    vec3f_copy(obj->header.gfx.pos, m->pos);

    // Mario normally applies these counters while executing his action. The
    // replay does not run the full action loop, so run the same health update
    // once from the clone's native behavior instead of duplicating counter logic.
    update_mario_health(m);
    if (m->health <= 0) {
        ghost_restart_after_death();
        gCurrentObject = savedCurrentObject;
        return;
    }

    // Start or extend an interaction only when a contact actually changes the
    // action. A held action must be allowed to expire instead of restarting
    // itself every frame merely because it differs from the recorded pose.
    bool actionChangedByContact = m->action != actionBeforeInteractions;
    if (actionChangedByContact && m->action == sLocal.gameplayRecordedAction) {
        // Keep the old action identifier until the next sync so it can clear
        // the interaction offset and restore the recorded pose cleanly.
        sLocal.gameplayActionTimer = 0;
    } else if (actionChangedByContact && m->action != sLocal.gameplayRecordedAction) {
        if (sLocal.gameplayActionTimer == 0 || m->action != sLocal.gameplayAction) {
            sLocal.gameplayActionTimer = 30;
        }
        sLocal.gameplayAction = m->action;
    } else if (sLocal.gameplayActionTimer > 0 && m->action != sLocal.gameplayAction) {
        // The custom action update may have advanced to a supported follow-up.
        sLocal.gameplayAction = m->action;
    }
    gCurrentObject = savedCurrentObject;
}

const struct PlayerPalette *emu_ghost_player_palette_for(struct Object *obj) {
    struct EmuGhostInstance *inst = ghost_instance_for(obj);
    if (inst == &sDev) { return &sGoldGhostPalette; }
    if (inst == &sLocal && sLocal.green) { return &sGreenGhostPalette; }
    return NULL;
}

static s32 ghost_gameplay_object_slot(struct Object *obj) {
    if (ghost_object_is_gameplay_marker(obj)) {
        s32 slot = (s32)obj->oBehParams - 1;
        if (slot > 0 && slot < MAX_PLAYERS) { return slot; }
    }
    return ghost_player_index();
}

struct MarioBodyState *emu_ghost_body_state_for(struct Object *obj) {
    struct EmuGhostInstance *inst = ghost_instance_for(obj);
    if (inst == NULL) { return NULL; }
    if (inst == &sLocal && inst->green && inst->obj == obj) {
        // Gameplay collisions, enemy AI and geometry all use the same selected
        // body state. Private copies are only for visual-only ghost objects.
        return &gBodyStates[ghost_gameplay_object_slot(obj)];
    }
    return &inst->body;
}

struct MarioState *emu_ghost_mario_state_for(struct Object *obj) {
    struct EmuGhostInstance *inst = ghost_instance_for(obj);
    if (inst == NULL) { return NULL; }
    if (inst == &sLocal && inst->green && inst->obj == obj) {
        return &gMarioStates[ghost_gameplay_object_slot(obj)];
    }
    return &inst->mario;
}

void emu_ghost_status(char *out, u32 outSize) {
    if (out == NULL || outSize == 0) { return; }
    out[0] = '\0';

    if (sRecording) {
        snprintf(out, outSize, "REC %d/%d", (int)sLocal.count, (int)sTargetFrames);
    } else if (sLocal.playing && sLocal.count > 0) {
        snprintf(out, outSize, sLocal.green ? "GREEN GHOST %d/%d" : "GHOST %d/%d",
                 (int)sPlayFrame, (int)sLocal.count);
    } else if (sDev.playing && sDev.count > 0) {
        snprintf(out, outSize, "DEV GHOST %d/%d", (int)sDev.playFrame, (int)sDev.count);
    }
}
