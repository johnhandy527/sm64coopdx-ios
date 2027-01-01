#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "types.h"
#include "game/area.h"
#include "game/camera.h"
#include "game/display.h"
#include "game/game_init.h"
#include "game/level_update.h"
#include "game/mario_misc.h"
#include "game/object_list_processor.h"
#include "game/obj_behaviors_2.h"
#include "game/rendering_graph_node.h"
#include "engine/behavior_script.h"
#include "engine/geo_layout.h"

#include "pc/djui/djui.h"
#include "pc/fs/fs.h"
#include "pc/platform.h"
#include "pc/emulator/emu_state.h"
#include "pc/emulator/emu_ghost.h"

struct EmuStateHeader {
    u32 magic;
    u32 version;
    u32 size;      // total blob size, including this header
    u32 checksum;  // FNV-1a over everything after the header
    s16 levelNum;
    s16 areaIndex;
    s16 actNum;
    s16 courseNum;
    s16 saveFileNum;
    s16 playMode;
    u16 numPlayers;
    u16 objectCapacity;
    u32 globalTimer;
    u32 session;        // launch that captured the state, see emu_state_session()
    u32 areaGeneration; // which build of the area, see emu_state_note_area_built()
};

// Everything that is not a big array lives here, in one struct, so adding a
// counter later only touches one place.
struct EmuStateMisc {
    u16 rngSeed;
    u16 areaUpdateCounter;
    s16 ttcSpeedSetting;
    u16 ghostPlaybackFlags; // bit 0: playing, bit 1: green gameplay clone
    u32 globalTimer;
    u32 ghostPlaybackFrame; // next local-ghost frame to apply
};

// The object list sentinels, the free list head and the render graph's object
// list head all live outside gObjectPool but point into it (and the pool's own
// links point back at them). They have to travel with the pool, or a restore
// leaves the lists inconsistent with the restored objects: the next spawn can
// hand out a live object, or a live object drops off every update list.
struct EmuStateObjectRoots {
    struct ObjectNode lists[NUM_OBJ_LISTS];
    struct ObjectNode freeList;
    struct GraphNode *objGraphChildren;
    struct Object *marioObject;
    struct Object *marioObjects[MAX_PLAYERS];
};

// object pool is huge, do not put it on the stack
static struct Object sObjectScratch[OBJECT_POOL_CAPACITY];

// A state holds raw pointers (into the level pool, collision data, behavior
// scripts, animation tables). Matching the level and area is not enough for
// them to be valid: after a relaunch ASLR moves everything, and leaving and
// re-entering an area (or dying and respawning) rebuilds it. So every state
// records the launch and the area build it came from, and is refused anywhere
// else.
static u32 sSessionId = 0;
static u32 sAreaGeneration = 0;

static u32 emu_state_session(void) {
    if (sSessionId == 0) {
        // not cryptographic, only has to differ between launches
        sSessionId = (u32)time(NULL) ^ (u32)(uintptr_t)&sSessionId;
        if (sSessionId == 0) { sSessionId = 1; }
    }
    return sSessionId;
}

void emu_state_note_area_built(void) {
    sAreaGeneration++;
}

u32 emu_state_area_generation(void) {
    return sAreaGeneration;
}

static u32 emu_state_payload_size(void) {
    u32 size = 0;
    size += MAX_PLAYERS * sizeof(struct MarioState);
    size += MAX_PLAYERS * sizeof(struct MarioBodyState);
    size += MAX_PLAYERS * sizeof(struct PlayerCameraState);
    size += sizeof(struct LakituState);
    size += sizeof(struct Camera);
    size += sizeof(struct HudDisplay);
    size += OBJECT_POOL_CAPACITY * sizeof(struct Object);
    size += sizeof(struct EmuStateObjectRoots);
    size += sizeof(struct EmuStateMisc);
    return size;
}

u32 emu_state_get_size(void) {
    return sizeof(struct EmuStateHeader) + emu_state_payload_size();
}

static u32 emu_state_checksum(const u8 *data, u32 size) {
    u32 hash = 2166136261u;
    for (u32 i = 0; i < size; i++) {
        hash ^= data[i];
        hash *= 16777619u;
    }
    return hash;
}

static void emu_copy_out(u8 **cursor, const void *src, u32 size) {
    memcpy(*cursor, src, size);
    *cursor += size;
}

