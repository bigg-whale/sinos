/*
 * start.c: the very first code of every program in programs/.
 *
 * The ELF header of each program says "start at _start". A C program
 * wants to begin at main() instead, and when main() returns, something
 * must tell the kernel "I am done". That something is this file. (On
 * Linux the same job is done by a file called crt0, "C runtime zero".)
 */

#include "user.h"

int main(void);

void _start(void)
{
    int code = main();
    sys_exit(code);         /* never returns */
}
