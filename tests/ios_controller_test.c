#include <assert.h>
#include <stdio.h>
#include "src/pc/configfile.c"
#include "src/pc/controller/controller_sdl.c"

NewCamera gNewCamera;
bool gDjuiHudLockMouse, gDjuiPanelPauseCreated, gDjuiInMainMenu, gDjuiChatBoxFocus, gDjuiConsoleFocus;
bool gGamepadActive, gInteractableOverridePad, mouse_init_ok;
u32 mouse_buttons;
struct GfxWindowManagerAPI *gWindowApi;
static int keydown[32], keyup[32], chat_presses;
bool get_first_person_enabled(void) { return false; }
bool is_game_paused(void) { return false; }
void controller_mouse_enter_relative(void) {}
void controller_mouse_leave_relative(void) {}
void controller_mouse_read_relative(void) {}
void djui_panel_pause_disconnect_key_update(int code) { (void)code; }
bool djui_interactable_on_key_down(int code) {
    if (code >= 0x1000 && code < 0x1020) { keydown[code - 0x1000]++; }
    for (int i = 0; i < MAX_BINDS; ++i) {
        if (code == (int)configKeyChat[i]) { chat_presses++; break; }
    }
    return false;
}
void djui_interactable_on_key_up(int code) { if (code >= 0x1000 && code < 0x1020) keyup[code-0x1000]++; }

static void test_virtual_joystick(void) {
    assert(SDL_Init(SDL_INIT_GAMECONTROLLER) == 0);
    init_ok = true;
    configDisableGamepads = false; configGamepadNumber = 0;
    configKeyA[1] = VK_BASE_SDL_GAMEPAD + SDL_CONTROLLER_BUTTON_A;
    configKeyChat[0] = 0x001c; configKeyChat[1] = VK_BASE_SDL_GAMEPAD + SDL_CONTROLLER_BUTTON_RIGHTSTICK; configKeyChat[2] = VK_INVALID;
    controller_sdl_bind();
    int index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_UNKNOWN, 4, 2, 0);
    assert(index == 0 && !SDL_IsGameController(index));
    SDL_Joystick *device = SDL_JoystickOpen(index); assert(device);
    assert(SDL_JoystickSetVirtualAxis(device, 3, -25000) == 0);
    assert(SDL_JoystickSetVirtualButton(device, 0, 1) == 0);
    SDL_JoystickUpdate();
    OSContPad pad = {0}; controller_sdl_read(&pad);
    assert((pad.button & A_BUTTON) && (pad.button & U_CBUTTONS));
    assert(keydown[0] == 1 && configKeyChat[1] != VK_BASE_SDL_GAMEPAD);
    assert(SDL_JoystickDetachVirtual(index) == 0);
    SDL_JoystickUpdate();
    pad = (OSContPad){0}; controller_sdl_read(&pad);
    assert(!sdl_joystick && !joy_buttons[0] && keyup[0] == 1);
    SDL_JoystickClose(device);

    // Existing six-axis N64 adapters still use axis 5 for the camera Y axis.
    index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_UNKNOWN, 6, 2, 0);
    assert(index == 0 && !SDL_IsGameController(index));
    device = SDL_JoystickOpen(index); assert(device);
    assert(SDL_JoystickSetVirtualAxis(device, 5, 25000) == 0);
    SDL_JoystickUpdate();
    pad = (OSContPad){0}; controller_sdl_read(&pad);
    assert(pad.button & D_CBUTTONS);
    assert(SDL_JoystickDetachVirtual(index) == 0);
    SDL_JoystickUpdate();
    pad = (OSContPad){0}; controller_sdl_read(&pad);
    assert(!sdl_joystick);
    SDL_JoystickClose(device);

    // A standardized SDL gamepad reports jump and right-stick click separately.
    index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 6, SDL_CONTROLLER_BUTTON_MAX, 0);
    assert(index == 0 && SDL_IsGameController(index));
    device = SDL_JoystickOpen(index); assert(device);
    assert(SDL_JoystickSetVirtualButton(device, SDL_CONTROLLER_BUTTON_A, 1) == 0);
    SDL_JoystickUpdate();
    int before_chat = chat_presses;
    pad = (OSContPad){0}; controller_sdl_read(&pad);
    assert((pad.button & A_BUTTON) && chat_presses == before_chat);
    assert(SDL_JoystickSetVirtualButton(device, SDL_CONTROLLER_BUTTON_A, 0) == 0);
    assert(SDL_JoystickSetVirtualButton(device, SDL_CONTROLLER_BUTTON_RIGHTSTICK, 1) == 0);
    SDL_JoystickUpdate();
    pad = (OSContPad){0}; controller_sdl_read(&pad);
    assert(!(pad.button & A_BUTTON) && chat_presses == before_chat + 1);
    configDisableGamepads = true;
    pad = (OSContPad){0}; controller_sdl_read(&pad);
    assert(!joy_buttons[SDL_CONTROLLER_BUTTON_RIGHTSTICK]);
    assert(keyup[SDL_CONTROLLER_BUTTON_RIGHTSTICK] == 1);
    configDisableGamepads = false;
    assert(SDL_JoystickDetachVirtual(index) == 0);
    SDL_JoystickUpdate();
    pad = (OSContPad){0}; controller_sdl_read(&pad);
    assert(!sdl_cntrl);
    SDL_JoystickClose(device);
    SDL_Quit();
}

int main(void) {
    const u32 jump = VK_BASE_SDL_GAMEPAD + SDL_CONTROLLER_BUTTON_A;
    const u32 chat = VK_BASE_SDL_GAMEPAD + SDL_CONTROLLER_BUTTON_RIGHTSTICK;
    assert(configKeyA[1] == jump && configKeyChat[1] == chat);
    configKeyChat[0] = 0x001C; configKeyChat[1] = VK_INVALID; configKeyChat[2] = VK_INVALID;
    configIOSControllerBindingsVersion = 0;
    configfile_migrate_ios_controller_bindings();
    assert(configKeyChat[1] == chat && configIOSControllerBindingsVersion == 1);
    configKeyChat[1] = VK_INVALID;
    configfile_migrate_ios_controller_bindings();
    assert(configKeyChat[1] == VK_INVALID);
    configIOSControllerBindingsVersion = 0;
    configKeyChat[1] = VK_BASE_SDL_GAMEPAD + SDL_CONTROLLER_BUTTON_Y;
    configfile_migrate_ios_controller_bindings();
    assert(configKeyChat[1] == VK_BASE_SDL_GAMEPAD + SDL_CONTROLLER_BUTTON_Y);
    configKeyChat[1] = jump;
    controller_sdl_bind();
    assert(configKeyChat[0] == 0x001C && configKeyChat[1] == chat);
    assert(configKeyA[1] == jump);
    configKeyA[1] = chat;
    controller_sdl_bind();
    assert(configKeyChat[1] == VK_INVALID && configKeyChat[0] == 0x001C);
    configKeyChat[1] = VK_BASE_SDL_GAMEPAD + SDL_CONTROLLER_BUTTON_Y;
    controller_sdl_bind();
    assert(configKeyChat[1] == VK_BASE_SDL_GAMEPAD + SDL_CONTROLLER_BUTTON_Y);
    configfile_reset_keybinds(true);
    assert(configKeyChat[1] == chat);
    test_virtual_joystick();
    puts("iOS controller bindings and virtual joystick: passed");
}
