/* netplay.c: two players over UDP with rollback, for the native port. The session is net_play.c's (GekkoNet, encrypted packets,
   room codes, LAN search; from the CvS2 port) and this file is the game's side of it (net_glue.h):

   - the game runs as a coroutine: the host loop here (port_net_run) resumes it for one frame, and the game gives control back at the
     frame's end (platform.c, port_frame_end). So between two frames the whole game is plain memory: the console's RAM, video RAM, sound
     RAM and registers, the chip's state and the game's own stack with its registers. A saved state is a copy of that, and loading one
     puts it back and goes on from the frame's end it was taken at;
   - the pads of both players are the session's, one frame at a time, so both sides run the same frames; a frame run again after a rollback
     is not drawn (platform.c, pvr.c) and runs on a fast clock (hw.c), so that the game's waits for the vertical blank take no time;
   - both sides start from the same game: no memory card (a blank one), no cheats, the disc read at once;
   - the state's sum, for the session's check that the two sides still agree, leaves out the words the game keeps its clocks in
     (game.c: port_volatile). PORT_NET_STRESS=N runs the session's own check alone: each frame the last N are run again and their sums compared.

   This is an arrangement of what the hardware model does in real time: nothing here makes the machine itself run on virtual time, so a
   frame is as long as the game's wait for the vertical blank, and the clock's rate (net_pace) is what keeps the two sides together. */
#define _GNU_SOURCE
#include <SDL3/SDL.h>
#include <dirent.h>
#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <ucontext.h>
#include <unistd.h>

#include "port.h"
#include "game.h"
#include "net_play.h"

extern int port_net_mode, port_net_again;
uint64_t port_net_local(void);                       /* platform.c */
void port_net_decode(const uint64_t pads[2]);
void port_net_events(void);
void port_net_status(const char *title, const char *const *lines, int n, const char *hint);
ucontext_t *port_game_context(void);                 /* runner.c */
uintptr_t port_context_sp(const ucontext_t *c);
void port_context_adopt(ucontext_t *c);
void port_game_resume(void);
void port_clock_rate(double rate);                   /* hw.c */
void hw_state(void (*add)(void *, size_t));
void aica_state(void (*add)(void *, size_t));
void aica_lock(void);
void aica_unlock(void);
void files_state(void (*add)(void *, size_t));
void gdfs_state(void (*add)(void *, size_t));
void adx_state(void (*add)(void *, size_t));
void pvr_state(void (*add)(void *, size_t));
void shim_state(void (*add)(void *, size_t));        /* shim.c */
void port_vmu_blank(void);                           /* vmu.c */
extern int port_sr, port_fr15;                       /* runner.c: the game's status register and register bank */
extern const char *port_data_dir;
extern unsigned long port_frames;
struct port_volatile { uint32_t addr, bytes; };
extern const struct port_volatile port_volatile[];   /* game.c: words the game keeps its clocks in */
extern const int port_volatile_count;

/* --- what net_play.c asks of the game ------------------------------------------------------------------------------------------- */

void host_log_text(const char *text) { fprintf(stderr, PORT_NAME ": %s\n", text); }

const char *config_get(const char *key)
{
    (void)key;
    return 0;                                        /* every setting at its default; the tests set theirs in the environment */
}

static uint64_t hash_bytes(const void *p, size_t n, uint64_t h)
{
    const uint8_t *b = p;
    for (size_t i = 0; i < n; i++)
        h = (h ^ b[i]) * 0x100000001B3ull;
    return h;
}

/* the same on both sides when the programs are: the program's own bytes */
uint64_t net_build_id(void)
{
    /* The same on every host (a Linux and a Windows build of one version play each other): the version of the session's rules, bumped
       whenever the game's state or its inputs change shape. The game's own bytes are checked by game_data_id */
    static const char rules[] = "chargenblast-net-1";
    return hash_bytes((const uint8_t *)rules, sizeof rules, 0xCBF29CE484222325ull) | 1;
}