static void emu_copy_in(const u8 **cursor, void *dst, u32 size) {
    memcpy(dst, *cursor, size);
    *cursor += size;
}

bool emu_state_in_game(void) {
    if (gDjuiInMainMenu) { return false; }
    if (gCurrentArea == NULL) { return false; }
    if (gMarioStates[0].marioObj == NULL) { return false; }
    return true;
}

static bool emu_state_can_capture_now(void) {
    if (!emu_state_in_game()) { return false; }
    // Never snapshot a half built area, the pool is being rewritten
    if (sCurrPlayMode != PLAY_MODE_NORMAL && sCurrPlayMode != PLAY_MODE_PAUSED) { return false; }
    return true;
}

static void emu_state_write(u8 *blob) {
    u32 total = emu_state_get_size();

    struct EmuStateHeader *header = (struct EmuStateHeader *)blob;
    memset(header, 0, sizeof(*header));
    header->magic          = EMU_STATE_MAGIC;
    header->version        = EMU_STATE_VERSION;
    header->size           = total;
    header->levelNum       = gCurrLevelNum;
    header->areaIndex      = gCurrAreaIndex;
    header->actNum         = gCurrActNum;
    header->courseNum      = gCurrCourseNum;
    header->saveFileNum    = gCurrSaveFileNum;
    header->playMode       = sCurrPlayMode;
    header->numPlayers     = MAX_PLAYERS;
    header->objectCapacity = OBJECT_POOL_CAPACITY;
    header->globalTimer    = gGlobalTimer;
    header->session        = emu_state_session();
    header->areaGeneration = sAreaGeneration;

    u8 *cursor = blob + sizeof(*header);
    emu_copy_out(&cursor, gMarioStates,        MAX_PLAYERS * sizeof(struct MarioState));
    emu_copy_out(&cursor, gBodyStates,         MAX_PLAYERS * sizeof(struct MarioBodyState));
    emu_copy_out(&cursor, gPlayerCameraState,  MAX_PLAYERS * sizeof(struct PlayerCameraState));
    emu_copy_out(&cursor, &gLakituState,       sizeof(struct LakituState));
    if (gCamera != NULL) {
        emu_copy_out(&cursor, gCamera,         sizeof(struct Camera));
    } else {
        memset(cursor, 0, sizeof(struct Camera));
        cursor += sizeof(struct Camera);
    }
    emu_copy_out(&cursor, &gHudDisplay,        sizeof(struct HudDisplay));
    emu_copy_out(&cursor, gObjectPool,         OBJECT_POOL_CAPACITY * sizeof(struct Object));

    struct EmuStateObjectRoots roots;
    memset(&roots, 0, sizeof(roots));
    memcpy(roots.lists, gObjectListArray, sizeof(roots.lists));
    roots.freeList         = gFreeObjectList;
    roots.objGraphChildren = gObjParentGraphNode.children;
    roots.marioObject      = gMarioObject;
    memcpy(roots.marioObjects, gMarioObjects, sizeof(roots.marioObjects));
    emu_copy_out(&cursor, &roots, sizeof(roots));

    bool ghostPlaying = false;
    bool ghostGreen = false;
    u32 ghostFrame = 0;
    emu_ghost_get_playback_state(&ghostPlaying, &ghostGreen, &ghostFrame);

    struct EmuStateMisc misc;
    memset(&misc, 0, sizeof(misc));
    misc.rngSeed           = random_get_seed();
    misc.areaUpdateCounter = gAreaUpdateCounter;
    misc.ttcSpeedSetting   = gTTCSpeedSetting;
    misc.ghostPlaybackFlags = (ghostPlaying ? 0x01 : 0) | (ghostGreen ? 0x02 : 0);
    misc.globalTimer       = gGlobalTimer;
    misc.ghostPlaybackFrame = ghostFrame;
    emu_copy_out(&cursor, &misc, sizeof(misc));

    header->checksum = emu_state_checksum(blob + sizeof(*header), total - sizeof(*header));
}

u8 *emu_state_capture(u32 *outSize) {
    if (!emu_state_can_capture_now()) { return NULL; }

    u32 total = emu_state_get_size();
    u8 *blob = malloc(total);
    if (blob == NULL) { return NULL; }

    emu_state_write(blob);

    if (outSize != NULL) { *outSize = total; }
    return blob;
}

