/* launch.c: the program's start on Windows: the game's block (block.py) put in memory (load.c), then the runtime's own main (runner.c's, as
   port_main). Compiled as ordinary Windows code but for what it calls. Beside the program: chargenblast.block, the game's code made on this
   machine from the user's own disc (block.py) */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define GUEST __attribute__((sysv_abi))
GUEST int port_main(int, char **);
GUEST const char *load_block(const char *);

/* what no one else took: where it was, and the addresses on the stack that are this program's or the game's */
static LONG WINAPI on_crash(EXCEPTION_POINTERS *e)
{
    const CONTEXT *c = e->ContextRecord;
    HMODULE m = 0;
    char name[MAX_PATH] = "?";
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (const char *)c->Rip, &m);
    if (m)
        GetModuleFileNameA(m, name, sizeof name);
    fprintf(stderr, "chargenblast: stopped by %08lx at %llx (%s + %llx), about %llx; called from", e->ExceptionRecord->ExceptionCode, c->Rip, name,
            m ? c->Rip - (DWORD64)m : 0, e->ExceptionRecord->NumberParameters > 1 ? (DWORD64)e->ExceptionRecord->ExceptionInformation[1] : 0);
    const DWORD64 *s = (const DWORD64 *)(c->Rsp & ~7ull);
    for (int i = 0, n = 0; i < 600 && n < 24 && !IsBadReadPtr(s + i, 8); i++)
        if (s[i] >= 0x50000000 && s[i] < 0x61000000)
            fprintf(stderr, " %llx", s[i]), n++;
    fprintf(stderr, "\n");
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 4);
    return 0;
}

int main(int argc, char **argv)
{
    SetUnhandledExceptionFilter(on_crash);
    char block[MAX_PATH + 32];
    const char *e = getenv("PORT_BLOCK");
    if (e)
        snprintf(block, sizeof block, "%s", e);
    else {
        GetModuleFileNameA(0, block, MAX_PATH);
        char *dot = strrchr(block, '.');
        strcpy(dot ? dot : block + strlen(block), ".block");
    }
    const char *wrong = load_block(block);
    if (wrong) {
        fprintf(stderr, "chargenblast: %s: %s\n", block, wrong);
        return 2;
    }
    return port_main(argc, argv);
}
