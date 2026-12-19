#include <assert.h>
#include <stdio.h>
#include "src/menu/star_select.c"

s16 gCurrCourseNum = 1, gCurrLevelNum = 9, gCurrSaveFileNum = 1;
static u32 testStars;
static s8 nextSelection;
static int calls, reportedCourse, reportedLevel, reportedAct, reportedCount;

u32 save_file_get_star_flags(s32 fileIndex, s32 courseIndex) {
    assert(fileIndex == 0 && courseIndex == 0);
    return testStars;
}
void handle_menu_scrolling(s8 direction, s8 *current, s8 min, s8 max) {
    (void)direction;
    assert(nextSelection >= min && nextSelection <= max);
    *current = nextSelection;
}
bool smlua_call_event_hooks_HOOK_ON_ACT_SELECT(s32 course, s32 level, s32 act, s32 visible) {
    calls++;
    reportedCourse = course; reportedLevel = level; reportedAct = act; reportedCount = visible;
    return true;
}

int main(void) {
    struct Object stars[6] = {0};
    for (int i = 0; i < 6; i++) sStarSelectorModels[i] = &stars[i];
    sVisibleStars = 6;
    sObtainedStars = 3;
    sInitSelectedActNum = 2;
    testStars = (1 << 0) | (1 << 2) | (1 << 5);
    nextSelection = 2; /* Third selectable star is act 3. */
    bhv_act_selector_loop();
    assert(calls == 1 && reportedCourse == 1 && reportedLevel == 9);
    assert(reportedAct == 2 && reportedCount == 6);
    assert(stars[2].oStarSelectorType == STAR_SELECTOR_SELECTED);
    assert(stars[0].oStarSelectorType == STAR_SELECTOR_NOT_SELECTED);
    sObtainedStars = 6;
    nextSelection = 5;
    bhv_act_selector_loop();
    assert(calls == 2 && reportedAct == 5 && reportedCount == 6);
    assert(stars[5].oStarSelectorType == STAR_SELECTOR_SELECTED);
    puts("Act select hook tests passed");
    return 0;
}