/* and when their game data are: the names and sizes of the disc's files, and the boot file's bytes */
uint64_t game_data_id(void)
{
    static uint64_t id;
    if (!id) {
        uint64_t h = 0xCBF29CE484222325ull;
        DIR *d = opendir(port_data_dir ? port_data_dir : ".");
        struct dirent *e;
        char path[1200];
        long names = 0;
        while (d && (e = readdir(d))) {
            struct stat st;
            snprintf(path, sizeof path, "%s/%s", port_data_dir, e->d_name);
            if (e->d_name[0] != '.' && !stat(path, &st) && S_ISREG(st.st_mode)) {
                /* the sum over the files is the same in any order */
                char up[256];                                    /* a name's case differs between file systems */
                size_t k = 0;
                for (; e->d_name[k] && k < sizeof up - 1; k++)
                    up[k] = (char)toupper((unsigned char)e->d_name[k]);
                uint64_t one = hash_bytes(up, k, 0xCBF29CE484222325ull);
                uint64_t size = (uint64_t)st.st_size;            /* fixed width: the same on every host */
                one = hash_bytes(&size, sizeof size, one);
                h += one * 0x9E3779B97F4A7C15ull;
                names++;
            }
        }
        if (d)
            closedir(d);
        id = (h ^ (uint64_t)names) | 1;
    }
    return id;
}

/* the sides start from the same settings: there are none to send but that both are this port */
int net_share_out(unsigned char *to)
{
    to[0] = 1;
    return 1;
}

int net_share_in(const unsigned char *from, int size, int host)
{
    (void)host;
    return size == 1 && from[0] == 1;
}

/* --- the state ----------------------------------------------------------------------------------------------------------------- */

#define GAME_STACK 0x20000000u            /* runner.c's */
#define GAME_STACK_SIZE 0x00800000u
extern unsigned long port_vsyncs;
#define REGIONS 40
#define STACK_TOP ((uintptr_t)GAME_STACK + GAME_STACK_SIZE)
#define STACK_MOST (512u << 10)

static struct { void *p; size_t n; } region[REGIONS];
static int nregion;
static size_t region_bytes;

static void add_region(void *p, size_t n)
{
    if (nregion < REGIONS) {
        region[nregion].p = p;
        region[nregion].n = n;
        nregion++;
        region_bytes += n;
    }
}

struct NET_STATE {
    uint32_t magic, frame, kept, stack_bytes;
    uintptr_t stack_at;
    ucontext_t ctx;
    uint8_t data[];                                   /* the regions in turn, then the stack */
};
#define MAGIC 0x4E425354u

int state_init(void)
{
    if (nregion)
        return 1;
    add_region((void *)(uintptr_t)0x8C000000u, PORT_RAM_SIZE);          /* main RAM: the first region, which the sum covers */
    add_region((void *)(uintptr_t)PORT_REG_ALIAS, 0x10000);            /* the system and video registers (the runtime's view: no traps) */
    add_region((void *)(uintptr_t)0xA0700000u, 0x10000);                /* the sound registers */
    add_region((void *)(uintptr_t)0xA0800000u, 0x200000);               /* sound RAM */
    add_region((void *)(uintptr_t)0xA4000000u, 0x800000);               /* video RAM, both views */
    add_region((void *)(uintptr_t)0xA5000000u, 0x800000);
    add_region(&port_sr, sizeof port_sr);
    add_region(&port_fr15, sizeof port_fr15);
    shim_state(add_region);
    files_state(add_region);
    gdfs_state(add_region);
    pvr_state(add_region);
    add_region(&port_vsyncs, sizeof port_vsyncs);
    hw_state(add_region);
    aica_state(add_region);
    return 1;
}

unsigned state_most(void)
{
    state_init();
    return (unsigned)(sizeof(struct NET_STATE) + region_bytes + STACK_MOST);
}

void state_tag(STATE *s, int frame) { s->frame = (uint32_t)frame; }
int state_tag_of(const STATE *s) { return (int)s->frame; }
int state_kept(const STATE *s) { return s->magic == MAGIC && s->kept; }

/* Nothing may run while the state is copied: the timer's tick (which delivers interrupts and raises events) is held off, and the sound
   thread's mix, which reads and writes the chip's state */
static void quiet(sigset_t *old)
{
    sigset_t all;
    sigfillset(&all);
    sigdelset(&all, SIGSEGV), sigdelset(&all, SIGBUS), sigdelset(&all, SIGILL), sigdelset(&all, SIGFPE);
    pthread_sigmask(SIG_BLOCK, &all, old);
    aica_lock();
}

