/* osd.c: the port's own menu (F1, or a gamepad's Back): what belongs to the port and not to the game, and the button test. Its look
   and lettering are the CvS2 and MvC2 ports' (menu_look.c, menu_font.c). The game's own options and the cheats are in the game's menu */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL_scancode.h>
#include "port.h"
#include "art.h"
#include "menu_font.h"
#include "menu_look.h"

int game_aims_with_buttons(void);    /* game.c */

enum { B_B = 2, B_A = 4, B_START = 8, B_UP = 0x10, B_DOWN = 0x20, B_LEFT = 0x40, B_RIGHT = 0x80, B_Y = 0x200, B_X = 0x400,
       B_NEXT = 1 << 16, B_PREV = 1 << 17 };      /* the shoulder buttons, the triggers and Tab (Shift+Tab): the next page, the one before */

static uint32_t *dst;
static int dst_w, dst_h;

static void text(int x, int y, const char *s, uint32_t color) { menu_text(dst, dst_w, dst_h, x, y, s, color, 2); }
static void centred(int cx, int y, const char *s, uint32_t color) { text(cx - (int)strlen(s) * 6 + 1, y, s, color); }
static void fill(int x0, int y0, int x1, int y1, uint32_t rgb) { look_fill(dst, dst_w, dst_h, x0, y0, x1, y1, rgb, 255); }

/* --- the tabs and their rows ---------------------------------------------------------------------------------------------- */
/* After the CvS2 port's F1 menu: its tabs in its order and under its names (CONTROLS, SETTINGS, DISPLAY), then this game's own; each tab a
   few boxes of rows. The game's name stays at the top. Tab, or a shoulder button or trigger, turns a tab. */

enum { ON_OFF, LEVEL, CHOICE, PERCENT, CONTROLLER, STYLE, CHEAT,       /* with arrows: a value to step */
       BIND_KEY, BIND_BTN, TEXT,                                       /* a value, set by pressing the key, or typing */
       CLOSE, RESTART, QUIT, OPEN, DEFAULTS, NET_HOST, NET_LAN, NET_JOIN };   /* a row that does something */
