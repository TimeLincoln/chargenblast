/* platform.c: the host's window, controller and sound output (SDL3), standing in for the Dreamcast's video output,
   Maple bus and audio.

   - the frame: the PowerVR's render start (pvr.c) ends a frame. The renderer (render.c, draw.c) draws what the TA
     recorded, the window shows it and the controller is read. The game paces itself on the V-blank interrupts (hw.c).
   - the controller: SDL's gamepad API (XInput and other pads), or the keyboard, as a Dreamcast standard controller in
     port A (pdGetPeripheral).
   - sound: a thread that runs the AICA (aica.c) and the mixer (sound.c) in real time and feeds an SDL audio stream. */
#define _GNU_SOURCE
#include <SDL3/SDL.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <math.h>
#include <xmmintrin.h>
#include <stdlib.h>
#include "gfx.h"
#include "port.h"
#include "post_filter.h"
extern const struct gfx_filter *render_filter;   /* render.c */
#include "game.h"

int port_headless;
int port_fast;
static SDL_Window *window;
SDL_Window *port_window;                    /* the same, for the backends */
static SDL_Window *window_for_mouse(void) { return window; }
const char *port_renderer;                  /* --renderer, PORT_RENDERER: vulkan, gl or auto */
static SDL_AudioStream *audio;

/* the host's own float rules while host code runs (SDL, OpenGL, the mixer); the game's are restored after */
/* host code that the game's interrupts must not run inside (hw.c holds them until it leaves) */
extern volatile int port_host_depth;
void hw_deliver(void);

unsigned port_host_fp_enter(void)
{
    unsigned game = _mm_getcsr();
    port_host_depth++;
    _mm_setcsr(0x1F80);
    return game;
}
void port_host_fp_leave(unsigned game)
{
    _mm_setcsr(game);
    if (--port_host_depth == 0)
        hw_deliver();
}

unsigned port_host_fp_enter(void);
void port_host_fp_leave(unsigned game);

/* --- the controller --------------------------------------------------------------------------------------------------- */

/* Katana's PDS_PERIPHERAL; the game reads support, on, r, l, x1 and y1 */
struct pds_peripheral {
    uint32_t id, support, on, off, press, release;
    uint16_t r, l;
    int16_t x1, y1, x2, y2;
    uint32_t name, extend, old, info;
};
static struct pds_peripheral peripheral[4];

/* the standard controller's buttons as Katana numbers them (on: set while held) */
#define PDD_DGT_TB (1u << 1)
#define PDD_DGT_TA (1u << 2)
#define PDD_DGT_ST (1u << 3)
#define PDD_DGT_KU (1u << 4)
#define PDD_DGT_KD (1u << 5)
#define PDD_DGT_KL (1u << 6)
#define PDD_DGT_KR (1u << 7)
#define PDD_DGT_TY (1u << 9)
#define PDD_DGT_TX (1u << 10)
#define PDD_DGT_TR (1u << 16)
#define PDD_DGT_TL (1u << 17)
#define PAD_SUPPORT 0x000F06FEu

/* a stick as eight directions, here as buttons: right, down, left, up in that order. The angle as a Dreamcast game keeps one
   (0 right, 0x4000 down, 0x8000 left, 0xC000 up), nothing under a threshold */
static int stick_angle(int x, int y)
{
    double a = atan2((double)y, (double)x) * (65536.0 / (2.0 * 3.14159265358979323846));
    return (int)(a < 0 ? a + 65536.0 : a) & 0xFFFF;
}
static uint32_t stick_buttons(int x, int y, const uint32_t b[4])
{
    if (x * x + y * y < 0x400)
        return 0;
    unsigned dir = (unsigned)((0x1000 + stick_angle(x, y)) & 0xE000) >> 13;
    return b[dir >> 1] | (dir & 1 ? b[((dir >> 1) + 1) & 3] : 0);
}

extern const char *port_keys, *port_keys2;
static uint32_t port_keys_held(unsigned long frame), port_keys2_held(unsigned long frame);
/* a --keys script's state: its text, what it parsed to, and the sticks it holds (left x y, right x y) */
struct script { const char *text; int n; struct { unsigned long at; uint32_t bits; int8_t axis, value; } k[64]; int stick[4]; };
static struct script script1 = {.n = -1}, script2 = {.n = -1};

/* the gamepads A-D. A letter stays with the gamepad that had it last (setting_pad: its GUID) as long as another one is free */
static SDL_Gamepad *pads[4];

static void find_pads(void)
{
    int n = 0;
    for (int i = 0; i < 4; i++)
        if (pads[i] && !SDL_GamepadConnected(pads[i])) {
            SDL_CloseGamepad(pads[i]);
            pads[i] = 0;
        }
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int k = 0; ids && k < n; k++) {
        char guid[40];
        int at = -1;
        for (int i = 0; i < 4; i++)
            if (pads[i] && SDL_GetGamepadID(pads[i]) == ids[k])
                at = i;
        if (at >= 0)
            continue;
        SDL_GUIDToString(SDL_GetGamepadGUIDForID(ids[k]), guid, sizeof guid);
        for (int i = 3; i >= 0; i--)
            if (!pads[i] && !strcmp(setting_pad[i], guid))
                at = i;
        for (int i = 0; i < 4 && at < 0; i++)
            if (!pads[i] && !setting_pad[i][0])
                at = i;
        for (int i = 0; i < 4 && at < 0; i++)
            if (!pads[i])
                at = i;
        if (at >= 0 && (pads[at] = SDL_OpenGamepad(ids[k])))
            snprintf(setting_pad[at], sizeof setting_pad[at], "%s", guid);
    }
    SDL_free(ids);
}

const char *port_pad_name(int i)
{
    const char *name = pads[i] ? SDL_GetGamepadName(pads[i]) : 0;
    return pads[i] && !name ? "gamepad" : name;
}

static void stronger(int *to, int v) { if (abs(v) > abs(*to)) *to = v; }

