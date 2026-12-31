#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "game/mario.h"
#include "game/game_init.h"
#include "game/level_update.h"
#include "game/object_list_processor.h"
#include "pc/fs/fs.h"
#include "pc/emulator/emu_ghost.h"
#include "pc/emulator/emu_ghost_file.h"

#define EMU_GHOST_POS_SCALE 4.0f

#pragma pack(1)
struct EmuGhostFileHeader {
    char magic[4];
    u16 version;
    u16 headerSize;
    s16 levelNum;
    s16 areaIndex;
    s16 actNum;
    u16 fps;
    u32 frameCount;
    u32 totalFrames;
    f32 origin[3];
    u32 checksum;
    char author[24];
};

// 16 bytes: position at 1/4 unit around the header origin, heading, and the
// animation the pose was in, which is all the renderer needs to rebuild a
// believable Mario.
struct EmuGhostFileFrame {
    s16 x;
    s16 y;
    s16 z;
    s16 yaw;
    s16 animID;
    u8 animFrame;
    u8 flags;
    u32 reserved;
};
#pragma pack()

#define EMU_GHOST_FLAG_AIRBORNE 0x01

static u32 ghost_file_checksum(const u8 *data, u32 size) {
    u32 hash = 2166136261u;
    for (u32 i = 0; i < size; i++) {
        hash ^= data[i];
        hash *= 16777619u;
    }
    return hash;
}

void emu_ghost_file_dir(char *out, u32 outSize) {
    snprintf(out, outSize, "%sghosts", fs_get_write_path(""));
}

void emu_ghost_file_dev_path(char *out, u32 outSize, s16 levelNum, s16 areaIndex) {
    char dir[SYS_MAX_PATH];
    emu_ghost_file_dir(dir, sizeof(dir));
    snprintf(out, outSize, "%s/dev_%d_%d%s", dir, (int)levelNum, (int)areaIndex, EMU_GHOST_FILE_EXT);
}

bool emu_ghost_file_save(const char *path, const struct EmuGhostFrame *frames, u32 count,
                         u32 totalFrames, s16 levelNum, s16 areaIndex, const char *author) {
    if (path == NULL || frames == NULL || count == 0) { return false; }

    u32 dataSize = count * (u32)sizeof(struct EmuGhostFileFrame);
    u8 *data = malloc(dataSize);
    if (data == NULL) { return false; }

    // store relative to the first frame so a level far from the origin still
    // fits in 16 bits at 1/4 unit precision
    f32 origin[3] = { frames[0].pos[0], frames[0].pos[1], frames[0].pos[2] };

    for (u32 i = 0; i < count; i++) {
        struct EmuGhostFileFrame *out = &((struct EmuGhostFileFrame *)data)[i];
        memset(out, 0, sizeof(*out));
        out->x = (s16)((frames[i].pos[0] - origin[0]) * EMU_GHOST_POS_SCALE);
        out->y = (s16)((frames[i].pos[1] - origin[1]) * EMU_GHOST_POS_SCALE);
        out->z = (s16)((frames[i].pos[2] - origin[2]) * EMU_GHOST_POS_SCALE);
        out->yaw = frames[i].angle[1];
        out->animID = frames[i].animInfo.animID;
        out->animFrame = (u8)(frames[i].animInfo.animFrame & 0xFF);
        out->flags = 0;
    }

    struct EmuGhostFileHeader header;
    memset(&header, 0, sizeof(header));
    memcpy(header.magic, EMU_GHOST_FILE_MAGIC, 4);
    header.version     = EMU_GHOST_FILE_VERSION;
    header.headerSize  = (u16)sizeof(header);
    header.levelNum    = levelNum;
    header.areaIndex   = areaIndex;
    header.fps         = EMU_GHOST_FPS;
    header.frameCount  = count;
    header.totalFrames = (totalFrames != 0) ? totalFrames : count;
    header.origin[0]   = origin[0];
    header.origin[1]   = origin[1];
    header.origin[2]   = origin[2];
    header.checksum    = ghost_file_checksum(data, dataSize);
    if (author != NULL) {
        strncpy(header.author, author, sizeof(header.author) - 1);
    }

    char dir[SYS_MAX_PATH];
    emu_ghost_file_dir(dir, sizeof(dir));
    fs_sys_mkdir(dir);

    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        free(data);
        return false;
    }

    bool ok = (fwrite(&header, sizeof(header), 1, f) == 1)
           && (fwrite(data, 1, dataSize, f) == dataSize);
    fclose(f);
    free(data);
    return ok;
}

// Resolves an animation id into the animation data the geo graph animates.
// set_mario_animation() writes through a MarioState's object, so a scratch pair
// is used to borrow Mario's own animation table.
static struct Object sAnimScratchObj;
static struct MarioState sAnimScratch;

static struct Animation *ghost_resolve_anim(s16 animID) {
    if (gMarioStates[0].animation == NULL) { return NULL; }