enum { TAB_CONTROLS, TAB_SETTINGS, TAB_DISPLAY, TAB_CHEATS, TAB_NETPLAY, TABS, TAB_KEYS = TABS, TAB_PAD, TABS_ALL };   /* the last two are pages opened from CONTROLS */
static const char *const tab_name[TABS] = {"CONTROLS", "SETTINGS", "DISPLAY", "CHEATS", "NETPLAY"};
static const uint32_t tab_accent[TABS] = {LOOK_CONTROLS, LOOK_SOUND, LOOK_SCREEN, LOOK_STATES, LOOK_NETPLAY};
enum { G_CONTROLS, G_CONFIGURE, G_SOUND, G_GAME, G_SCREEN, G_FILTERS, G_CHEATS, G_NET, G_KEYS, G_PAD, GROUPS };
static const struct { int tab; const char *name; uint32_t accent; } groups[GROUPS] = {
    {TAB_CONTROLS, "CONTROLS", LOOK_CONTROLS}, {TAB_CONTROLS, "BUTTONS", LOOK_CONTROLS},
    {TAB_SETTINGS, "SOUND", LOOK_SOUND}, {TAB_SETTINGS, "GAME", LOOK_GAME},
    {TAB_DISPLAY, "SCREEN", LOOK_SCREEN}, {TAB_DISPLAY, "RETRO FILTERS", LOOK_SCREEN}, {TAB_CHEATS, "CHEATS", LOOK_STATES},
    {TAB_NETPLAY, "TWO PLAYERS, ONLINE", LOOK_NETPLAY}, {TAB_KEYS, "KEYBOARD KEYS", LOOK_CONTROLS}, {TAB_PAD, "GAMEPAD BUTTONS", LOOK_CONTROLS},
};
static const struct { int group; const char *label; int kind, arg; } specs[] = {
    {G_CONTROLS, "CONTROLLER", CONTROLLER, SET_CONTROLLER}, {G_CONTROLS, "CONTROLS", STYLE, SET_STYLE}, {G_CONTROLS, "RUMBLE", ON_OFF, SET_RUMBLE},
    {G_CONFIGURE, "KEYBOARD KEYS", OPEN, TAB_KEYS}, {G_CONFIGURE, "GAMEPAD BUTTONS", OPEN, TAB_PAD}, {G_CONFIGURE, "DEFAULT CONTROLS", DEFAULTS, 2},
    {G_SOUND, "MUSIC VOLUME", LEVEL, SET_MUSIC}, {G_SOUND, "SOUND VOLUME", LEVEL, SET_SOUND}, {G_SOUND, "SOUND MODE", CHOICE, SET_AUDIO_MODE},
    {G_SOUND, "OUTPUT DEVICE", CHOICE, SET_AUDIO_DEVICE},
    {G_GAME, "BACK TO THE GAME", CLOSE, 0}, {G_GAME, "RESTART THE GAME", RESTART, 0}, {G_GAME, "EXIT THE GAME", QUIT, 0},
    {G_SCREEN, "FULL SCREEN", ON_OFF, SET_FULL_SCREEN}, {G_SCREEN, "EXACT PIXELS", ON_OFF, SET_EXACT}, {G_SCREEN, "INTERNAL RESOLUTION", CHOICE, SET_RENDERRES},
    {G_SCREEN, "VSYNC", ON_OFF, SET_VSYNC}, {G_SCREEN, "RENDERER (RESTART)", CHOICE, SET_RENDERER}, {G_SCREEN, "SHOW FRAME RATE", ON_OFF, SET_SHOW_FPS},
    {G_FILTERS, "SCALER", CHOICE, SET_SCALER}, {G_FILTERS, "SCANLINES", PERCENT, SET_SCANLINES}, {G_FILTERS, "SCANLINE SIZE", CHOICE, SET_SCANSIZE},
    {G_FILTERS, "PHOSPHOR MASK", PERCENT, SET_MASK}, {G_FILTERS, "CURVED SCREEN", PERCENT, SET_CURVE},
    {G_NET, "HOST A GAME", NET_HOST, 0}, {G_NET, "JOIN ON THE LAN", NET_LAN, 0}, {G_NET, "ADDRESS OR ROOM CODE", TEXT, 0},
    {G_NET, "JOIN THAT HOST", NET_JOIN, 0}, {G_NET, "ROOM CODE STUN", ON_OFF, SET_NET_STUN},
    {G_KEYS, "UP", BIND_KEY, SET_KEY_UP}, {G_KEYS, "DOWN", BIND_KEY, SET_KEY_DOWN}, {G_KEYS, "LEFT", BIND_KEY, SET_KEY_LEFT},
    {G_KEYS, "RIGHT", BIND_KEY, SET_KEY_RIGHT}, {G_KEYS, "A  FIRE", BIND_KEY, SET_KEY_A}, {G_KEYS, "B", BIND_KEY, SET_KEY_B},
    {G_KEYS, "X", BIND_KEY, SET_KEY_X}, {G_KEYS, "Y", BIND_KEY, SET_KEY_Y}, {G_KEYS, "START", BIND_KEY, SET_KEY_START},
    {G_KEYS, "L  MOVE LEFT", BIND_KEY, SET_KEY_L}, {G_KEYS, "R  MOVE RIGHT", BIND_KEY, SET_KEY_R}, {G_KEYS, "DEFAULT KEYS", DEFAULTS, 0},
    {G_PAD, "A  FIRE", BIND_BTN, SET_BTN_A}, {G_PAD, "B", BIND_BTN, SET_BTN_B}, {G_PAD, "X", BIND_BTN, SET_BTN_X}, {G_PAD, "Y", BIND_BTN, SET_BTN_Y},
    {G_PAD, "START", BIND_BTN, SET_BTN_START}, {G_PAD, "DEFAULT BUTTONS", DEFAULTS, 1},
};
static const char *const scaler_name[] = {"OFF", "SHARP BILINEAR", "2XSAI", "XBR"}, *const size_name[] = {"1X", "2X", "3X"},
    *const res_name[] = {"AUTO", "480P (2X)", "720P (3X)", "960P (4X)", "1440P (6X)", "1920P (8X)", "2880P (12X)"},
    *const renderer_name[] = {"AUTO", "VULKAN", "OPENGL"}, *const mode_name[] = {"STEREO", "MONO"};

/* the rows of the tab shown, with where each is drawn (and where its right arrow is, for the mouse), and each box's top and bottom */
static struct item { const char *label; int kind, arg, group, y, right; } items[40];
static int nitems, box_top[GROUPS], box_bottom[GROUPS], tab_x[TABS + 1];
static char join_address[64];                        /* the host to join: an address, or a room code; kept in a file beside the memory card's */

static FILE *address_file(const char *mode)
{
    char path[1200];
    snprintf(path, sizeof path, "%s/.joinaddr", port_vmu_folder());
    return fopen(path, mode);
}

static void address_load(void)
{
    FILE *f = address_file("r");
    if (f) {
        if (fgets(join_address, sizeof join_address, f))
            join_address[strcspn(join_address, "\r\n")] = 0;
        fclose(f);
    }
}

static void address_save(void)
{
    FILE *f = address_file("w");
    if (f) {
        fprintf(f, "%s\n", join_address);
        fclose(f);
    }
}