static void add_pad(struct port_input *in, SDL_Gamepad *pad)
{
    static const struct { SDL_GamepadButton b; uint32_t dc; } map[] = {
        {SDL_GAMEPAD_BUTTON_SOUTH, PDD_DGT_TA}, {SDL_GAMEPAD_BUTTON_EAST, PDD_DGT_TB},
        {SDL_GAMEPAD_BUTTON_WEST, PDD_DGT_TX}, {SDL_GAMEPAD_BUTTON_NORTH, PDD_DGT_TY},
        {SDL_GAMEPAD_BUTTON_START, PDD_DGT_ST}, {SDL_GAMEPAD_BUTTON_DPAD_UP, PDD_DGT_KU},
        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, PDD_DGT_KD}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, PDD_DGT_KL},
        {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, PDD_DGT_KR}, {SDL_GAMEPAD_BUTTON_BACK, PORT_MENU_BUTTON},
    };
    static const struct { int set; uint32_t dc; } face[] = {{SET_BTN_A, PDD_DGT_TA}, {SET_BTN_B, PDD_DGT_TB}, {SET_BTN_X, PDD_DGT_TX},
                                                           {SET_BTN_Y, PDD_DGT_TY}, {SET_BTN_START, PDD_DGT_ST}};
    for (unsigned i = 5; i < sizeof map / sizeof map[0]; i++)          /* the first five are the face buttons and Start: the settings' */
        if (SDL_GetGamepadButton(pad, map[i].b))
            in->on |= map[i].dc;
    for (unsigned i = 0; i < 5; i++)
        if (SDL_GetGamepadButton(pad, (SDL_GamepadButton)setting[face[i].set]))
            in->on |= face[i].dc;
    stronger(&in->lx, SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 256);
    stronger(&in->ly, SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY) / 256);
    stronger(&in->rx, SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX) / 256);
    stronger(&in->ry, SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY) / 256);
    /* the triggers (analog, 0-255) and the shoulder buttons, kept apart: what each does is the control style's (restyle) */
    stronger(&in->tl, SDL_GamepadHasAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) ? SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) / 128 : 0);
    stronger(&in->tr, SDL_GamepadHasAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) ? SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) / 128 : 0);
    in->sl |= SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    in->sr |= SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
}

/* the keyboard: arrows, Z X C V for A B X Y, Enter for Start, A and S for the triggers */
static int mouse_dx, mouse_dy;       /* the mouse's motion since the last frame (events) */

static void add_keyboard(struct port_input *in, int style)
{
    static const struct { int set; uint32_t dc; } map[] = {
        {SET_KEY_UP, PDD_DGT_KU}, {SET_KEY_DOWN, PDD_DGT_KD}, {SET_KEY_LEFT, PDD_DGT_KL}, {SET_KEY_RIGHT, PDD_DGT_KR},
        {SET_KEY_A, PDD_DGT_TA}, {SET_KEY_B, PDD_DGT_TB}, {SET_KEY_X, PDD_DGT_TX}, {SET_KEY_Y, PDD_DGT_TY},
        {SET_KEY_START, PDD_DGT_ST},
    };
    const bool *k = SDL_GetKeyboardState(0);
    if (k[SDL_SCANCODE_LALT] || k[SDL_SCANCODE_RALT])        /* Alt+Enter: the full screen */
        return;
    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)
        if (k[setting[map[i].set]])
            in->on |= map[i].dc;
    if (k[setting[SET_KEY_L]]) in->l = 255;
    if (k[style == STYLE_MOUSE && setting[SET_KEY_R] == SDL_SCANCODE_S ? SDL_SCANCODE_D : setting[SET_KEY_R]]) in->r = 255;
    if (style == STYLE_MOUSE) {          /* the mouse aims (its motion is the stick's push) and fires (the left button is A) */
        uint32_t b = SDL_GetMouseState(0, 0);
        if (b & SDL_BUTTON_LMASK) in->on |= PDD_DGT_TA;
        if (k[SDL_SCANCODE_Q]) in->on |= PDD_DGT_TX;     /* the weapons under the hand that moves: Q W E are X Y B */
        if (k[SDL_SCANCODE_W]) in->on |= PDD_DGT_TY;
        if (k[SDL_SCANCODE_E]) in->on |= PDD_DGT_TB;
        in->mx = mouse_dx, in->my = mouse_dy;
    }
}

/* --keys' buttons and sticks */
static void add_script(struct port_input *in, int player2, int buttons)
{
    extern unsigned long port_frames;
    uint32_t on = player2 ? port_keys2_held(port_frames) : port_keys_held(port_frames);
    const int *stick = (player2 ? &script2 : &script1)->stick;
    if (!buttons) {                  /* the sticks go through the control style with the real ones, the buttons are the game's own */
        if (stick[0] | stick[1]) in->lx = stick[0], in->ly = stick[1];
        if (stick[2] | stick[3]) in->rx = stick[2], in->ry = stick[3];
        return;
    }
    in->on |= on;
    if (on & PDD_DGT_TL) in->l = 255;
    if (on & PDD_DGT_TR) in->r = 255;
}

/* The control style: what the host's controls are, as the Dreamcast pad the game reads (one stick, a D-pad, A B X Y, the triggers L
   and R). In the game's play only A (fires), L and R (move along the lane), the D-pad and the stick count; B, X and Y are for its menus.
   STYLE_CLASSIC: as the console: the stick aims, the triggers and shoulders are L and R.
   STYLE_MODERN: the left stick moves (left L, right R), the right stick aims; both thumbs are busy, so the face buttons are on the triggers and
   bumpers: right trigger A (fires), left trigger X, left bumper Y, right bumper B (the three weapons). The face buttons work too.
   STYLE_MOUSE: A and D are L and R (they move), Q W E are X Y B (the weapons), the mouse aims and its left button is A */
enum { MOVE_DEAD = 48, TRIGGER_DOWN = 0x60, AIM_DEAD = 16 };

static int dead_zone(int v) { return v > -AIM_DEAD && v < AIM_DEAD ? 0 : v; }     /* a stick at rest is not exactly 0 */

static void restyle(struct port_input *in, int style)
{
    switch (style) {
    case STYLE_MODERN:
        in->ax = dead_zone(in->rx), in->ay = dead_zone(in->ry);
        if (in->lx <= -MOVE_DEAD) in->l = 255;
        if (in->lx >= MOVE_DEAD) in->r = 255;
        if (in->tr > TRIGGER_DOWN) in->on |= PDD_DGT_TA;
        if (in->sr) in->on |= PDD_DGT_TB;
        if (in->tl > TRIGGER_DOWN) in->on |= PDD_DGT_TX;
        if (in->sl) in->on |= PDD_DGT_TY;
        break;
    case STYLE_MOUSE: {
        int x = in->mx * 8, y = in->my * 8;      /* the mouse's motion in a frame, as how far the stick is pushed */
        in->ax = x < -127 ? -127 : x > 127 ? 127 : x;
        in->ay = y < -127 ? -127 : y > 127 ? 127 : y;
        break;
    }
    default:
        in->ax = dead_zone(in->lx), in->ay = dead_zone(in->ly);
        if (in->tl > in->l) in->l = in->tl;
        if (in->tr > in->r) in->r = in->tr;
        if (in->sl) in->l = 255;
        if (in->sr) in->r = 255;
    }
}

struct port_input port_input;        /* what the chosen controller holds: player 1's */
struct port_input port_input2;       /* player 2's: a second gamepad, or --keys2 */
int port_player2;                    /* a player 2 is there (port B holds a controller) */

static int used_pad = -1;            /* the gamepad that rumbles: player 1's */

/* Player 1 is the chosen controller (automatic: the keyboard and the first gamepad). Player 2 is the next gamepad, or the first when the
   keyboard is player 1's; with no second gamepad port B is empty, as the game's 2P mode needs it to be there */
static int in_osd;                   /* the port's menu is open: the mouse is the host's again */

