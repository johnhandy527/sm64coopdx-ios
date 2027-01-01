#include "djui_panel_mod_manager.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "djui_panel.h"
#include "djui_panel_menu.h"
#include "data/dynos.c.h"
#include "pc/mods/mod_manager.h"
#include "pc/mods/mods.h"
#include "pc/mods/mods_utils.h"
#include "pc/network/network.h"

static struct DjuiFlowLayout *sManagerResults = NULL;
static struct DjuiSearchbox *sManagerSearchbox = NULL;
static struct DjuiButton *sManagerSearchButton = NULL;
static struct DjuiText *sManagerDetail = NULL;
static struct DjuiText *sManagerStatus = NULL;
static struct DjuiText *sManagerPageText = NULL;
static struct DjuiProgressBar *sManagerProgress = NULL;
static struct DjuiButton *sManagerPrevious = NULL;
static struct DjuiButton *sManagerNext = NULL;
static struct DjuiButton *sManagerCatalogButton = NULL;
static float sManagerProgressValue = 0.0f;

static ModManagerSnapshot sManagerSnapshot = { 0 };
static char sManagerQuery[256] = { 0 };
static int sManagerPage = 1;
static int sManagerSelected = -1;
static bool sManagerShowCatalog = true;

static void mod_manager_ui_mod_click(struct DjuiBase *caller);
static void mod_manager_ui_file_click(struct DjuiBase *caller);

static void mod_manager_ui_append(char *destination, size_t destinationSize, const char *text) {
    size_t used = strlen(destination);
    if (used >= destinationSize - 1) {
        return;
    }
    size_t length = strlen(text);
    if (length > destinationSize - used - 1) {
        length = destinationSize - used - 1;
    }
    memcpy(destination + used, text, length);
    destination[used + length] = '\0';
}

static bool mod_manager_ui_busy(ModManagerStatus status) {
    return status == MOD_MANAGER_STATUS_LOADING || status == MOD_MANAGER_STATUS_DOWNLOADING ||
           status == MOD_MANAGER_STATUS_INSTALLING;
}

static void mod_manager_ui_set_detail(void) {
    if (sManagerDetail == NULL) {
        return;
    }
    char detail[2048] = { 0 };
    if (!sManagerShowCatalog && sManagerSelected >= 0 && sManagerSelected < sManagerSnapshot.modCount) {
        ModManagerMod *mod = &sManagerSnapshot.mods[sManagerSelected];
        mod_manager_ui_append(detail, sizeof(detail), mod->name);
        if (mod->version[0] != '\0') {
            mod_manager_ui_append(detail, sizeof(detail), "\nVersion: ");
            mod_manager_ui_append(detail, sizeof(detail), mod->version);
        }
        if (mod->author[0] != '\0') {
            mod_manager_ui_append(detail, sizeof(detail), "\nBy: ");
            mod_manager_ui_append(detail, sizeof(detail), mod->author);
        }
        if (mod->description[0] != '\0') {
            mod_manager_ui_append(detail, sizeof(detail), "\n");
            mod_manager_ui_append(detail, sizeof(detail), mod->description);
        }
    } else {
        mod_manager_ui_append(detail, sizeof(detail), DLANG(MOD_MANAGER, SELECT_MOD));
    }
    djui_text_set_text(sManagerDetail, detail);
}

