#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "behavior_data.h"
#include "engine/graph_node.h"
#include "engine/math_util.h"
#include "game/area.h"
#include "game/game_init.h"
#include "game/level_update.h"
#include "game/mario_misc.h"
#include "game/object_list_processor.h"
#include "game/spawn_object.h"

#include "pc/configfile.h"
#include "pc/djui/djui.h"
#include "pc/network/network_player.h"
#include "pc/emulator/emu_ghost.h"

#define EMU_GHOST_FPS          30
#define EMU_GHOST_DEFAULT_SECONDS (3 * 60)
#define EMU_GHOST_MAX_SECONDS  (10 * 60)
#define EMU_GHOST_MAX_FRAMES   (EMU_GHOST_FPS * EMU_GHOST_MAX_SECONDS)
#define EMU_GHOST_ALPHA        0x98
#define EMU_GHOST_BEHPARAM     0x47480000 // 'GH'
#define EMU_GHOST_DRAW_DIST    20000.0f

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

static struct EmuGhostFrame *sFrames = NULL;
static u32 sFrameCount = 0;
static u32 sFrameCapacity = 0;
static u32 sTargetFrames = EMU_GHOST_FPS * EMU_GHOST_DEFAULT_SECONDS;

static bool sRecording = false;
static bool sPlaying = false;

static u32 sPlayFrame = 0;
static s16 sRecordLevel = -1;
static s16 sRecordArea = -1;

static struct Object *sGhostObject = NULL;

// body state and mario state handed to the Mario geo callbacks while the ghost
// is being drawn
static struct MarioBodyState sGhostBody;
static struct MarioState sGhostMario;

  ////////////////
 // recording  //
////////////////

static struct Object *ghost_mario_object(void) {
    struct MarioState *m = &gMarioStates[0];
    return m->marioObj;
}

static struct MarioBodyState *ghost_live_body_state(void) {
    struct MarioState *m = &gMarioStates[0];
    if (m->marioBodyState != NULL) { return m->marioBodyState; }
    return &gBodyStates[0];
}

static bool ghost_area_matches(void) {
    if (sRecordLevel < 0) { return false; }
    return sRecordLevel == gCurrLevelNum && sRecordArea == gCurrAreaIndex;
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

    frame->action     = m->action;
    frame->flags      = m->flags;
    frame->cap        = m->cap;
    frame->capTimer   = m->capTimer;
    frame->invincTimer = m->invincTimer;
}

static bool ghost_push_frame(void) {
    if (sFrameCount >= sFrameCapacity) {
        u32 newCapacity = (sFrameCapacity == 0) ? 512 : sFrameCapacity * 2;
        if (newCapacity > EMU_GHOST_MAX_FRAMES) { newCapacity = EMU_GHOST_MAX_FRAMES; }
        if (newCapacity <= sFrameCapacity) { return false; }

        struct EmuGhostFrame *grown = realloc(sFrames, sizeof(struct EmuGhostFrame) * newCapacity);
        if (grown == NULL) { return false; }
        sFrames = grown;
        sFrameCapacity = newCapacity;
    }

    ghost_capture_frame(&sFrames[sFrameCount]);
    sFrameCount++;
    return true;
}

bool emu_ghost_is_recording(void) { return sRecording; }
bool emu_ghost_is_playing(void)   { return sPlaying; }
bool emu_ghost_has_recording(void) { return sFrameCount > 0; }
u32  emu_ghost_frame_count(void)  { return sFrameCount; }

u32 emu_ghost_record_frame(void) {
    return sRecording ? sFrameCount : 0;
}

u32 emu_ghost_record_total(void) {
    return sTargetFrames;
}