/* The controls in force. The keyboard and mouse are one scheme, chosen by setting the controller to KEYBOARD; a gamepad (or AUTOMATIC, which
   plays a gamepad when there is one) takes the classic or the modern layout, so a gamepad is never paired with the keyboard and mouse scheme.
   PORT_STYLE=n forces a style for a test. */
int port_control_style(void)
{
    static int forced = -2;
    if (forced == -2)
        forced = getenv("PORT_STYLE") ? atoi(getenv("PORT_STYLE")) % STYLES : -1;
    if (forced >= 0)
        return forced;
    if (setting[SET_CONTROLLER] == 1)
        return STYLE_MOUSE;
    return setting[SET_STYLE] == STYLE_MODERN ? STYLE_MODERN : STYLE_CLASSIC;
}
#define control_style port_control_style

/* the mouse is held in the window and hidden while it aims, and let go in the port's menu */
static void mouse_mode(int style)
{
    static int held;
    SDL_Window *w = window_for_mouse();
    int want = style == STYLE_MOUSE && !in_osd && w != 0;
    if (want != held && w) {
        SDL_SetWindowRelativeMouseMode(w, want);
        held = want;
    }
}

static void read_input(void)
{
    static const uint32_t aim[4] = {PDD_DGT_TB, PDD_DGT_TA, PDD_DGT_TX, PDD_DGT_TY};
    struct port_input in = {0}, in2 = {0};
    int style = control_style();
    mouse_mode(style);
    find_pads();
    int v = setting[SET_CONTROLLER];
    if (v >= 2 && !pads[v - 2])      /* the chosen gamepad is gone: as if automatic */
        v = 0;
    int first = -1, second = -1, p1 = -1, p2 = -1;
    for (int i = 0; i < 4; i++)
        if (pads[i]) {
            if (first < 0) first = i;
            else if (second < 0) second = i;
        }
    if (v >= 2) {
        p1 = v - 2;
        p2 = first == p1 ? second : first;
    } else if (v == 1) {
        p2 = first;
    } else {
        p1 = first;
        p2 = second;
    }
    used_pad = p1;
    if (p1 >= 0)
        add_pad(&in, pads[p1]);
    if (v < 2)
        add_keyboard(&in, style);
    add_script(&in, 0, 0);
    restyle(&in, style);
    add_script(&in, 0, 1);
    in.aim = stick_buttons(in.rx, in.ry, aim);
    port_input = in;
    mouse_dx = mouse_dy = 0;
    if (p2 >= 0)
        add_pad(&in2, pads[p2]);
    add_script(&in2, 1, 0);
    restyle(&in2, style == STYLE_MOUSE ? STYLE_CLASSIC : style);
    add_script(&in2, 1, 1);
    in2.aim = stick_buttons(in2.rx, in2.ry, aim);
    port_input2 = in2;
    port_player2 = p2 >= 0 || port_keys2;
}

static uint32_t swallowed;

/* the controller as the game reads it */
static void give(struct pds_peripheral *p, const struct port_input *in)
{
    uint32_t on = in->on;
    /* the left stick also presses the direction pad (the game's menus move with it); the stick's own axes, which aim, are the control
       style's (restyle) */
    static const uint32_t move[4] = {PDD_DGT_KR, PDD_DGT_KD, PDD_DGT_KL, PDD_DGT_KU};
    on |= stick_buttons(in->lx, in->ly, move);
    if (game_aims_with_buttons())
        on |= in->aim;
    /* the triggers as buttons too: the pad library sets a trigger's bit in the button word from its travel, pressed from 0xC0
       up and released from 0xA0 down (its levels at start), beside the analog value; a game reads either (Crazy Taxi the
       values, Jet Set Radio the bits) */
    on &= ~(PDD_DGT_TL | PDD_DGT_TR | PORT_MENU_BUTTON);
    swallowed &= on;                             /* what was held as the OSD closed does nothing until it is let go */
    on &= ~swallowed;
    if (in->l >= 0xC0 || (in->l > 0xA0 && (p->on & PDD_DGT_TL))) on |= PDD_DGT_TL;
    if (in->r >= 0xC0 || (in->r > 0xA0 && (p->on & PDD_DGT_TR))) on |= PDD_DGT_TR;
    p->id = 1;             /* the device type, nonzero while connected: padUnplugCheck pauses the match when it reads 0 */
    p->support = PAD_SUPPORT;
    if (port_trace_on && p == &peripheral[0] && (on != p->on || in->l / 32 != p->l / 32 || in->r / 32 != p->r / 32))
        PORT_TRACE("pad 1: buttons %08X (was %08X), triggers %d %d, stick %d %d", on, p->on, in->l, in->r, in->ax, in->ay);
    p->press = on & ~p->on;
    p->release = p->on & ~on;
    p->on = on;
    p->off = ~on;
    p->x1 = (int16_t)(in->ax < -128 ? -128 : in->ax > 127 ? 127 : in->ax);
    p->y1 = (int16_t)(in->ay < -128 ? -128 : in->ay > 127 ? 127 : in->ay);
    p->l = (uint16_t)(in->l > 255 ? 255 : in->l);
    p->r = (uint16_t)(in->r > 255 ? 255 : in->r);
}

/* --- netplay (netplay.c): the pad as the session carries it, 48 bits: the buttons the game gets (16), the aim stick's two axes and the
   two triggers' travel. Both sides give the game both players' pads from these, so the game runs the same on each ---------------------- */
int port_net_mode;                        /* a session runs: the game yields at each frame's end and takes its pads from port_net_pad */
int port_net_again;                       /* the frame under way is one run again after a rollback: nothing drawn */
static struct port_input port_net_pad[2];

uint64_t port_net_local(void)             /* this side's pad, as give() would hand it to the game */
{
    static const uint32_t move[4] = {PDD_DGT_KR, PDD_DGT_KD, PDD_DGT_KL, PDD_DGT_KU};
    read_input();
    port_player2 = 1;                        /* both pads are there in a session */
    const struct port_input *in = &port_input;
    uint32_t on = in->on | stick_buttons(in->lx, in->ly, move);
    if (game_aims_with_buttons())
        on |= in->aim;
    on &= ~(PDD_DGT_TL | PDD_DGT_TR | PORT_MENU_BUTTON);
    on &= 0xFFFFu;
    swallowed &= on;
    on &= ~swallowed;
    int ax = in->ax < -128 ? -128 : in->ax > 127 ? 127 : in->ax, ay = in->ay < -128 ? -128 : in->ay > 127 ? 127 : in->ay;
    int l = in->l < 0 ? 0 : in->l > 255 ? 255 : in->l, r = in->r < 0 ? 0 : in->r > 255 ? 255 : in->r;
    return (uint64_t)on | (uint64_t)(uint8_t)ax << 16 | (uint64_t)(uint8_t)ay << 24 | (uint64_t)l << 32 | (uint64_t)r << 40;
}