static void layout(int tab)
{
    int top = 88;                                              /* under the name and the tab bar */
    nitems = 0;
    for (int g = 0; g < GROUPS; g++) {
        if (groups[g].tab != tab)
            continue;
        int first = nitems;
        if (g == G_CHEATS) {
            for (int i = 0; i < cheat_count() && nitems < 40; i++)
                items[nitems++] = (struct item){cheat_label(i), CHEAT, i, g, 0, 0};
        } else {
            for (unsigned i = 0; i < sizeof specs / sizeof *specs; i++)
                if (specs[i].group == g)
                    items[nitems++] = (struct item){specs[i].label, specs[i].kind, specs[i].arg, g, 0, 0};
        }
        for (int i = first; i < nitems; i++)
            items[i].y = top + 16 + 24 * (i - first);
        box_top[g] = top;
        box_bottom[g] = top + 16 + 24 * (nitems - first) + 2;
        top = box_bottom[g] + 10;
    }
}

static void step_controller(int by)  /* past the gamepads that are not there */
{
    int *v = &setting[SET_CONTROLLER];
    do
        *v = (*v + by + 6) % 6;
    while (*v >= 2 && !port_pad_name(*v - 2));
}

static const char *style_value(void)
{
    static const char *const name[STYLES] = {"CLASSIC CONTROLS", "MODERN CONTROLS", "KEYBOARD AND MOUSE"};
    return name[port_control_style()];
}

static const char *controller_value(void)
{
    static char s[40];
    int v = setting[SET_CONTROLLER];
    if (v < 2)
        return v ? "KEYBOARD" : "AUTOMATIC";
    const char *name = port_pad_name(v - 2);
    snprintf(s, sizeof s, "%c: %.21s", 'A' + v - 2, name ? name : "NOT CONNECTED");
    return s;
}

static int choice_count(int set)
{
    switch (set) {
    case SET_SCALER: return 4;
    case SET_RENDERRES: return 7;
    case SET_RENDERER: return 3;
    case SET_AUDIO_MODE: return 2;
    case SET_AUDIO_DEVICE: return 1 + port_audio_devices();
    default: return 3;
    }
}

static const char *choice_value(int set)
{
    static char s[40];
    int v = setting[set];
    switch (set) {
    case SET_SCALER: return scaler_name[v];
    case SET_RENDERRES: return res_name[v];
    case SET_RENDERER: return renderer_name[v];
    case SET_AUDIO_MODE: return mode_name[v];
    case SET_AUDIO_DEVICE: {
        const char *n = v ? port_audio_device_name(v) : 0;
        if (!n)
            return "DEFAULT";
        snprintf(s, sizeof s, "%.22s", n);
        for (char *c = s; *c; c++)
            *c = (char)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);
        return s;
    }
    default: return size_name[v];
    }
}

static int capture, editing, tick;                   /* a key (1) or a button (2) being asked for; the address being typed */
static int capture_armed;                            /* the button that asked is let go */