static void mod_manager_ui_rebuild_results(void) {
    if (sManagerResults == NULL) {
        return;
    }
    djui_base_destroy_children(&sManagerResults->base);
    bool catalog = sManagerShowCatalog || sManagerSnapshot.view == MOD_MANAGER_VIEW_CATALOG;
    int count = catalog ? sManagerSnapshot.modCount : sManagerSnapshot.fileCount;
    bool busy = mod_manager_ui_busy(sManagerSnapshot.status);

    if (count == 0) {
        const char *message = DLANG(MOD_MANAGER, NO_RESULTS);
        if (busy) {
            message = catalog ? DLANG(MOD_MANAGER, LOADING_CATALOG) : DLANG(MOD_MANAGER, LOADING_FILES);
        } else if (!catalog && sManagerSnapshot.status == MOD_MANAGER_STATUS_ERROR) {
            message = DLANG(MOD_MANAGER, NO_FILES);
        }
        struct DjuiText *text = djui_text_create(&sManagerResults->base, message);
        djui_base_set_size_type(&text->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
        djui_base_set_size(&text->base, 1.0f, 48);
        djui_text_set_alignment(text, DJUI_HALIGN_CENTER, DJUI_VALIGN_CENTER);
        djui_base_set_size(&sManagerResults->base, 1.0f, 64);
        return;
    }

    for (int i = 0; i < count; i++) {
        char label[512] = { 0 };
        if (catalog) {
            ModManagerMod *mod = &sManagerSnapshot.mods[i];
            mod_manager_ui_append(label, sizeof(label), mod->name);
            if (mod->version[0] != '\0') {
                mod_manager_ui_append(label, sizeof(label), "  ");
                mod_manager_ui_append(label, sizeof(label), mod->version);
            }
        } else {
            ModManagerFile *file = &sManagerSnapshot.files[i];
            mod_manager_ui_append(label, sizeof(label), file->name);
            if (file->size[0] != '\0') {
                mod_manager_ui_append(label, sizeof(label), "  (");
                mod_manager_ui_append(label, sizeof(label), file->size);
                mod_manager_ui_append(label, sizeof(label), ")");
            }
        }
        struct DjuiButton *button = djui_button_create(&sManagerResults->base, label,
                                                        DJUI_BUTTON_STYLE_NORMAL,
                                                        catalog ? mod_manager_ui_mod_click : mod_manager_ui_file_click);
        button->base.tag = i;
        djui_base_set_size(&button->base, 1.0f, 48);
        djui_base_set_enabled(&button->base, !busy);
    }
    djui_base_set_size(&sManagerResults->base, 1.0f, count * 56.0f);
}

static void mod_manager_ui_update_status(void) {
    if (sManagerStatus == NULL) {
        return;
    }
    const char *message = sManagerSnapshot.statusText;
    if (sManagerSnapshot.error[0] != '\0') {
        message = sManagerSnapshot.error;
    } else if (sManagerSnapshot.status == MOD_MANAGER_STATUS_IDLE) {
        message = DLANG(MOD_MANAGER, SELECT_MOD);
    } else if (sManagerSnapshot.status == MOD_MANAGER_STATUS_COMPLETE && gNetworkType != NT_NONE) {
        message = DLANG(MOD_MANAGER, RESTART_NOTICE);
    }
    djui_text_set_text(sManagerStatus, message != NULL ? message : "");
    djui_base_set_color(&sManagerStatus->base,
                        sManagerSnapshot.error[0] != '\0' ? 255 : 220,
                        sManagerSnapshot.error[0] != '\0' ? 100 : 220,
                        sManagerSnapshot.error[0] != '\0' ? 100 : 220, 255);

    bool showProgress = mod_manager_ui_busy(sManagerSnapshot.status);
    if (sManagerProgress != NULL) {
        djui_base_set_visible(&sManagerProgress->base, showProgress);
    }
    sManagerProgressValue = sManagerSnapshot.progress;
    if (sManagerPageText != NULL) {
        char page[64];
        snprintf(page, sizeof(page), "Page %d", sManagerSnapshot.page > 0 ? sManagerSnapshot.page : 1);
        djui_text_set_text(sManagerPageText, page);
    }
}

static void mod_manager_ui_update_controls(void) {
    bool busy = mod_manager_ui_busy(sManagerSnapshot.status);
    if (sManagerSearchbox != NULL) {
        djui_base_set_enabled(&sManagerSearchbox->base, !busy);
    }
    if (sManagerSearchButton != NULL) {
        djui_base_set_enabled(&sManagerSearchButton->base, !busy);
    }
    bool catalog = sManagerShowCatalog || sManagerSnapshot.view == MOD_MANAGER_VIEW_CATALOG;
    if (sManagerPrevious != NULL) {
        djui_base_set_visible(&sManagerPrevious->base, catalog);
        djui_base_set_enabled(&sManagerPrevious->base, !busy && catalog && sManagerSnapshot.page > 1);
    }
    if (sManagerNext != NULL) {
        djui_base_set_visible(&sManagerNext->base, catalog);
        djui_base_set_enabled(&sManagerNext->base, !busy && catalog);
    }
    if (sManagerPageText != NULL) {
        djui_base_set_visible(&sManagerPageText->base, catalog);
    }
    if (sManagerCatalogButton != NULL) {
        djui_base_set_visible(&sManagerCatalogButton->base, !sManagerShowCatalog);
        djui_base_set_enabled(&sManagerCatalogButton->base, !busy);
    }
}

static void mod_manager_ui_refresh(bool force) {
    mod_manager_poll();
    ModManagerSnapshot next;
    mod_manager_get_snapshot(&next);
    ModManagerStatus oldStatus = sManagerSnapshot.status;
    ModManagerView oldView = sManagerSnapshot.view;
    int oldModCount = sManagerSnapshot.modCount;
    int oldFileCount = sManagerSnapshot.fileCount;
    int oldPage = sManagerSnapshot.page;

    if (next.installType != MOD_MANAGER_INSTALL_NONE && oldStatus != next.status && gNetworkType == NT_NONE) {
        mods_refresh_local();
        mods_update_selectable();
        if (next.installType == MOD_MANAGER_INSTALL_DYNOS) {
            dynos_gfx_init();
        }
    }

    sManagerSnapshot = next;
    if (next.status == MOD_MANAGER_STATUS_CATALOG_READY ||
        (next.status == MOD_MANAGER_STATUS_LOADING && next.view == MOD_MANAGER_VIEW_CATALOG)) {
        sManagerShowCatalog = true;
        sManagerPage = next.page;
    } else if (next.status == MOD_MANAGER_STATUS_FILES_READY ||
               next.status == MOD_MANAGER_STATUS_DOWNLOADING || next.status == MOD_MANAGER_STATUS_INSTALLING) {
        sManagerShowCatalog = false;
    }
    if (next.modCount != oldModCount || next.status == MOD_MANAGER_STATUS_CATALOG_READY) {
        sManagerSelected = -1;
    }
    if (!sManagerShowCatalog && next.selectedMod[0] != '\0') {
        sManagerSelected = -1;
        for (int i = 0; i < next.modCount; i++) {
            if (strcmp(next.mods[i].name, next.selectedMod) == 0) {
                sManagerSelected = i;
                break;
            }
        }
    }

    bool changed = force || oldStatus != next.status || oldView != next.view ||
                   oldModCount != next.modCount || oldFileCount != next.fileCount || oldPage != next.page;
    if (changed) {
        mod_manager_ui_rebuild_results();
        mod_manager_ui_set_detail();
    }
    mod_manager_ui_update_status();
    mod_manager_ui_update_controls();
}

static void mod_manager_ui_render_pre(UNUSED struct DjuiBase *base, UNUSED bool *skipRender) {
    mod_manager_ui_refresh(false);
}

static void mod_manager_ui_search(void) {
    if (sManagerSearchbox == NULL || sManagerSearchbox->inputbox == NULL || mod_manager_is_busy()) {
        return;
    }
    snprintf(sManagerQuery, sizeof(sManagerQuery), "%s", sManagerSearchbox->inputbox->buffer);
    sManagerPage = 1;
    sManagerShowCatalog = true;
    sManagerSelected = -1;
    char error[256] = { 0 };
    if (!mod_manager_request_catalog(sManagerQuery, sManagerPage, error, sizeof(error))) {
        djui_popup_create(error, 2);
    }
    mod_manager_ui_refresh(true);
}

static void mod_manager_ui_search_enter(UNUSED struct DjuiInputbox *inputbox) {
    mod_manager_ui_search();
}

static void mod_manager_ui_search_click(UNUSED struct DjuiBase *base) {
    mod_manager_ui_search();
}

static void mod_manager_ui_mod_click(struct DjuiBase *caller) {
    int index = (int)caller->tag;
    if (index < 0 || index >= sManagerSnapshot.modCount || mod_manager_is_busy()) {
        return;
    }
    ModManagerMod *mod = &sManagerSnapshot.mods[index];
    sManagerSelected = index;
    sManagerShowCatalog = false;
    char error[256] = { 0 };
    if (!mod_manager_request_files(mod->url, mod->name, error, sizeof(error))) {
        sManagerShowCatalog = true;
        djui_popup_create(error, 2);
    }
    mod_manager_ui_refresh(true);
}

static void mod_manager_ui_file_click(struct DjuiBase *caller) {
    int index = (int)caller->tag;
    if (index < 0 || index >= sManagerSnapshot.fileCount || mod_manager_is_busy()) {
        return;
    }
    ModManagerFile *file = &sManagerSnapshot.files[index];
    char error[256] = { 0 };
    if (!mod_manager_request_download(file->url, file->name, error, sizeof(error))) {
        djui_popup_create(error, 2);
    }
    mod_manager_ui_refresh(true);
}

static void mod_manager_ui_previous(UNUSED struct DjuiBase *base) {
    if (sManagerSnapshot.page <= 1 || mod_manager_is_busy()) {
        return;
    }
    char error[256] = { 0 };
    int targetPage = sManagerSnapshot.page - 1;
    if (mod_manager_request_catalog(sManagerQuery, targetPage, error, sizeof(error))) {
        sManagerPage = targetPage;
    } else {
        djui_popup_create(error, 2);
    }
    mod_manager_ui_refresh(true);
}

static void mod_manager_ui_next(UNUSED struct DjuiBase *base) {
    if (mod_manager_is_busy()) {
        return;
    }
    char error[256] = { 0 };
    int targetPage = sManagerSnapshot.page + 1;
    if (mod_manager_request_catalog(sManagerQuery, targetPage, error, sizeof(error))) {
        sManagerPage = targetPage;
    } else {
        djui_popup_create(error, 2);
    }
    mod_manager_ui_refresh(true);
}

static void mod_manager_ui_catalog(UNUSED struct DjuiBase *base) {
    if (mod_manager_is_busy()) {
        return;
    }
    sManagerShowCatalog = true;
    sManagerSelected = -1;
    mod_manager_ui_rebuild_results();
    mod_manager_ui_set_detail();
    mod_manager_ui_update_controls();
}

static void mod_manager_ui_destroy(struct DjuiBase *base) {
    sManagerResults = NULL;
    sManagerSearchbox = NULL;
    sManagerSearchButton = NULL;
    sManagerDetail = NULL;
    sManagerStatus = NULL;
    sManagerPageText = NULL;
    sManagerProgress = NULL;
    sManagerPrevious = NULL;
    sManagerNext = NULL;
    sManagerCatalogButton = NULL;
    free(base);
}

void djui_panel_mod_manager_create(struct DjuiBase *caller) {
    mod_manager_init();
    mod_manager_poll();
    mod_manager_get_snapshot(&sManagerSnapshot);
    sManagerShowCatalog = sManagerSnapshot.view == MOD_MANAGER_VIEW_CATALOG;
    sManagerSelected = -1;

    struct DjuiThreePanel *panel = djui_panel_menu_create(DLANG(MOD_MANAGER, TITLE), false);
    struct DjuiBase *body = djui_three_panel_get_body(panel);
    {
        struct DjuiRect *searchRow = djui_rect_container_create(body, 40);
        sManagerSearchbox = djui_searchbox_create(&searchRow->base, NULL);
        djui_base_set_size(&sManagerSearchbox->base, 0.68f, 40);
        djui_base_set_alignment(&sManagerSearchbox->base, DJUI_HALIGN_LEFT, DJUI_VALIGN_CENTER);
        sManagerSearchButton = djui_button_right_create(&searchRow->base, DLANG(MOD_MANAGER, SEARCH),
                                                        DJUI_BUTTON_STYLE_NORMAL, mod_manager_ui_search_click);
        djui_base_set_size(&sManagerSearchButton->base, 0.30f, 40);
        djui_inputbox_hook_enter_press(sManagerSearchbox->inputbox, mod_manager_ui_search_enter);
        if (sManagerQuery[0] != '\0') {
            djui_inputbox_set_text(sManagerSearchbox->inputbox, sManagerQuery);
        }

        sManagerResults = djui_flow_layout_create(body);
        djui_base_set_size_type(&sManagerResults->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
        djui_base_set_size(&sManagerResults->base, 1.0f, 240);
        djui_flow_layout_set_flow_direction(sManagerResults, DJUI_FLOW_DIR_DOWN);
        djui_flow_layout_set_margin(sManagerResults, 8);

        sManagerDetail = djui_text_create(body, "");
        djui_base_set_size_type(&sManagerDetail->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
        djui_base_set_size(&sManagerDetail->base, 1.0f, 104);
        djui_base_set_color(&sManagerDetail->base, 222, 222, 222, 255);
        djui_text_set_drop_shadow(sManagerDetail, 64, 64, 64, 100);

        sManagerStatus = djui_text_create(body, "");
        djui_base_set_size_type(&sManagerStatus->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
        djui_base_set_size(&sManagerStatus->base, 1.0f, 48);
        djui_text_set_alignment(sManagerStatus, DJUI_HALIGN_CENTER, DJUI_VALIGN_CENTER);

        sManagerProgress = djui_progress_bar_create(body, &sManagerProgressValue, 0.0f, 1.0f, false);
        djui_base_set_size(&sManagerProgress->base, 1.0f, 16);
        djui_base_set_visible(&sManagerProgress->base, false);

        struct DjuiRect *navigation = djui_rect_container_create(body, 45);
        sManagerPrevious = djui_button_left_create(&navigation->base, DLANG(MOD_MANAGER, PREVIOUS),
                                                   DJUI_BUTTON_STYLE_NORMAL, mod_manager_ui_previous);
        sManagerNext = djui_button_right_create(&navigation->base, DLANG(MOD_MANAGER, NEXT),
                                                DJUI_BUTTON_STYLE_NORMAL, mod_manager_ui_next);
        djui_base_set_size(&sManagerPrevious->base, 0.485f, 45);
        djui_base_set_size(&sManagerNext->base, 0.485f, 45);

        sManagerPageText = djui_text_create(body, "");
        djui_base_set_size_type(&sManagerPageText->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
        djui_base_set_size(&sManagerPageText->base, 1.0f, 24);
        djui_text_set_alignment(sManagerPageText, DJUI_HALIGN_CENTER, DJUI_VALIGN_CENTER);

        sManagerCatalogButton = djui_button_create(body, DLANG(MOD_MANAGER, BACK_TO_RESULTS),
                                                   DJUI_BUTTON_STYLE_NORMAL, mod_manager_ui_catalog);
        djui_button_create(body, DLANG(MENU, BACK), DJUI_BUTTON_STYLE_BACK, djui_panel_menu_back);
    }
    djui_three_panel_recalculate_body_size(panel);
    panel->base.destroy = mod_manager_ui_destroy;
    panel->base.on_render_pre = mod_manager_ui_render_pre;
    djui_panel_add(caller, panel, NULL);

    if (sManagerSnapshot.status == MOD_MANAGER_STATUS_IDLE ||
        (sManagerSnapshot.status == MOD_MANAGER_STATUS_ERROR && sManagerSnapshot.modCount == 0 &&
         sManagerSnapshot.fileCount == 0 && sManagerSnapshot.view == MOD_MANAGER_VIEW_CATALOG)) {
        char error[256] = { 0 };
        if (!mod_manager_request_catalog(sManagerQuery, sManagerPage, error, sizeof(error))) {
            djui_popup_create(error, 2);
        }
    }
    mod_manager_ui_refresh(true);
}