void port_net_decode(const uint64_t pads[2])
{
    for (int i = 0; i < 2; i++) {
        struct port_input *in = &port_net_pad[i];
        memset(in, 0, sizeof *in);
        in->on = (uint32_t)(pads[i] & 0xFFFFu);
        in->ax = (int8_t)(pads[i] >> 16);
        in->ay = (int8_t)(pads[i] >> 24);
        in->l = (int)(pads[i] >> 32 & 255);
        in->r = (int)(pads[i] >> 40 & 255);
    }
}

void port_net_yield(void);                /* runner.c: back to the host loop until it runs the next frame */

static void read_controller(void)
{
    read_input();
    give(&peripheral[0], &port_input);
    if (port_player2)
        give(&peripheral[1], &port_input2);
    else
        peripheral[1].id = 0;
}

/* every controller at once: any of them works the OSD, whichever is chosen there */
static uint32_t any_held(void)
{
    static const uint32_t move[4] = {PDD_DGT_KR, PDD_DGT_KD, PDD_DGT_KL, PDD_DGT_KU};
    struct port_input in = {0};
    for (int i = 0; i < 4; i++)
        if (pads[i])
            add_pad(&in, pads[i]);
    add_keyboard(&in, STYLE_CLASSIC);
    add_script(&in, 0, 1);
    add_script(&in, 1, 1);
    uint32_t pages = 0;                  /* the menu's pages: a shoulder button or trigger, or Tab, turns one (the left ones back, Shift+Tab back) */
    const bool *k = SDL_GetKeyboardState(NULL);
    if (in.sl || in.tl > TRIGGER_DOWN) pages |= PDD_DGT_TL;
    if (in.sr || in.tr > TRIGGER_DOWN) pages |= PDD_DGT_TR;
    if (k[SDL_SCANCODE_TAB]) pages |= k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT] ? PDD_DGT_TL : PDD_DGT_TR;
    return in.on | pages | stick_buttons(in.lx, in.ly, move);
}

/* pdGetPeripheral(port): pdGetPeripheral. Port A (0) holds the controller; the others are empty */
struct pds_peripheral *pdGetPeripheral(uint32_t port) __asm__("pdGetPeripheral");
/* PDS_PERIPHERALINFO: the device's function bits first (1 controller, 0x100 vibration), its product name at +0x14 */
struct pds_peripheral_info {
    uint32_t type, reserved[3];
    uint8_t is_root, area_code, connector_dir[2];
    char product_name[32];
    char license[64];
    uint16_t stdby_pow, max_pow;
};
struct pds_peripheral_info *pd_get_peripheral_info(uint32_t port) __asm__("pdGetPeripheralInfo");
struct pds_peripheral *pdGetPeripheral(uint32_t port)
{
    struct pds_peripheral *p = &peripheral[(port / 6) & 3];
    /* .info points at the device's record (PDS_PERIPHERALINFO): its function bits say what the device has (0x100: vibration) */
    struct pds_peripheral_info *info = pd_get_peripheral_info(((port / 6) & 3) * 6);
    p->info = (uint32_t)(uintptr_t)info;
    /* .name points at the device's product name, in the same record */
    p->name = (uint32_t)(uintptr_t)info->product_name;
    if (p == &peripheral[0] || (p == &peripheral[1] && port_player2)) {
        p->id = 1;
        p->support = PAD_SUPPORT;
    }
    return p;
}

/* the rest of Katana's peripheral API (pd*) as the game uses it. The Maple bus's driver (mpdrv_*, kd*) has no C; the
   controller is read once a frame (port_frame_end) */
#define NOOP(sym, fn)                                                                                                  \
    int32_t fn(void) __asm__(sym);                                                                                     \
    int32_t fn(void) { return 0; }
NOOP("pdInitPeripheral", pd_init_peripheral)
NOOP("pdExecPeripheralServer", pd_exec_server)
NOOP("pdExitPeripheral", pd_exit_peripheral)
NOOP("pdVmsLcdWrite1", pd_vms_lcd_write)          /* the memory card's screen */
NOOP("pdTmrAlarm", pd_tmr_alarm)                  /* the memory card's beeper */

static struct pds_peripheral_info peripheral_info[24];

static SDL_Gamepad *rumble_pad(uint32_t h);

/* pdGetPeripheralInfo(port): port * 6 + socket; A0 the controller, A2 its vibration pack when the host pad rumbles */
struct pds_peripheral_info *pd_get_peripheral_info(uint32_t port) __asm__("pdGetPeripheralInfo");
struct pds_peripheral_info *pd_get_peripheral_info(uint32_t port)
{
    struct pds_peripheral_info *i = &peripheral_info[port % 24];
    memset(i, 0, sizeof *i);
    if (port == 0 || (port == 6 && port_player2)) {
        i->type = 1;
        i->is_root = 1;
        snprintf(i->product_name, sizeof i->product_name, "Dreamcast Controller");
    } else if (port == 1) {               /* A1: the memory card (vmu.c): storage, screen, timer */
        i->type = 0x0E;
        snprintf(i->product_name, sizeof i->product_name, "Visual Memory");
    } else if (rumble_pad(port)) {
        i->type = 0x100;
        snprintf(i->product_name, sizeof i->product_name, "Puru Puru Pack");
    }
    return i;
}

/* pdVibMxStart(port, pattern) / pdVibMxStop(port): the pattern's first byte holds the power (0-7 in its low bits) */
int32_t pd_vib_start(uint32_t h, uint32_t param) __asm__("pdVibMxStart");
int32_t pd_vib_start(uint32_t h, uint32_t param)
{
    SDL_Gamepad *pad = rumble_pad(h);
    if (!pad || !param || !setting[SET_RUMBLE])
        return 0;
    int power = *(uint8_t *)(uintptr_t)param & 7;
    uint16_t strength = (uint16_t)(power ? 0x3000 + power * 0x1800 : 0x8000);
    unsigned game = port_host_fp_enter();
    SDL_RumbleGamepad(pad, strength, strength, 500);
    port_host_fp_leave(game);
    return 0;
}

int32_t pd_vib_stop(uint32_t h) __asm__("pdVibMxStop");
int32_t pd_vib_stop(uint32_t h)
{
    SDL_Gamepad *pad = rumble_pad(h);
    if (pad) {
        unsigned game = port_host_fp_enter();
        SDL_RumbleGamepad(pad, 0, 0, 0);
        port_host_fp_leave(game);
    }
    return 0;
}

/* --- vibration (the Puru Puru pack): the game's handles are Maple port * 6 + expansion socket; port A's first socket
   is the host pad's rumble. The game times each pattern itself and stops it with pdVibMxStop ---------------------- */

static SDL_Gamepad *rumble_pad(uint32_t h)
{
    int i = h == 1 ? used_pad : -1;
    return i >= 0 && pads[i] && SDL_GetBooleanProperty(SDL_GetGamepadProperties(pads[i]), SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false) ? pads[i] : 0;
}

/* --- sound output ----------------------------------------------------------------------------------------------------- */

void port_mix(int16_t *out, int frames); /* sound.c */