bool emu_ghost_start_recording(void) {
    // nothing to record without a Mario in a level
    if (ghost_mario_object() == NULL || gCurrentArea == NULL || gDjuiInMainMenu) { return false; }

    u32 seconds = configEmuGhostLength;
    if (seconds < 1) { seconds = 1; }
    if (seconds > EMU_GHOST_MAX_SECONDS) { seconds = EMU_GHOST_MAX_SECONDS; }
    sTargetFrames = seconds * EMU_GHOST_FPS;

    emu_ghost_hide();

    sFrameCount = 0;
    sPlayFrame = 0;
    sRecordLevel = gCurrLevelNum;
    sRecordArea = gCurrAreaIndex;
    sRecording = true;

    // Size the buffer for the whole recording up front: a three minute ghost is
    // a few megabytes, and reallocating that mid-run would hitch the frame.
    if (sFrameCapacity < sTargetFrames) {
        struct EmuGhostFrame *grown = realloc(sFrames, sizeof(struct EmuGhostFrame) * sTargetFrames);
        if (grown == NULL) {
            sRecording = false;
            return false;
        }
        sFrames = grown;
        sFrameCapacity = sTargetFrames;
    }

    return true;
}

void emu_ghost_stop_recording(void) {
    if (!sRecording) { return; }
    sRecording = false;

    if (sFrameCount > 0) {
        // straight into the ghost, that is the whole point of recording
        emu_ghost_play();
    }
}

bool emu_ghost_toggle_recording(void) {
    if (sRecording) {
        emu_ghost_stop_recording();
        return false;
    }
    return emu_ghost_start_recording();
}

void emu_ghost_clear(void) {
    sRecording = false;
    emu_ghost_hide();
    sFrameCount = 0;
    sPlayFrame = 0;
    sRecordLevel = -1;
    sRecordArea = -1;
}

  ///////////////////
 // ghost object  //
///////////////////

static const BehaviorScript *ghost_behavior(void) {
    return bhvStaticObject;
}

static bool ghost_object_is_valid(void) {
    if (sGhostObject == NULL) { return false; }
    if (sGhostObject->behavior != ghost_behavior()) { return false; }
    if (sGhostObject->oBehParams != EMU_GHOST_BEHPARAM) { return false; }
    if (sGhostObject->activeFlags == ACTIVE_FLAG_DEACTIVATED) { return false; }
    if (sGhostObject->header.gfx.node.prev == NULL && sGhostObject->header.gfx.node.next == NULL) { return false; }
    return true;
}

static void ghost_destroy_object(void) {
    if (sGhostObject != NULL && ghost_object_is_valid()) {
        sGhostObject->activeFlags = ACTIVE_FLAG_DEACTIVATED;
    }
    sGhostObject = NULL;
}

static struct Object *ghost_spawn_object(void) {
    struct Object *obj = create_object(ghost_behavior());
    if (obj == NULL) { return NULL; }

    obj->oBehParams = EMU_GHOST_BEHPARAM;
    obj->oBehParams2ndByte = 0;
    obj->globalPlayerIndex = (gNetworkPlayerLocal != NULL) ? gNetworkPlayerLocal->globalIndex : 0;
    obj->oDrawingDistance = EMU_GHOST_DRAW_DIST;
    obj->oCollisionDistance = 0.0f;
    obj->oGraphYOffset = 0.0f;
    obj->oInteractType = 0;
    obj->oIntangibleTimer = -1;
    obj->oRoom = -1;
    obj->allowRemoteInteractions = FALSE;
    obj->hitboxRadius = 0.0f;
    obj->hitboxHeight = 0.0f;
    obj->hurtboxRadius = 0.0f;
    obj->hurtboxHeight = 0.0f;
    obj->header.gfx.node.flags |= GRAPH_RENDER_ACTIVE;
    obj->header.gfx.node.flags |= GRAPH_RENDER_HAS_ANIMATION;
    obj->header.gfx.areaIndex = gCurrAreaIndex;
    obj->header.gfx.activeAreaIndex = gCurrAreaIndex;
    obj->header.gfx.shadowInvisible = true;

    return obj;
}

// Mario's own geo graph, shared the same way the mirror room shares it.
static struct GraphNode *ghost_mario_geo(void) {
    struct Object *marioObj = ghost_mario_object();
    if (marioObj == NULL) { return NULL; }
    return marioObj->header.gfx.sharedChild;
}

