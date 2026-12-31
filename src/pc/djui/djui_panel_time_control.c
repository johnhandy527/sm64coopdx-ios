#include "sm64.h"
#include "djui.h"
#include "djui_panel.h"
#include "djui_panel_menu.h"
#include "pc/configfile.h"
#include "pc/pc_main.h"
#include "pc/emulator/emu_state.h"
#include "pc/emulator/emu_ghost.h"
#include "pc/emulator/emu_dev_race.h"
#include "pc/emulator/emu_rollback.h"
#include "pc/emulator/emu_timetrial.h"
#include "pc/emulator/emu_dev_ghosts.h"
#include "pc/emulator/emu_time.h"
#include "pc/djui/djui_panel_time_control.h"

static u32 sSlotChoice = 0;
static u32 sFFChoice = 2;
static u32 sSlowChoice = 1;
static u32 sMemoryChoice = 2;
static u32 sIntervalChoice = 2;
static u32 sGhostLengthChoice = 1;

static const u32 sFFValues[]       = { 2, 3, 4, 6, 8, 16 };
static const u32 sSlowValues[]     = { 2, 3, 4, 8 };
static const u32 sMemoryValues[]   = { 16, 32, 64, 128, 256, 512 };
static const u32 sIntervalValues[] = { 1, 2, 3, 6, 12 };
static const u32 sGhostLengthValues[] = { 30, 60, 120, 180, 300, 600 };
static const u32 sRollbackDepthValues[] = { 1, 2, 3, 4, 6, 8 };
static u32 sRollbackDepthChoice = 3;

static char* sFFChoices[6]       = { "2x", "3x", "4x", "6x", "8x", "16x" };
static char* sSlowChoices[4]     = { "1/2", "1/3", "1/4", "1/8" };
static char* sMemoryChoices[6]   = { "16 MB", "32 MB", "64 MB", "128 MB", "256 MB", "512 MB" };
static char* sIntervalChoices[5] = { "Every frame", "Every 2", "Every 3", "Every 6", "Every 12" };
static char* sGhostLengthChoices[6] = { "30 s", "1 min", "2 min", "3 min", "5 min", "10 min" };
static char* sRollbackDepthChoices[6] = { "1 frame", "2 frames", "3 frames", "4 frames", "6 frames", "8 frames" };
static char* sSlotChoices[EMU_STATE_SLOT_COUNT] = { "Slot 1", "Slot 2", "Slot 3", "Slot 4", "Slot 5", "Slot 6", "Slot 7", "Slot 8" };

static u32 find_choice(const u32 *values, u32 count, u32 value, u32 fallback) {
    for (u32 i = 0; i < count; i++) {
        if (values[i] == value) { return i; }
    }
    return fallback;
}

static void djui_panel_time_control_apply_ff(UNUSED struct DjuiBase* caller) {
    if (sFFChoice < sizeof(sFFValues) / sizeof(sFFValues[0])) {
        configEmuFastForwardSpeed = sFFValues[sFFChoice];
    }
}

static void djui_panel_time_control_apply_slow(UNUSED struct DjuiBase* caller) {
    if (sSlowChoice < sizeof(sSlowValues) / sizeof(sSlowValues[0])) {
        configEmuSlowSpeed = sSlowValues[sSlowChoice];
    }
}

static void djui_panel_time_control_apply_memory(UNUSED struct DjuiBase* caller) {
    if (sMemoryChoice < sizeof(sMemoryValues) / sizeof(sMemoryValues[0])) {
        configEmuRewindMemoryMB = sMemoryValues[sMemoryChoice];
    }
}

static void djui_panel_time_control_apply_interval(UNUSED struct DjuiBase* caller) {
    if (sIntervalChoice < sizeof(sIntervalValues) / sizeof(sIntervalValues[0])) {
        configEmuRewindInterval = sIntervalValues[sIntervalChoice];
    }
}

static void djui_panel_time_control_apply_rollback_depth(UNUSED struct DjuiBase* caller) {
    if (sRollbackDepthChoice < sizeof(sRollbackDepthValues) / sizeof(sRollbackDepthValues[0])) {
        configEmuRollbackFrames = sRollbackDepthValues[sRollbackDepthChoice];
    }
}

static void djui_panel_time_control_apply_ghost_length(UNUSED struct DjuiBase* caller) {
    if (sGhostLengthChoice < sizeof(sGhostLengthValues) / sizeof(sGhostLengthValues[0])) {
        configEmuGhostLength = sGhostLengthValues[sGhostLengthChoice];
    }
}

static void djui_panel_time_control_apply_slot(UNUSED struct DjuiBase* caller) {
    emu_time_set_slot((s32)sSlotChoice);
}