static void draw_rows(int tab, int chosen)
{
    const int left = 14, right = dst_w - 15, value = 270;
    look_tab(dst, dst_w, dst_h, 32, 16, "CHARGE 'N BLAST", LOOK_GAME, 1);
    int x = 32, lit = tab >= TABS ? TAB_CONTROLS : tab;
    for (int p = 0; p < TABS; p++) {
        tab_x[p] = x;
        x = look_tab(dst, dst_w, dst_h, x, 52, tab_name[p], tab_accent[p], p == lit) + 18;
    }
    tab_x[TABS] = x;
    for (int g = 0; g < GROUPS; g++)
        if (groups[g].tab == tab)
            look_box(dst, dst_w, dst_h, left, box_top[g], right, box_bottom[g], groups[g].accent, groups[g].name);
    for (int i = 0; i < nitems; i++) {
        struct item *r = &items[i];
        uint32_t accent = groups[r->group].accent & 0xFFFFFFu;
        if (i == chosen) {
            look_fill(dst, dst_w, dst_h, left + 4, r->y - 5, right - 4, r->y + 18, accent, 96);
            fill(left + 4, r->y - 5, left + 6, r->y + 18, accent);
        }
        text(32, r->y, r->label, r->kind >= CLOSE && i == chosen ? LOOK_PICK : LOOK_LABEL);
        if (r->kind >= CLOSE)
            continue;
        char n[64];
        const char *v;
        int arrows = r->kind < BIND_KEY;
        int fixed = (r->kind == STYLE && setting[SET_CONTROLLER] == 1) || !arrows;   /* the keyboard has one scheme: no arrows, nothing to change */
        switch (r->kind) {
        case ON_OFF: v = setting[r->arg] ? "ON" : "OFF"; break;
        case CONTROLLER: v = controller_value(); break;
        case STYLE: v = style_value(); break;
        case CHEAT: v = cheat_get(r->arg) ? "ON" : "OFF"; break;
        case CHOICE: v = choice_value(r->arg); break;
        case BIND_KEY: v = capture == 1 && i == chosen ? ((tick / 20) & 1 ? "PRESS A KEY" : "") : port_key_name(setting[r->arg]); break;
        case BIND_BTN: v = capture == 2 && i == chosen ? ((tick / 20) & 1 ? "PRESS A BUTTON" : "") : port_button_name(setting[r->arg]); break;
        case TEXT: {
            const char *a = join_address;
            size_t len = strlen(a);
            if (len > 24)
                a += len - 24;
            snprintf(n, sizeof n, "%s%s", a, editing && (tick / 20) & 1 ? "_" : "");
            v = *join_address || editing ? n : "NONE";
            break;
        }
        case PERCENT:
            snprintf(n, sizeof n, "%d%%", setting[r->arg] * 10);
            v = setting[r->arg] ? n : "OFF";
            break;
        default: v = ""; break;
        }
        if (!fixed)
            text(value, r->y, "<", LOOK_ARROW);
        int vx = value + 24;
        if (r->kind == LEVEL) {
            snprintf(n, sizeof n, "%d", setting[r->arg]);
            look_meter(dst, dst_w, dst_h, vx, r->y + 1, 20, setting[r->arg] * 10);
            text(vx + 150, r->y, n, i == chosen ? LOOK_PICK : LOOK_VALUE);
            vx += 150 + 12 * 3;
        } else {
            text(vx, r->y, v, i == chosen ? LOOK_PICK : LOOK_VALUE);
            vx += 12 * ((int)strlen(v) + 1);
        }
        r->right = fixed ? 0 : vx;
        if (!fixed)
            text(vx, r->y, ">", LOOK_ARROW);
    }
    if (tab == TAB_NETPLAY) {
        int y = box_bottom[G_NET] + 14;
        text(32, y, "EXPERIMENTAL: THE TWO SIDES CAN DESYNC IN PLAY", LOOK_LABEL);
        text(32, y + 24, "BOTH NEED THE SAME GAME DATA. THE HOST SHOWS", LOOK_LABEL);
        text(32, y + 48, "A ROOM CODE: TYPE OR PASTE (CTRL+V) IT HERE", LOOK_LABEL);
    }
    if (capture) {
        look_hint(dst, dst_w, dst_h, 32, 420, capture == 1 ? "PRESS THE NEW KEY" : "PRESS THE NEW BUTTON", 2);
        look_hint(dst, dst_w, dst_h, 32, 444, "ESC CANCELS", 2);
    } else if (editing) {
        look_hint(dst, dst_w, dst_h, 32, 420, "TYPE  CTRL+V PASTES  BACKSPACE ERASES", 2);
        look_hint(dst, dst_w, dst_h, 32, 444, "ENTER KEEPS IT  ESC CANCELS", 2);
    } else {
        look_hint(dst, dst_w, dst_h, 32, 420, "UP/DOWN CHOOSE  LEFT/RIGHT CHANGE  MOUSE WORKS", 2);
        look_hint(dst, dst_w, dst_h, 32, 444, tab >= TABS ? "ENTER/A SELECT  ESC/B BACK" : "ENTER/A SELECT  TAB/LB/RB PAGE  ESC/B CLOSE", 2);
    }
}

/* --- the control guide: a pad (or a keyboard and a mouse) drawn from port/art/, with what each control does in the chosen style -- */

static void disc(int cx, int cy, int r, uint32_t rgb);

static void dot_line(int x0, int y0, int x1, int y1, uint32_t rgb)               /* a leader: any slope, one pixel wide */
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0, sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        fill(x0, y0, x0, y0, rgb);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) err += dy, x0 += sx;
        if (e2 <= dx) err += dx, y0 += sy;
    }
}

enum { LEADER = 0x8890A8 };

/* a label at (tx, ty) (right-aligned to tx when `right`), joined to the parts it names */
static void label(int tx, int ty, int right, const char *s, const int (*to)[2], int n)
{
    const char *bar = strchr(s, '|');                    /* a '|' ends the first of two lines */
    char one[32];
    int first = bar ? (int)(bar - s) : (int)strlen(s), w = 12 * first, edge;
    snprintf(one, sizeof one, "%.*s", first, s);
    if (bar && 12 * (int)strlen(bar + 1) > w)
        w = 12 * (int)strlen(bar + 1);
    int x = right ? tx - w : tx;
    edge = right ? x - 6 : x + w + 6;
    text(right ? tx - 12 * first : x, ty, one, LOOK_VALUE);
    if (bar)
        text(right ? tx - 12 * (int)strlen(bar + 1) : x, ty + 20, bar + 1, LOOK_VALUE);
    for (int i = 0; i < n; i++) {
        dot_line(edge, ty + 8, to[i][0], to[i][1], LEADER);
        fill(to[i][0] - 2, to[i][1] - 2, to[i][0] + 2, to[i][1] + 2, LOOK_PICK);
    }
}

