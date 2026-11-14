/*
 * programs.c: five small programs that run in ring 3.
 *
 * For now they are built into the kernel file, in their own area that the
 * kernel opens to ring 3 (see ".user" in linker.ld). Milestone 8 will
 * load programs from separate files instead.
 *
 * Every program must end with sys_exit(). There is nothing to "return"
 * to: the kernel jumped here, nobody called us.
 */

#include "user.h"

/* Print a small number. A program has no kprintf, only write, so it
 * turns the number into digit characters itself. */
static void print_number(unsigned n)
{
    char digits[10];
    unsigned count = 0;

    do {
        digits[count++] = (char)('0' + n % 10);
        n /= 10;
    } while (n > 0);

    /* The digits came out last-first. Print them in reading order. */
    while (count > 0)
        sys_write(&digits[--count], 1);
}

/* A well behaved program: asks the kernel for everything, politely. */
void user_hello(void)
{
    unsigned me = (unsigned)sys_getpid();

    print("Hello from ring 3! I am task ");
    print_number(me);
    print(".\n");

    for (unsigned i = 1; i <= 3; i++) {
        sys_sleep(300);
        print("  task ");
        print_number(me);
        print(": awake again, round ");
        print_number(i);
        print("\n");
    }

    sys_exit(0);
}

/* Tries a forbidden INSTRUCTION. "cli" switches interrupts off. If ring 3
 * could do that, one program could stop the timer and keep the CPU
 * forever. The CPU refuses: general protection fault (exception 13). */
void user_cli(void)
{
    print("cli program: I will try to switch interrupts off...\n");
    __asm__ volatile ("cli");
    print("cli program: it worked?! (you should never see this)\n");
    sys_exit(1);
}

/* Tries to write straight to the screen's memory instead of asking the
 * kernel. That page is kernel-only: page fault (exception 14). */
void user_poke(void)
{
    print("poke program: I will try to write to the screen at 0xB8000...\n");
    volatile unsigned short *screen = (volatile unsigned short *)0xB8000;
    *screen = 0x4F21;           /* a white '!' on red, top-left corner */
    print("poke program: it worked?! (you should never see this)\n");
    sys_exit(1);
}

/* Tries to TRICK the kernel: asks write() to print from an address inside
 * the kernel (0x100000 is where the kernel starts). The program may not
 * read that memory itself, but the kernel may. A careless kernel would
 * print its own secrets for us. Ours checks the pointer and says no. */
void user_trick(void)
{
    print("trick program: I will ask write() to print kernel memory...\n");
    int answer = sys_write((const char *)0x100000, 16);
    if (answer == -1)
        print("trick program: the kernel refused (answer -1). Good kernel.\n");
    else
        print("\ntrick program: the kernel printed its own memory! (a bug)\n");
    sys_exit(0);
}

/* Never asks the kernel for anything while it counts: no sleep, no
 * write. It just keeps the CPU busy in ring 3. The timer still cuts in
 * (through the TSS, onto this task's kernel stack) and the other tasks
 * still get their turns. Preemption works on ring-3 programs too. */
void user_spin(void)
{
    print("spin program: counting to 30 million without a break...\n");
    for (volatile unsigned n = 0; n < 30000000; n++)
        ;
    print("spin program: done counting.\n");
    sys_exit(0);
}
