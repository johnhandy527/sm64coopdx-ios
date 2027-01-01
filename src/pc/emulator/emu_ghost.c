#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "sm64.h"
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

#define EMU_GHOST_DEFAULT_SECONDS (3 * 60)
#define EMU_GHOST_MAX_SECONDS  (10 * 60)
#define EMU_GHOST_MAX_FRAMES   (EMU_GHOST_FPS * EMU_GHOST_MAX_SECONDS)
#define EMU_GHOST_ALPHA        0x98
#define EMU_GHOST_BEHPARAM     0x47484C00 // 'GHL' local ghost
#define EMU_DEV_GHOST_BEHPARAM 0x47484400 // 'GHD' developer ghost
#define EMU_GHOST_DRAW_DIST    20000.0f

// A ghost that is currently in the level. Two of these exist: the local ghost
// (what Record Ghost records) and the developer ghost (time trial).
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
};

static struct EmuGhostInstance sLocal = { .levelNum = -1, .areaIndex = -1, .behParams = EMU_GHOST_BEHPARAM };
static struct EmuGhostInstance sDev   = { .levelNum = -1, .areaIndex = -1, .behParams = EMU_DEV_GHOST_BEHPARAM };

// Developer ghosts are drawn red without changing any NetworkPlayer palette.
// Keeping this separate from the player palette is important: both ghosts use
// Mario's shared geo graph and can be visible in the same frame.
// Shades of red rather than one flat red, so the ghost keeps its shape and a
// readable cap emblem while never reading as a player's own ghost.
static const struct PlayerPalette sDevGhostPalette =
//  Overalls   Shirt      Gloves     Shoes      Hair       Skin       Cap        Emblem
{ { { 0xb0, 0x10, 0x10 }, { 0xff, 0x20, 0x20 }, { 0xff, 0x90, 0x90 }, { 0x70, 0x08, 0x08 },
    { 0x80, 0x10, 0x10 }, { 0xff, 0x70, 0x70 }, { 0xff, 0x20, 0x20 }, { 0xff, 0xff, 0xff } } };

static u32 sTargetFrames = EMU_GHOST_FPS * EMU_GHOST_DEFAULT_SECONDS;
static bool sRecording = false;

static u32 sPlayFrame = 0;
static s16 sRecordLevel = -1;
static s16 sRecordArea = -1;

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
bool emu_ghost_is_playing(void)   { return sLocal.playing; }
bool emu_ghost_has_recording(void) { return sLocal.count > 0; }
u32  emu_ghost_frame_count(void)  { return sLocal.count; }

u32 emu_ghost_record_frame(void) {
    return sRecording ? sLocal.count : 0;
}

u32 emu_ghost_record_total(void) {
    return sTargetFrames;
}

bool emu_ghost_start_recording(void) {
    u32 seconds = configEmuGhostLength;
    if (seconds < 1) { seconds = 1; }
    if (seconds > EMU_GHOST_MAX_SECONDS) { seconds = EMU_GHOST_MAX_SECONDS; }
    return emu_ghost_start_recording_limit(seconds * EMU_GHOST_FPS);
}

bool emu_ghost_start_recording_limit(u32 maxFrames) {
    // nothing to record without a Mario in a level
    if (ghost_mario_object() == NULL || gCurrentArea == NULL || gDjuiInMainMenu) { return false; }

    if (maxFrames < EMU_GHOST_FPS) { maxFrames = EMU_GHOST_FPS; }
    if (maxFrames > EMU_GHOST_MAX_FRAMES) { maxFrames = EMU_GHOST_MAX_FRAMES; }
    sTargetFrames = maxFrames;

    emu_ghost_hide();

    sLocal.count = 0;
    sPlayFrame = 0;
    sRecordLevel = gCurrLevelNum;
    sRecordArea = gCurrAreaIndex;
    sLocal.levelNum = sRecordLevel;
    sLocal.areaIndex = sRecordArea;
    sRecording = true;

    // Size the buffer for the whole recording up front: a three minute ghost is
    // a few megabytes, and reallocating that mid-run would hitch the frame.
    if (sLocal.capacity < sTargetFrames) {
        struct EmuGhostFrame *grown = realloc(sLocal.frames, sizeof(struct EmuGhostFrame) * sTargetFrames);
        if (grown == NULL) {
            sRecording = false;
            return false;
        }
        sLocal.frames = grown;
        sLocal.capacity = sTargetFrames;
    }

    return true;
}