#define ONE(name, x, y) static const int name[1][2] = {{x, y}}

static void draw_guide(int style)
{
    int cx = dst_w / 2;
    static const char *const name[STYLES] = {"CLASSIC CONTROLS", "MODERN CONTROLS", "KEYBOARD AND MOUSE"};
    look_tab(dst, dst_w, dst_h, 32, 20, "CONTROL GUIDE", LOOK_CONTROLS, 1);
    int active = style == port_control_style();                  /* the page you opened on is the one in use */
    centred(cx, 56, name[style], active ? LOOK_PICK : LOOK_VALUE);
    text(cx - 12 * (int)strlen(name[style]) / 2 - 26, 56, "<", LOOK_ARROW);
    text(cx + 12 * (int)strlen(name[style]) / 2 + 12, 56, ">", LOOK_ARROW);
    if (active)
        text(dst_w - 14 - 12 * 6, 24, "IN USE", LOOK_PICK);
    if (style == STYLE_MOUSE) {
        look_box(dst, dst_w, dst_h, 14, 80, 306, 384, LOOK_CONTROLS, "KEYBOARD");
        look_box(dst, dst_w, dst_h, 322, 80, dst_w - 15, 384, LOOK_CONTROLS, "MOUSE");
        static const struct { const struct art *art; int x, y; const char *key, *does; } keys[] = {
            {&art_key_q, 36, 100, "Q", "1"}, {&art_key_w, 96, 100, "W", "2"}, {&art_key_e, 156, 100, "E", "3"},
            {&art_key_a, 36, 176, "A", "L"}, {&art_key_d, 156, 176, "D", "R"},
        };
        for (int i = 0; i < 5; i++) {
            art_draw(dst, dst_w, dst_h, keys[i].x, keys[i].y, keys[i].art, 0xE0E8F8, NULL);
            centred(keys[i].x + 22, keys[i].y + 50, keys[i].does, LOOK_PICK);
        }
        text(32, 252, "Q W E: CHARGE", LOOK_VALUE); text(32, 272, "WEAPONS 1 2 3 (X Y B)", LOOK_VALUE);
        text(32, 300, "A D: MOVE (L, R)", LOOK_VALUE);
        text(32, 328, "Z X C V = A B X Y", LOOK_VALUE); text(32, 352, "ARROWS, ENTER: MENUS", LOOK_VALUE);
        art_draw(dst, dst_w, dst_h, 350, 108, &art_mouse_left, 0xE0E8F8, NULL);
        text(476, 138, "LEFT BUTTON", LOOK_VALUE); text(476, 162, "FIRES (A)", LOOK_PICK);
        art_draw(dst, dst_w, dst_h, 373, 236, &art_mouse_move, 0xE0E8F8, NULL);
        text(476, 252, "MOVE IT", LOOK_VALUE); text(476, 276, "AIMS", LOOK_PICK);
    } else {
        const int ax = 170, ay = 100;
        const uint32_t letters[4] = {0xFFE040, 0x70A0FF, 0xFF4040, 0x40E060};         /* Y X B A, as the pad's own */
        art_draw(dst, dst_w, dst_h, ax, ay, &art_pad, 0xC8D0E0, letters);
        /* the parts, on the 300 x 226 drawing */
        ONE(left_stick, ax + 77, ay + 64); ONE(right_stick, ax + 188, ay + 121); ONE(dpad, ax + 113, ay + 119);
        ONE(lt, ax + 61, ay + 10); ONE(lb, ax + 80, ay + 22); ONE(rt, ax + 241, ay + 10); ONE(rb, ax + 220, ay + 22);
        ONE(btn_a, ax + 228, ay + 84);
        static const int xyb[3][2] = {{170 + 228, 100 + 43}, {170 + 207, 100 + 64}, {170 + 249, 100 + 64}};   /* Y X B */
        const int left = 14, right = dst_w - 14;
        {                                                                               /* START: the pad's menu button, labelled below */
            centred(ax + 174, ay + 230, "START", LOOK_VALUE);
            dot_line(ax + 174, ay + 228, ax + 174, ay + 64, LEADER);
            fill(ax + 172, ay + 62, ax + 176, ay + 66, LOOK_PICK);
        }
        if (style == STYLE_CLASSIC) {
            label(left, 66, 0, "LT: MOVE", lt, 1);
            label(left, 100, 0, "LB: MOVE", lb, 1);
            label(left, 160, 0, "STICK: AIM", left_stick, 1);
            label(left, 228, 0, "D-PAD: MENUS", dpad, 1);
            label(right, 66, 1, "RT: MOVE", rt, 1);
            label(right, 100, 1, "RB: MOVE", rb, 1);
            label(right, 136, 1, "X Y B: CHARGE|WEAPONS 1 2 3", xyb, 3);
            label(right, 196, 1, "A: FIRE", btn_a, 1);
        } else {
            label(left, 62, 0, "LT: CHARGE|WEAPON 1 (X)", lt, 1);
            label(left, 108, 0, "LB: CHARGE|WEAPON 2 (Y)", lb, 1);
            label(left, 168, 0, "STICK: MOVE", left_stick, 1);
            label(right, 66, 1, "RT: FIRE (A)", rt, 1);
            label(right, 108, 1, "RB: CHARGE|WEAPON 3 (B)", rb, 1);
            label(right, 228, 1, "STICK: AIM", right_stick, 1);
            centred(cx, 372, "THE FACE BUTTONS WORK AS WELL", LOOK_LABEL);
        }
    }
    centred(cx, 396, "A BUTTON TEST   B BACK", LOOK_WORD);
    look_hint(dst, dst_w, dst_h, 32, 424, "LEFT/RIGHT, SHOULDER OR TAB: OTHER CONTROLS", 2);
}

