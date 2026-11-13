/*
 * panic.c: SinOS's "blue screen" (ours is red).
 *
 * When the kernel finds something it cannot safely recover from, carrying
 * on would only corrupt more data. So panic() prints why, to the screen
 * and the serial log, and then stops the CPU for good.
 */

#include "kprintf.h"
#include "vga.h"

void panic(const char *fmt, ...)
{
    /* Turn off interrupts first, so nothing can run after this point.
     * (We don't have interrupts yet; from Milestone 3 on this matters.) */
    __asm__ volatile ("cli");

    vga_set_colour(WHITE, RED);
    vga_clear();

    kprintf("\n  *** KERNEL PANIC ***\n\n  ");

    va_list args;
    va_start(args, fmt);
    kvprintf(fmt, args);
    va_end(args);

    kprintf("\n\n  SinOS has stopped. Close QEMU to restart.\n");

    /* Sleep forever. With interrupts off, nothing will wake the CPU, but
     * loop anyway in case something does. */
    for (;;)
        __asm__ volatile ("hlt");
}
