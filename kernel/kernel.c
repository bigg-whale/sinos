/*
 * kernel.c: the C side of SinOS. kernel_main() starts everything in order.
 *
 * Milestone 2: the screen and serial drivers are ready, so the kernel no
 * longer pokes 0xB8000 itself. It just calls kprintf() and the drivers
 * handle where the text goes.
 */

#include "vga.h"
#include "serial.h"
#include "kprintf.h"

void kernel_main(void)
{
    /* Start the drivers first: everything after this can print. */
    serial_init();
    vga_init();

    /* Scrolling test: 100 lines on a 25-line screen. When this finishes,
     * the screen should show the LAST lines, and every line should also be
     * in the terminal through the serial port. */
    for (int i = 1; i <= 100; i++)
        kprintf("Line %d of 100: in hex that's %x\n", i, i);

    vga_set_colour(YELLOW, BLUE);
    kprintf("Hello from SinOS");
    vga_set_colour(LIGHT_GREY, BLACK);
    kprintf(" - Milestone 2: screen driver + serial log\n");

    kprintf("%%s test: %s | %%d test: %d | %%x test: %x\n",
            "SinOS", -42, 0xB8000);

#ifdef PANIC_TEST
    /* Built only with: make PANIC_TEST=1. Shows the panic screen. */
    panic("This is a test panic. The value was %x.", 0xDEADBEEF);
#endif

    /* Returning drops us back into boot.asm, which halts the CPU. */
}
