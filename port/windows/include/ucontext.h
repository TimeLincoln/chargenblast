#ifndef OS_UCONTEXT_H
#define OS_UCONTEXT_H
#include <signal.h>
typedef long long greg_t;
enum { REG_R8, REG_R9, REG_R10, REG_R11, REG_R12, REG_R13, REG_R14, REG_R15, REG_RDI, REG_RSI, REG_RBP, REG_RBX, REG_RDX, REG_RAX, REG_RCX,
       REG_RSP, REG_RIP, REG_EFL, REG_ERR, REGS };
typedef struct ucontext {
    struct { greg_t gregs[REGS]; } uc_mcontext;
    sigset_t uc_sigmask;
    stack_t uc_stack;
    struct ucontext *uc_link;
    void (*start)(void);
    int started;                                             /* its function has been run on its stack */
} ucontext_t;
#define getcontext(c) ((void)(c), 0)
#define makecontext(c, f, n) ((c)->start = (f))
OS int os_swapcontext(ucontext_t *, ucontext_t *);           /* the second is a new one (its function runs on its stack) or one that an earlier swap left */
#define swapcontext os_swapcontext
#endif
