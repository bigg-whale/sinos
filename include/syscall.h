/*
 * syscall.h: system calls, the only door from ring 3 into the kernel.
 *
 * A ring-3 program cannot touch the screen, the timer or kernel memory.
 * To get anything done it puts a request in registers and runs
 * "int 0x80". The CPU switches to ring 0 and jumps to the kernel, which
 * checks the request and does the work.
 *
 *   eax = which system call (the numbers below)
 *   ebx, ecx, edx = its arguments
 *   the answer comes back in eax
 *
 * This file is shared: the kernel includes it, and so do the ring-3
 * programs in user/ (they only use the numbers).
 */

#ifndef SINOS_SYSCALL_H
#define SINOS_SYSCALL_H

#define SYSCALL_VECTOR 0x80     /* interrupt number 128 */

#define SYS_EXIT   0   /* exit(code): end this program. Never returns. */
#define SYS_WRITE  1   /* write(text, length): print. Returns the length,
                          or -1 if the text is not in the program's own
                          memory. */
#define SYS_SLEEP  2   /* sleep(ms): pause for at least ms milliseconds. */
#define SYS_GETPID 3   /* getpid(): returns this task's id number. */

#ifndef SINOS_USER_PROGRAM
struct registers;

/* Called by isr_handler() when interrupt 0x80 arrives. */
void syscall_dispatch(struct registers *r);
#endif

#endif
