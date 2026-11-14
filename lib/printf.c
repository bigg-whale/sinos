/*
 * printf.c: kprintf(), our own printf.
 *
 * It walks the template one character at a time. Normal characters are
 * printed as they are. A '%' means "fill in a blank": the next letter says
 * what kind, and we take the next value from the extra arguments.
 *
 * The values arrive through a va_list ("variable argument list"), the
 * standard C way to write a function that takes any number of arguments.
 */

#include "kprintf.h"
#include "vga.h"
#include "serial.h"
#include "io.h"
#include <stdint.h>

/* One character, to both outputs. */
static void put(char c)
{
    vga_putc(c);
    serial_putc(c);
}

static void put_string(const char *s)
{
    if (!s)
        s = "(null)";
    while (*s)
        put(*s++);
}

/*
 * Print a number in any base (10 for decimal, 16 for hex).
 *
 * Taking "% base" gives the LAST digit, so we collect digits backwards into
 * a buffer, then print the buffer in reverse. Example, 255 in base 16:
 *   255 % 16 = 15 -> 'F', 255 / 16 = 15
 *    15 % 16 = 15 -> 'F',  15 / 16 = 0   stop.  Reversed: "FF"
 */
static void put_unsigned(uint32_t value, uint32_t base)
{
    const char *digits = "0123456789ABCDEF";
    char buf[32];
    int i = 0;

    do {
        buf[i++] = digits[value % base];
        value /= base;
    } while (value != 0);

    while (i > 0)
        put(buf[--i]);
}

static void put_signed(int32_t value)
{
    if (value < 0) {
        put('-');
        /* Negate as unsigned so the most negative int doesn't overflow. */
        put_unsigned((uint32_t)0 - (uint32_t)value, 10);
    } else {
        put_unsigned((uint32_t)value, 10);
    }
}

void kvprintf(const char *fmt, va_list args)
{
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            put(*fmt);
            continue;
        }

        fmt++; /* look at the letter after '%' */
        switch (*fmt) {
        case 'd': put_signed(va_arg(args, int32_t));                 break;
        case 'u': put_unsigned(va_arg(args, uint32_t), 10);          break;
        case 'x': put_string("0x");
                  put_unsigned(va_arg(args, uint32_t), 16);          break;
        case 'c': put((char)va_arg(args, int));                      break;
        case 's': put_string(va_arg(args, const char *));            break;
        case '%': put('%');                                          break;
        case '\0': return;                     /* template ended right after '%' */
        default:  put('%'); put(*fmt);          /* unknown: print it as-is */
        }
    }
}

void kprintf(const char *fmt, ...)
{
    /* Interrupts off while we print, so the timer cannot switch to another
     * task halfway through a line and mix two messages together. */
    uint32_t flags = irq_save();

    va_list args;
    va_start(args, fmt);
    kvprintf(fmt, args);
    va_end(args);

    irq_restore(flags);
}