u32 emu_state_capture_into(u8 *buffer, u32 bufferSize) {
    if (buffer == NULL) { return 0; }
    if (bufferSize < emu_state_get_size()) { return 0; }
    if (!emu_state_can_capture_now()) { return 0; }

    emu_state_write(buffer);
    return emu_state_get_size();
}

static enum EmuStateResult emu_state_restore(const u8 *blob, u32 size, bool verifyChecksum) {
    if (blob == NULL || size < sizeof(struct EmuStateHeader)) { return EMU_STATE_ERR_BAD_STATE; }

    const struct EmuStateHeader *header = (const struct EmuStateHeader *)blob;
    if (header->magic != EMU_STATE_MAGIC)   { return EMU_STATE_ERR_BAD_STATE; }
    if (header->version != EMU_STATE_VERSION) { return EMU_STATE_ERR_BAD_STATE; }
    if (header->size != size)               { return EMU_STATE_ERR_BAD_STATE; }
    if (header->size != emu_state_get_size()) { return EMU_STATE_ERR_BAD_STATE; }

    if (verifyChecksum) {
        u32 expect = emu_state_checksum(blob + sizeof(*header), size - sizeof(*header));
        if (expect != header->checksum) { return EMU_STATE_ERR_BAD_STATE; }
    }
    if (!emu_state_in_game())       { return EMU_STATE_ERR_NOT_IN_GAME; }

    // Pointer bearing data only survives if we are in the same geometry
    if (header->levelNum != gCurrLevelNum || header->areaIndex != gCurrAreaIndex) {
        return EMU_STATE_ERR_WRONG_PLACE;
    }

    // ...and only in the launch and the build of that area that produced them
    if (header->session != emu_state_session() || header->areaGeneration != sAreaGeneration) {
        return EMU_STATE_ERR_STALE;
    }

    gCurrActNum    = header->actNum;
    gCurrCourseNum = header->courseNum;
    gCurrSaveFileNum = header->saveFileNum;
    gGlobalTimer   = header->globalTimer;

    // Deserialize objects into scratch first so a truncated blob cannot leave
    // the live pool half restored.
    const u8 *cursor = blob + sizeof(*header);

    emu_copy_in(&cursor, gMarioStates,       MAX_PLAYERS * sizeof(struct MarioState));
    emu_copy_in(&cursor, gBodyStates,        MAX_PLAYERS * sizeof(struct MarioBodyState));
    emu_copy_in(&cursor, gPlayerCameraState, MAX_PLAYERS * sizeof(struct PlayerCameraState));
    emu_copy_in(&cursor, &gLakituState,      sizeof(struct LakituState));
    if (gCamera != NULL) {
        emu_copy_in(&cursor, gCamera,        sizeof(struct Camera));
    } else {
        cursor += sizeof(struct Camera);
    }
    emu_copy_in(&cursor, &gHudDisplay,       sizeof(struct HudDisplay));
    emu_copy_in(&cursor, sObjectScratch,     OBJECT_POOL_CAPACITY * sizeof(struct Object));

    struct EmuStateObjectRoots roots;
    emu_copy_in(&cursor, &roots, sizeof(roots));

    struct EmuStateMisc misc;
    emu_copy_in(&cursor, &misc, sizeof(misc));
    emu_ghost_restore_playback_state((misc.ghostPlaybackFlags & 0x01) != 0,
                                     (misc.ghostPlaybackFlags & 0x02) != 0,
                                     misc.ghostPlaybackFrame);

    // commit objects together with every list root that points into them
    memcpy(gObjectPool, sObjectScratch, sizeof(sObjectScratch));
    memcpy(gObjectListArray, roots.lists, sizeof(roots.lists));
    gObjectLists = gObjectListArray;
    gFreeObjectList = roots.freeList;
    gObjParentGraphNode.children = roots.objGraphChildren;
    gMarioObject = roots.marioObject;
    memcpy(gMarioObjects, roots.marioObjects, sizeof(roots.marioObjects));

    random_set_seed(misc.rngSeed);
    gAreaUpdateCounter = misc.areaUpdateCounter;
    gTTCSpeedSetting   = misc.ttcSpeedSetting;

    // Never restore a transient play mode, it can leave the game stuck in a
    // transition that will never finish.
    sCurrPlayMode = PLAY_MODE_NORMAL;