/* the sound output: the device the menu chose (0 the default, then the others in the host's order) */
static SDL_AudioDeviceID *devices;
static int device_count;
static void audio_list(void)
{
    SDL_free(devices);
    devices = SDL_GetAudioPlaybackDevices(&device_count);
    if (!devices)
        device_count = 0;
}
int port_audio_devices(void) { audio_list(); return device_count; }
const char *port_audio_device_name(int i)         /* i 0: the default; 1 and up: the host's devices */
{
    if (i <= 0 || i > device_count)
        return 0;
    return SDL_GetAudioDeviceName(devices[i - 1]);
}
static int audio_mono, audio_device_open = -1;
static void audio_open(void)
{
    SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, 44100};
    audio_list();
    int pick = setting[SET_AUDIO_DEVICE];
    SDL_AudioDeviceID dev = pick >= 1 && pick <= device_count ? devices[pick - 1] : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    SDL_AudioStream *a = SDL_OpenAudioDeviceStream(dev, &spec, 0, 0);
    if (!a && dev != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)
        a = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, 0, 0);
    if (a)
        SDL_ResumeAudioStreamDevice(a);
    else
        fprintf(stderr, PORT_NAME ": no sound output: %s\n", SDL_GetError());
    SDL_AudioStream *old = audio;
    audio = a;
    if (old) {
        SDL_DelayNS(30000000);                  /* the sound thread's last write to it is done */
        SDL_DestroyAudioStream(old);
    }
    audio_mono = setting[SET_AUDIO_MODE];
    audio_device_open = pick;
}
void port_audio_changed(void)
{
    if (!audio)
        return;
    if (audio_device_open != setting[SET_AUDIO_DEVICE]) {
        audio_device_open = setting[SET_AUDIO_DEVICE];
        audio_open();
    }
    audio_mono = setting[SET_AUDIO_MODE];
}

/* the sound thread: the mix (with the AICA's ARM7 and channels) is made in real time, 256 frames at a time, and goes
   to the audio device when there is one; without one the AICA still runs, at the same pace */
static int SDLCALL sound_thread(void *arg)
{
    (void)arg;
    static int16_t buf[256 * 2];
    uint64_t start = SDL_GetTicksNS(), made = 0;
    for (;;) {
        port_mix(buf, 256);
        made += 256;
        if (getenv("PORT_DEBUG_AUDIO")) {
            static double energy;
            static unsigned long n;
            for (int i = 0; i < 512; i++)
                energy += (double)buf[i] * buf[i];
            n += 512;
            if (made % 44032 == 0) {
                extern unsigned long aica_key_ons(void);
                extern uint32_t aica_arm_pc(void);
                extern int aica_arm_running(void);
                fprintf(stderr, "audio %.1fs rms %.0f  arm %s pc %06X key-ons %lu ready %X\n", made / 44100.0,
                        n ? sqrt(energy / n) : 0.0, aica_arm_running() ? "on" : "off", aica_arm_pc(), aica_key_ons(),
                        *(volatile uint32_t *)(uintptr_t)0xA080005Cu);
                energy = 0;
                n = 0;
            }
        }
        SDL_AudioStream *out = audio;
        if (out) {
            if (audio_mono)
                for (int i = 0; i < 256; i++)
                    buf[2 * i] = buf[2 * i + 1] = (int16_t)(((int)buf[2 * i] + buf[2 * i + 1]) / 2);
            SDL_PutAudioStreamData(out, buf, sizeof buf);
        }
        /* stay about 50 ms ahead of real time */
        uint64_t due = start + made * 1000000000ull / 44100;
        uint64_t now = SDL_GetTicksNS();
        if (due > now + 50000000ull)
            SDL_DelayNS(due - now - 50000000ull);
    }
    return 0;
}

/* --- the window ------------------------------------------------------------------------------------------------------- */

void port_render_init(void);           /* render.c */
void port_render_frame(int w, int h);  /* render.c: draws the frame's records, then clears them */

int port_window_w, port_window_h;     /* --window */

int port_platform_init(void)
{
    settings_load();
    port_trace_on = getenv("PORT_TRACE") != 0;
    if (port_headless)
        SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");           /* an unattended run makes no sound */
    if (!SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_AUDIO | (port_headless ? 0 : SDL_INIT_VIDEO))) {
        fprintf(stderr, PORT_NAME ": SDL: %s\n", SDL_GetError());
        return 0;
    }
    if (!port_headless) {
        /* the backends in the order tried: the one asked for (--renderer, PORT_RENDERER), else Vulkan, then OpenGL. A window is made
           for each: the API it draws with is the window's */
        const char *want = port_renderer ? port_renderer : getenv("PORT_RENDERER");
        const struct gfx_ops *order[2] = {&gfx_vk_ops, &gfx_gl_ops};
        int n = 2;
        if (want && (!strcmp(want, "gl") || !strcmp(want, "opengl")))
            order[0] = &gfx_gl_ops, n = 1;
        else if (want && !strcmp(want, "vulkan"))
            n = 1;
        else if (setting[SET_RENDERER] == 2)               /* the menu's choice: the other one still tried if it fails */
            order[0] = &gfx_gl_ops, order[1] = &gfx_vk_ops;
        else if (setting[SET_RENDERER] == 1)
            ;
        for (int i = 0; i < n && !gfx; i++) {
            if (order[i] == &gfx_gl_ops) {
                SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
                SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
                SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
                SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
            }
            window = SDL_CreateWindow(PORT_TITLE, port_window_w ? port_window_w : 1280,
                                      port_window_h ? port_window_h : 1280 * PORT_ASPECT_H / PORT_ASPECT_W,
                                      order[i]->window_flag | SDL_WINDOW_RESIZABLE);   /* the picture's shape (PORT_WIDESCREEN) */
            port_window = window;
            if (window && order[i]->init(window)) {
                gfx = order[i];
            } else {
                fprintf(stderr, PORT_NAME ": %s: %s\n", order[i]->name, SDL_GetError());
                if (window)
                    SDL_DestroyWindow(window);
                window = port_window = 0;
            }
        }
        if (!gfx) {
            fprintf(stderr, PORT_NAME ": no window\n");
            return 0;
        }
        port_render_init();
    }
    audio_open();
    SDL_CreateThread(sound_thread, "sound", 0);
    return 1;
}

unsigned long port_frames, port_press_frame;

/* --poke FRAME:ADDR=VALUE[:BYTES]: a word of the game's memory set at a frame (a test aid: ADDR and VALUE in hex, 1, 2 or 4 bytes, 4 by
   default); more than one with commas */
