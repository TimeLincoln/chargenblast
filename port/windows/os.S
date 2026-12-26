# os.S: the few things that take no C
        .text
        .globl os_on_stack
os_on_stack:                            # rcx the stack's top, rdx a function of the runtime's
        pushq   %rbp
        movq    %rsp, %rbp
        subq    $16, %rcx
        andq    $-16, %rcx
        movq    %rcx, %rsp
        pushq   %rdi
        pushq   %rsi
        callq   *%rdx
        popq    %rsi
        popq    %rdi
        movq    %rbp, %rsp
        popq    %rbp
        ret
# Coroutines, for the rollback: the game's context and the host's switch in both directions. Called with Linux's convention (rdi, rsi, rdx);
# a context's registers are ucontext's gregs (REG_R12 4 ... REG_RBX 11, REG_RSP 15, REG_RIP 16, 8 bytes each): what that convention keeps.
        .globl os_switch, os_launch
os_switch:                              # rdi: where to keep this one, rsi: the one to go on with
        movq    %rbx, 88(%rdi)
        movq    %rbp, 80(%rdi)
        movq    %r12, 32(%rdi)
        movq    %r13, 40(%rdi)
        movq    %r14, 48(%rdi)
        movq    %r15, 56(%rdi)
        leaq    8(%rsp), %rax
        movq    %rax, 120(%rdi)         # the stack as it is once this call has returned
        movq    (%rsp), %rax
        movq    %rax, 128(%rdi)         # and where that is
os_restore:                             # rsi: the context to go on with
        movq    88(%rsi), %rbx
        movq    80(%rsi), %rbp
        movq    32(%rsi), %r12
        movq    40(%rsi), %r13
        movq    48(%rsi), %r14
        movq    56(%rsi), %r15
        movq    120(%rsi), %rsp
        movq    128(%rsi), %rcx
        xorl    %eax, %eax
        jmp     *%rcx
os_launch:                              # rdi: where to keep this one, rsi: the new stack's top, rdx: what to run on it
        movq    %rbx, 88(%rdi)
        movq    %rbp, 80(%rdi)
        movq    %r12, 32(%rdi)
        movq    %r13, 40(%rdi)
        movq    %r14, 48(%rdi)
        movq    %r15, 56(%rdi)
        leaq    8(%rsp), %rax
        movq    %rax, 120(%rdi)
        movq    (%rsp), %rax
        movq    %rax, 128(%rdi)
        movq    %rdi, %rbx              # kept for when it ends
        movq    %rsi, %rsp
        andq    $-16, %rsp
        xorl    %ebp, %ebp
        callq   *%rdx
        movq    %rbx, %rsi              # it ended: on with the one that started it
        jmp     os_restore
# the game's own setjmp and longjmp, with Linux's calling convention
        .globl os_setjmp
os_setjmp:
        movq    %rbx, (%rdi)
        movq    %rbp, 8(%rdi)
        movq    %r12, 16(%rdi)
        movq    %r13, 24(%rdi)
        movq    %r14, 32(%rdi)
        movq    %r15, 40(%rdi)
        leaq    8(%rsp), %rax
        movq    %rax, 48(%rdi)
        movq    (%rsp), %rax
        movq    %rax, 56(%rdi)
        xorl    %eax, %eax
        ret
        .globl os_longjmp
os_longjmp:
        movl    %esi, %eax
        testl   %eax, %eax
        jne     1f
        incl    %eax
1:      movq    (%rdi), %rbx
        movq    8(%rdi), %rbp
        movq    16(%rdi), %r12
        movq    24(%rdi), %r13
        movq    32(%rdi), %r14
        movq    40(%rdi), %r15
        movq    48(%rdi), %rsp
        jmpq    *56(%rdi)
# what a compiler calls by itself, for the game's block
        .globl os_memset
os_memset:
        movq    %rdi, %r8
        movl    %esi, %eax
        movq    %rdx, %rcx
        rep stosb
        movq    %r8, %rax
        ret
        .globl os_memmove, os_memcpy
os_memmove:
        movq    %rdi, %rax
        subq    %rsi, %rax
        cmpq    %rdx, %rax
        jae     os_memcpy
        movq    %rdi, %rax              # the end first: they overlap
        movq    %rdx, %rcx
        leaq    -1(%rdi,%rdx), %rdi
        leaq    -1(%rsi,%rdx), %rsi
        std
        rep movsb
        cld
        ret
os_memcpy:
        movq    %rdi, %rax
        movq    %rdx, %rcx
        rep movsb
        ret
# sh4.c asks where it was called from: nothing to say here
        .globl backtrace, backtrace_symbols_fd
backtrace:
backtrace_symbols_fd:
        xorl    %eax, %eax
        ret
