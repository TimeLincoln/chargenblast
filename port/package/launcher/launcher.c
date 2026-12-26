#define _GNU_SOURCE
// launcher.c: what the package starts. The game runs if this version has made it. If not, it is made from the player's own
// disc: the .gdi beside the package, or one picked by hand. One window, in the look of the Bangai-O port's (menu_look.c).
//   home: ChargenblastData beside the package if .portable is there too, else ~/.local/share/Chargenblast or %LOCALAPPDATA%\Chargenblast
//   home/made-by: the version that made home/bin
// launcher --make DISC  makes it without a window.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdio.h>

#include "make.h"
#include "menu_font.h"
#include "menu_look.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define EXE ".exe"
#else
#include <stdlib.h>
#include <unistd.h>
#define EXE ""
#endif

enum { W = 640, H = 480 };
static uint32_t frame[W * H];
static char beside[FOLDER_MAX], id[64];

static const char *path(const char *folder, const char *name)
{
    static char p[4][PATH_SIZE];
    static int n;
    n = (n + 1) % 4;
    SDL_snprintf(p[n], sizeof p[n], "%s/%s", folder, name);
    return p[n];
}
static void first_line(const char *file, char *out, size_t size)
{
    char *s = SDL_LoadFile(file, NULL);
    SDL_strlcpy(out, s ? s : "", size);
    for (char *end; (end = SDL_strpbrk(out, "\r\n"));)
        *end = 0;
    SDL_free(s);
}

// ---- folders

static bool can_write(const char *folder)
{
    const char *p = path(folder, ".writing");
    bool good = SDL_SaveFile(p, "", 0);
    if (good)
        SDL_RemovePath(p);
    return good;
}
static bool set_portable(int want) // 1, 0: makes or removes .portable; -1: as it is. Sets home; true if it is beside now
{
    const char *mark = path(beside, ".portable");
    if (want >= 0)
        SDL_RemovePath(home); // only if it is empty
    if (want == 1)
        SDL_SaveFile(mark, "", 0);
    else if (want == 0)
        SDL_RemovePath(mark);
    if (SDL_GetPathInfo(mark, NULL)) {
        SDL_snprintf(home, sizeof home, "%s/ChargenblastData", beside);
        if (SDL_CreateDirectory(home) && can_write(home))
            return true;
        SDL_Log("Charge 'N Blast: .portable is there, but %s cannot be written to; using the user's folder", home);
    }
#ifdef _WIN32
    const char *user = SDL_getenv("LOCALAPPDATA");
    SDL_snprintf(home, sizeof home, "%s\\Chargenblast", user ? user : beside);
#else
    const char *xdg = SDL_getenv("XDG_DATA_HOME"), *user = SDL_getenv("HOME");
    SDL_snprintf(home, sizeof home, "%s%s/Chargenblast", xdg && *xdg ? xdg : user ? user : "", xdg && *xdg ? "" : "/.local/share");
#endif
    SDL_CreateDirectory(home);
    return false;
}
static void set_folders(void)
{
    SDL_strlcpy(beside, SDL_GetBasePath(), sizeof beside);
    for (size_t n = SDL_strlen(beside); n > 1 && (beside[n - 1] == '/' || beside[n - 1] == '\\'); n--)
        beside[n - 1] = 0;
    SDL_strlcpy(kit, path(beside, "kit"), sizeof kit);
#ifndef _WIN32
    const char *package = SDL_getenv("APPIMAGE");
    if (package && *package) {
        SDL_strlcpy(beside, package, sizeof beside);
        *SDL_strrchr(beside, '/') = 0;
    }
#endif
    set_portable(-1);
    first_line(path(kit, "ID"), id, sizeof id);
}

// ---- the game