static void ghost_apply_frame(struct EmuGhostFrame *frame) {
    struct Object *obj = sGhostObject;
    if (obj == NULL) { return; }

    struct GraphNode *geo = ghost_mario_geo();
    if (geo == NULL) {
        // the ghost cannot be drawn without Mario's geo (e.g. not in a level)
        obj->header.gfx.node.flags &= ~GRAPH_RENDER_ACTIVE;
        return;
    }

    obj->header.gfx.sharedChild = geo;

    obj->oPosX = frame->pos[0];
    obj->oPosY = frame->pos[1];
    obj->oPosZ = frame->pos[2];
    obj->oFaceAnglePitch = frame->angle[0];
    obj->oFaceAngleYaw = frame->angle[1];
    obj->oFaceAngleRoll = frame->angle[2];

    vec3f_copy(obj->header.gfx.pos, frame->pos);
    vec3f_copy(obj->header.gfx.prevPos, frame->pos);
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
    obj->activeFlags = ACTIVE_FLAG_ACTIVE | ACTIVE_FLAG_UNK8;
    obj->oDrawingDistance = EMU_GHOST_DRAW_DIST;

    // body state used by the geo callbacks, drawn translucent so the ghost
    // cannot be mistaken for a real Mario
    sGhostBody = frame->body;
    sGhostBody.modelState = 0x100 | EMU_GHOST_ALPHA;

    memset(&sGhostMario, 0, sizeof(sGhostMario));
    sGhostMario.action = frame->action;
    sGhostMario.flags = frame->flags;
    sGhostMario.cap = frame->cap;
    sGhostMario.capTimer = frame->capTimer;
    sGhostMario.invincTimer = frame->invincTimer;
    sGhostMario.marioBodyState = &sGhostBody;
    sGhostMario.playerIndex = 0;
}

  ////////////////
 // playback   //
////////////////

void emu_ghost_play(void) {
    if (sFrameCount == 0) { return; }
    sRecording = false;
    sPlaying = true;
    sPlayFrame = 0;
}

void emu_ghost_hide(void) {
    sPlaying = false;
    ghost_destroy_object();
}

bool emu_ghost_toggle_playback(void) {
    if (sPlaying) {
        emu_ghost_hide();
        return false;
    }
    if (sFrameCount == 0) { return false; }
    emu_ghost_play();
    return true;
}

u32 emu_ghost_play_frame(void) {
    return sPlaying ? sPlayFrame : 0;
}

void emu_ghost_tick(void) {
    if (gCurrentArea == NULL || gMarioStates[0].marioObj == NULL) {
        if (sRecording) { emu_ghost_clear(); }
        else if (sPlaying) { ghost_destroy_object(); }
        return;
    }

    if (sRecording) {
        if (!ghost_area_matches()) {
            // walked through a door or the level changed, the recording is no
            // longer applicable
            emu_ghost_clear();
            return;
        }

        if (!ghost_push_frame()) {
            emu_ghost_stop_recording();
            return;
        }

        if (sFrameCount >= sTargetFrames) {
            emu_ghost_stop_recording();
        }
        return;
    }

    if (!sPlaying) { return; }

    if (!ghost_area_matches() || sFrameCount == 0) {
        ghost_destroy_object();
        return;
    }

    if (!ghost_object_is_valid()) {
        sGhostObject = ghost_spawn_object();
        if (sGhostObject == NULL) { return; }
    }

    if (sPlayFrame >= sFrameCount) { sPlayFrame = 0; }
    ghost_apply_frame(&sFrames[sPlayFrame]);
    sPlayFrame++;
}

  ////////////////////////
 // render integration //
////////////////////////

struct MarioBodyState *emu_ghost_body_state_for(struct Object *obj) {
    if (obj == NULL || sGhostObject == NULL || obj != sGhostObject) { return NULL; }
    return &sGhostBody;
}

struct MarioState *emu_ghost_mario_state_for(struct Object *obj) {
    if (obj == NULL || sGhostObject == NULL || obj != sGhostObject) { return NULL; }
    return &sGhostMario;
}

void emu_ghost_status(char *out, u32 outSize) {
    if (out == NULL || outSize == 0) { return; }
    out[0] = '\0';

    if (sRecording) {
        snprintf(out, outSize, "REC %d/%d", (int)sFrameCount, (int)sTargetFrames);
    } else if (sPlaying && sFrameCount > 0) {
        snprintf(out, outSize, "GHOST %d/%d", (int)sPlayFrame, (int)sFrameCount);
    }
}