    memset(&sAnimScratch, 0, sizeof(sAnimScratch));
    sAnimScratch.marioObj = &sAnimScratchObj;
    sAnimScratch.animation = gMarioStates[0].animation;
    sAnimScratchObj.header.gfx.animInfo.animID = -1;
    sAnimScratchObj.header.gfx.animInfo.curAnim = NULL;

    set_mario_animation(&sAnimScratch, animID);
    return sAnimScratchObj.header.gfx.animInfo.curAnim;
}

struct EmuGhostFrame *emu_ghost_file_parse(const u8 *data, u32 size, u32 *outCount,
                                          u32 *outTotalFrames, s16 *outLevelNum, s16 *outAreaIndex) {
    if (data == NULL || size < sizeof(struct EmuGhostFileHeader)) { return NULL; }

    struct EmuGhostFileHeader header;
    memcpy(&header, data, sizeof(header));

    if (memcmp(header.magic, EMU_GHOST_FILE_MAGIC, 4) != 0) { return NULL; }
    if (header.version != EMU_GHOST_FILE_VERSION) { return NULL; }
    if (header.headerSize != sizeof(struct EmuGhostFileHeader)) { return NULL; }
    if (header.fps != EMU_GHOST_FPS) { return NULL; }
    if (header.frameCount == 0) { return NULL; }
    // bound the count by the bytes actually present before multiplying, so a
    // huge count cannot wrap dataSize and slip past the size check
    if (header.frameCount > (size - sizeof(header)) / sizeof(struct EmuGhostFileFrame)) { return NULL; }

    u32 dataSize = header.frameCount * (u32)sizeof(struct EmuGhostFileFrame);
    if (size < sizeof(header) + dataSize) { return NULL; }

    const u8 *frameData = data + sizeof(header);
    if (ghost_file_checksum(frameData, dataSize) != header.checksum) { return NULL; }

    struct EmuGhostFrame *frames = malloc(sizeof(struct EmuGhostFrame) * header.frameCount);
    if (frames == NULL) { return NULL; }
    memset(frames, 0, sizeof(struct EmuGhostFrame) * header.frameCount);

    for (u32 i = 0; i < header.frameCount; i++) {
        const struct EmuGhostFileFrame *in = &((const struct EmuGhostFileFrame *)frameData)[i];
        struct EmuGhostFrame *out = &frames[i];

        out->pos[0] = header.origin[0] + (in->x / EMU_GHOST_POS_SCALE);
        out->pos[1] = header.origin[1] + (in->y / EMU_GHOST_POS_SCALE);
        out->pos[2] = header.origin[2] + (in->z / EMU_GHOST_POS_SCALE);
        out->angle[0] = 0;
        out->angle[1] = in->yaw;
        out->angle[2] = 0;
        out->scale[0] = 1.0f;
        out->scale[1] = 1.0f;
        out->scale[2] = 1.0f;

        out->animInfo.animID = in->animID;
        out->animInfo.curAnim = ghost_resolve_anim(in->animID);
        out->animInfo.animFrame = in->animFrame;
        out->animInfo.prevAnimFrame = in->animFrame;
        out->animInfo.animFrameAccelAssist = (s32)in->animFrame << 16;
        out->animInfo.animAccel = 0;

        // A neutral body state: normal cap, no special eyes or hands, and the
        // same default lighting as a freshly spawned Mario. The file format is
        // a position track, not a full pose archive.
        out->body.capState = 0;
        out->body.eyeState = 0;
        out->body.handState = 0;
        out->body.modelState = 0;
        out->body.shadeR = 127;
        out->body.shadeG = 127;
        out->body.shadeB = 127;
        out->body.lightR = 255;
        out->body.lightG = 255;
        out->body.lightB = 255;
    }

    if (outCount != NULL) { *outCount = header.frameCount; }
    if (outTotalFrames != NULL) { *outTotalFrames = header.totalFrames; }
    if (outLevelNum != NULL) { *outLevelNum = header.levelNum; }
    if (outAreaIndex != NULL) { *outAreaIndex = header.areaIndex; }
    return frames;
}

struct EmuGhostFrame *emu_ghost_file_load(const char *path, u32 *outCount, u32 *outTotalFrames,
                                          s16 *outLevelNum, s16 *outAreaIndex) {
    if (path == NULL) { return NULL; }

    FILE *f = fopen(path, "rb");
    if (f == NULL) { return NULL; }

    fseek(f, 0, SEEK_END);
    long length = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (length <= 0) {
        fclose(f);
        return NULL;
    }

    u8 *data = malloc((size_t)length);
    if (data == NULL) {
        fclose(f);
        return NULL;
    }

    size_t read = fread(data, 1, (size_t)length, f);
    fclose(f);

    struct EmuGhostFrame *frames = NULL;
    if (read == (size_t)length) {
        frames = emu_ghost_file_parse(data, (u32)length, outCount, outTotalFrames, outLevelNum, outAreaIndex);
    }

    free(data);
    return frames;
}