/* --- the button test: the stick, the direction pad, the triggers' travel and the buttons, lit while held ------------------- */

enum { DARK = 0x303848, LIT = 0xFFD840, BUTTON = 0x505868 };

static void disc(int cx, int cy, int r, uint32_t rgb)
{
    for (int y = -r; y <= r; y++) {
        int x = (int)sqrtf((float)(r * r - y * y) + 0.5f);
        fill(cx - x, cy + y, cx + x, cy + y, rgb);
    }
}

static void button(int cx, int cy, const char *name, int on)
{
    disc(cx, cy, 27, on ? 0xFFFFFF : 0x202830);
    disc(cx, cy, 24, on ? LIT : BUTTON);
    centred(cx, cy + 36, name, on ? LOOK_PICK : LOOK_LABEL);
}

/* an arrow head, its tip 62 from cx, cy */
static void arrow(int cx, int cy, int dx, int dy, int on)
{
    for (int i = 0; i < 30; i++) {
        int at = 62 - i, half = i * 2 / 3;
        if (dx)
            fill(cx + dx * at, cy - half, cx + dx * at, cy + half, on ? LIT : DARK);
        else
            fill(cx - half, cy + dy * at, cx + half, cy + dy * at, on ? LIT : DARK);
    }
}

/* a trigger's travel; its name lights from where the game takes it as pressed */
static void trigger(int x, int y, const char *name, int v)
{
    char n[8];
    v = v > 255 ? 255 : v < 0 ? 0 : v;
    snprintf(n, sizeof n, "%3d", v);
    text(x, y, name, v >= 0xC0 ? LOOK_PICK : LOOK_LABEL);
    text(x + 124, y, n, v ? LOOK_VALUE : LOOK_OFF);
    look_meter(dst, dst_w, dst_h, x, y + 22, 23, v * 100 / 255);
}

static void draw_test(void)
{
    struct port_input in = port_input;
    if (game_aims_with_buttons())
        in.on |= in.aim;                                     /* the right stick, as the game gets it */
    int cx = dst_w / 2, left = cx - 304, y = 168;
    centred(cx, 24, "BUTTON TEST", LOOK_VALUE);
    centred(cx, 48, controller_value(), LOOK_WORD);
    look_box(dst, dst_w, dst_h, left, 80, left + 196, 256, LOOK_CONTROLS, "STICK");
    look_box(dst, dst_w, dst_h, left + 206, 80, left + 402, 256, LOOK_CONTROLS, "D-PAD");
    look_box(dst, dst_w, dst_h, left + 412, 80, left + 608, 256, LOOK_CONTROLS, "TRIGGERS");
    look_box(dst, dst_w, dst_h, left, 276, left + 608, 408, LOOK_CONTROLS, "BUTTONS");
    int x = left + 98;
    disc(x, y, 64, DARK);
    disc(x + in.lx * 40 / 128, y + in.ly * 40 / 128, 22, in.lx * in.lx + in.ly * in.ly >= 0x400 ? LIT : BUTTON);
    x = left + 304;
    arrow(x, y, 0, -1, !!(in.on & B_UP));
    arrow(x, y, 0, 1, !!(in.on & B_DOWN));
    arrow(x, y, -1, 0, !!(in.on & B_LEFT));
    arrow(x, y, 1, 0, !!(in.on & B_RIGHT));
    trigger(left + 430, 112, "L", in.l);
    trigger(left + 430, 184, "R", in.r);
    static const struct { const char *name; int bit; } of[] = {{"A", B_A}, {"B", B_B}, {"X", B_X}, {"Y", B_Y}, {"START", B_START}};
    for (int i = 0; i < 5; i++)
        button(left + 64 + i * 120, 330, of[i].name, !!(in.on & of[i].bit));
    centred(cx, 444, "START + B, OR ESC, TO CLOSE", LOOK_WORD);
}