const char *port_pokes;
static void apply_pokes(void)
{
    for (const char *s = port_pokes; s && *s;) {
        char *e;
        unsigned long frame = strtoul(s, &e, 10);
        if (*e != ':')
            return;
        unsigned long addr = strtoul(e + 1, &e, 16);
        if (*e != '=')
            return;
        unsigned long value = strtoul(e + 1, &e, 16);
        int bytes = 4;
        if (*e == ':')
            bytes = (int)strtoul(e + 1, &e, 10);
        if (frame == port_frames) {
            if (bytes == 1) *(volatile uint8_t *)(uintptr_t)addr = (uint8_t)value;
            else if (bytes == 2) *(volatile uint16_t *)(uintptr_t)addr = (uint16_t)value;
            else *(volatile uint32_t *)(uintptr_t)addr = (uint32_t)value;
        }
        s = *e == ',' ? e + 1 : e;
        if (*e != ',')
            break;
    }
}

int port_trace_on;
void port_trace_text(const char *text) { fprintf(stderr, "trace: frame %lu: %s\n", port_frames, text); }

/* --keys FRAME:BUTTON[,FRAME:BUTTON...]: each button held for 10 frames from its frame, to play a path through the menus
   unattended (A B X Y, S Start, U D L R the pad's directions). An unknown button stops the run */
const char *port_keys, *port_keys2;                /* --keys, and --keys2 for player 2 */
static uint32_t script_held(struct script *sc, unsigned long frame)
{
    typeof(sc->k) *kp = &sc->k;
#define k (*kp)
#define n sc->n
    if (n < 0) {
        n = 0;
        for (const char *s = sc->text; s && *s && n < 64;) {
            char *end;
            unsigned long at = strtoul(s, &end, 10);
            if (*end != ':') { fprintf(stderr, PORT_NAME ": --keys: expected FRAME:BUTTON at \"%s\"\n", s); exit(2); }
            s = end + 1;
            uint32_t bits = 0;
            switch (*s) {
            case 'A': bits = PDD_DGT_TA; break;
            case 'B': bits = PDD_DGT_TB; break;
            case 'X': bits = PDD_DGT_TX; break;
            case 'Y': bits = PDD_DGT_TY; break;
            case 'Z': bits = 1u << 8; break;
            case 'S': bits = PDD_DGT_ST; break;
            case 'U': bits = PDD_DGT_KU; break;
            case 'D': bits = PDD_DGT_KD; break;
            case 'L': bits = PDD_DGT_KL; break;
            case 'R': bits = PDD_DGT_KR; break;
            case 'M': bits = PORT_MENU_BUTTON; break;
            case '<': bits = PDD_DGT_TL; break;                     /* the triggers */
            case '>': bits = PDD_DGT_TR; break;
            case 'u': k[n].axis = 2, k[n].value = -127; break;      /* the sticks, held for 60 frames: the left one */
            case 'd': k[n].axis = 2, k[n].value = 127; break;
            case 'l': k[n].axis = 1, k[n].value = -127; break;
            case 'r': k[n].axis = 1, k[n].value = 127; break;
            case '8': k[n].axis = 4, k[n].value = -127; break;      /* and the right one, as on a number pad */
            case '2': k[n].axis = 4, k[n].value = 127; break;
            case '4': k[n].axis = 3, k[n].value = -127; break;
            case '6': k[n].axis = 3, k[n].value = 127; break;
            default: fprintf(stderr, PORT_NAME ": --keys: unknown button '%c' (A B X Y S U D L R M, sticks u d l r and 8 2 4 6)\n", *s); exit(2);
            }
            k[n].at = at;
            k[n++].bits = bits;
            s++;
            if (*s == ',')
                s++;
        }
    }
    uint32_t on = 0;
    memset(sc->stick, 0, sizeof sc->stick);
    for (int i = 0; i < n; i++)
        if (k[i].axis && frame >= k[i].at && frame < k[i].at + 60)
            sc->stick[k[i].axis - 1] = k[i].value;
    for (int i = 0; i < n; i++)
        if (frame >= k[i].at && frame < k[i].at + 10)
            on |= k[i].bits;
    return on;
#undef k
#undef n
}
static uint32_t port_keys_held(unsigned long frame) { script1.text = port_keys; return script_held(&script1, frame); }
static uint32_t port_keys2_held(unsigned long frame) { script2.text = port_keys2; return script_held(&script2, frame); }
unsigned long port_shot_frame;
const char *port_shot_file;

/* the window's picture as a PPM file (--screenshot) */
unsigned long port_shot_every;

static void screenshot(int w, int h)
{
    char name[1024];
    if (port_shot_every)
        snprintf(name, sizeof name, "%s%06lu.ppm", port_shot_file, port_frames);
    else
        snprintf(name, sizeof name, "%s", port_shot_file);
    unsigned char *px = malloc((size_t)w * h * 3);
    FILE *f = fopen(name, "wb");
    if (!px || !f)
        return;
    gfx->screenshot(px, w, h);
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    fwrite(px, 1, (size_t)w * h * 3, f);
    fclose(f);
    free(px);
    fprintf(stderr, PORT_NAME ": frame %lu saved to %s\n", port_frames, name);
}

/* F12: the next frame's model draws to models.txt, for nlib.c to write (a game on the NAOMI library) */
int port_dump_models;
/* nlib.c's report at a frame's end; a game without the NAOMI library has no nlib.c (port/README.md) and this empty one runs */
__attribute__((weak)) void port_models_frame_end(void) {}

/* the end of a frame (pvr.c's render start): draw, show, read the controller */
void port_boot_step(void) __attribute__((weak));   /* boot.c, where a game has one: its debug step, once a frame */

static int key_menu, key_escape;         /* F1 and Escape pressed */

/* the window closed, Alt+F4, Escape in the game, or the menu's exit: the options kept, then out (the memory card's files are written
   as the game writes them) */
void port_quit(void)
{
    fprintf(stderr, PORT_NAME ": closed after %lu frames\n", port_frames);
    settings_save();
    fflush(stderr);
    exit(0);
}

struct osd_pointer port_osd_pointer;
static int osd_key, osd_wheel;
static char osd_chars[64];
int port_osd_key(void) { int k = osd_key; osd_key = 0; return k; }
const char *port_osd_text(void)
{
    static char t[64];
    snprintf(t, sizeof t, "%s", osd_chars);
    osd_chars[0] = 0;
    return t;
}
const char *port_key_name(int sc)
{
    static char n[40];
    const char *name = SDL_GetScancodeName((SDL_Scancode)sc);
    snprintf(n, sizeof n, "%s", name && *name ? name : "NONE");
    for (char *c = n; *c; c++)
        *c = (char)toupper((unsigned char)*c);
    return n;
}
const char *port_button_name(int b)
{
    static char n[40];
    static const char *const face[] = {"A (SOUTH)", "B (EAST)", "X (WEST)", "Y (NORTH)"};
    if (b >= 0 && b < 4)
        return face[b];
    const char *name = SDL_GetGamepadStringForButton((SDL_GamepadButton)b);
    snprintf(n, sizeof n, "%s", name ? name : "NONE");
    for (char *c = n; *c; c++)
        *c = *c == '_' ? ' ' : (char)toupper((unsigned char)*c);
    return n;
}
int port_pad_button(void)           /* the first gamepad button held on any gamepad (-1: none) */
{
    for (int i = 0; i < 4; i++)
        if (pads[i])
            for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT && b <= 25; b++)
                if (b != SDL_GAMEPAD_BUTTON_GUIDE && SDL_GetGamepadButton(pads[i], (SDL_GamepadButton)b))
                    return b;
    return -1;
}

