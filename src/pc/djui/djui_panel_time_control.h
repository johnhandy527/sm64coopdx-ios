#pragma once
#include "djui.h"

void djui_panel_time_control_create(struct DjuiBase* caller);

// small always-on indicator, mirrors the FPS display
void djui_time_display_create(void);
void djui_time_display_destroy(void);
void djui_time_display_render(void);