/* the connecting screens: a title tab, lines of text and a hint, on the OSD's look */
void osd_message(uint32_t *f, int w, int h, const char *title, const char *const *lines, int n, const char *hint)
{
    dst = f, dst_w = w, dst_h = h;
    look_back(f, w, h);
    look_tab(dst, dst_w, dst_h, 32, 20, title, LOOK_NETPLAY, 1);
    for (int i = 0; i < n; i++)
        text(32, 100 + 36 * i, lines[i], i ? LOOK_VALUE : LOOK_PICK);
    look_hint(dst, dst_w, dst_h, 32, 444, hint, 2);
}

/* --- a frame -------------------------------------------------------------------------------------------------------------- */

static void net_go(int kind)
{
    if (kind == NET_JOIN && !*join_address)
        return;
    settings_save();
    address_save();
    if (!setting[SET_NET_STUN])
        setenv("PORT_NET_STUN", "off", 1);
    if (kind == NET_HOST)
        port_restart_with("--host", 0);
    else
        port_restart_with("--join", kind == NET_LAN ? "lan" : join_address);
}

/* a key or a button given to an action: the one that had it takes this action's old one, so no two share */
static void bind(int set, int first, int count, int v)
{
    for (int j = first; j < first + count; j++)
        if (j != set && setting[j] == v)
            setting[j] = setting[set];
    setting[set] = v;
}