void emu_ghost_stop_recording(void) {
    if (!sRecording) { return; }
    sRecording = false;

    if (sLocal.count > 0) {
        // straight into the ghost, that is the whole point of recording
        emu_ghost_play();
    }
}

void emu_ghost_stop_recording_no_play(void) {
    sRecording = false;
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
    sLocal.count = 0;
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

static const BehaviorScript *ghost_behavior(void) {
    return bhvStaticObject;
}

static bool ghost_object_is_valid(struct EmuGhostInstance *inst) {
    if (inst->obj == NULL) { return false; }
    if (inst->obj->behavior != ghost_behavior()) { return false; }
    if ((u32)inst->obj->oBehParams != inst->behParams) { return false; }
    if (inst->obj->activeFlags == ACTIVE_FLAG_DEACTIVATED) { return false; }
    if (inst->obj->header.gfx.node.prev == NULL && inst->obj->header.gfx.node.next == NULL) { return false; }
    return true;
}

static void ghost_destroy_object(struct EmuGhostInstance *inst) {
    if (inst->obj != NULL && ghost_object_is_valid(inst)) {
        inst->obj->activeFlags = ACTIVE_FLAG_DEACTIVATED;
    }
    inst->obj = NULL;
}

static struct Object *ghost_spawn_object(struct EmuGhostInstance *inst) {
    struct Object *obj = create_object(ghost_behavior());
    if (obj == NULL) { return NULL; }

    obj->oBehParams = (s32)inst->behParams;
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

static void ghost_apply_frame(struct EmuGhostInstance *inst, struct EmuGhostFrame *frame) {
    struct Object *obj = inst->obj;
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

    // the ghost has no live Mario behind it, so give it a character and anim
    // table too, otherwise the animation callbacks read through NULL
    if (gMarioStates[0].character != NULL) {
        inst->mario.character = gMarioStates[0].character;
    }
}

  /////////////////
 // local ghost //
/////////////////

void emu_ghost_play(void) {
    if (sLocal.count == 0) { return; }
    sRecording = false;
    sLocal.playing = true;
    sLocal.playFrame = 0;
    sPlayFrame = 0;
}

void emu_ghost_hide(void) {
    sLocal.playing = false;
    ghost_destroy_object(&sLocal);
}

bool emu_ghost_toggle_playback(void) {
    if (sLocal.playing) {
        emu_ghost_hide();
        return false;
    }
    if (sLocal.count == 0) { return false; }
    emu_ghost_play();
    return true;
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
        if (sDev.playing) { ghost_destroy_object(&sDev); }
        return;
    }

    if (sRecording) {
        if (!ghost_area_matches(sRecordLevel, sRecordArea)) {
            // walked through a door or the level changed, the recording is no
            // longer applicable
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
        if (!ghost_area_matches(sLocal.levelNum, sLocal.areaIndex) || sLocal.count == 0) {
            ghost_destroy_object(&sLocal);
        } else {
            if (!ghost_object_is_valid(&sLocal)) {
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

const struct PlayerPalette *emu_ghost_player_palette_for(struct Object *obj) {
    struct EmuGhostInstance *inst = ghost_instance_for(obj);
    return (inst == &sDev) ? &sDevGhostPalette : NULL;
}

struct MarioBodyState *emu_ghost_body_state_for(struct Object *obj) {
    struct EmuGhostInstance *inst = ghost_instance_for(obj);
    if (inst == NULL) { return NULL; }
    return &inst->body;
}

struct MarioState *emu_ghost_mario_state_for(struct Object *obj) {
    struct EmuGhostInstance *inst = ghost_instance_for(obj);
    if (inst == NULL) { return NULL; }
    return &inst->mario;
}

void emu_ghost_status(char *out, u32 outSize) {
    if (out == NULL || outSize == 0) { return; }
    out[0] = '\0';

    if (sRecording) {
        snprintf(out, outSize, "REC %d/%d", (int)sLocal.count, (int)sTargetFrames);
    } else if (sLocal.playing && sLocal.count > 0) {
        snprintf(out, outSize, "GHOST %d/%d", (int)sPlayFrame, (int)sLocal.count);
    } else if (sDev.playing && sDev.count > 0) {
        snprintf(out, outSize, "DEV GHOST %d/%d", (int)sDev.playFrame, (int)sDev.count);
    }
}