    // Throw away render interpolation so the first frame after the jump does not
    // slide every object in from its old position.
    geo_clear_interp_data();
    skip_camera_interpolation();
    emu_ghost_on_state_restored();
    obj_clear_attack_sources();

    return EMU_STATE_OK;
}

enum EmuStateResult emu_state_apply(const u8 *blob, u32 size) {
    return emu_state_restore(blob, size, true);
}

enum EmuStateResult emu_state_apply_fast(const u8 *blob, u32 size) {
    return emu_state_restore(blob, size, false);
}

void emu_state_free(u8 *blob) {
    free(blob);
}

static void emu_state_dir(char *out, u32 outSize) {
    snprintf(out, outSize, "%ssavestates", fs_get_write_path(""));
}

static const char *emu_state_slot_path(s32 slot) {
    static char buf[SYS_MAX_PATH];
    char dir[SYS_MAX_PATH];
    emu_state_dir(dir, sizeof(dir));
    snprintf(buf, sizeof(buf), "%s/slot%d.st", dir, (int)slot);
    return buf;
}

bool emu_state_slot_exists(s32 slot) {
    FILE *f = fopen(emu_state_slot_path(slot), "rb");
    if (f == NULL) { return false; }
    fclose(f);
    return true;
}

void emu_state_delete_slot(s32 slot) {
    remove(emu_state_slot_path(slot));
}

void emu_state_slot_name(s32 slot, char *out, u32 outSize) {
    snprintf(out, outSize, "SLOT %d", (int)(slot + 1));
}

enum EmuStateResult emu_state_save_slot(s32 slot) {
    if (slot < 0 || slot >= EMU_STATE_SLOT_COUNT) { return EMU_STATE_ERR_IO; }

    u32 size = 0;
    u8 *blob = emu_state_capture(&size);
    if (blob == NULL) { return EMU_STATE_ERR_NOT_IN_GAME; }

    char dir[SYS_MAX_PATH];
    emu_state_dir(dir, sizeof(dir));
    fs_sys_mkdir(dir);

    FILE *f = fopen(emu_state_slot_path(slot), "wb");
    if (f == NULL) {
        emu_state_free(blob);
        return EMU_STATE_ERR_IO;
    }
    size_t written = fwrite(blob, 1, size, f);
    fclose(f);
    emu_state_free(blob);

    return (written == size) ? EMU_STATE_OK : EMU_STATE_ERR_IO;
}

enum EmuStateResult emu_state_load_slot(s32 slot) {
    if (slot < 0 || slot >= EMU_STATE_SLOT_COUNT) { return EMU_STATE_ERR_IO; }

    FILE *f = fopen(emu_state_slot_path(slot), "rb");
    if (f == NULL) { return EMU_STATE_ERR_EMPTY_SLOT; }

    fseek(f, 0, SEEK_END);
    long length = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (length <= 0) {
        fclose(f);
        return EMU_STATE_ERR_BAD_STATE;
    }

    u8 *blob = malloc((size_t)length);
    if (blob == NULL) {
        fclose(f);
        return EMU_STATE_ERR_IO;
    }

    size_t read = fread(blob, 1, (size_t)length, f);
    fclose(f);

    enum EmuStateResult result;
    if (read != (size_t)length) {
        result = EMU_STATE_ERR_IO;
    } else {
        result = emu_state_apply(blob, (u32)length);
    }

    emu_state_free(blob);
    return result;
}

const char *emu_state_result_string(enum EmuStateResult result) {
    switch (result) {
        case EMU_STATE_OK:              return "OK";
        case EMU_STATE_ERR_NOT_IN_GAME: return "NOT IN A LEVEL";
        case EMU_STATE_ERR_BAD_STATE:   return "STATE IS CORRUPT";
        case EMU_STATE_ERR_WRONG_PLACE: return "WRONG LEVEL OR AREA";
        case EMU_STATE_ERR_EMPTY_SLOT:  return "SLOT IS EMPTY";
        case EMU_STATE_ERR_IO:          return "FILE ERROR";
        case EMU_STATE_ERR_BUSY:        return "BUSY";
        case EMU_STATE_ERR_STALE:       return "STATE IS FROM AN EARLIER VISIT";
        default:                        return "UNKNOWN ERROR";
    }
}