int osd_frame(uint32_t *f, int w, int h, uint32_t held, int escape)
{
    static int open, testing, row, repeat, tab, guide, gpage;
    static uint32_t last;
    dst = f, dst_w = w, dst_h = h;
    tick++;
    if (!open) {
        open = 1, testing = 0, repeat = 0, guide = 0, tab = 0, row = 0, last = ~0u;     /* what is held as it opens counts once it is let go */
        capture = editing = 0;
        address_load();
        port_osd_key();
        port_osd_text();
    }
    const struct osd_pointer *mp = &port_osd_pointer;
    uint32_t pressed = held & ~last, ways = held & (B_UP | B_DOWN | B_LEFT | B_RIGHT);
    last = held;
    repeat = ways ? repeat + 1 : 0;
    if (repeat > 24 && repeat % 5 == 0)
        pressed |= ways;
    escape |= (pressed & PORT_MENU_BUTTON) != 0 || mp->right;
    if (testing) {
        if (escape || (held & (B_START | B_B)) == (B_START | B_B))
            testing = 0;
    } else if (guide) {
        if (pressed & (B_LEFT | B_PREV))
            gpage = (gpage + STYLES - 1) % STYLES;
        if (pressed & (B_RIGHT | B_NEXT))
            gpage = (gpage + 1) % STYLES;
        if (pressed & (B_A | B_START) || mp->left)
            testing = 1;
        else if (escape || (pressed & B_B))
            guide = 0;
    } else if (capture) {                                  /* a key or a button asked for: nothing else happens */
        layout(tab);
        const struct item *r = &items[row];
        if (escape) {
            capture = 0;
        } else if (capture == 1) {
            int k = port_osd_key();
            if (k && k != SDL_SCANCODE_ESCAPE)
                bind(r->arg, SET_KEY_FIRST, SET_KEYS, k), capture = 0, last = ~0u;     /* the key still held is not a press of its new meaning */
        } else {
            int b = port_pad_button();
            if (b < 0)
                capture_armed = 1;
            else if (capture_armed)
                bind(r->arg, SET_BTN_FIRST, SET_BTNS, b), capture = 0, last = ~0u;
        }
    } else if (editing) {                                  /* the address typed */
        const char *t = port_osd_text();
        size_t n = strlen(join_address);
        for (; *t && n < sizeof join_address - 1; t++)
            if ((unsigned char)*t >= 32 && (unsigned char)*t < 127)
                join_address[n++] = *t, join_address[n] = 0;
        int k = port_osd_key();
        if (k == SDL_SCANCODE_BACKSPACE && n)
            join_address[n - 1] = 0;
        if (escape)
            editing = 0, address_load();
        else if (k == SDL_SCANCODE_RETURN || k == SDL_SCANCODE_KP_ENTER)
            editing = 0, address_save();
    } else {
        if (tab < TABS && (pressed & (B_PREV | B_NEXT))) {
            tab = (tab + (pressed & B_PREV ? TABS - 1 : 1)) % TABS;
            row = 0;
        }
        layout(tab);
        if (row >= nitems)
            row = 0;
        if (nitems && (pressed & (B_UP | B_DOWN)))
            row = (row + (pressed & B_UP ? nitems - 1 : 1)) % nitems;
        if (nitems && mp->wheel)
            row = (row + (mp->wheel > 0 ? nitems - 1 : 1)) % nitems;
        int by = pressed & B_LEFT ? -1 : pressed & B_RIGHT ? 1 : 0, ok = (pressed & (B_A | B_START)) != 0;
        if (mp->moved)                                      /* the pointer chooses the row it moves onto */
            for (int i = 0; i < nitems; i++)
                if (mp->x >= 14 && mp->x < dst_w - 15 && mp->y >= items[i].y - 5 && mp->y <= items[i].y + 18)
                    row = i;
        if (mp->left) {
            if (mp->y >= 40 && mp->y < 82) {
                for (int p = 0; p < TABS; p++)
                    if (mp->x >= tab_x[p] && mp->x < tab_x[p + 1] - 18 && p != (tab >= TABS ? TAB_CONTROLS : tab))
                        tab = p, row = 0;
                layout(tab);
            } else {
                for (int i = 0; i < nitems; i++)
                    if (mp->x >= 14 && mp->x < dst_w - 15 && mp->y >= items[i].y - 5 && mp->y <= items[i].y + 18) {
                        row = i;
                        if (items[i].right && mp->x >= items[i].right - 6)
                            by = 1;
                        else if (items[i].right && mp->x >= 264 && mp->x < 294)
                            by = -1;
                        else
                            ok = 1;
                    }
            }
        }
        const struct item *r = &items[row];
        if (nitems && (by || ok)) {
            switch (r->kind) {
            case ON_OFF: setting_step(r->arg, 1); break;
            case LEVEL: if (by) setting_step(r->arg, by); break;
            case PERCENT: setting[r->arg] = (setting[r->arg] + (by ? by : 1) + 11) % 11; break;
            case CHOICE:
                setting[r->arg] = (setting[r->arg] + (by ? by : 1) + choice_count(r->arg)) % choice_count(r->arg);
                if (r->arg == SET_AUDIO_DEVICE || r->arg == SET_AUDIO_MODE)
                    port_audio_changed();
                break;
            case CONTROLLER: step_controller(by ? by : 1); break;
            case STYLE:
                if (by && setting[SET_CONTROLLER] != 1)      /* with the keyboard, the keyboard and mouse are all there is */
                    setting[SET_STYLE] = setting[SET_STYLE] == STYLE_MODERN ? STYLE_CLASSIC : STYLE_MODERN;
                else if (ok)
                    guide = 1, gpage = port_control_style();   /* A on the chosen controls: how they work, drawn; the others are a page away */
                break;
            case CHEAT: cheat_set(r->arg, !cheat_get(r->arg)); break;
            case BIND_KEY: if (ok) capture = 1, port_osd_key(); break;
            case BIND_BTN: if (ok) capture = 2, capture_armed = 0; break;
            case TEXT: if (ok) editing = 1, port_osd_text(), port_osd_key(); break;
            case OPEN: if (ok) tab = r->arg, row = 0; break;
            case DEFAULTS:
                if (ok) {
                    if (r->arg != 1) setting_reset(SET_KEY_FIRST, SET_KEYS);
                    if (r->arg != 0) setting_reset(SET_BTN_FIRST, SET_BTNS);
                }
                break;
            case NET_HOST: case NET_LAN: case NET_JOIN: if (ok) net_go(r->kind); break;
            case RESTART: if (ok) { settings_save(); port_restart(); } break;
            case QUIT: if (ok) port_quit(); break;
            default: break;
            }
        }
        if (!guide && !capture && !editing && (escape || (pressed & B_B))) {
            if (tab >= TABS)
                tab = TAB_CONTROLS, row = 0;
            else
                open = 0;
        } else if (nitems && r->kind == CLOSE && ok)
            open = 0;
    }
    look_back(f, w, h);
    if (testing)
        draw_test();
    else if (guide)
        draw_guide(gpage);
    else {
        layout(tab);
        draw_rows(tab, row);
    }
    return open;
}