static bool made(void)
{
    char by[64];
    first_line(path(home, "made-by"), by, sizeof by);
    return id[0] && !SDL_strcmp(by, id) && SDL_GetPathInfo(path(home, "bin/chargenblast" EXE), NULL);
}
static int play(int argc, char **argv) // comes back when the game has ended, or could not start
{
    const char *program = path(home, "bin/chargenblast" EXE);
    static char data[PATH_SIZE], vmu[PATH_SIZE];
    SDL_snprintf(data, sizeof data, "%s/bin/data", home);
    SDL_snprintf(vmu, sizeof vmu, "%s/vmu", home);
    const char **args = SDL_calloc((size_t)argc + 6, sizeof *args);
    int n = 0;
    args[n++] = program;
    args[n++] = "--data";
    args[n++] = data;
    args[n++] = "--vmu";
    args[n++] = vmu;
    for (int i = 1; i < argc; i++)
        args[n++] = argv[i];
#ifdef _WIN32
    SDL_Environment *env = SDL_CreateEnvironment(true);
    SDL_PropertiesID p = SDL_CreateProperties();
    SDL_SetPointerProperty(p, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args);
    SDL_SetPointerProperty(p, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env);
    SetCurrentDirectoryA(path(home, "bin")); // SDL 3.2 has no working-directory property: the game starts in its folder
    SDL_Process *game = SDL_CreateProcessWithProperties(p);
    int code = 1;
    if (game)
        SDL_WaitProcess(game, true, &code);
    else
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Charge 'N Blast", SDL_GetError(), NULL);
    return code;
#else
    char libraries[PATH_SIZE]; // SDL 3 comes with the package (the game was linked against it)
    SDL_snprintf(libraries, sizeof libraries, "%s/sdl%s%s", kit, getenv("LD_LIBRARY_PATH") ? ":" : "", getenv("LD_LIBRARY_PATH") ? getenv("LD_LIBRARY_PATH") : "");
    setenv("LD_LIBRARY_PATH", libraries, 1);
    execv(program, (char **)args);
    perror(program);
    return 1;
#endif
}

#ifdef _WIN32
static HANDLE job; // the maker's programs end with this one, however it ends
static void making(bool on)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {0};
    if (!job) {
        job = CreateJobObjectW(NULL, NULL);
        AssignProcessToJobObject(job, GetCurrentProcess());
    }
    limit.BasicLimitInformation.LimitFlags = on ? JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE : 0;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit);
    SetPriorityClass(GetCurrentProcess(), on ? BELOW_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS);
}
#else
static void making(bool on) { (void)on; }
#endif

static void sign(void) { SDL_SaveFile(path(home, "made-by"), id, SDL_strlen(id)); }

static int make_without_window(const char *disc)
{
    char said[256], last[256] = "", full[PATH_SIZE];
    int percent, state;
    if (disc[0] != '/' && disc[0] != '\\' && disc[1] != ':') {
        char *now = SDL_GetCurrentDirectory();
        SDL_snprintf(full, sizeof full, "%s%s", now ? now : "", disc);
        SDL_free(now);
        disc = full;
    }
    char found[PATH_SIZE], wrong[256];
    find_start(disc);
    while ((state = find_state(found, sizeof found, wrong, sizeof wrong)) == FIND_BUSY)
        SDL_Delay(50);
    if (state != FIND_FOUND)
        return fprintf(stderr, "%s\n", wrong[0] ? wrong : "There is no disc image of Charge 'N Blast there."), 1;
    disc = found;
    making(true);
    make_start(disc, false);
    do {
        SDL_Delay(50);
        state = make_state(&percent, said, sizeof said);
        if (SDL_strcmp(said, last))
            printf("%3d %s\n", percent, said), fflush(stdout);
        SDL_strlcpy(last, said, sizeof last);
    } while (state == MAKE_BUSY);
    making(false);
    if (state == MAKE_DONE)
        sign(), printf("%s\n", home);
    return state != MAKE_DONE;
}

// ---- the window

static char picked[PATH_SIZE];
static SDL_AtomicInt has_picked;
static void SDLCALL on_pick(void *user, const char *const *files, int filter)
{
    (void)user, (void)filter;
    if (files && files[0]) {
        SDL_strlcpy(picked, files[0], sizeof picked);
        SDL_SetAtomicInt(&has_picked, 1);
    }
}

