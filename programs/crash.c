/*
 * crash.c: a badly behaved program, to prove the shell survives it.
 *
 * It tries to write into the kernel's memory at 1 MiB. That page is not
 * open to ring 3, so the CPU raises a page fault, the kernel kills only
 * this process, frees its whole address space, and the shell carries on.
 */

#include "user.h"

int main(void)
{
    print("crash: I will now write to kernel memory at 0x100000...\n");
    volatile unsigned *kernel = (volatile unsigned *)0x100000;
    *kernel = 0xBAD;
    print("crash: it worked?! (you should never see this)\n");
    return 1;
}