static void loud(const sigset_t *old)
{
    aica_unlock();
    pthread_sigmask(SIG_SETMASK, old, 0);
}

static uint8_t *dump_ring[6];
static int dump_frame[6];
void state_save(STATE *s)
{
    sigset_t old;
    ucontext_t *ctx = port_game_context();
    uintptr_t sp = port_context_sp(ctx);
    uintptr_t from = sp > STACK_TOP - STACK_MOST + 256 ? (sp - 256) & ~(uintptr_t)15 : STACK_TOP - STACK_MOST;
    quiet(&old);
    uint8_t *d = s->data;
    if (getenv("PORT_NET_DEBUG"))
        fprintf(stderr, "state_save: %d regions, %zu bytes, most %u, header %zu\n", nregion, region_bytes, state_most(), sizeof *s);
    for (int i = 0; i < nregion; i++) {
        if (getenv("PORT_NET_DEBUG"))
            fprintf(stderr, "  region %d %p %zu at %zu\n", i, region[i].p, region[i].n, (size_t)(d - s->data));
        memcpy(d, region[i].p, region[i].n);
        d += region[i].n;
    }
    {   /* PORT_NET_DIFF=1: the words that differ from the last time this frame was saved (what makes two runs of a frame differ) */
        static uint8_t *ring[16];
        static int frames[16];
        static int on = -1;
        if (on < 0)
            on = getenv("PORT_NET_DIFF") != 0;
        if (on) {
            int k = (int)(s->frame & 15);
            if (!ring[k])
                ring[k] = malloc(PORT_RAM_SIZE), frames[k] = -1;
            const uint32_t *a = (const uint32_t *)ring[k], *b = (const uint32_t *)s->data;
            if (frames[k] == (int)s->frame) {
                int shown = 0;
                for (uint32_t i = 0; i < PORT_RAM_SIZE / 4 && shown < 12; i++)
                    if (a[i] != b[i]) {
                        int vol = 0;
                        for (int v = 0; v < port_volatile_count; v++)
                            vol |= 0x8C000000u + i * 4 >= port_volatile[v].addr && 0x8C000000u + i * 4 < port_volatile[v].addr + port_volatile[v].bytes;
                        if (!vol)
                            fprintf(stderr, "diff frame %u: %08X was %08X now %08X\n", s->frame, 0x8C000000u + i * 4, a[i], b[i]), shown++;
                    }
            }
            memcpy(ring[k], s->data, PORT_RAM_SIZE);
            frames[k] = (int)s->frame;
        }
    }
    if (getenv("PORT_NET_DUMPFILE")) {                  /* the check: the last frames' RAM, for the one that differs (net_desync_dump) */
        int k = (int)(s->frame % 6);
        if (!dump_ring[k])
            dump_ring[k] = malloc(PORT_RAM_SIZE);
        memcpy(dump_ring[k], s->data, PORT_RAM_SIZE);
        dump_frame[k] = (int)s->frame;
    }
    if (getenv("PORT_NET_DUMP") && (int)s->frame >= atoi(getenv("PORT_NET_DUMP")) && (int)s->frame < atoi(getenv("PORT_NET_DUMP")) + 8) {      /* the check: this frame's RAM, to compare two runs */
        char dn[300];
        snprintf(dn, sizeof dn, "%s.%d.%d", getenv("PORT_NET_DUMPFILE"), (int)getpid(), (int)s->frame);
        FILE *f = fopen(dn, "wb");
        if (f)
            fwrite(s->data, 1, PORT_RAM_SIZE, f), fclose(f);
    }
    s->ctx = *ctx;
    s->stack_at = from;
    s->stack_bytes = (uint32_t)(STACK_TOP - from);
    if (getenv("PORT_NET_DEBUG"))
        fprintf(stderr, "  stack: sp %lx from %lx bytes %u, state at %p, d %p\n", (unsigned long)sp, (unsigned long)from, s->stack_bytes, (void *)s, (void *)d);
    memcpy(d, (void *)from, s->stack_bytes);
    s->magic = MAGIC;
    s->kept = from >= STACK_TOP - STACK_MOST;
    loud(&old);
}

