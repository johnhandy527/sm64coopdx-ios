#include <string.h>

#include "types.h"
#include "course_table.h"
#include "game/save_file.h"
#include "game/level_update.h"
#include "buffers/buffers.h"
#include "pc/network/network.h"
#include "pc/utils/misc.h"
#include "pc/save_file_perfect.h"

// Every progress bit a finished file has. The cap-on-ground flags are
// deliberately absent: they mean "Mario lost his cap", not "owns every cap".
#define PERFECT_FLAGS ( \
    SAVE_FLAG_FILE_EXISTS | \
    SAVE_FLAG_HAVE_WING_CAP | SAVE_FLAG_HAVE_METAL_CAP | SAVE_FLAG_HAVE_VANISH_CAP | \
    SAVE_FLAG_HAVE_KEY_1 | SAVE_FLAG_HAVE_KEY_2 | \
    SAVE_FLAG_UNLOCKED_BASEMENT_DOOR | SAVE_FLAG_UNLOCKED_UPSTAIRS_DOOR | \
    SAVE_FLAG_DDD_MOVED_BACK | SAVE_FLAG_MOAT_DRAINED | \
    SAVE_FLAG_UNLOCKED_PSS_DOOR | SAVE_FLAG_UNLOCKED_WF_DOOR | \
    SAVE_FLAG_UNLOCKED_CCM_DOOR | SAVE_FLAG_UNLOCKED_JRB_DOOR | \
    SAVE_FLAG_UNLOCKED_BITDW_DOOR | SAVE_FLAG_UNLOCKED_BITFS_DOOR | \
    SAVE_FLAG_UNLOCKED_50_STAR_DOOR | \
    SAVE_FLAG_COLLECTED_TOAD_STAR_1 | SAVE_FLAG_COLLECTED_TOAD_STAR_2 | \
    SAVE_FLAG_COLLECTED_TOAD_STAR_3 | \
    SAVE_FLAG_COLLECTED_MIPS_STAR_1 | SAVE_FLAG_COLLECTED_MIPS_STAR_2)

// courseStars is indexed by course number - 1. The low seven bits are the stars,
// bit 7 is the cannon.
#define STAR_FLAGS_SIX_PLUS_COIN 0x7F
#define STAR_FLAG_CANNON         0x80

static u8 perfect_star_flags_for_course(s32 courseIndex) {
    s32 courseNum = courseIndex + 1;

    // the fifteen main courses: six stars plus the 100 coin star, cannon open
    if (courseNum >= COURSE_BOB && courseNum <= COURSE_RR) {
        return STAR_FLAGS_SIX_PLUS_COIN | STAR_FLAG_CANNON;
    }

    switch (courseNum) {
        case COURSE_BITDW:
        case COURSE_BITFS:
        case COURSE_BITS:
        case COURSE_COTMC:
        case COURSE_TOTWC:
        case COURSE_VCUTM:
        case COURSE_WMOTR:
        case COURSE_SA:
            return 0x01;
        case COURSE_PSS:
            return 0x03; // the slide has two stars
        default:
            return 0;
    }
}

u32 save_file_perfect_star_count(void) {
    u32 stars = 0;

    u32 secretFlags = 0;
    u32 flags = PERFECT_FLAGS;
    // mirror SAVE_FLAG_TO_STAR_FLAG(): the castle secret stars live in the top
    // bits of the progress flags
    secretFlags = (flags >> 24) & 0x7F;

    for (s32 i = 0; i < 7; i++) {
        if (secretFlags & (1u << i)) { stars++; }
    }

    for (s32 course = 0; course < COURSE_COUNT; course++) {
        u8 courseFlags = perfect_star_flags_for_course(course) & 0x7F;
        for (s32 i = 0; i < 7; i++) {
            if (courseFlags & (1 << i)) { stars++; }
        }
    }

    return stars;
}

bool save_file_perfect(u8 fileIndex) {
    if (fileIndex >= NUM_SAVE_FILES) { return false; }

    // A save file is only meaningful with no session fighting over it, and the
    // host would have to replicate this to every client otherwise.
    if (gNetworkType != NT_NONE) { return false; }

    struct SaveFile *saveFile = &gSaveBuffer.files[fileIndex][0];
    memset(saveFile, 0, sizeof(*saveFile));

    // Clearing the backup slot as well: save_file_do_save() only stamps a
    // signature on slot 0, and a stale backup would win if slot 0 ever failed
    // its checksum (this is what save_file_erase() does too).
    memset(&gSaveBuffer.files[fileIndex][1], 0, sizeof(gSaveBuffer.files[fileIndex][1]));

    saveFile->flags = PERFECT_FLAGS;
    for (s32 course = 0; course < COURSE_COUNT; course++) {
        saveFile->courseStars[course] = perfect_star_flags_for_course(course);
    }
    for (s32 stage = 0; stage < COURSE_STAGES_COUNT; stage++) {
        saveFile->courseCoinScores[stage] = 100;
    }
    saveFile->capLevel = 0;
    saveFile->capArea = 0;
    saveFile->capPos[0] = 0;
    saveFile->capPos[1] = 0;
    saveFile->capPos[2] = 0;

    gSaveFileModified = TRUE;
    save_file_do_save((s32)fileIndex, TRUE);

    // the star counters are cached on every Mario state
    if ((s32)fileIndex == gCurrSaveFileNum - 1) {
        update_all_mario_stars();
    }

    return true;
}

bool save_file_perfect_current(void) {
    if (gCurrSaveFileNum <= 0 || gCurrSaveFileNum > NUM_SAVE_FILES) { return false; }
    return save_file_perfect((u8)(gCurrSaveFileNum - 1));
}
