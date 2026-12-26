// make.c: makes the game from the player's disc: kit/python runs kit/make_game.py, which prints `PERCENT text` lines (and `ERROR text` at a failure).
// Nothing of the game is in the package: everything made from the disc is put in the game's folder (home).
#include "make.h"

#include <stdio.h>

char kit[FOLDER_MAX], home[FOLDER_MAX];

static SDL_Thread *thread;
static SDL_Process *process;
static SDL_Mutex *lock;
static SDL_AtomicInt stop, state;
static int shown_percent;
static char shown[256], disc_path[PATH_SIZE];
static bool want_wide;

static void say(int percent, const char *text)
{
    SDL_LockMutex(lock);
    shown_percent = percent;
    SDL_strlcpy(shown, text, sizeof shown);
    SDL_UnlockMutex(lock);
}

// ---- looking for the disc: make_game.py --find prints `found PATH` for the first image of the right game, `wrong NAME: WHY` for one that is not it

static SDL_Thread *finder;
static SDL_Process *finding;
static SDL_AtomicInt find_done;
static char find_place[PATH_SIZE], find_path[PATH_SIZE], find_wrong[256];

// The next character of a program's output; false at its end. The pipe does not wait (an empty read says "not ready", which is not the end).
static bool next_char(SDL_IOStream *out, char *c)
{
    for (;;) {
        if (out && SDL_ReadIO(out, c, 1) == 1)
            return true;
        if (!out || SDL_GetIOStatus(out) != SDL_IO_STATUS_NOT_READY)
            return false;
        SDL_Delay(10);
    }
}

static SDL_Process *start_python(const char **args)
{
    SDL_Environment *env = SDL_CreateEnvironment(true);
#ifndef _WIN32
    char libraries[PATH_SIZE];
    SDL_snprintf(libraries, sizeof libraries, "%s/lib", kit); // the kit's own libraries (Python's, LLVM's)
    SDL_SetEnvironmentVariable(env, "LD_LIBRARY_PATH", libraries, true);
#endif
    SDL_PropertiesID p = SDL_CreateProperties();
    SDL_SetPointerProperty(p, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void *)args);
    SDL_SetPointerProperty(p, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env);
    SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(p, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
#ifdef _WIN32
    SDL_SetBooleanProperty(p, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true); // no console window
#endif
    SDL_Process *started = SDL_CreateProcessWithProperties(p);
    SDL_DestroyProperties(p);
    SDL_DestroyEnvironment(env);
    return started;
}

static void python_path(char *python, char *script, size_t size)
{
#ifdef _WIN32
    SDL_snprintf(python, size, "%s/python/python.exe", kit);
#else
    SDL_snprintf(python, size, "%s/python/bin/python3", kit);
#endif
    SDL_snprintf(script, size, "%s/make_game.py", kit);
}

static int SDLCALL find_thread(void *unused)
{
    (void)unused;
    char python[PATH_SIZE], script[PATH_SIZE];
    python_path(python, script, sizeof python);
    const char *args[] = {python, "-I", script, "--kit", kit, "--find", find_place, NULL};
    SDL_Process *looking = start_python(args);
    if (looking) {
        finding = looking;
        SDL_IOStream *out = SDL_GetProcessOutput(looking);
        char line[PATH_SIZE + 16];
        size_t n = 0;
        for (char c; next_char(out, &c);) {
            if (c != '\n' && c != '\r') {
                if (n + 1 < sizeof line)
                    line[n++] = c;
                continue;
            }
            line[n] = 0;
            n = 0;
            if (!SDL_strncmp(line, "found ", 6) && !find_path[0])
                SDL_strlcpy(find_path, line + 6, sizeof find_path);
            else if (!SDL_strncmp(line, "wrong ", 6) && !find_wrong[0])
                SDL_strlcpy(find_wrong, line + 6, sizeof find_wrong);
        }
        int code;
        SDL_WaitProcess(looking, true, &code);
        SDL_DestroyProcess(looking);
        finding = NULL;
    } else
        SDL_snprintf(find_wrong, sizeof find_wrong, "The maker could not be started: %s", SDL_GetError());
    SDL_SetAtomicInt(&find_done, 1);
    return 0;
}

