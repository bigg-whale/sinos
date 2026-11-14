/*
 * user.h: what a ring-3 program may use. Nothing else.
 *
 * Programs in user/ run in ring 3. They cannot call kernel functions like
 * kprintf (the kernel's code pages are not open to ring 3: the call would
 * be a page fault). Everything goes through "int 0x80".
 */

#ifndef SINOS_USER_H
#define SINOS_USER_H

#define SINOS_USER_PROGRAM
#include "syscall.h"

/*
 * One system call: put the number in eax and the arguments in ebx, ecx,
 * edx, run "int 0x80", and read the answer from eax. The "a", "b", "c",
 * "d" below tell the compiler which register each value goes in.
 */
static inline int syscall(int number, int a, int b, int c)
{
    int answer;
    __asm__ volatile ("int $0x80"
                      : "=a"(answer)
                      : "a"(number), "b"(a), "c"(b), "d"(c)
                      : "memory");
    return answer;
}

static inline void sys_exit(int code)
{
    syscall(SYS_EXIT, code, 0, 0);
    for (;;)
        ;                       /* not reached */
}

static inline int sys_write(const char *text, unsigned length)
{
    return syscall(SYS_WRITE, (int)text, (int)length, 0);
}

static inline void sys_sleep(unsigned ms)
{
    syscall(SYS_SLEEP, (int)ms, 0, 0);
}

static inline int sys_getpid(void)
{
    return syscall(SYS_GETPID, 0, 0, 0);
}

/* Print a fixed piece of text. sizeof counts the hidden 0 at the end of
 * the text, so we take one off. */
#define print(text) sys_write(text, sizeof(text) - 1)

#endif