int state_load(const STATE *s)
{
    sigset_t old;
    ucontext_t *ctx = port_game_context();
    if (!state_kept(s))
        return 0;
    quiet(&old);
    const uint8_t *d = s->data;
    for (int i = 0; i < nregion; i++) {
        memcpy(region[i].p, d, region[i].n);
        d += region[i].n;
    }
    *ctx = s->ctx;
    port_context_adopt(ctx);                           /* the copy's own floating point state, not the saved one's */
    memcpy((void *)s->stack_at, d, s->stack_bytes);
    loud(&old);
    return 1;
}

/* the sum of the state's main RAM but for the words the game keeps its clocks in (the sides' frames are not the same length of time, so
   those differ though the game runs alike). Four lanes at once: about 8 GB a second */
/* What the sum sees of a word: not an address of the game's own code (0x60000000 up: a build's layout, which another system's differs in) nor of
   its stack (0x20000000 up: where a call chain was when it was written down), which the same game on another system holds differently */
static inline uint32_t seen(uint32_t x)
{
    return (x - 0x60000000u < 0x01000000u) | (x - 0x20000000u < 0x00800000u) ? 0 : x;
}
static inline uint64_t seen2(uint64_t w) { return (uint64_t)seen((uint32_t)(w >> 32)) << 32 | seen((uint32_t)w); }

static uint32_t sum_ram(const uint8_t *ram)
{
    uint64_t h[4] = {0x9E3779B97F4A7C15ull, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull, 0x27D4EB2F165667C5ull};
    uint32_t at = 0;
    for (int part = 0; part <= port_volatile_count; part++) {
        uint32_t end = part < port_volatile_count ? port_volatile[part].addr - 0x8C000000u : PORT_RAM_SIZE;
        for (; at + 32 <= end; at += 32) {
            const uint64_t *w = (const uint64_t *)(ram + at);
            for (int k = 0; k < 4; k++)
                h[k] = (h[k] ^ seen2(w[k])) * 0x100000001B3ull, h[k] ^= h[k] >> 29;
        }
        for (; at < end; at += 4) {
            uint32_t w = seen(*(const uint32_t *)(ram + at));
            h[0] = (h[0] ^ w) * 0x100000001B3ull;
        }
        if (part < port_volatile_count)
            at = end + port_volatile[part].bytes;
    }
    uint64_t r = h[0] ^ h[1] * 3 ^ h[2] * 5 ^ h[3] * 7;
    return (uint32_t)(r ^ r >> 32);
}

uint32_t state_checksum(const STATE *s) { return sum_ram(s->data); }
uint32_t state_sum_now(void) { return sum_ram((const uint8_t *)(uintptr_t)0x8C000000u); }

/* --- the frames ---------------------------------------------------------------------------------------------------------------- */

void net_desync_dump(int frame)
{
    (void)frame;
    if (!getenv("PORT_NET_DUMPFILE"))
        return;
    for (int k = 0; k < 6; k++) {
        if (!dump_ring[k])
            continue;
        char dn[300];
        snprintf(dn, sizeof dn, "%s.%d.%d", getenv("PORT_NET_DUMPFILE"), (int)getpid(), dump_frame[k]);
        FILE *f = fopen(dn, "wb");
        if (f)
            fwrite(dump_ring[k], 1, PORT_RAM_SIZE, f), fclose(f);
    }
}

static void dump_at_exit(void)
{
    net_desync_dump(0);
}

static unsigned long frames_run;
static double pace_rate = 1.0;

int net_can_roll(void)
{
    return frames_run > 240;                          /* the start-up (the disc read, the first screens) waits for both sides' pads */
}

void net_run_frame(const HOST_INPUT *in, int frame, int again)
{
    (void)frame;
    port_net_decode(in->player);
    if (getenv("PORT_NET_PADLOG"))
        fprintf(stderr, "pad %d %d %016llX %016llX\n", frame, again, (unsigned long long)in->player[0], (unsigned long long)in->player[1]);
    port_net_again = again;
    port_clock_rate(again ? 40.0 : pace_rate);
    if (frames_run == 1) {
        /* the start-up (the first frame) had the real vertical blanks, as many as the time took: this side's count of them is not the
           other's. The game keeps it in two words (what its frames are numbered by); both sides start from the same one */
        *(volatile uint32_t *)(uintptr_t)0x8C117750u = 0x100;
        *(volatile uint32_t *)(uintptr_t)0x8C117764u = 0x100;
    }
    if (frames_run) {                                 /* the first frame (the start-up) has the real vertical blanks */
        extern void hw_net_vblank(void);
        hw_net_vblank();
    }
    port_game_resume();
    port_net_again = 0;
    port_clock_rate(pace_rate);
    if (!again)
        frames_run++;
}

