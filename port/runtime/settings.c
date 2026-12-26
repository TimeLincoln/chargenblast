/* settings.c: what the port keeps of the player's options (the cheats are cheats.c's), one line each, beside the memory card's files */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_gamepad.h>
#include "port.h"

static const struct { const char *key; int first, most; } known[SETTINGS] = {
    [SET_FULL_SCREEN] = {"full_screen", 0, 1}, [SET_EXACT] = {"exact_pixels", 0, 1},
    [SET_MUSIC] = {"music_volume", 10, 10}, [SET_SOUND] = {"sound_volume", 10, 10}, [SET_RUMBLE] = {"rumble", 1, 1},
    [SET_CONTROLLER] = {"controller", 0, 5}, [SET_STYLE] = {"control_style", 0, STYLE_MODERN},
    [SET_SCALER] = {"filter", 0, 3}, [SET_SCANLINES] = {"scanlines", 0, 10}, [SET_SCANSIZE] = {"scanline_size", 1, 2},
    [SET_MASK] = {"mask", 0, 10}, [SET_CURVE] = {"curve", 0, 10}, [SET_RENDERRES] = {"internal_resolution", 0, 6},
    [SET_VSYNC] = {"vsync", 0, 1}, [SET_RENDERER] = {"renderer", 0, 2}, [SET_AUDIO_MODE] = {"audio_mode", 0, 1},
    [SET_AUDIO_DEVICE] = {"audio_device", 0, 63}, [SET_SHOW_FPS] = {"show_fps", 0, 1}, [SET_NET_STUN] = {"net_stun", 1, 1},
    [SET_KEY_UP] = {"key_up", SDL_SCANCODE_UP, 511}, [SET_KEY_DOWN] = {"key_down", SDL_SCANCODE_DOWN, 511},
    [SET_KEY_LEFT] = {"key_left", SDL_SCANCODE_LEFT, 511}, [SET_KEY_RIGHT] = {"key_right", SDL_SCANCODE_RIGHT, 511},
    [SET_KEY_A] = {"key_a", SDL_SCANCODE_Z, 511}, [SET_KEY_B] = {"key_b", SDL_SCANCODE_X, 511},
    [SET_KEY_X] = {"key_x", SDL_SCANCODE_C, 511}, [SET_KEY_Y] = {"key_y", SDL_SCANCODE_V, 511},
    [SET_KEY_START] = {"key_start", SDL_SCANCODE_RETURN, 511}, [SET_KEY_L] = {"key_l", SDL_SCANCODE_A, 511},
    [SET_KEY_R] = {"key_r", SDL_SCANCODE_S, 511},
    [SET_BTN_A] = {"button_a", SDL_GAMEPAD_BUTTON_SOUTH, 25}, [SET_BTN_B] = {"button_b", SDL_GAMEPAD_BUTTON_EAST, 25},
    [SET_BTN_X] = {"button_x", SDL_GAMEPAD_BUTTON_WEST, 25}, [SET_BTN_Y] = {"button_y", SDL_GAMEPAD_BUTTON_NORTH, 25},
    [SET_BTN_START] = {"button_start", SDL_GAMEPAD_BUTTON_START, 25},
};
int setting[SETTINGS];
char setting_pad[4][40];             /* the gamepads' identities, so that each keeps its letter */

static FILE *file(const char *name, const char *mode)
{
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", port_vmu_folder(), name);
    return fopen(path, mode);
}

void settings_load(void)
{
    char key[32], value[40];
    for (int i = 0; i < SETTINGS; i++)
        setting[i] = known[i].first;
    FILE *f = file(".settings", "r");
    if (!f)
        return;
    while (fscanf(f, "%31s %39s", key, value) == 2) {
        int v = atoi(value);
        for (int i = 0; i < SETTINGS; i++)
            if (!strcmp(key, known[i].key) && v >= 0 && v <= known[i].most)
                setting[i] = v;
        if (!strncmp(key, "pad", 3) && key[3] >= 'A' && key[3] <= 'D' && !key[4])
            strcpy(setting_pad[key[3] - 'A'], value);
    }
    fclose(f);
}

void settings_save(void)
{
    FILE *f = file(".settings", "w");
    if (!f)
        return;
    for (int i = 0; i < SETTINGS; i++)
        fprintf(f, "%s %d\n", known[i].key, setting[i]);
    for (int i = 0; i < 4; i++)
        if (setting_pad[i][0])
            fprintf(f, "pad%c %s\n", 'A' + i, setting_pad[i]);
    fclose(f);
}

/* one step up or down, round the ends for on/off, stopping at them for a level */
void setting_step(int i, int by)
{
    int n = known[i].most + 1, v = setting[i] + by;
    setting[i] = n == 2 ? !setting[i] : v < 0 ? 0 : v >= n ? n - 1 : v;
}

void setting_reset(int first, int count)
{
    for (int i = first; i < first + count && i < SETTINGS; i++)
        setting[i] = known[i].first;
}