static void events(void)
{
    SDL_Event e;
    extern int port_dump_polys;
    while (SDL_PollEvent(&e))
        if (e.type == SDL_EVENT_TEXT_INPUT) {
            size_t n = strlen(osd_chars);
            snprintf(osd_chars + n, sizeof osd_chars - n, "%s", e.text.text);
        }
        else if (e.type == SDL_EVENT_MOUSE_WHEEL)
            osd_wheel += e.wheel.y > 0 ? 1 : e.wheel.y < 0 ? -1 : 0;
        else if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && (osd_key = e.key.scancode, 0))
            ;
        else if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_F12)
        {
            port_dump_polys = 1;           /* F12: the next frame's polygons to polys.txt (pvr.c), models to models.txt */
            port_dump_models = 1;
        }
        else if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && (e.key.scancode == SDL_SCANCODE_F11 ||
                 (e.key.scancode == SDL_SCANCODE_RETURN && (e.key.mod & SDL_KMOD_ALT)))) {
            setting_step(SET_FULL_SCREEN, 1);
            settings_save();
        }
        else if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.scancode == SDL_SCANCODE_F1)
            key_menu = 1;
        else if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_F4 && (e.key.mod & SDL_KMOD_ALT))
            port_quit();                   /* Alt+F4, where the window manager leaves it to the program */
        else if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.scancode == SDL_SCANCODE_ESCAPE)
            key_escape = 1;
        else if (e.type == SDL_EVENT_MOUSE_MOTION)
            mouse_dx += (int)e.motion.xrel, mouse_dy += (int)e.motion.yrel;
        else if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
            port_quit();
}

/* the retro filters as the settings ask: the scaler, and each effect from tenths to percent (the scan size is 1 to 3 lines) */
static const PF_SETTINGS *port_filter(void)
{
    static PF_SETTINGS s;
    s.scaler = setting[SET_SCALER];
    s.scanlines = setting[SET_SCANLINES] * 10;
    s.size = setting[SET_SCANSIZE] + 1;
    s.mask = setting[SET_MASK] * 10;
    s.curve = setting[SET_CURVE] * 10;
    return &s;
}

/* a picture in the window: the game's, or px (OSD_W x OSD_H), the OSD's */
#define OSD_H 480
#define OSD_W (OSD_H * PORT_ASPECT_W / PORT_ASPECT_H)
static void show(const uint32_t *px)
{
    int w, h;
    static int full;
    if (full != setting[SET_FULL_SCREEN]) {
        full = setting[SET_FULL_SCREEN];
        SDL_SetWindowFullscreen(window, full);
        if (full)
            SDL_HideCursor();
        else
            SDL_ShowCursor();
    }
    static int synced = -1;
    if (synced != setting[SET_VSYNC]) {
        synced = setting[SET_VSYNC];
        if (gfx->set_vsync)
            gfx->set_vsync(synced);
    }
    {                                                  /* the frame rate, in the window's title once a second */
        static uint64_t since;
        static unsigned long at;
        static int shown;
        uint64_t now = SDL_GetTicksNS();
        if (setting[SET_SHOW_FPS] && now - since >= 1000000000ull) {
            char t[80];
            snprintf(t, sizeof t, PORT_TITLE "  %.0f FPS", (port_frames - at) * 1e9 / (double)(now - since));
            SDL_SetWindowTitle(window, t);
            since = now, at = port_frames, shown = 1;
        } else if (!setting[SET_SHOW_FPS] && shown) {
            SDL_SetWindowTitle(window, PORT_TITLE);
            shown = 0;
        }
        if (now - since >= 2000000000ull)
            since = now, at = port_frames;
    }
    SDL_GetWindowSizeInPixels(window, &w, &h);
    if (px) {
        render_show(px, OSD_W, OSD_H, w, h);
    } else if (pf_active(port_filter())) {
        /* the retro filters, on the GPU, over the picture at whatever size it was drawn (the internal resolution) */
        const PF_SETTINGS *s = port_filter();
        static struct gfx_filter f;
        f.scaler = s->scaler, f.scanlines = s->scanlines / 100.0f, f.mask = s->mask / 100.0f, f.curve = s->curve / 100.0f, f.size = s->size;
        render_filter = &f;
        port_render_frame(w, h);
        render_filter = 0;
    } else {
        port_render_frame(w, h);
    }
    if (port_shot_file && port_shot_every && port_frames % port_shot_every == 0)
        screenshot(w, h);
    else if (port_shot_file && !port_shot_every && port_frames == port_shot_frame) {
        screenshot(w, h);
        exit(0);
    }
    gfx->swap();
}

/* the OSD, from F1 or a gamepad's Back: the game waits here, between two frames, until it is closed. The frames count on, for
   --keys and the watchdog; the sound goes on, so that the volumes can be heard */
static void osd(void)
{
    static uint32_t back[OSD_W * OSD_H], px[OSD_W * OSD_H];
    render_grab(back, OSD_W, OSD_H);
    key_menu = key_escape = 0;
    in_osd = 1;
    mouse_mode(control_style());
    SDL_ShowCursor();
    SDL_StartTextInput(window);
    uint32_t buttons_before = 0;
    port_osd_key();
    port_osd_text();
    for (int open = 1; open;) {
        uint64_t start = SDL_GetTicksNS();
        osd_wheel = 0;
        events();
        read_input();
        {                                            /* the pointer, in the OSD's pixels (the picture is centred in the window, in its shape) */
            float mx, my;
            uint32_t b = SDL_GetMouseState(&mx, &my);
            int ww, wh, pw, ph;
            SDL_GetWindowSize(window, &ww, &wh);
            SDL_GetWindowSizeInPixels(window, &pw, &ph);
            mx *= ww ? (float)pw / ww : 1, my *= wh ? (float)ph / wh : 1;
            int vw = pw, vh = ph;
            if (pw * OSD_H > ph * OSD_W) vw = ph * OSD_W / OSD_H; else vh = pw * OSD_H / OSD_W;
            int nx = (int)((mx - (pw - vw) / 2) * OSD_W / (vw ? vw : 1)), ny = (int)((my - (ph - vh) / 2) * OSD_H / (vh ? vh : 1));
            struct osd_pointer *o = &port_osd_pointer;
            o->moved = nx != o->x || ny != o->y;
            o->x = nx, o->y = ny;
            o->left = (b & SDL_BUTTON_LMASK) && !(buttons_before & SDL_BUTTON_LMASK);
            o->right = (b & SDL_BUTTON_RMASK) && !(buttons_before & SDL_BUTTON_RMASK);
            o->wheel = osd_wheel;
            buttons_before = b;
        }
        memcpy(px, back, sizeof px);
        open = osd_frame(px, OSD_W, OSD_H, any_held(), key_menu || key_escape);
        key_menu = key_escape = 0;
        show(px);
        port_frames++;
        uint64_t took = SDL_GetTicksNS() - start;
        if (took < 1000000000ull / 60)
            SDL_DelayNS(1000000000ull / 60 - took);
    }
    settings_save();
    SDL_StopTextInput(window);
    if (setting[SET_FULL_SCREEN])
        SDL_HideCursor();
    swallowed = ~0u;
    in_osd = 0;
    mouse_mode(control_style());
}