static int text(int y, const char *s, uint32_t c) // broken at a space, or every 47 characters; three lines at most; the y past it
{
    char part[48];
    for (int i = 0; i < 3 && (i == 0 || *s); i++, y += 22) {
        size_t n = SDL_strlcpy(part, s, sizeof part);
        if (n >= sizeof part) {
            char *space = SDL_strrchr(part, ' ');
            if (space && space > part + 20)
                *space = 0;
        }
        menu_text(frame, W, H, 32, y, part, c, 2);
        s += SDL_strlen(part);
        s += *s == ' ';
    }
    return y;
}

int main(int argc, char **argv)
{
    enum { FINDING, MISSING, READY, MAKING, FAILED } at = FINDING;
    char disc[PATH_SIZE] = "", said[256] = "";
    bool wide = false;
    set_folders();
    if (argc == 3 && !SDL_strcmp(argv[1], "--make"))
        return make_without_window(argv[2]);
    if (made())
        return play(argc, argv);

    SDL_Window *window;
    SDL_Renderer *r;
    SDL_SetAppMetadata("Charge 'N Blast", id, "chargenblast");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD) || !SDL_CreateWindowAndRenderer("Charge 'N Blast", W, H, SDL_WINDOW_RESIZABLE, &window, &r))
        return SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Charge 'N Blast", SDL_GetError(), NULL), 1;
    SDL_Rect screen;
    if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(window), &screen)) {
        int h = SDL_clamp(SDL_min(screen.h * 85 / 100, screen.w * 85 / 100 * H / W), H, 2 * H);
        SDL_SetWindowSize(window, h * W / H, h);
        SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    }
    SDL_SetRenderLogicalPresentation(r, W, H, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_Texture *t = SDL_CreateTexture(r, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, W, H);
    int percent = 0, portable = set_portable(-1);
    bool look = true, done = false;

    while (!done) {
        bool again = false, pick = false, quit = false, box = false, start = false;
        int box_y = at == READY ? 256 : 384;
        if (look) { // at the start, in another place, or asked to
            look = false;
            if (made()) { // it was made there
                done = true;
                break;
            }
            if (at != READY)
                at = FINDING, said[0] = 0, find_start(beside);
        }
        for (SDL_Event e; SDL_PollEvent(&e);) {
            SDL_Keycode key = e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat ? e.key.key : 0;
            int b = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ? e.gbutton.button : -1;
            if (e.type == SDL_EVENT_GAMEPAD_ADDED)
                SDL_OpenGamepad(e.gdevice.which);
            again |= key == SDLK_RETURN || key == SDLK_KP_ENTER || b == SDL_GAMEPAD_BUTTON_SOUTH;
            pick |= key == SDLK_O || b == SDL_GAMEPAD_BUTTON_WEST;
            box |= key == SDLK_P || b == SDL_GAMEPAD_BUTTON_NORTH;
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && SDL_ConvertEventToRenderCoordinates(r, &e)) {
                box |= e.button.y >= box_y - 8 && e.button.y < box_y + 22;
                bool row = e.button.y >= 412 && e.button.y < 440; // the first row of hints: its words are buttons too
                again |= row && (at == READY ? e.button.x < 320 : e.button.x >= 320);
                pick |= row && (at == READY ? e.button.x >= 320 : e.button.x < 320);
            }
            quit |= key == SDLK_ESCAPE || (b == SDL_GAMEPAD_BUTTON_EAST && at != MAKING) || e.type == SDL_EVENT_QUIT;
        }
        if (quit) {
            if (at == MAKING || at == FINDING)
                make_stop();
            SDL_Quit();
            return 0;
        }
        if (at == FINDING) {
            int state = find_state(disc, sizeof disc, said, sizeof said);
            if (state == FIND_FOUND)
                at = READY;
            else if (state == FIND_NONE) {
                at = MISSING;
                if (!said[0])
                    SDL_strlcpy(said, "There is no disc image of Charge 'N Blast here.", sizeof said);
            }
        } else if (at == MAKING) {
            int state = make_state(&percent, said, sizeof said);
            if (state == MAKE_DONE)
                sign(), done = true;
            else if (state == MAKE_FAILED)
                at = FAILED;
            if (state != MAKE_BUSY)
                making(false);
        } else if (box) {
            portable = set_portable(!portable);
            look = true;
            continue;
        } else {
            static const SDL_DialogFileFilter kinds[] = {{"Dreamcast disc images", "gdi;cue"}, {"All files", "*"}};
            if (pick)
                SDL_ShowOpenFileDialog(on_pick, NULL, window, kinds, 2, path(beside, ""), false);
            if (SDL_SetAtomicInt(&has_picked, 0))
                at = FINDING, said[0] = disc[0] = 0, find_start(picked);
            else if (again && at == READY)
                start = true;
            else if (again)
                look = true;
        }
        if (start) {
            at = MAKING, percent = 0, said[0] = 0;
            making(true);
            make_start(disc, wide);
        }

        for (int i = 0; i < W * H; i++)
            frame[i] = LOOK_TINT;
        if (at == MAKING) {
            look_box(frame, W, H, 14, 150, W - 15, 290, LOOK_GAME, "MAKING THE GAME FROM YOUR DISC");
            text(176, said, LOOK_VALUE);
            for (int i = 0; i < 48; i++) // as a line of text: a cell for each character
                look_fill(frame, W, H, 32 + i * 12, 210, 32 + i * 12 + 9, 210 + 13, 0xFFFFFF, i * 100 < percent * 48 ? 255 : 30);
            text(246, "ONLY THE FIRST TIME. THIS TAKES A FEW MINUTES.", LOOK_WORD);
            look_hint(frame, W, H, 32, 444, "ESC STOP AND EXIT", 2);
        } else if (at == READY) {
            look_box(frame, W, H, 14, 130, W - 15, 290, LOOK_GAME, "DISC IMAGE FOUND");
            text(156, "THIS IS THE RIGHT DISC. READY TO MAKE THE GAME.", LOOK_SOUND);
            text(178, disc, LOOK_PICK);
            look_hint(frame, W, H, 32, 420, "ENTER/A MAKE THE GAME  O/X CHOOSE THE FILE", 2);
            look_hint(frame, W, H, 32, 444, "ESC/B EXIT", 2);
        } else {
            look_box(frame, W, H, 14, 60, W - 15, 360, LOOK_GAME, at == FAILED ? "THE GAME WAS NOT MADE" : "DISC IMAGE NEEDED");
            text(84, "PLACE YOUR CHARGE 'N BLAST (USA) DISC IMAGE", LOOK_VALUE);
            text(106, "(GDI OR CUE, WITH ITS TRACK FILES) NEXT TO THIS PROGRAM, IN", LOOK_VALUE);
            text(150, beside, LOOK_PICK);
            text(206, "ITS BOOT FILE, 1ST_READ.US, HAS THIS SHA-1:", LOOK_LABEL);
            text(232, "9B7AF693759A929E783B69E4DE77019BD64E1669", LOOK_VALUE);
            text(284, at == FINDING ? "LOOKING..." : said, at == FINDING ? LOOK_WORD : LOOK_WARN);
            look_hint(frame, W, H, 32, 420, "O/X CHOOSE THE FILE  ENTER/A LOOK AGAIN", 2);
            look_hint(frame, W, H, 32, 444, "ESC/B EXIT", 2);
        }
        if (at != MAKING)
            text(box_y, portable ? "[X] P/Y PORTABLE: KEEP ALL FILES HERE" : "[ ] P/Y PORTABLE: KEEP ALL FILES HERE", portable ? LOOK_PICK : LOOK_LABEL);
        SDL_UpdateTexture(t, NULL, frame, W * 4);
        SDL_RenderClear(r);
        SDL_RenderTexture(r, t, NULL, NULL);
        SDL_RenderPresent(r);
        SDL_Delay(30);
    }
    SDL_Quit();
    return play(argc, argv);
}