static void djui_panel_time_control_save(UNUSED struct DjuiBase* caller) {
    emu_time_savestate();
}

static void djui_panel_time_control_load(UNUSED struct DjuiBase* caller) {
    emu_time_loadstate();
}

static void djui_panel_time_control_rewind(UNUSED struct DjuiBase* caller) {
    emu_time_toggle_rewind();
}

static void djui_panel_time_control_fast_forward(UNUSED struct DjuiBase* caller) {
    emu_time_toggle_fast_forward();
}

static void djui_panel_time_control_slow(UNUSED struct DjuiBase* caller) {
    emu_time_toggle_slow();
}

static void djui_panel_time_control_pause(UNUSED struct DjuiBase* caller) {
    emu_time_toggle_pause();
}

static void djui_panel_time_control_step(UNUSED struct DjuiBase* caller) {
    emu_time_request_step();
}

static void djui_panel_time_control_record(UNUSED struct DjuiBase* caller) {
    emu_time_toggle_record();
}

static void djui_panel_time_control_play(UNUSED struct DjuiBase* caller) {
    emu_time_toggle_playback();
}

static void djui_panel_time_control_time_trial(UNUSED struct DjuiBase* caller) {
    emu_time_trial_toggle();
}

static void djui_panel_time_control_race_dev_ghost(UNUSED struct DjuiBase* caller) {
    emu_dev_race_toggle();
}

static void djui_panel_time_control_save_dev_ghost(UNUSED struct DjuiBase* caller) {
    emu_time_trial_save_dev_ghost();
}

static void djui_panel_time_control_settings_create(struct DjuiBase* caller);
static void djui_panel_time_control_binds_create(struct DjuiBase* caller);

