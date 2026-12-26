/* game.c: host versions of this game's console-only library functions that the other runtime files do not cover (here:
   the ones Crazy Taxi needed; a game whose C covers one drops it). A function defined here wins over the interpreter's
   wrapper (tools/A-port/native_build.py). The addresses come from game.h. */
#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include "port.h"
#include "game.h"

uint32_t port_mmio_r32(uint32_t a);
#define U32(a) (*(volatile uint32_t *)(uintptr_t)(a))

/* kdGetDeviceInfo(port): the Maple driver's record of the device on a port. A standard controller on every port, with no extension
   (the first word is the function codes: the controller; its vibration bit, 0x100, is clear: pdVibIsReady then says no). A record of
   0x40 bytes a port at the top of RAM, above the interpreter's stack (0x0CFEFF00). */
int kdGetDeviceInfo(int port)
{
    uint32_t rec = 0x8CFF1000u + (uint32_t)(port & 3) * 0x40u;
    U32(rec) = 0x01000000u;
    return (int)(rec & 0x00FFFFFFu | 0x0C000000u);
}

/* the system layer: the host has no hardware to initialise, no caches, no MMU, and a clock of its own (the Dreamcast's counts seconds
   since 1950) */
#define NOP0(name) int name(void) { return 0; }
NOP0(syCachePurgeAll)
NOP0(syMmuAddEntry)
NOP0(syMmuDeleteEntry)
NOP0(syIntAdrChk_init)
NOP0(syRtcDbgWriteLog)
/* syCblCheckCable: the cable type, 0 VGA (a host window is a progressive 640x480) */
int syCblCheckCable(void) { return 0; }
int64_t net_clock(void);                                    /* net_play.c */
extern int port_net_mode;
unsigned int syRtcGetCountForce(void) { return (unsigned int)((port_net_mode ? (long)net_clock() : (long)time(0)) + 631152000L); }
/* the peripheral API's extras: no memory card screen, nothing to serve (the controller is read once a frame, platform.c) */
NOP0(pdExecPeripheralServerUser)
NOP0(pdVmsLcdBlt)

/* The two routines that clear the SH-4's operand cache through its address array (0xF4000000), run from the uncached mirror
   (asm-functions.txt keeps them original code in the disc build): FUN_8c0c54e0 (syCacheInit, the cache purges) and
   FUN_8c0ceed0 (Sofdec's). A host has no such cache: nothing to do */
void FUN_8c0c54e0(void) { }
void FUN_8c0ceed0(void) { }

/* syHwInit and syHwInit2: the game's own C (src/gen_bd.c) */

#ifdef GAME_DEFAULT_HANDLER
/* Interrupts. The game's exception vector code (copied by syIntInit) is assembly with no C, and its table has only the default
   handler for the HOLLY interrupts: Kamui registers its handler with kmiRegisterPhIntHandler, and the vertical blank goes through the
   system's handler chain (syChainMasterHandler, event 0x900). port_game_irq does what that code does for those: Kamui's handler (which
   reads and clears SB_ISTNRM and services list ends, render end and DMA end), then the chain for a vertical blank. */
/* kmiRegisterPhIntHandler (no C) runs in the interpreter: it opens the SB_IML masks itself. The game registers one handler,
   kmiInterruptHandlerSH (game.h) */
static const uint32_t ph_handler = GAME_KAMUI_HANDLER;
int syChainMasterHandler(int event);
void port_game_irq(int evt)
{
    (void)evt;
    uint32_t pending = port_mmio_r32(0xA05F6900u);
    if (ph_handler) {
        const struct port_entry *e = port_lookup(0x8C000000u | (ph_handler & 0x00FFFFFFu));
        if (e)
            ((int (*)(int, int, int, int))e->fn)(0, 0, 0, 0);
    }
    if (pending & 8)                                   /* the vertical blank */
        syChainMasterHandler(0x900);
}
#endif

/* the words the game keeps its clocks in (found by running twice with the same pads and comparing the RAM, PORT_SUMS): they differ between
   two runs and between the two sides of a session while the game runs alike, so the session's sum leaves them out (netplay.c). In order */
struct port_volatile { uint32_t addr, bytes; };
/* (the last: the game's stack, whose dead slots hold what the code before left, which differs from machine to machine) */
const struct port_volatile port_volatile[] = {
    {0x8C117750, 24}, {0x8C1D84BC, 4}, {0x8C1DAF54, 8}, {0x8C1DAF7C, 4}, {0x8C1E07F4, 4}, {0x8C27209C, 4}, {0x8C272238, 4}, {0x8C272274, 28}, {0x8C2723AC, 4}, {0x8CFEFE00, 0x200},
};
const int port_volatile_count = sizeof port_volatile / sizeof *port_volatile;

/* hooks the shared runtime calls (platform.c, osd.c, gdfs.c); this game needs none of them yet */
void cheat_frame(void);                                    /* cheats.c */
void game_frame(void) { cheat_frame(); }                    /* once a frame */
int game_aims_with_buttons(void) { return 0; }              /* the right stick as the face buttons */
const uint8_t *port_disc_extra(const char *path, FILE *f, int32_t *size) { (void)path; (void)f; (void)size; return 0; }
