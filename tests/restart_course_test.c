#include <assert.h>
#include <string.h>
#include "src/pc/djui/djui_panel_pause.c"

s16 gCurrCourseNum;
s16 gCurrLevelNum;
s16 gCurrActNum;
bool gDjuiInMainMenu;
const BehaviorScript bhvActSelector[] = { 0 };

static bool selectorPresent;
static bool warpSucceeds;
static int warpRequests;
static int restartHooks;
static int shutdowns;
static int confirmations;
static int popups;
static int targetLevel, targetArea, targetAct;
static void (*confirmYes)(struct DjuiBase *);

struct Object *find_object_with_behavior(const BehaviorScript *behavior) {
    assert(behavior == bhvActSelector);
    return selectorPresent ? (struct Object *)1 : NULL;
}

bool dynos_warp_restart_level(void) {
    warpRequests++;
    return warpSucceeds;
}

bool dynos_warp_to_level(s32 level, s32 area, s32 act) {
    targetLevel = level;
    targetArea = area;
    targetAct = act;
    warpRequests++;
    return warpSucceeds;
}

bool smlua_call_event_hooks_HOOK_ON_RESTART_COURSE(void) {
    restartHooks++;
    return true;
}

void djui_panel_shutdown(void) { shutdowns++; }
void djui_popup_create(const char *message, int lines) { assert(message && lines == 2); popups++; }
char *djui_language_get(const char *section, const char *key) { (void)section; return (char *)key; }
void djui_panel_confirm_create(struct DjuiBase *caller, char *title, char *message,
                               void (*on_yes)(struct DjuiBase *)) {
    (void)caller;
    assert(title && message);
    confirmations++;
    confirmYes = on_yes;
}

int main(void) {
    assert(!djui_panel_pause_can_restart_course());
    djui_panel_pause_restart(NULL);
    assert(confirmations == 0 && warpRequests == 0);

    gCurrCourseNum = 1;
    gDjuiInMainMenu = true;
    assert(!djui_panel_pause_can_restart_course());
    gDjuiInMainMenu = false;
    selectorPresent = true;
    assert(!djui_panel_pause_can_restart_course());
    selectorPresent = false;
    assert(djui_panel_pause_can_restart_course());

    djui_panel_pause_restart(NULL);
    assert(confirmations == 1 && warpRequests == 0 && confirmYes);

    // A transition between opening confirmation and accepting it is harmless.
    gCurrCourseNum = COURSE_NONE;
    confirmYes(NULL);
    assert(warpRequests == 0 && restartHooks == 0 && shutdowns == 0);

    gCurrCourseNum = 1;
    confirmYes(NULL);
    assert(warpRequests == 1 && popups == 1 && restartHooks == 0 && shutdowns == 0);

    warpSucceeds = true;
    confirmYes(NULL);
    assert(warpRequests == 2 && restartHooks == 1 && shutdowns == 1);

    const int arenas[] = { LEVEL_BOWSER_1, LEVEL_BOWSER_2, LEVEL_BOWSER_3 };
    const int courses[] = { LEVEL_BITDW, LEVEL_BITFS, LEVEL_BITS };
    gCurrActNum = 3;
    for (int i = 0; i < 3; i++) {
        gCurrLevelNum = arenas[i];
        confirmYes(NULL);
        assert(targetLevel == courses[i] && targetArea == 1 && targetAct == 3);
    }
    assert(warpRequests == 5 && restartHooks == 4 && shutdowns == 4);
    return 0;
}