static void djui_panel_time_control_settings_create(struct DjuiBase* caller) {
    struct DjuiThreePanel* panel = djui_panel_menu_create(DLANG(TIME, SETTINGS), false);
    struct DjuiBase* body = djui_three_panel_get_body(panel);

    sSlotChoice = (u32)emu_time_slot();
    djui_selectionbox_create(body, DLANG(TIME, SLOT), sSlotChoices, EMU_STATE_SLOT_COUNT, &sSlotChoice, djui_panel_time_control_apply_slot);

    sFFChoice = find_choice(sFFValues, 6, configEmuFastForwardSpeed, 2);
    djui_selectionbox_create(body, DLANG(TIME, FF_SPEED), sFFChoices, 6, &sFFChoice, djui_panel_time_control_apply_ff);

    sSlowChoice = find_choice(sSlowValues, 4, configEmuSlowSpeed, 1);
    djui_selectionbox_create(body, DLANG(TIME, SLOW_SPEED), sSlowChoices, 4, &sSlowChoice, djui_panel_time_control_apply_slow);

    sMemoryChoice = find_choice(sMemoryValues, 6, configEmuRewindMemoryMB, 2);
    djui_selectionbox_create(body, DLANG(TIME, REWIND_MEMORY), sMemoryChoices, 6, &sMemoryChoice, djui_panel_time_control_apply_memory);

    sIntervalChoice = find_choice(sIntervalValues, 5, configEmuRewindInterval, 2);
    djui_selectionbox_create(body, DLANG(TIME, REWIND_INTERVAL), sIntervalChoices, 5, &sIntervalChoice, djui_panel_time_control_apply_interval);

    sGhostLengthChoice = find_choice(sGhostLengthValues, 6, configEmuGhostLength, 3);
    djui_selectionbox_create(body, DLANG(TIME, GHOST_LENGTH), sGhostLengthChoices, 6, &sGhostLengthChoice, djui_panel_time_control_apply_ghost_length);

    djui_checkbox_create(body, DLANG(TIME, SHOW_INDICATOR), &configEmuShowIndicator, NULL);

    djui_checkbox_create(body, DLANG(TIME, ROLLBACK_NETCODE), &configEmuRollback, NULL);
    sRollbackDepthChoice = find_choice(sRollbackDepthValues, 6, configEmuRollbackFrames, 2);
    djui_selectionbox_create(body, DLANG(TIME, ROLLBACK_DEPTH), sRollbackDepthChoices, 6, &sRollbackDepthChoice, djui_panel_time_control_apply_rollback_depth);

    {
        char buffer[128];
        snprintf(buffer, sizeof(buffer), DLANG(TIME, ROLLBACK_STATS_FORMAT),
                 (int)emu_rollback_correction_count(),
                 (int)emu_rollback_resimulated_frames(),
                 (int)emu_rollback_deepest_rollback());
        struct DjuiText* text = djui_text_create(body, buffer);
        djui_base_set_size_type(&text->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
        djui_base_set_size(&text->base, 1.0f, 32);
        djui_base_set_color(&text->base, 200, 200, 200, 255);
        djui_text_set_alignment(text, DJUI_HALIGN_CENTER, DJUI_VALIGN_CENTER);
    }

    {
        char buffer[64];
        snprintf(buffer, sizeof(buffer), DLANG(TIME, REWIND_HISTORY_FORMAT), (int)emu_time_rewind_seconds());
        struct DjuiText* text = djui_text_create(body, buffer);
        djui_base_set_size_type(&text->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
        djui_base_set_size(&text->base, 1.0f, 32);
        djui_base_set_color(&text->base, 200, 200, 200, 255);
        djui_text_set_alignment(text, DJUI_HALIGN_CENTER, DJUI_VALIGN_CENTER);
    }

    {
        const char *label = emu_time_trial_is_active() ? DLANG(TIME, TT_STOP) : DLANG(TIME, TT_START);
        djui_button_create(body, label, DJUI_BUTTON_STYLE_NORMAL, djui_panel_time_control_time_trial);
        const char *raceLabel = emu_dev_race_is_active() ? DLANG(TIME, RACE_STOP) : DLANG(TIME, RACE_START);
        djui_button_create(body, raceLabel, DJUI_BUTTON_STYLE_NORMAL, djui_panel_time_control_race_dev_ghost);
        djui_button_create(body, DLANG(TIME, TT_SAVE_DEV_GHOST), DJUI_BUTTON_STYLE_NORMAL, djui_panel_time_control_save_dev_ghost);

        char buffer[160];
        char bestText[16];
        char devText[16];
        u32 best = emu_time_trial_best_frames();
        if (best != 0) { emu_time_trial_format(bestText, sizeof(bestText), best); }
        else { snprintf(bestText, sizeof(bestText), "--"); }

        if (emu_dev_ghost_available()) {
            emu_time_trial_format(devText, sizeof(devText), emu_time_trial_dev_total_frames());
            snprintf(buffer, sizeof(buffer), DLANG(TIME, TT_INFO_FORMAT), bestText, devText, emu_dev_ghost_source());
        } else {
            snprintf(buffer, sizeof(buffer), DLANG(TIME, TT_INFO_NO_GHOST_FORMAT), bestText);
        }

        struct DjuiText* text = djui_text_create(body, buffer);
        djui_base_set_size_type(&text->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
        djui_base_set_size(&text->base, 1.0f, 32);
        djui_base_set_color(&text->base, 200, 200, 200, 255);
        djui_text_set_alignment(text, DJUI_HALIGN_CENTER, DJUI_VALIGN_CENTER);
    }

    djui_button_create(body, DLANG(TIME, HOTKEYS), DJUI_BUTTON_STYLE_NORMAL, djui_panel_time_control_binds_create);
    djui_button_create(body, DLANG(MENU, BACK), DJUI_BUTTON_STYLE_BACK, djui_panel_menu_back);

    djui_panel_add(caller, panel, NULL);
}

static void djui_panel_time_control_binds_create(struct DjuiBase* caller) {
    f32 bindBodyHeight = 28 * 11 + 10; // eleven binds

    struct DjuiThreePanel* panel = djui_panel_menu_create(DLANG(TIME, HOTKEYS), false);
    struct DjuiBase* body = djui_three_panel_get_body(panel);
    {
        struct DjuiFlowLayout* bindBody = djui_flow_layout_create(body);
        djui_base_set_size_type(&bindBody->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
        djui_base_set_size(&bindBody->base, 1.0f, bindBodyHeight);
        djui_base_set_color(&bindBody->base, 0, 0, 0, 0);
        djui_flow_layout_set_margin(bindBody, 1);
        {
            djui_bind_create(&bindBody->base, DLANG(TIME, SAVE_STATE),   configKeyTimeSave);
            djui_bind_create(&bindBody->base, DLANG(TIME, LOAD_STATE),   configKeyTimeLoad);
            djui_bind_create(&bindBody->base, DLANG(TIME, REWIND),       configKeyTimeRewind);
            djui_bind_create(&bindBody->base, DLANG(TIME, FAST_FORWARD), configKeyTimeFF);
            djui_bind_create(&bindBody->base, DLANG(TIME, SLOW_MOTION),  configKeyTimeSlow);
            djui_bind_create(&bindBody->base, DLANG(TIME, PAUSE_TIME),   configKeyTimePause);
            djui_bind_create(&bindBody->base, DLANG(TIME, STEP),         configKeyTimeStep);
            djui_bind_create(&bindBody->base, DLANG(TIME, RECORD),       configKeyTimeRecord);
            djui_bind_create(&bindBody->base, DLANG(TIME, PLAY_RUN),     configKeyTimePlay);
            djui_bind_create(&bindBody->base, DLANG(TIME, TT_START),     configKeyTimeTrial);
            djui_bind_create(&bindBody->base, DLANG(TIME, RACE_START),   configKeyTimeRace);
        }
        djui_button_create(body, DLANG(MENU, BACK), DJUI_BUTTON_STYLE_BACK, djui_panel_menu_back);
    }

    djui_panel_add(caller, panel, NULL);
}

void djui_panel_time_control_create(struct DjuiBase* caller) {
    struct DjuiThreePanel* panel = djui_panel_menu_create(DLANG(TIME, TIME_CONTROL), false);
    struct DjuiBase* body = djui_three_panel_get_body(panel);
    {
        djui_button_create(body, DLANG(TIME, SAVE_STATE), DJUI_BUTTON_STYLE_NORMAL, djui_panel_time_control_save);
        djui_button_create(body, DLANG(TIME, LOAD_STATE), DJUI_BUTTON_STYLE_NORMAL, djui_panel_time_control_load);
        djui_button_create(body, DLANG(TIME, REWIND), DJUI_BUTTON_STYLE_NORMAL, djui_panel_time_control_rewind);
        djui_button_create(body, DLANG(TIME, FAST_FORWARD), DJUI_BUTTON_STYLE_NORMAL, djui_panel_time_control_fast_forward);
        djui_button_create(body, DLANG(TIME, SLOW_MOTION), DJUI_BUTTON_STYLE_NORMAL, djui_panel_time_control_slow);
        djui_button_create(body, DLANG(TIME, PAUSE_TIME), DJUI_BUTTON_STYLE_NORMAL, djui_panel_time_control_pause);
        djui_button_create(body, DLANG(TIME, STEP), DJUI_BUTTON_STYLE_NORMAL, djui_panel_time_control_step);
        djui_button_create(body, DLANG(TIME, RECORD), DJUI_BUTTON_STYLE_NORMAL, djui_panel_time_control_record);
        djui_button_create(body, DLANG(TIME, PLAY_RUN), DJUI_BUTTON_STYLE_NORMAL, djui_panel_time_control_play);
        djui_button_create(body, DLANG(TIME, SETTINGS), DJUI_BUTTON_STYLE_NORMAL, djui_panel_time_control_settings_create);
        djui_button_create(body, DLANG(MENU, BACK), DJUI_BUTTON_STYLE_BACK, djui_panel_menu_back);
    }

    djui_panel_add(caller, panel, NULL);
}

  ////////////////
 // indicator  //
////////////////

struct DjuiTimeDisplay {
    struct DjuiText *text;
    struct DjuiBase base;
};

static struct DjuiTimeDisplay *sTimeDisplay = NULL;

void djui_time_display_create(void) {
    struct DjuiTimeDisplay *display = calloc(1, sizeof(struct DjuiTimeDisplay));
    struct DjuiBase* base = &display->base;
    djui_base_init(NULL, base, NULL, NULL);
    djui_base_set_size(base, 240, 50);
    djui_base_set_color(base, 0, 0, 0, 200);
    djui_base_set_border_color(base, 0, 0, 0, 160);
    djui_base_set_border_width(base, 4);
    djui_base_set_padding(base, 16, 16, 16, 16);
    djui_base_set_location(base, 0, 56);
    djui_base_set_visible(base, false);

    {
        struct DjuiText *text = djui_text_create(base, "");
        djui_text_set_alignment(text, DJUI_HALIGN_CENTER, DJUI_VALIGN_TOP);
        djui_base_set_size_type(&text->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
        djui_base_set_size(&text->base, 1.0f, text->fontScale * 2);
        djui_base_set_location(&text->base, 0, -text->fontScale / 3.0f);
        display->text = text;
    }

    sTimeDisplay = display;
}

void djui_time_display_destroy(void) {
    if (sTimeDisplay != NULL) {
        djui_base_destroy(&sTimeDisplay->base);
        sTimeDisplay = NULL;
    }
}

void djui_time_display_render(void) {
    if (!configEmuShowIndicator || sTimeDisplay == NULL) { return; }

    char status[96];
    emu_time_status(status, sizeof(status));

    // no time control active but rollback is: show the rollback counters instead
    if (status[0] == '\0') {
        emu_rollback_status(status, sizeof(status));
    }

    bool visible = (status[0] != '\0');
    djui_base_set_visible(&sTimeDisplay->base, visible);
    if (!visible) { return; }

    djui_text_set_text(sTimeDisplay->text, status);
    djui_rect_render(&sTimeDisplay->base);
    djui_base_render(&sTimeDisplay->base);
}