void find_start(const char *place)
{
    if (finder) {
        SDL_WaitThread(finder, NULL);
        finder = NULL;
    }
    SDL_strlcpy(find_place, place, sizeof find_place);
    find_path[0] = find_wrong[0] = 0;
    SDL_SetAtomicInt(&find_done, 0);
    finder = SDL_CreateThread(find_thread, "find", NULL);
}

int find_state(char *found, size_t size, char *wrong, size_t wsize)
{
    if (!SDL_GetAtomicInt(&find_done))
        return FIND_BUSY;
    if (finder) {
        SDL_WaitThread(finder, NULL);
        finder = NULL;
    }
    SDL_strlcpy(found, find_path, size);
    SDL_strlcpy(wrong, find_wrong, wsize);
    return find_path[0] ? FIND_FOUND : FIND_NONE;
}

static int SDLCALL make_thread(void *unused)
{
    (void)unused;
    char python[PATH_SIZE], script[PATH_SIZE], wide[2] = {want_wide ? '1' : '0', 0};
    python_path(python, script, sizeof python);
    const char *args[] = {python, "-I", script, "--kit", kit, "--home", home, "--disc", disc_path, "--wide", wide, NULL};
    process = start_python(args);
    if (!process) {
        char text[256];
        SDL_snprintf(text, sizeof text, "The maker could not be started: %s", SDL_GetError());
        say(0, text);
        SDL_SetAtomicInt(&state, MAKE_FAILED);
        return 1;
    }
    SDL_IOStream *out = SDL_GetProcessOutput(process);
    char line[512];
    size_t n = 0;
    bool failed = false;
    for (char c; next_char(out, &c);) {
        if (c != '\n' && c != '\r') {
            if (n + 1 < sizeof line)
                line[n++] = c;
            continue;
        }
        line[n] = 0;
        n = 0;
        if (!SDL_strncmp(line, "ERROR ", 6)) {
            say(shown_percent, line + 6);
            failed = true;
        } else if (line[0] >= '0' && line[0] <= '9') {
            char *space = SDL_strchr(line, ' ');
            if (space)
                say(SDL_atoi(line), space + 1);
        }
    }
    int code = 1;
    SDL_WaitProcess(process, true, &code);
    SDL_DestroyProcess(process);
    process = NULL;
    if (SDL_GetAtomicInt(&stop))
        say(0, "Stopped.");
    SDL_SetAtomicInt(&state, code == 0 && !failed && !SDL_GetAtomicInt(&stop) ? MAKE_DONE : MAKE_FAILED);
    if (code != 0 && !failed && !SDL_GetAtomicInt(&stop))
        say(shown_percent, "The maker stopped without saying why. See make.log in the game's folder.");
    return 0;
}

void make_start(const char *disc, bool wide)
{
    if (!lock)
        lock = SDL_CreateMutex();
    SDL_strlcpy(disc_path, disc, sizeof disc_path);
    want_wide = wide;
    SDL_SetAtomicInt(&stop, 0);
    SDL_SetAtomicInt(&state, MAKE_BUSY);
    say(0, "Starting.");
    thread = SDL_CreateThread(make_thread, "make", NULL);
}

int make_state(int *percent, char *said, size_t size)
{
    SDL_LockMutex(lock);
    *percent = shown_percent;
    SDL_strlcpy(said, shown, size);
    SDL_UnlockMutex(lock);
    int s = SDL_GetAtomicInt(&state);
    if (s != MAKE_BUSY && thread) {
        SDL_WaitThread(thread, NULL);
        thread = NULL;
    }
    return s;
}

void make_stop(void)
{
    SDL_SetAtomicInt(&stop, 1);
    if (process)
        SDL_KillProcess(process, true);
    if (thread) {
        SDL_WaitThread(thread, NULL);
        thread = NULL;
    }
    if (finding)
        SDL_KillProcess(finding, true);
    if (finder) {
        SDL_WaitThread(finder, NULL);
        finder = NULL;
    }
}