/* --- the screens and the loop -------------------------------------------------------------------------------------------------- */

static char title_line[256], told[256];

static void on_title(const char *text)     /* the net layer's "<game>: <what it is doing>": what it is doing */
{
    const char *colon = strstr(text, ": ");
    snprintf(title_line, sizeof title_line, "%s", colon ? colon + 2 : text);
}
static void on_tell(const char *text) { snprintf(told, sizeof told, "%s", text); }
static double now_ms(void) { return (double)SDL_GetTicksNS() / 1e6; }
static void sleep_ms(int ms) { SDL_Delay((Uint32)ms); }

/* while connecting, every few ms: the window's events, and what is going on, drawn */
static int waiting(void)
{
    static double drawn;
    port_net_events();
    double t = now_ms();
    if (t - drawn >= 100) {
        const char *lines[6];
        char l1[96], l2[96], l3[96];
        int n = 0;
        drawn = t;
        lines[n++] = title_line[0] ? title_line : "CONNECTING";
        if (net_code()[0]) {
            snprintf(l1, sizeof l1, "ROOM CODE  %s", net_code());
            lines[n++] = l1;
        }
        if (net_hosting() && net_port()) {
            snprintf(l2, sizeof l2, "PORT %d  (JOIN BY LAN OR ADDRESS)", net_port());
            lines[n++] = l2;
        }
        if (net_ping() >= 0) {
            snprintf(l3, sizeof l3, "PING %d MS", net_ping());
            lines[n++] = l3;
        }
        port_net_status("NETPLAY", lines, n, "ESC CANCELS");
    }
    return 1;
}

/* a message that stays until a key is pressed or the window closed */
static void stop_with(const char *text)
{
    const char *lines[1] = {text};
    for (;;) {
        port_net_events();
        port_net_status("NETPLAY", lines, 1, "ESC CLOSES THE GAME");
        SDL_Delay(50);
    }
}

/* the session's own check: PORT_NET_STRESS=N, each frame the last N run again and their sums compared (net_play.c) */

/* the game's start under a session: the connecting screens (net_start), then the loop. The game is not running until the first frame the
   session asks for; every frame after goes through net_frame, which runs the game by net_run_frame and keeps its states */
void port_net_run(void)
{
    static const NET_FRONT front = {.now_ms = now_ms, .sleep_ms = sleep_ms, .waiting = waiting, .title = on_title, .tell = on_tell,
                                    .catches_up = 0, .lockstep = 0, .rate = 0, .screen_hz = 60};
    setenv("PORT_DISC_SPEED", "0", 1);               /* the disc at once: no wait that the real time could make different */
    port_vmu_blank();
    if (!net_start(&front)) {
        stop_with(told[0] ? told : "COULD NOT CONNECT");
        return;
    }
    port_net_mode = 1;
    if (getenv("PORT_NET_DUMPFILE"))
        atexit(dump_at_exit);
    { extern int port_fast_fpu; port_fast_fpu = 0; }                            /* the integer math: the same bits on every host (the libm's sin and cos differ between them) */
    port_net_decode((const uint64_t[2]){0, 0});
    if (getenv("PORT_NET_WARM")) {                      /* the check: run the start-up first, with nothing to roll back */
        HOST_INPUT w;
        memset(&w, 0, sizeof w);
        for (int i = atoi(getenv("PORT_NET_WARM")); i > 0; i--) {
            port_net_events();
            net_run_frame(&w, 0, 0);
        }
    }
    for (;;) {
        HOST_INPUT in;
        memset(&in, 0, sizeof in);
        port_net_events();
        in.player[0] = port_net_local();
        int shown = net_frame(&in, 0);
        if (net_over())
            stop_with(net_over_text());
        double pace = net_pace();
        pace_rate = 1.0 / (1.0 + pace);              /* ahead of the other side: frames a little longer */
        if (!shown) {
            net_poll();
            SDL_Delay(1);
        }
    }
}