/* a page of text over black, for the connecting screens (osd.c's look) */
void osd_message(uint32_t *f, int w, int h, const char *title, const char *const *lines, int n, const char *hint);
void port_net_status(const char *title, const char *const *lines, int n, const char *hint)
{
    static uint32_t px[OSD_W * OSD_H];
    memset(px, 0, sizeof px);
    osd_message(px, OSD_W, OSD_H, title, lines, n, hint);
    if (window)
        show(px);
}

void port_frame_end(void)
{
    unsigned game = port_host_fp_enter();
    if (port_boot_step)
        port_boot_step();
    if (!port_net_mode)
        game_frame();                                 /* the cheats: not in a session, where both sides must run alike */
    {
        /* PORT_DEBUG_LISTS: each list's lowest and highest pointer at frame ends, every 600 frames (a buffer that is not
           reset each scene shows as a lowest value that climbs) */
        static int on = -1;
        static uint32_t lo[5], hi[5];
        if (on < 0)
            on = getenv("PORT_DEBUG_LISTS") != 0;
        uint32_t arr = GAME_NL_LIST_PTRS ? *(volatile uint32_t *)(uintptr_t)GAME_NL_LIST_PTRS : 0;   /* 0: no NAOMI library */
        if (on && (arr >> 24 == 0x0C || arr >> 24 == 0x8C)) {
            for (int k = 0; k < 5; k++) {
                uint32_t v = *(volatile uint32_t *)(uintptr_t)(arr + 4u * (uint32_t)k);
                if (!lo[k] || v < lo[k])
                    lo[k] = v;
                if (v > hi[k])
                    hi[k] = v;
            }
            if (port_frames % 600 == 0) {
                fprintf(stderr, "lists f%lu:", port_frames);
                for (int k = 0; k < 5; k++)
                    fprintf(stderr, " %d:%08X-%08X", k, lo[k], hi[k]), lo[k] = hi[k] = 0;
                fprintf(stderr, "\n");
            }
        }
    }
    events();
    if (key_escape && window)
        port_quit();                       /* Escape outside the menu closes the game; inside it, the menu's */
    if (window) {
        static uint32_t before;
        uint32_t menu = any_held() & PORT_MENU_BUTTON;
        if (!port_net_again)
            show(0);                                  /* a frame run again after a rollback is not shown */
        if (!port_net_mode && (key_menu || (menu & ~before)))
            osd();
        before = any_held() & PORT_MENU_BUTTON;
    }
    key_menu = key_escape = 0;
    {   /* PORT_DUMP_RAM=<frame>: main memory at that frame, to ram.bin */
        static long at = -2;
        if (at == -2)
            at = getenv("PORT_DUMP_RAM") ? atol(getenv("PORT_DUMP_RAM")) : -1;
        FILE *f = at >= 0 && (unsigned long)at == port_frames ? fopen("build/ram.bin", "wb") : 0;
        if (f) {
            fwrite((const void *)(uintptr_t)0x8C000000u, 1, 0x01000000, f);
            fwrite((const void *)(uintptr_t)0xA0800000u, 1, 0x00200000, f);     /* then sound memory */
            fclose(f);
        }
    }
    {   /* PORT_SUMS=file: each frame's sum of each megabyte of main RAM, to compare two runs (what a rollback needs to be the same on both sides) */
        static FILE *sums;
        static int tried;
        if (!tried++ && getenv("PORT_SUMS"))
            sums = fopen(getenv("PORT_SUMS"), "w");
        if (sums) {
            fprintf(sums, "%lu", port_frames);
            for (int m = 0; m < 16; m++) {
                uint64_t h = 1469598103934665603ull;
                const uint64_t *p = (const uint64_t *)(uintptr_t)(0x8C000000u + (uint32_t)m * 0x100000u);
                for (int i = 0; i < 0x20000; i++)
                    h = (h ^ p[i]) * 1099511628211ull;
                fprintf(sums, " %08x", (unsigned)(h ^ h >> 32));
            }
            fprintf(sums, "\n");
            fflush(sums);
        }
    }
    if (!port_net_mode)
        read_controller();
    port_models_frame_end();
    port_frames++;
    { extern void pvr_trace_frame(unsigned long); pvr_trace_frame(port_frames); }
    apply_pokes();
    if (port_trace_on) {
        /* the stage's weather: the storm flag the game sets once at stage start (FUN_8c01761e) from the player's counter and the
           stage state; the lightning (FUN_8c017700) and the storm sky (FUN_8c0177b8) run only with it set */
        static int last_flag = -1;
        int flag = *(volatile uint8_t *)0x8C1777C4u;
        if (flag != last_flag || port_frames % 600 == 0) {
            uint32_t pl = *(volatile uint32_t *)0x8C155880u;
            int counter = pl >= 0x8C000000u && pl < 0x8D000000u ? *(volatile int32_t *)(uintptr_t)(pl + 0x3C) : -1;
            PORT_TRACE("weather: frame %lu storm flag %d (was %d), mode %d, stage var %d, phase %d/%d, player counter %d, flags %08X",
                       (unsigned long)port_frames, flag, last_flag, *(volatile int32_t *)0x8C117704u,
                       *(volatile int8_t *)0x8C11776Au, *(volatile int16_t *)0x8C177778u, *(volatile int32_t *)0x8C17777Cu,
                       counter, *(volatile uint32_t *)0x8C117720u);
            last_flag = flag;
        }
    }
    port_host_fp_leave(game);
    extern void port_vmu_deliver(void);
    port_vmu_deliver();
    if (port_net_mode) {
        /* the host loop (netplay.c) runs the frames the session says; it keeps this point as the state to go back to. The pads
           it set are what the next frame's logic reads */
        { extern unsigned long port_vsyncs, port_interrupts, port_reg_traps; PORT_TRACE("net frame %lu: vsyncs %lu interrupts %lu traps %lu", port_frames, port_vsyncs, port_interrupts, port_reg_traps); }
        port_host_depth++;                   /* parked: no interrupt runs while the host loop does */
        port_net_yield();
        port_host_depth--;
        { extern void port_net_vt_step(void); port_net_vt_step(); }
        give(&peripheral[0], &port_net_pad[0]);
        give(&peripheral[1], &port_net_pad[1]);
    }
}

/* the host loop's: the window's events (a close or Escape ends the game), and a page of text for the connecting screens */
void port_net_events(void)
{
    events();
    if (key_escape)
        port_quit();
    key_menu = key_escape = 0;
}

