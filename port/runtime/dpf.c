/* dpf.c: the SDK's debug-print functions that take every argument on the stack (the format first, then its values), as the
   Hitachi compiler passes the arguments of a function with "...". The decomp's C reads them as the parameters a8, a9, a10 (and only
   those three), and its callers pass them as "...": on the host a8 is then a register nobody set, so the format is garbage and
   vsprintf reads a pointer from nowhere (a fault at stage 2's load, in game_memcpy). Here each takes the four register slots, then
   the stack words as "...". The callers that pass the registers too (f(a4, a5, a6, a7, format)) reach the same words; the ones that
   pass the stack words alone get four zeros in front of them (native_build.py, DPF_CALLS).
   Each formats into its own buffer and hands it to the callback the game may have set (the library's message hook, usually none). */
#include <stdarg.h>
#include <stdint.h>
#include "port.h"

extern int port_vsprintf(int buf, int fmt, int va) __asm__("vsprintf");

enum { WORDS = 12 };

static int dpf(uint32_t buf, uint32_t hook, int with_arg, int a6, int a7, int *w)
{
    int n = port_vsprintf((int)buf, w[0], (int)(intptr_t)(w + 1));
    uint32_t cb = *(volatile uint32_t *)(uintptr_t)hook;
    if (!cb)
        return n;
    const struct port_entry *e = port_lookup(0x8C000000u | (cb & 0x00FFFFFFu));
    if (!e)
        return n;
    if (with_arg) {                                    /* (the hook's argument, the text, r6, r7, the values after the first) */
        uint32_t arg = *(volatile uint32_t *)(uintptr_t)(hook + 4);
        return ((int (*)(int, int, int, int, int, int, int, int, int, int, int))e->fn)((int)arg, (int)buf, a6, a7, w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
    }
    return ((int (*)(int, int, int, int, int, int, int, int, int, int, int))e->fn)((int)buf, 0, a6, a7, w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
}

#define DPF(name, buf, hook, with_arg)                                                              \
    int name(int a4, int a5, int a6, int a7, ...)                                                   \
    {                                                                                               \
        int w[WORDS];                                                                               \
        va_list ap;                                                                                 \
        (void)a4, (void)a5;                                                                         \
        va_start(ap, a7);                                                                           \
        for (int i = 0; i < WORDS; i++)                                                             \
            w[i] = va_arg(ap, int);                                                                 \
        va_end(ap);                                                                                 \
        return dpf(buf, hook, with_arg, a6, a7, w);                                                 \
    }

DPF(FUN_8c0cd582, 0x8C24103Cu, 0x8C0E4CD4u, 1)
DPF(vmsfs_dpf,    0x8C2407BCu, 0x8C0E4B60u, 0)
DPF(FUN_8c0dda8e, 0x8C273BA0u, 0x8C0E50FCu, 1)
DPF(FUN_8c0de768, 0x8C274820u, 0x8C0E5178u, 1)
