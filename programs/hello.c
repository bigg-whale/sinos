/*
 * hello.c: the first program SinOS loads from a FILE ("run hello").
 *
 * It is compiled on its own, not linked into the kernel. The build puts
 * the result in the RAM disk as /bin/hello, and the ELF loader
 * (proc/elf.c) copies it into a brand new address space.
 *
 * The two counters show that every run gets FRESH memory: each time you
 * type "run hello" they start again from their values in the file, even
 * though the last run changed them. Each run is a new process made from
 * the same program.
 */

#include "user.h"

static unsigned runs = 100;     /* .data: comes from the file */
static unsigned zeroed;         /* .bss: not in the file, starts as 0 */

static void print_number(unsigned n)
{
    char digits[10];
    unsigned count = 0;
    do {
        digits[count++] = (char)('0' + n % 10);
        n /= 10;
    } while (n > 0);
    while (count > 0)
        sys_write(&digits[--count], 1);
}

int main(void)
{
    runs++;
    zeroed++;

    print("Hello from userland! I am process ");
    print_number((unsigned)sys_getpid());
    print(", loaded from /bin/hello.\n");

    print("  my counters: runs=");
    print_number(runs);
    print(" zeroed=");
    print_number(zeroed);
    print(" (always 101 and 1: fresh memory every run)\n");

    print("  where my code lives: ");
    print_number((unsigned)(unsigned long)&main >> 20);
    print(" MiB into my own address space\n");
    return 0;
}
