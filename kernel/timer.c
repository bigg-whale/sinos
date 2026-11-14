/*
 * timer.c: the driver for the PIT (Programmable Interval Timer).
 *
 * What the PIT is:
 *   A small chip on the motherboard with its own crystal, like the one in
 *   a wristwatch. The crystal pulses 1,193,182 times every second. Inside
 *   the chip is a counter that counts DOWN by one on every pulse, starting
 *   from a number we choose (the "divisor"). When it reaches zero, the chip
 *   pulls IRQ 0 (so the CPU gets interrupt 32) and starts again from the
 *   divisor. It is a kitchen egg timer that rings, resets itself, and
 *   rings again, forever.
 *
 * Why we divide:
 *   1,193,182 rings a second would be far too many for the CPU to handle.
 *   We want a calm, round number, so we pick the divisor ourselves:
 *       1193182 / 100 = 11931 (rounded down)
 *   The counter counts 11931 pulses between rings, so IRQ 0 fires about
 *   100 times a second. One "tick" is then 10 milliseconds.
 *
 * Why this matters later:
 *   The tick is the kernel's heartbeat. When we build multitasking, every
 *   tick will be a chance to say "that's enough time for this program,
 *   let the next one run".
 */

#include <stdint.h>
#include "timer.h"
#include "idt.h"
#include "pic.h"
#include "io.h"
#include "vga.h"
#include "kprintf.h"
#include "task.h"

/* The PIT's ports. Channel 0 is the one wired to IRQ 0. */
#define PIT_CHANNEL0 0x40   /* data port for channel 0 */
#define PIT_COMMAND  0x43   /* command port: settings for the chip */
#define PIT_BASE_HZ  1193182

/*
 * The tick counter lives in memory that the interrupt handler changes
 * "behind the back" of normal code. Without "volatile", the compiler might
 * read it once, keep it in a CPU register, and never notice that it
 * changed, like checking a clock once and then assuming it never moves.
 * "volatile" means: always read the real value from memory.
 */
static volatile uint32_t ticks;

/* How many ticks make one second. Set by timer_init(). */
static uint32_t ticks_per_second = 1;

/* Where the uptime display sits: row 0 (top), 16 cells wide at the right. */
#define UPTIME_WIDTH 16
#define UPTIME_ROW   0
#define UPTIME_COL   (80 - UPTIME_WIDTH)

/*
 * Write an unsigned number into buf as text, and return the length.
 * We have no sprintf in SinOS, so we do it by hand: peel off the last
 * digit with "% 10", then reverse the digits into the right order.
 */
static int number_to_text(uint32_t n, char *buf)
{
    char reversed[10];
    int count = 0;

    do {
        reversed[count++] = (char)('0' + n % 10);
        n /= 10;
    } while (n > 0);

    for (int i = 0; i < count; i++)
        buf[i] = reversed[count - 1 - i];
    return count;
}

/*
 * Redraw "Uptime: N s" in the top-right corner. vga_write_at() draws
 * straight into screen memory, so the normal text cursor does not move
 * and nothing scrolls. This goes to the screen only, not the serial port,
 * so it never clutters the log.
 */
static void draw_uptime(uint32_t seconds)
{
    char digits[11];
    char text[UPTIME_WIDTH + 1];
    int length = number_to_text(seconds, digits);

    /* "Uptime: " (8) + digits + " s" (2) is 10 characters plus the
     * digits. Pad the front with spaces so the field is always
     * UPTIME_WIDTH wide: the text hugs the right edge and wipes out the
     * previous value. */
    int pos = 0;
    while (pos < UPTIME_WIDTH - 10 - length)
        text[pos++] = ' ';
    const char *label = "Uptime: ";
    while (*label)
        text[pos++] = *label++;
    for (int i = 0; i < length; i++)
        text[pos++] = digits[i];
    text[pos++] = ' ';
    text[pos++] = 's';
    text[pos] = '\0';

    vga_write_at(UPTIME_ROW, UPTIME_COL, text, YELLOW, BLUE);
}

/* Runs on every tick (100 times a second). Keep it short and quick: the
 * CPU was interrupted in the middle of something else. */
static void timer_handler(struct registers *r)
{
    (void)r; /* we do not need the CPU snapshot, only the fact it fired */

    ticks++;

    /* Once per second, every ticks_per_second ticks. */
    if (ticks % ticks_per_second == 0) {
        uint32_t seconds = ticks / ticks_per_second;
        draw_uptime(seconds);

        /*
         * Boot self-check: for the first 3 seconds, also log a line, so
         * the serial log proves the timer really ticks at the speed we
         * asked for. After that it stays quiet.
         */
        if (seconds <= 3)
            kprintf("Timer: %u second%s of uptime (%u ticks)\n",
                    seconds, seconds == 1 ? "" : "s", ticks);
    }

    /*
     * The heartbeat of multitasking. Must be the LAST thing here: it may
     * switch to another task, and then the rest of this function only
     * continues when this task gets its next turn.
     */
    task_tick();
}

void timer_init(uint32_t hz)
{
    ticks_per_second = hz;

    /* The divisor is sent as two bytes, so it must fit in 16 bits. */
    uint32_t divisor = PIT_BASE_HZ / hz;

    /*
     * Command byte 0x36 = 0011 0110, which means:
     *   channel 0, send low byte then high byte, mode 3 (square wave:
     *   a steady, repeating signal), count in plain binary.
     */
    outb(PIT_COMMAND, 0x36);
    outb(PIT_CHANNEL0, (uint8_t)(divisor & 0xFF));         /* low byte  */
    outb(PIT_CHANNEL0, (uint8_t)((divisor >> 8) & 0xFF));  /* high byte */

    /* Sign up for IRQ 0, then let that wire through the PIC. */
    irq_install_handler(0, timer_handler);
    pic_unmask(0);
}

uint32_t timer_ticks(void)
{
    return ticks;
}

uint32_t timer_hz(void)
{
    return ticks_per_second;
}

uint32_t timer_uptime_seconds(void)
{
    return ticks / ticks_per_second;
}
