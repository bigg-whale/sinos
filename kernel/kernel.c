/*
 * kernel.c: the C side of SinOS. kernel_main() starts everything in order.
 *
 * Milestone 3 (in progress): interrupts, timer and keyboard.
 *   Step 1: our own GDT.
 *   Step 2: the IDT, with handlers for the 32 CPU exceptions.
 *   Step 3: remap the PIC, so hardware interrupts reach our C code.
 *   Step 4: the timer (PIT), ticking 100 times a second.
 *   Step 5: the keyboard, so typing shows up on the screen.
 */

#include <stdint.h>
#include "vga.h"
#include "serial.h"
#include "kprintf.h"
#include "gdt.h"
#include "idt.h"
#include "pic.h"
#include "timer.h"
#include "keyboard.h"

/* Read the code segment register (CS): which GDT entry our code runs under. */
static uint16_t read_cs(void)
{
    uint16_t cs;
    __asm__ volatile ("mov %%cs, %0" : "=r"(cs));
    return cs;
}

void kernel_main(void)
{
    /* Start the drivers first: everything after this can print. */
    serial_init();
    vga_init();

    vga_set_colour(YELLOW, BLUE);
    kprintf("Hello from SinOS");
    vga_set_colour(LIGHT_GREY, BLACK);
    kprintf(" - Milestone 3: interrupts, timer and keyboard\n\n");

    /* Step 1: swap GRUB's borrowed GDT for our own. */
    kprintf("CS before gdt_init: %x (GRUB's table)\n", read_cs());
    gdt_init();
    kprintf("CS after  gdt_init: %x (our table: kernel code)\n", read_cs());
    kprintf("GDT loaded.\n");

    /* Step 2: fill in the interrupt table, so CPU errors reach our code. */
    idt_init();
    kprintf("IDT loaded: 32 CPU exceptions have handlers.\n");

#ifdef DIVZERO_TEST
    /* Built only with: make DIVZERO_TEST=1. Divides by zero on purpose.
     * "volatile" hides both values from the compiler, so it cannot work the
     * answer out in advance and has to make the CPU really divide. */
    kprintf("About to divide by zero...\n");
    volatile int number = 42;
    volatile int zero = 0;
    volatile int result = number / zero;
    (void)result;
    kprintf("If you can read this, the exception did not fire.\n");
#endif

    /* Step 3: move hardware interrupts out of the way of CPU exceptions.
     * All 16 lines start silenced (masked). */
    pic_init();
    kprintf("PIC remapped: hardware interrupts now use numbers 32-47.\n");

#ifdef PANIC_TEST
    /* Built only with: make PANIC_TEST=1. Shows the panic screen. */
    panic("This is a test panic. The value was %x.", 0xDEADBEEF);
#endif

    /*
     * Step 4: start the timer. It will tick 100 times a second (every
     * 10 ms). timer_init() also lets IRQ 0 through the PIC. Then "sti"
     * (set interrupt flag) tells the CPU to start accepting hardware
     * interrupts, and the ticks begin to arrive.
     */
    timer_init(100);
    kprintf("Timer started: 100 ticks per second.\n");

    /*
     * Step 5: start the keyboard. Like the timer, it signs up for its IRQ
     * line (IRQ 1) and unmasks it. Nothing happens until "sti" below.
     */
    keyboard_init();
    kprintf("Keyboard ready.\n");

    __asm__ volatile ("sti");
    kprintf("Interrupts switched on.\n");
    kprintf("Type something: ");

    /*
     * From now on kernel_main must never return: interrupts are on, and
     * the code in boot.asm after us would switch them off again.
     * "hlt" puts the CPU to sleep until the next interrupt arrives. The
     * interrupt is handled, the CPU comes back here, and goes to sleep
     * again. This saves power compared to spinning in an empty loop.
     */
    for (;;)
        __asm__ volatile ("hlt");
}
